/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026 John Cairns <john@2ad.com>
 */

/*
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301  USA
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "gmanattributes.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmancomposite.h"
#include "gmandenoise.h"
#include "gmanemitter.h"
#include "gmanframebuffer.h"
#include "gmanlightsourcemgr.h"
#include "gmanlog.h"
#include "gmanmath.h"
#include "gmanmatrix4.h"
#include "gmannormal.h"
#include "gmanoptions.h"
#include "gmanparallel.h"
#include "gmanpathtracerenderer.h"
#include "gmanpathtracerweights.h"
#include "gmanpoint.h"
#include "gmanprimitive.h"
#include "gmanprimitivefactory.h"
#include "gmanray.h"
#include "gmanraybvh.h"
#include "gmanrayoccluder.h"
#include "gmanrayprimitive.h"
#include "gmanreal.h"
#include "gmanrenderer.h"
#include "gmanrenderprogress.h"
#include "gmansamplebuffer.h"
#include "gmansampling.h"
#include "gmanshading.h"
#include "gmanstraightwalk.h"
#include "gmanvector.h"
#include "gmanviewingsystem.h"
#include "gmanworld.h"
#include "ri.h"

namespace {

// Russian roulette plays from this vertex on, counted from 0.
constexpr std::uint32_t kRouletteFirstVertex = 3;

// The survival cap of Russian roulette from kRouletteCapVertex on: every path
// ends with probability 1. Before that vertex a path that has lost no light
// always survives, so it keeps its exact radiance.
constexpr std::uint32_t kRouletteCapVertex = 64;
constexpr gman::Real kRouletteCap = (gman::Real)0.99;

} // namespace

namespace gman {

std::vector<bool> emitterScope(std::vector<gman::Emitter> const& emitters,
                               std::vector<GMANLight const*> const& lights) {
  auto scope = std::vector<bool>(emitters.size());
  for (auto j = std::size_t{0}; j < emitters.size(); ++j) {
    scope[j] = emitters[j].shape != nullptr || std::ranges::find(lights, emitters[j].light) != lights.end();
  }
  return scope;
}

Real lightChoiceWeights(std::vector<gman::Emitter> const& emitters, std::vector<bool> const& scope, GMANPoint const& p,
                        GMANRayPrimitive const* primitive, std::vector<Real>& lightWeight) {
  auto totalWeight = Real{0};
  for (auto j = std::size_t{0}; j < emitters.size(); ++j) {
    auto w = Real{0};
    if (scope[j] && emitters[j].shape != primitive) {
      w = gman::lightChoiceWeight(emitters[j], p);
    }
    lightWeight[j] = w;
    totalWeight += w;
  }
  return totalWeight;
}

Real lightChoiceProbability(std::vector<gman::Emitter> const& emitters, std::vector<bool> const& scope,
                            GMANPoint const& p, GMANRayPrimitive const* primitive, std::size_t index,
                            std::vector<Real>& lightWeight) {
  const auto totalWeight = lightChoiceWeights(emitters, scope, p, primitive, lightWeight);
  return (totalWeight > 0.0f) ? lightWeight[index] / totalWeight : 0.0f;
}

Real nextEventWeight(bool lightIsDelta, bool misEnabled, Real pLight, Real pBsdf) {
  if (lightIsDelta || !misEnabled) {
    return 1.0f;
  }
  return gman::powerHeuristic(pLight, pBsdf);
}

Real rouletteSurvival(Real throughput, std::uint32_t k) {
  if (k < kRouletteFirstVertex) {
    return Real{1};
  }
  auto cap = Real{1};
  if (k >= kRouletteCapVertex) {
    cap = kRouletteCap;
  }
  return GMANMin(cap, throughput);
}

Real emitterHitWeight(bool rayEligibleForEmitterHit, bool misEnabled, Real pBsdf, Real pLight) {
  if (rayEligibleForEmitterHit) {
    return 1.0f;
  }
  if (!misEnabled) {
    return 0.0f;
  }
  return gman::powerHeuristic(pBsdf, pLight);
}

Real escapeWeight(EmitterHitEligibility eligibility, bool hasScattered, bool misEnabled, Real pBsdf, Real pLight) {
  if (!hasScattered || eligibility == EmitterHitEligibility::suppressed) {
    return 0.0f;
  }
  return emitterHitWeight(eligibility == EmitterHitEligibility::eligible, misEnabled, pBsdf, pLight);
}

EmitterHitEligibility nextEmitterHitEligibility(EmitterHitEligibility current, bool isDelta, bool isTransmission) {
  if (!isDelta) {
    return EmitterHitEligibility::weighted;
  }
  if (!isTransmission) {
    return EmitterHitEligibility::eligible;
  }
  return current == EmitterHitEligibility::eligible ? EmitterHitEligibility::eligible
                                                    : EmitterHitEligibility::suppressed;
}

void addPath(SlotStatistics& stats, GMANColor const& L, GMANColor const& alphaHat) {
  const auto values = std::array<double, SlotStatistics::kChannels>{
      L.getRed(), L.getGreen(), L.getBlue(), alphaHat.getRed(), alphaHat.getGreen(), alphaHat.getBlue()};
  ++stats.paths;
  const auto count = static_cast<double>(stats.paths);
  for (auto q = std::size_t{0}; q < SlotStatistics::kChannels; ++q) {
    const auto delta = values[q] - stats.mean[q];
    stats.mean[q] += delta / count;
    stats.sumSquaredDeviations[q] += delta * (values[q] - stats.mean[q]);
  }
}

std::uint32_t requiredPaths(SlotStatistics const& pilot, Real tolerance, std::uint32_t minPaths,
                            std::uint32_t maxPaths) {
  if (pilot.paths < 2 || !(tolerance > 0.0f)) {
    return maxPaths;
  }
  const auto degrees = static_cast<double>(pilot.paths) - 1.0;
  auto variance = 0.0;
  for (auto const sumSquares : pilot.sumSquaredDeviations) {
    const auto channelVariance = sumSquares / degrees;
    if (!std::isfinite(channelVariance)) {
      return maxPaths;
    }
    variance = std::max(variance, channelVariance);
  }
  const auto squaredTolerance = static_cast<double>(tolerance) * static_cast<double>(tolerance);
  const auto required = std::floor(variance / squaredTolerance) + 1.0;
  return static_cast<std::uint32_t>(GMANClamp(required, static_cast<double>(minPaths), static_cast<double>(maxPaths)));
}

} // namespace gman

namespace {

// Pins every image this plugin renders; changing it moves all of them.
constexpr std::uint32_t kSeed = 0x9e3779b9u;

// Seeds the pattern of the fresh batch, a hash stream independent of kSeed's.
constexpr std::uint32_t kFreshSeed = 0x7f4a7c15u;

constexpr char const* kDenoiseAtrous = "atrous";
constexpr char const* kDenoiseNone = "none";

gman::Real meanChannel(GMANColor const& c) { return (c.getRed() + c.getGreen() + c.getBlue()) / (gman::Real)3.0; }

gman::Real maxChannel(GMANColor const& c) { return GMANMax(c.getRed(), c.getGreen(), c.getBlue()); }

bool colorFinite(GMANColor const& c) {
  return std::isfinite(c.getRed()) && std::isfinite(c.getGreen()) && std::isfinite(c.getBlue());
}

// Orders light lists by their contents, so a vertex finds the scope of the
// list of its primitive without a primitive pointer.
struct LightListOrder {
  bool operator()(std::vector<GMANLight const*> const& a, std::vector<GMANLight const*> const& b) const {
    return std::ranges::lexicographical_compare(a, b, std::less<>());
  }
};

// gman::emitterScope of each distinct Appearance::lights among the world's
// primitives, built once before the rows run and used as const by every one of
// them. The faces of a mesh, which the BVH holds in its place, carry the light
// list of the mesh.
using EmitterScopes = std::map<std::vector<GMANLight const*>, std::vector<bool>, LightListOrder>;

EmitterScopes buildEmitterScopes(GMANWorld const& world, std::vector<gman::Emitter> const& emitters) {
  auto scopes = EmitterScopes();
  for (auto const& primitive : world.ofType<GMANRayPrimitive>()) {
    auto const& lights = primitive.getAppearance().lights;
    if (!scopes.contains(lights)) {
      scopes.emplace(lights, gman::emitterScope(emitters, lights));
    }
  }
  return scopes;
}

// The contribution of a single path to a slot: its radiance and coverage
// estimate, whether its camera ray hit anything, the camera-space z of that
// first hit if so and whether every channel it touched stayed finite. A
// guided path also carries the albedo of that first hit and its camera-facing
// normal, the normal in the channels of a colour, each black where it was not
// finite.
struct PathResult {
  GMANColor L = gman::kBlack;
  GMANColor alphaHat = gman::kBlack;
  GMANColor albedo = gman::kBlack;
  GMANColor normal = gman::kBlack;
  bool finite = true;
  bool hasFirstHit = false;
  gman::Real firstHitZ = 0.0f;
};

GMANColor finiteOrBlack(GMANColor const& c) { return colorFinite(c) ? c : gman::kBlack; }

// The guides of the first hit of the camera ray: its albedo, where shade
// would shade point, and its normal, unit length and turned to face the ray.
void recordGuides(PathResult& result, gman::Appearance const& appearance, gman::SurfacePoint const& point,
                  GMANMatrix4 const& cameraToWorld) {
  result.albedo = finiteOrBlack(gman::albedo(appearance, point, cameraToWorld));
  auto facing = point.N;
  facing = gman::normalized(facing).value_or(facing);
  const auto side = facing.dot(point.I) > 0.0f ? gman::Real{-1} : gman::Real{1};
  result.normal = finiteOrBlack(GMANColor(side * facing.getX(), side * facing.getY(), side * facing.getZ()));
}

// The pass-through branch of coverage: the path continues straight along its
// direction, weighted by (1 - Os)/qPass. Returns false once a straight run of
// more than kMaxCompositeLayers such vertices ends the path.
bool passThrough(GMANHit const& hit, gman::SurfacePoint const& point, GMANColor const& os, gman::Real qPass,
                 gman::Real surfaceMagnitude, GMANColor& beta, int& passThroughRun, GMANRay& ray) {
  beta = beta * ((gman::kWhite - os) / qPass);
  ++passThroughRun;
  if (passThroughRun > gman::kMaxCompositeLayers) {
    return false;
  }
  const auto origin = gman::offsetOrigin(hit.point, point.Ng, ray.getDirection(), surfaceMagnitude);
  ray = GMANRay(origin, ray.getDirection());
  return true;
}

bool isAmbient(GMANLight const* light) { return light->getType() == GMAN_LIGHT_AMBIENT; }

bool isDome(gman::Emitter const& emitter) { return emitter.light->getType() == GMAN_LIGHT_DOME; }

bool isAreaOrDome(gman::Emitter const& emitter) { return emitter.shape != nullptr || isDome(emitter); }

// What the ambient lights in the light list of appearance add to the Ci of the
// shader: gman::shade under those lights alone less gman::shade under none, so
// whatever else the shader adds, an environment, constant or emission term,
// cancels. Black where the layer has no shader or no ambient light.
GMANColor layerAmbient(gman::Appearance const& appearance, gman::SurfacePoint const& point,
                       GMANMatrix4 const& cameraToWorld) {
  if (!appearance.shader || !std::ranges::any_of(appearance.lights, isAmbient)) {
    return gman::kBlack;
  }
  auto probe = appearance;
  probe.lights.clear();
  std::ranges::copy_if(appearance.lights, std::back_inserter(probe.lights), isAmbient);
  const auto lit = gman::shade(probe, point, cameraToWorld, nullptr, nullptr, nullptr);
  probe.lights.clear();
  const auto unlit = gman::shade(probe, point, cameraToWorld, nullptr, nullptr, nullptr);
  return lit.Ci - unlit.Ci;
}

// The ambient composite along the straight run that starts at ray, whose
// nearest hit is hit on hitPrimitive: each layer's ambient Ci, composited
// front to back as GMANRayTracer::compositeLayers composites a run, ending
// where it ends: at a layer with no transmission, at no further hit
// or after gman::kMaxCompositeLayers layers.
GMANColor ambientAlongRun(GMANRayBVH const& bvh, GMANRay const& ray, GMANHit const& hit,
                          GMANRayPrimitive const& hitPrimitive, GMANMatrix4 const& cameraToWorld) {
  auto running = gman::Composite{};
  auto layerRay = ray;
  auto layerHit = hit;
  auto const* layerPrimitive = &hitPrimitive;
  for (auto layer = 0; layer < gman::kMaxCompositeLayers && layerPrimitive != nullptr; ++layer) {
    const auto point = gman::hitSurfacePoint(layerRay, layerHit);
    auto const& appearance = layerPrimitive->getAppearance();
    const auto oi = gman::opacity(appearance, point, cameraToWorld);
    running = gman::composeBehind(running, layerAmbient(appearance, point, cameraToWorld), oi);
    if (gman::transmissionNegligible(running.transmission)) {
      break;
    }
    const auto origin = gman::offsetOrigin(point.P, point.Ng, layerRay.getDirection(), point.surfaceMagnitude);
    layerRay = GMANRay(origin, layerRay.getDirection());
    layerHit = GMANHit();
    layerPrimitive = nullptr;
    if (!bvh.nearestHit(layerRay, layerHit, layerPrimitive)) {
      break;
    }
  }
  return running.colour;
}

// Chooses one emitter at the shading point p and returns true.
//
// chosen is set to the index of the selected emitter, and pj to its
// probability, which is its weight divided by the total weight. The choice uses
// the random number at dimension 2 + 5k of the path, with k the index of the
// vertex.
//
// Returns false, with chosen and pj unchanged, when no emitter has positive
// weight at p or the total weight is not finite.
//
// scope holds one on/off flag per emitter for the light list of the shading
// point (see emitterScope). primitive is the primitive of the shading point.
// The weight of an emitter comes from lightChoiceWeights. It is 0 when scope
// excludes the emitter. It is also 0 when the shape of the emitter is
// primitive, because p lies on that surface. Otherwise it is
// gman::lightChoiceWeight. For a delta emitter that is the mean channel of the
// radiance of a fixed preview draw. For a dome light it is pi times the mean
// radiance. For an area emitter it is power / (4 max(d^2, r^2)), with d the
// distance from p to the placed centre and r the bounding radius. The floor r
// keeps the weight positive wherever the emitter contributes.
//
// lightWeight is the per-path buffer of the caller, sized to emitters.size()
// and overwritten in place.
bool chooseLight(std::vector<gman::Emitter> const& emitters, std::vector<bool> const& scope, GMANPoint const& p,
                 GMANRayPrimitive const* primitive, std::uint32_t seed, int sx, int sy, std::uint32_t i,
                 std::uint32_t N, std::uint32_t k, std::vector<gman::Real>& lightWeight, std::size_t& chosen,
                 gman::Real& pj) {
  const auto totalWeight = lightChoiceWeights(emitters, scope, p, primitive, lightWeight);
  if (!(totalWeight > 0.0f) || !std::isfinite(totalWeight)) {
    return false;
  }

  const auto lightU = gman::sample1D(seed, sx, sy, i, N, 2u + 5u * k);
  const auto target = lightU * totalWeight;
  auto cumulative = gman::Real{0};
  auto lastPositive = std::size_t{0};
  auto found = false;
  chosen = 0;
  for (auto j = std::size_t{0}; j < emitters.size(); ++j) {
    if (lightWeight[j] > 0.0f) {
      lastPositive = j;
    }
    cumulative += lightWeight[j];
    if (!found && cumulative > target) {
      chosen = j;
      found = true;
    }
  }
  if (!found) {
    chosen = lastPositive;
  }

  // lightChoiceWeights computed the weights of this vertex above. The weight of
  // an emitter hit computes this same probability through that one function
  // again, from the same point, primitive and scope, so the two sides agree.
  pj = lightWeight[chosen] / totalWeight;
  return true;
}

// The initial direction and distance of a shadow walk from origin. When
// keepsDirection holds (a delta or dome light draw), the walk keeps the wi and
// the true distance of the draw. That distance is RI_INFINITY for a distant
// light and a dome light. An area draw starts along the unit direction from
// origin to shadowTarget, over their distance, because the small offset of
// origin from the shading point moves the end point of the true walk by a
// comparable amount.
struct ShadowWalkStart {
  GMANVector wi;
  gman::Real distance;
};

ShadowWalkStart shadowWalkStart(GMANPoint const& origin, gman::EmitterSample const& es, bool keepsDirection) {
  if (keepsDirection) {
    return {es.wi, es.distance};
  }
  auto toTarget = GMANVector(origin, es.shadowTarget);
  const auto distance = gman::magnitude(toTarget);
  toTarget = gman::normalized(toTarget).value_or(toTarget);
  return {toTarget, distance};
}

// One light sample's shadowed contribution: betaResponse (throughput times the
// response of the view, which includes the cosine and the terminator factor)
// scaled by weight / pLight, the Cl of the light and the transmittance v of the
// shadow walk. The weight multiplies all of v, its dielectric part included,
// which the straight walk of a BSDF draw adds with the complementary weight.
GMANColor weightedShadowedTerm(GMANColor const& betaResponse, gman::Real pLight, gman::Real weight, GMANColor const& cl,
                               GMANColor const& v) {
  auto term = betaResponse * (weight / pLight);
  term = term * cl;
  return term * v;
}

// One light drawn for a shading point: the emitter that chooseLight selected,
// a sample of it as seen from the point, and pdf, the probability of choosing
// that emitter times the pdf of the sample.
struct LightDraw {
  gman::Emitter const* emitter;
  gman::EmitterSample sample;
  gman::Real pdf;
};

// Draws one light for the shading point p of a path vertex. chooseLight selects
// one emitter from scope, which holds one on/off flag per emitter for the light
// list of the shading point (see emitterScope). primitive is the primitive of
// the shading point. The direction toward the emitter is drawn from the random
// pair (u1, u2) at dimension 3 + 5k, where k is the index of the vertex in the
// path. That dimension is reserved for this draw and distinct from the fixed
// preview draw of chooseLight.
//
// The result is empty when chooseLight selects no emitter, when the pdf of the
// draw is not positive or when the Cl of the sample is black.
//
// lightWeight is the per-path buffer of the caller, sized to emitters.size() and
// overwritten in place.
std::optional<LightDraw> drawLight(std::vector<gman::Emitter> const& emitters, std::vector<bool> const& scope,
                                   GMANPoint const& p, GMANRayPrimitive const* primitive, std::uint32_t seed, int sx,
                                   int sy, std::uint32_t i, std::uint32_t N, std::uint32_t k,
                                   std::vector<gman::Real>& lightWeight) {
  auto chosen = std::size_t{0};
  auto pj = gman::Real{0};
  if (!chooseLight(emitters, scope, p, primitive, seed, sx, sy, i, N, k, lightWeight, chosen, pj)) {
    return std::nullopt;
  }
  const auto uv = gman::sample2D(seed, sx, sy, i, N, 3u + 5u * k);
  const auto sample = gman::sample(emitters[chosen], p, uv.u1, uv.u2);
  const auto pdf = pj * sample.pdf;
  if (!(pdf > gman::Real{0}) || gman::isBlack(sample.Cl)) {
    return std::nullopt;
  }
  return LightDraw{&emitters[chosen], sample, pdf};
}

// The transmittance of the shadow walk from point to the light of the draw. The
// walk starts at the origin of shadowStart, offset off the surface, and takes
// its direction and distance from shadowWalkStart.
gman::ShadowWalkResult walkToLight(GMANRayBVH const& bvh, gman::SurfacePoint const& point, LightDraw const& light,
                                   GMANMatrix4 const& cameraToWorld) {
  auto const& es = light.sample;
  const auto start = gman::shadowStart(point, es.wi);
  const auto origin = gman::offsetOrigin(start.origin, point.Ng, es.wi, point.surfaceMagnitude);
  const auto keepsDirection = es.isDelta || isDome(*light.emitter);
  const auto aim = shadowWalkStart(origin, es, keepsDirection);
  return gman::shadowWalk(bvh, origin, aim.wi, aim.distance, keepsDirection, es.shadowTarget, cameraToWorld,
                          start.terminatorOrigin, gman::ShadowTransmissionMode::straightThrough);
}

// Next-event estimation at a scattering vertex. Returns the shadowed
// contribution of one light sample to the radiance L of the path, scaled by the
// throughput beta of the path.
//
// view is the BSDF at the shading point frozen toward the direction back
// along the incoming ray; its response includes the cosine against the shading
// normal and the terminator factor. misEnabled is true when multiple importance
// sampling is enabled. hitPrimitive is the primitive of the shading point. It is
// excluded from the choice, because no light from a primitive reaches a point
// on that primitive. scope, k and lightWeight go to drawLight.
//
// The result is black when drawLight is empty or when the view is black toward
// the draw. The view is tested before the shadow walk, which costs many times
// what eval does and which a black response makes pointless.
//
// The weight of the contribution is 1 for a delta light, since a BSDF-sampled
// ray cannot reach it. It is also 1 when misEnabled is false. Otherwise the
// emitter is an area emitter or a dome light, and the weight is
// nextEventWeight: the power heuristic between the density of the draw and the
// density of the view toward the same direction. It multiplies the whole
// transmittance of the shadow walk.
GMANColor nextEventEstimation(GMANRayBVH const& bvh, std::vector<gman::Emitter> const& emitters,
                              std::vector<bool> const& scope, GMANRayPrimitive const* hitPrimitive,
                              gman::SurfacePoint const& point, gman::BSDFView const& view, GMANColor const& beta,
                              GMANMatrix4 const& cameraToWorld, std::uint32_t seed, int sx, int sy, std::uint32_t i,
                              std::uint32_t N, std::uint32_t k, std::vector<gman::Real>& lightWeight, bool misEnabled) {
  const auto light = drawLight(emitters, scope, point.P, hitPrimitive, seed, sx, sy, i, N, k, lightWeight);
  if (!light) {
    return gman::kBlack;
  }

  auto const& es = light->sample;
  const auto response = view.eval(es.wi);
  if (gman::isBlack(response)) {
    return gman::kBlack;
  }

  const auto pBsdf = view.pdf(es.wi);
  const auto weight = gman::nextEventWeight(es.isDelta, misEnabled, light->pdf, pBsdf);
  const auto walk = walkToLight(bvh, point, *light, cameraToWorld);
  return weightedShadowedTerm(beta * response, light->pdf, weight, es.Cl, walk.v);
}

// The BSDF draw that carries a path onward: its direction, its solid-angle
// pdf (the multiple importance sampling (MIS) weight of an emitter hit uses it
// for a non-delta departure), whether the lobe sampled is a delta lobe and
// whether wi lies on the opposite side of the geometric normal from wo (a
// delta transmission; meaningless unless isDelta). The last is the input of
// the emitter-hit eligibility chain.
struct BSDFStepDraw {
  GMANVector wi;
  gman::Real pdf;
  bool isDelta;
  bool isTransmission;
};

// The BSDF step: draws a direction from view and multiplies beta by the weight
// of the draw, which carries the cosine and the terminator factor, and etaScale
// by the eta scale of the draw; then Russian roulette, which keeps the path
// with the gman::rouletteSurvival of the largest channel of beta * etaScale and
// divides beta by it. Returns nullopt, ending the path, on a pdf of 0 or a lost
// roulette draw. A non-finite beta likewise ends the path and clears finite.
std::optional<BSDFStepDraw> bsdfStepAndRoulette(gman::BSDFView const& view, GMANVector const& wo,
                                                gman::SurfacePoint const& point, std::uint32_t seed, int sx, int sy,
                                                std::uint32_t i, std::uint32_t N, std::uint32_t k, GMANColor& beta,
                                                gman::Real& etaScale, bool& finite) {
  const auto uvBsdf = gman::sample2D(seed, sx, sy, i, N, 4u + 5u * k);
  const auto sample = view.sample(uvBsdf.u1, uvBsdf.u2);
  if (!(sample.pdf > 0.0f)) {
    return std::nullopt;
  }

  beta = beta * sample.weight;
  if (!colorFinite(beta)) {
    finite = false;
    return std::nullopt;
  }

  etaScale = etaScale * sample.etaScale;

  const auto q = gman::rouletteSurvival(maxChannel(beta * etaScale), k);
  const auto rouletteU = gman::sample1D(seed, sx, sy, i, N, 5u + 5u * k);
  if (!(rouletteU < q)) {
    return std::nullopt;
  }
  beta = beta / q;

  // The geometric normal, not the shading normal: the emitter-hit chain rule
  // tests whether a crossing leaves the geometric side of the surface, not
  // whether a bump-perturbed shading normal does.
  const auto isTransmission = (point.Ng.dot(wo) > 0.0f) != (point.Ng.dot(sample.wi) > 0.0f);
  return BSDFStepDraw{sample.wi, sample.pdf, sample.isDelta, isTransmission};
}

// The emitter-hit term at a hit, added once per vertex before anything else
// there. It is black unless the area light of the hit is eligible and
// supported, the geometric normal of the hit faces the incoming ray and
// eligibility is not suppressed. An eligible and supported area light is
// present in emitters, which already filters both, and a face of a polygon
// mesh matches the emitter that names its mesh. Eligibility is suppressed
// after a straight delta-transmission chain back to a non-delta departure,
// whose shadow ray and straight walk carry this light through those surfaces.
// Eligibility eligible gives weight 1: the one case with no competing
// technique, or the one where the next-event estimation term at the departing
// vertex is already black, so the hit duplicates no light that next-event
// estimation adds. Otherwise (weighted) the departure was a non-delta draw,
// from departureP on departurePrimitive under departureScope, the
// emitterScope of the departing vertex, with the density departurePdf that
// the draw reports. The term is weighted by emitterHitWeight against the
// light-choice and solid-angle density that next-event estimation would have
// used for this same emitter from that same departure, and the weight is 0
// when misEnabled is false. departureScope is the scope of the departure,
// never that of this hit: next-event estimation at the departure drew from
// it, so a weight computed through any other scope would not sum to 1 with
// the weight of that draw. lightWeight is the per-path buffer of the caller,
// sized to emitters.size() and free at this point, since next-event
// estimation at the same vertex runs after it.
GMANColor emitterHitLe(std::vector<gman::Emitter> const& emitters, GMANRayPrimitive const* hitPrimitive,
                       gman::Appearance const& appearance, GMANHit const& hit, gman::SurfacePoint const& point,
                       gman::EmitterHitEligibility eligibility, bool misEnabled, GMANPoint const& departureP,
                       GMANRayPrimitive const* departurePrimitive, std::vector<bool> const* departureScope,
                       gman::Real departurePdf, std::vector<gman::Real>& lightWeight) {
  if (appearance.areaLight == nullptr || eligibility == gman::EmitterHitEligibility::suppressed) {
    return gman::kBlack;
  }
  const auto emitter = gman::emitterIndex(emitters, hitPrimitive);
  if (!emitter) {
    return gman::kBlack;
  }
  const auto j = *emitter;
  const auto geometricNormal = GMANNormal(hit.normal.getX(), hit.normal.getY(), hit.normal.getZ());
  const auto cosTheta = geometricNormal.dot(-point.I);
  if (!(cosTheta > 0.0f)) {
    return gman::kBlack;
  }
  const auto rayEligible = eligibility == gman::EmitterHitEligibility::eligible;
  auto pLight = gman::Real{0};
  if (misEnabled && !rayEligible) {
    pLight = gman::lightChoiceProbability(emitters, *departureScope, departureP, departurePrimitive, j, lightWeight) *
             gman::lightSolidAnglePdf(emitters[j], departureP, point.P, geometricNormal);
  }
  const auto weight = gman::emitterHitWeight(rayEligible, misEnabled, departurePdf, pLight);
  return emitters[j].light->getCl() * weight;
}

// A straight walk whose first hit is the next hit of the path: the throughput
// of the draw that it follows and the terminator origin of its start.
struct PendingWalk {
  GMANColor beta;
  GMANPrimitive const* terminatorOrigin;
};

// The mutable state of one path as it walks its vertices.
//
// result accumulates the radiance and coverage of the path. beta and etaScale
// are its throughput and eta-scale. hasScattered records whether the path has
// scattered yet. ray is the current ray, and passThroughRun is the length of its
// run of straight pass-through vertices.
//
// eligibility is the current emitter-hit eligibility. After a non-delta
// departure, departureP, departurePrimitive, departureScope and departurePdf
// hold the shading point, primitive, emitter scope and BSDF-sample density of
// that departure. They are used only when eligibility is weighted. lastScope is
// the emitter scope of the last scattering vertex, delta or not. It is null
// until the path scatters.
//
// walksDraws holds when multiple importance sampling is on and an emitter is an
// area or dome light: each non-delta draw then adds the light of its straight
// walk. pendingWalk holds the walk of the last draw from its vertex until the
// next hit of the path, which is the first hit of the walk.
//
// lightWeight is the chooseLight scratch buffer, sized once to emitters.size()
// and reused at every vertex. guided is true when the path records the guides
// of its first hit.
//
// onEyeChain holds until the first non-delta bounce of the path. ambientDue
// holds from the start of each straight run on the eye chain until the first
// hit of the run adds its ambient composite. ambientPresent records whether any
// primitive's light list holds an ambient light. Without one, ambientDue never
// holds and no run is walked.
struct PathState {
  PathResult result;
  GMANColor beta = gman::kWhite;
  gman::Real etaScale = 1.0f;
  bool hasScattered = false;
  bool onEyeChain = true;
  bool ambientDue;
  bool ambientPresent;
  // The camera ray itself is eligible: it carries no earlier BSDF draw, so
  // it has no earlier next-event estimate to double.
  gman::EmitterHitEligibility eligibility = gman::EmitterHitEligibility::eligible;
  GMANPoint departureP;
  GMANRayPrimitive const* departurePrimitive = nullptr;
  std::vector<bool> const* departureScope = nullptr;
  gman::Real departurePdf = 0.0f;
  std::vector<bool> const* lastScope = nullptr;
  bool walksDraws = false;
  std::optional<PendingWalk> pendingWalk;
  int passThroughRun = 0;
  GMANRay ray;
  std::vector<gman::Real> lightWeight;
  bool guided;

  PathState(GMANRay const& cameraRay, std::size_t emitterCount, bool wantsGuides, bool sceneHasAmbient)
      : ambientDue(sceneHasAmbient), ambientPresent(sceneHasAmbient), ray(cameraRay), lightWeight(emitterCount),
        guided(wantsGuides) {}
};

// Adds the ambient composite along the straight run that hit starts, weighted
// by the path's delta throughput, when the run is due one.
void addRunAmbient(PathState& state, GMANRayBVH const& bvh, GMANHit const& hit, GMANRayPrimitive const& hitPrimitive,
                   GMANMatrix4 const& cameraToWorld) {
  if (!state.ambientDue) {
    return;
  }
  state.ambientDue = false;
  state.result.L =
      state.result.L + state.beta * state.etaScale * ambientAlongRun(bvh, state.ray, hit, hitPrimitive, cameraToWorld);
}

// Ends the current straight run with a bounce: the path stays on its eye chain
// through a delta bounce alone, and the next run is due its ambient composite
// while it does.
void followEyeChain(PathState& state, bool bounceIsDelta) {
  state.onEyeChain = state.onEyeChain && bounceIsDelta;
  state.ambientDue = state.onEyeChain && state.ambientPresent;
}

// Adds beta times the light of the straight walk from origin along wi, the
// direction of the draw at the departure that state holds. first, when it
// holds one, is the walk's first hit, already found and shaded.
void addWalk(PathState& state, GMANRayBVH const& bvh, std::vector<gman::Emitter> const& emitters,
             GMANMatrix4 const& cameraToWorld, GMANColor const& beta, GMANPoint const& origin, GMANVector const& wi,
             GMANPrimitive const* terminatorOrigin, std::optional<gman::ShadedHit> const& first) {
  const auto departure =
      gman::Departure{state.departureP, state.departurePrimitive, state.departureScope, state.departurePdf};
  state.result.L = state.result.L + beta * gman::straightWalkLight(bvh, emitters, cameraToWorld, departure, origin, wi,
                                                                   terminatorOrigin, first, state.lightWeight);
}

// Completes the pending walk at hit, the hit of the path's ray, from the
// coverage and BSDF of that hit.
void completeWalk(PathState& state, GMANRayBVH const& bvh, std::vector<gman::Emitter> const& emitters,
                  GMANMatrix4 const& cameraToWorld, GMANHit const& hit, GMANRayPrimitive const& hitPrimitive,
                  GMANColor const& coverage, gman::BSDF const& bsdf) {
  const auto first = gman::ShadedHit{hit, hitPrimitive, coverage, bsdf};
  addWalk(state, bvh, emitters, cameraToWorld, state.pendingWalk->beta, state.ray.getOrigin(), state.ray.getDirection(),
          state.pendingWalk->terminatorOrigin, first);
  state.pendingWalk.reset();
}

// Starts the straight walk of a non-delta draw along wi from point: run here
// when gman::shadowStart lifts its origin and left pending otherwise.
void startWalk(PathState& state, GMANRayBVH const& bvh, std::vector<gman::Emitter> const& emitters,
               GMANMatrix4 const& cameraToWorld, gman::SurfacePoint const& point, GMANVector const& wi) {
  const auto start = gman::straightWalkStart(point, wi);
  if (start.leavesSurfacePoint) {
    state.pendingWalk = PendingWalk{state.beta, start.terminatorOrigin};
    return;
  }
  addWalk(state, bvh, emitters, cameraToWorld, state.beta, start.origin, wi, start.terminatorOrigin, std::nullopt);
}

// The work of one vertex, once a hit is found: the ambient composite along the
// straight run that this hit starts, when one is due, then the Le of an
// eligible emitter hit, then the pass-through of coverage or scattering with
// next-event estimation, drawn from the emitters that the light list of the
// hit primitive includes, then a BSDF-sampled bounce. Either branch first
// completes the pending walk of the last draw. A non-delta bounce starts its
// straight walk. Updates state in place and returns false to end the path
// here.
bool tracePathVertex(GMANRayBVH const& bvh, std::vector<gman::Emitter> const& emitters, EmitterScopes const& scopes,
                     GMANMatrix4 const& cameraToWorld, GMANHit const& hit, GMANRayPrimitive const* hitPrimitive,
                     std::uint32_t seed, int sx, int sy, std::uint32_t i, std::uint32_t N, std::uint32_t k,
                     bool misEnabled, PathState& state) {
  const auto point = gman::hitSurfacePoint(state.ray, hit);
  auto const& appearance = hitPrimitive->getAppearance();
  const auto surfaceMagnitude = point.surfaceMagnitude;

  if (k == 0 && state.guided) {
    recordGuides(state.result, appearance, point, cameraToWorld);
  }

  addRunAmbient(state, bvh, hit, *hitPrimitive, cameraToWorld);

  state.result.L =
      state.result.L + state.beta * emitterHitLe(emitters, hitPrimitive, appearance, hit, point, state.eligibility,
                                                 misEnabled, state.departureP, state.departurePrimitive,
                                                 state.departureScope, state.departurePdf, state.lightWeight);

  const auto os = gman::clampCoverage(gman::opacity(appearance, point, cameraToWorld));
  const auto qPass = meanChannel(gman::kWhite - os);
  const auto coverageU = gman::sample1D(seed, sx, sy, i, N, 1u + 5u * k);
  if (coverageU < qPass) {
    if (state.pendingWalk) {
      completeWalk(state, bvh, emitters, cameraToWorld, hit, *hitPrimitive, os,
                   gman::bsdf(appearance, point, cameraToWorld));
    }
    return passThrough(hit, point, os, qPass, surfaceMagnitude, state.beta, state.passThroughRun, state.ray);
  }

  // Coverage: scatter.
  state.passThroughRun = 0;
  state.hasScattered = true;
  state.beta = state.beta * (os / ((gman::Real)1.0 - qPass));
  const auto wo = -point.I;
  const auto bsdf = gman::bsdf(appearance, point, cameraToWorld);
  if (state.pendingWalk) {
    completeWalk(state, bvh, emitters, cameraToWorld, hit, *hitPrimitive, os, bsdf);
  }
  const auto view = bsdf.toward(wo);
  auto const& scope = scopes.at(appearance.lights);
  state.lastScope = &scope;
  state.result.L =
      state.result.L + nextEventEstimation(bvh, emitters, scope, hitPrimitive, point, view, state.beta, cameraToWorld,
                                           seed, sx, sy, i, N, k, state.lightWeight, misEnabled);
  const auto draw =
      bsdfStepAndRoulette(view, wo, point, seed, sx, sy, i, N, k, state.beta, state.etaScale, state.result.finite);
  if (!draw) {
    return false;
  }
  state.eligibility = gman::nextEmitterHitEligibility(state.eligibility, draw->isDelta, draw->isTransmission);
  followEyeChain(state, draw->isDelta);
  if (!draw->isDelta) {
    state.departureP = hit.point;
    state.departurePrimitive = hitPrimitive;
    state.departureScope = &scope;
    state.departurePdf = draw->pdf;
  }
  const auto origin = gman::offsetOrigin(hit.point, point.Ng, draw->wi, surfaceMagnitude);
  state.ray = GMANRay(origin, draw->wi);
  if (state.walksDraws && !draw->isDelta) {
    startWalk(state, bvh, emitters, cameraToWorld, point, draw->wi);
  }
  return true;
}

// The dome light radiance that an escaped ray adds. It is the radiance of each
// dome light that the escape scope includes, times escapeWeight.
//
// The term is black before the first scattering vertex of the path, because a
// camera ray that escapes before any bounce returns the background.
//
// The escape scope is the scope of the last scattering vertex. After a
// non-delta departure (weighted) that is departureScope, the scope from which
// next-event estimation sampled. The weight is then the power heuristic against
// the density with which next-event estimation would have drawn the same
// direction, which is the light choice under departureScope times the pdf of
// the uniform sphere. This weight and the weight of next-event estimation sum
// to 1.
//
// After a delta chain, the scope of the last delta vertex applies with weight
// 1, because no competing technique exists there. A suppressed chain adds 0,
// since the shadow ray and the straight walk of its departure carry the dome
// light through those surfaces. A dome light that the scope excludes also adds
// 0, because next-event estimation never samples it.
GMANColor escapedDome(std::vector<gman::Emitter> const& emitters, PathState& state, bool misEnabled) {
  if (!state.hasScattered) {
    return gman::kBlack;
  }
  const auto weighted = state.eligibility == gman::EmitterHitEligibility::weighted;
  auto const* const scope = weighted ? state.departureScope : state.lastScope;
  auto radiance = gman::kBlack;
  for (auto j = std::size_t{0}; j < emitters.size(); ++j) {
    if (!isDome(emitters[j]) || !(*scope)[j]) {
      continue;
    }
    auto pLight = gman::Real{0};
    if (weighted && misEnabled) {
      pLight = gman::lightChoiceProbability(emitters, *state.departureScope, state.departureP, state.departurePrimitive,
                                            j, state.lightWeight) *
               gman::uniformSpherePdf();
    }
    const auto weight =
        gman::escapeWeight(state.eligibility, state.hasScattered, misEnabled, state.departurePdf, pLight);
    radiance = radiance + emitters[j].light->getCl() * weight;
  }
  return radiance;
}

// Traces one path from cameraRay.
//
// A vertex adds the ambient composite of its eye-chain run and the Le of an
// emitter hit, weighted by gman::emitterHitWeight. The path then either passes
// straight through (coverage) or scatters. A scattering vertex evaluates
// next-event estimation with one emitter chosen from those that its scope
// includes. It then samples a BSDF bounce, with Russian roulette, and a
// non-delta bounce adds the light of its straight walk.
//
// The path ends when it escapes, is rouletted out, fails a BSDF draw or runs
// past the composite-layer cap on a straight run of pass-throughs. An escape
// adds the background and, once the path has scattered, the dome light term.
//
// (sx, sy) is the absolute sample-grid coordinate of the slot. (i, N) is the
// index of the path among the N of its pattern. Every random draw is a pure
// function of seed, these four values and a per-vertex dimension, so no state
// passes between paths or slots.
PathResult tracePath(GMANRayBVH const& bvh, std::vector<gman::Emitter> const& emitters, EmitterScopes const& scopes,
                     GMANMatrix4 const& cameraToWorld, GMANColor const& background, GMANRay cameraRay,
                     std::uint32_t seed, int sx, int sy, std::uint32_t i, std::uint32_t N, bool misEnabled, bool guided,
                     bool ambientPresent) {
  auto state = PathState(cameraRay, emitters.size(), guided, ambientPresent);
  state.walksDraws = misEnabled && std::ranges::any_of(emitters, isAreaOrDome);
  auto escaped = false;
  for (auto k = std::uint32_t{0};; ++k) {
    auto hit = GMANHit();
    auto const* hitPrimitive = static_cast<GMANRayPrimitive const*>(nullptr);
    const auto hitFound = bvh.nearestHit(state.ray, hit, hitPrimitive);
    if (k == 0 && hitFound) {
      state.result.hasFirstHit = true;
      state.result.firstHitZ = hit.point.getZ();
    }
    if (!hitFound) {
      state.result.L = state.result.L + state.beta * background;
      state.result.L = state.result.L + state.beta * escapedDome(emitters, state, misEnabled);
      escaped = true;
      break;
    }
    if (!tracePathVertex(bvh, emitters, scopes, cameraToWorld, hit, hitPrimitive, seed, sx, sy, i, N, k, misEnabled,
                         state)) {
      break;
    }
  }
  // 1 - beta only for a path escaping before its first scattering vertex;
  // any other ending, the pass-through cap included, is fully covered.
  state.result.alphaHat = (escaped && !state.hasScattered) ? gman::kWhite - state.beta : gman::kWhite;
  // finite also fails here when L or alphaHat itself went non-finite, not
  // only when the BSDF step already cleared it.
  state.result.finite = state.result.finite && colorFinite(state.result.L) && colorFinite(state.result.alphaHat);
  return state.result;
}

// The estimate of one slot, summed for render(): the mean radiance and
// coverage estimate, and the means of the guides, go to the calls of the row
// to zTestAndSet once it is known whether the camera ray of any averaged path
// hit anything. A dropped path contributes zero to every sum and is counted.
// estimatePaths is the number of paths that the sums average, hits the number
// of them whose camera ray hit a surface and that were not dropped, and paths
// the number the slot traced in all, a pilot's included.
struct SlotResult {
  GMANColor sumL = gman::kBlack;
  GMANColor sumAlpha = gman::kBlack;
  GMANColor sumAlbedo = gman::kBlack;
  GMANColor sumNormal = gman::kBlack;
  gman::Real minZ = RI_INFINITY;
  bool anyHit = false;
  std::size_t dropped = 0;
  std::uint32_t paths = 0;
  std::uint32_t estimatePaths = 0;
  std::uint32_t hits = 0;
};

// How a slot spends its paths: under a positive pixelVariance a pilot of
// pilotSize paths sizes a fresh batch, unless two pilots would reach the
// maximum.
struct SamplingPlan {
  gman::Real pixelVariance;
  std::uint32_t pilotSize;
};

bool usesPilot(SamplingPlan const& plan, std::uint32_t N) {
  return plan.pixelVariance > 0.0f && static_cast<std::uint64_t>(plan.pilotSize) * 2 < N;
}

// Everything the paths of one slot have in common: the scene they trace, the
// absolute sample-grid coordinate (sx, sy) of the slot and the sample layout
// of the pixel.
struct SlotTrace {
  GMANRayBVH const& bvh;
  std::vector<gman::Emitter> const& emitters;
  EmitterScopes const& scopes;
  GMANViewingSystem const* viewingSys;
  GMANMatrix4 const& cameraToWorld;
  GMANColor const& background;
  int sx;
  int sy;
  int xsamples;
  int ysamples;
  bool misEnabled;
  bool guided;
  bool ambientPresent;
};

// The sample buffers the guides accumulate into, both null when the render
// runs no denoise stage. The alpha of each holds the coverage, the fraction of
// the camera rays that hit a surface.
struct GuideSamples {
  GMANSampleBuffer* albedo = nullptr;
  GMANSampleBuffer* normal = nullptr;
};

PathResult tracePathInSlot(SlotTrace const& slot, std::uint32_t seed, std::uint32_t i, std::uint32_t patternSize) {
  const auto uv0 = gman::sample2D(seed, slot.sx, slot.sy, i, patternSize, 0u);
  const auto rasterX = ((gman::Real)slot.sx + uv0.u1) / (gman::Real)slot.xsamples;
  const auto rasterY = ((gman::Real)slot.sy + uv0.u2) / (gman::Real)slot.ysamples;
  const auto cameraRay = slot.viewingSys->cameraRay(rasterX, rasterY);
  return tracePath(slot.bvh, slot.emitters, slot.scopes, slot.cameraToWorld, slot.background, cameraRay, seed, slot.sx,
                   slot.sy, i, patternSize, slot.misEnabled, slot.guided, slot.ambientPresent);
}

void accumulateEstimate(SlotResult& result, PathResult const& path) {
  ++result.paths;
  ++result.estimatePaths;
  if (path.hasFirstHit && path.firstHitZ < result.minZ) {
    result.minZ = path.firstHitZ;
    result.anyHit = true;
  }
  if (!path.finite) {
    ++result.dropped;
    return;
  }
  if (path.hasFirstHit) {
    ++result.hits;
  }
  result.sumL = result.sumL + path.L;
  result.sumAlpha = result.sumAlpha + path.alphaHat;
  result.sumAlbedo = result.sumAlbedo + path.albedo;
  result.sumNormal = result.sumNormal + path.normal;
}

void traceEstimate(SlotTrace const& slot, std::uint32_t seed, std::uint32_t count, SlotResult& result) {
  for (auto i = std::uint32_t{0}; i < count; ++i) {
    accumulateEstimate(result, tracePathInSlot(slot, seed, i, count));
  }
}

gman::SlotStatistics tracePilot(SlotTrace const& slot, std::uint32_t pilotSize, std::uint32_t N, SlotResult& result) {
  auto pilot = gman::SlotStatistics();
  for (auto i = std::uint32_t{0}; i < pilotSize; ++i) {
    const auto path = tracePathInSlot(slot, kSeed, i, N);
    ++result.paths;
    if (!path.finite) {
      ++result.dropped;
      gman::addPath(pilot, gman::kBlack, gman::kBlack);
      continue;
    }
    gman::addPath(pilot, path.L, path.alphaHat);
  }
  return pilot;
}

std::uint32_t defaultPilotSize(std::uint32_t N) {
  auto root = static_cast<std::uint32_t>(std::sqrt(static_cast<double>(N)));
  while (static_cast<std::uint64_t>(root) * root < N) {
    ++root;
  }
  return GMANMax(root, 2u);
}

std::uint32_t pilotSize(GMANOptions const& options, std::uint32_t N) {
  auto const* const named = options.getNamedOption("pathtracer", "minsamples");
  const auto fallback = defaultPilotSize(N);
  if (named == nullptr) {
    return fallback;
  }
  auto const* const integers = std::get_if<std::vector<int>>(named);
  if (integers == nullptr || integers->empty() || integers->front() < 2) {
    warning("gmanpathtracer: Option \"pathtracer\" \"minsamples\" must be an integer of at least 2; using {}.",
            fallback);
    return fallback;
  }
  return static_cast<std::uint32_t>(integers->front());
}

bool denoiseRequested(GMANOptions const& options) {
  auto const* const named = options.getNamedOption("pathtracer", "denoise");
  if (named == nullptr) {
    return false;
  }
  auto const* const names = std::get_if<std::vector<std::string>>(named);
  if (names != nullptr && !names->empty() && names->front() == kDenoiseAtrous) {
    return true;
  }
  if (names == nullptr || names->empty() || names->front() != kDenoiseNone) {
    warning("gmanpathtracer: Option \"pathtracer\" \"denoise\" must be \"{}\" or \"{}\"; rendering without "
            "denoising.",
            kDenoiseAtrous, kDenoiseNone);
  }
  return false;
}

void warnOfRemovedAmbientOption(GMANOptions const& options) {
  if (options.getNamedOption("pathtracer", "ambient") == nullptr) {
    return;
  }
  warning("gmanpathtracer: Option \"pathtracer\" \"ambient\" is removed; an ambientlight renders as the shader's "
          "ambient term.");
}

void warnOfRemovedFresnelOption(GMANOptions const& options) {
  if (options.getNamedOption("pathtracer", "fresnel") == nullptr) {
    return;
  }
  warning("gmanpathtracer: Option \"pathtracer\" \"fresnel\" is removed; every coat is weighted by Fresnel.");
}

int denoiseIterations(GMANOptions const& options, int fallback) {
  auto const* const named = options.getNamedOption("pathtracer", "denoiseiterations");
  if (named == nullptr) {
    return fallback;
  }
  auto const* const integers = std::get_if<std::vector<int>>(named);
  if (integers == nullptr || integers->empty() || integers->front() < 1) {
    warning("gmanpathtracer: Option \"pathtracer\" \"denoiseiterations\" must be an integer of at least 1; using {}.",
            fallback);
    return fallback;
  }
  return integers->front();
}

std::optional<gman::Real> denoiseSigma(GMANOptions const& options, char const* parameter, std::string const& fallback) {
  auto const* const named = options.getNamedOption("pathtracer", parameter);
  if (named == nullptr) {
    return std::nullopt;
  }
  auto const* const floats = std::get_if<std::vector<gman::Real>>(named);
  if (floats == nullptr || floats->empty() || !std::isfinite(floats->front()) || !(floats->front() > 0.0f)) {
    warning("gmanpathtracer: Option \"pathtracer\" \"{}\" must be a finite positive float; using {}.", parameter,
            fallback);
    return std::nullopt;
  }
  return floats->front();
}

gman::AtrousParameters atrousParameters(GMANOptions const& options) {
  const auto defaults = gman::AtrousParameters();
  auto parameters = gman::AtrousParameters();
  parameters.iterations = denoiseIterations(options, defaults.iterations);
  parameters.sigmaColor = denoiseSigma(options, "denoisecolor", "the median color norm in the image");
  parameters.sigmaNormal =
      denoiseSigma(options, "denoisenormal", std::format("{}", defaults.sigmaNormal)).value_or(defaults.sigmaNormal);
  parameters.sigmaAlbedo =
      denoiseSigma(options, "denoisealbedo", std::format("{}", defaults.sigmaAlbedo)).value_or(defaults.sigmaAlbedo);
  return parameters;
}

std::vector<GMANColor> readPixels(GMANFrameBuffer const& frameBuffer) {
  const auto width = frameBuffer.getWidth();
  const auto height = frameBuffer.getHeight();
  auto pixels = std::vector<GMANColor>();
  pixels.reserve(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
  for (auto y = 0; y < height; ++y) {
    for (auto x = 0; x < width; ++x) {
      pixels.push_back(frameBuffer.getPixel(x, y));
    }
  }
  return pixels;
}

std::vector<gman::Real> readCoverage(GMANFrameBuffer const& frameBuffer) {
  const auto width = frameBuffer.getWidth();
  const auto height = frameBuffer.getHeight();
  auto coverage = std::vector<gman::Real>();
  coverage.reserve(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
  for (auto y = 0; y < height; ++y) {
    for (auto x = 0; x < width; ++x) {
      coverage.push_back(frameBuffer.getAlpha(x, y).getRed());
    }
  }
  return coverage;
}

std::vector<GMANColor> resolvePixels(GMANSampleBuffer& samples, GMANFrameBuffer* frameBuffer,
                                     GMANOptions::PixelFilterStruct const& pf) {
  samples.resolve(frameBuffer, pf.filterfunc, pf.xwidth, pf.ywidth);
  return readPixels(*frameBuffer);
}

gman::GuidedImage resolveGuided(GMANFrameBuffer* frameBuffer, GMANOptions::PixelFilterStruct const& pf,
                                GMANSampleBuffer& colorSamples, GMANSampleBuffer& albedoSamples,
                                GMANSampleBuffer& normalSamples, GMANColor const& background) {
  auto image = gman::GuidedImage();
  image.width = frameBuffer->getWidth();
  image.height = frameBuffer->getHeight();
  image.background = background;
  image.albedo = resolvePixels(albedoSamples, frameBuffer, pf);
  image.coverage = readCoverage(*frameBuffer);
  for (auto const& pixel : resolvePixels(normalSamples, frameBuffer, pf)) {
    image.normal.emplace_back(pixel.getRed(), pixel.getGreen(), pixel.getBlue());
  }
  image.color = resolvePixels(colorSamples, frameBuffer, pf);
  return image;
}

SlotResult renderSlot(SlotTrace const& slot, std::uint32_t N, SamplingPlan const& plan) {
  auto result = SlotResult();
  if (!usesPilot(plan, N)) {
    traceEstimate(slot, kSeed, N, result);
    return result;
  }
  const auto pilot = tracePilot(slot, plan.pilotSize, N, result);
  const auto fresh = gman::requiredPaths(pilot, plan.pixelVariance, plan.pilotSize, N - plan.pilotSize);
  traceEstimate(slot, kFreshSeed, fresh, result);
  return result;
}

// The unit of work of one row: traces every one of its slots and writes only
// its slots of sampleBuffer and slotPaths and the dropped count. It uses the
// BVH, the light set, its scopes, the viewing system and the raster data it is
// given as const. render() runs one row per gman::parallelFor body.
void renderRow(GMANRayBVH const& bvh, std::vector<gman::Emitter> const& emitters, EmitterScopes const& scopes,
               GMANViewingSystem const* viewingSys, GMANMatrix4 const& cameraToWorld,
               GMANOptions::RasterInfo const& raster, int width, int xsamples, int ysamples, std::uint32_t N,
               SamplingPlan const& plan, GMANColor const& background, int py, GMANSampleBuffer& sampleBuffer,
               GuideSamples const& guides, std::vector<std::uint32_t>& slotPaths, std::size_t& dropped, bool misEnabled,
               bool ambientPresent) {
  const auto subsPerColumn = xsamples * ysamples;
  for (auto px = 0; px < width; ++px) {
    for (auto sub = 0; sub < subsPerColumn; ++sub) {
      const auto subX = sub % xsamples;
      const auto subY = sub / xsamples;
      const auto sampleX = px * xsamples + subX;
      const auto sampleY = py * ysamples + subY;
      const auto sx = raster.rxmin * xsamples + sampleX;
      const auto sy = raster.rymin * ysamples + sampleY;

      const auto trace = SlotTrace{bvh,           emitters,   scopes,     viewingSys,
                                   cameraToWorld, background, sx,         sy,
                                   xsamples,      ysamples,   misEnabled, guides.albedo != nullptr,
                                   ambientPresent};
      const auto slot = renderSlot(trace, N, plan);
      slotPaths[static_cast<std::size_t>(sampleY) * static_cast<std::size_t>(width * xsamples) +
                static_cast<std::size_t>(sampleX)] = slot.paths;
      dropped += slot.dropped;
      if (!slot.anyHit) {
        continue;
      }
      const auto meanL = slot.sumL / (gman::Real)slot.estimatePaths;
      const auto meanAlpha = slot.sumAlpha / (gman::Real)slot.estimatePaths;
      const auto alpha = GMANAlpha(meanAlpha.getRed(), meanAlpha.getGreen(), meanAlpha.getBlue());
      sampleBuffer.zTestAndSet(sampleX, sampleY, slot.minZ, meanL, alpha);
      if (guides.albedo != nullptr) {
        const auto coverage =
            GMANAlpha(static_cast<gman::Real>(slot.hits) / static_cast<gman::Real>(slot.estimatePaths));
        const auto meanAlbedo = slot.sumAlbedo / (gman::Real)slot.estimatePaths;
        const auto meanNormal = slot.sumNormal / (gman::Real)slot.estimatePaths;
        guides.albedo->zTestAndSet(sampleX, sampleY, slot.minZ, meanAlbedo, coverage);
        guides.normal->zTestAndSet(sampleX, sampleY, slot.minZ, meanNormal, coverage);
      }
    }
  }
}

// gman::blockerTransmittance in mode straightThrough for hit on primitive.
// Where shaded holds that hit, the factor comes from its coverage and BSDF, and
// the hit is not shaded again.
gman::BlockerTransmittance crossingTransmittance(GMANRay const& ray, GMANHit const& hit,
                                                 GMANRayPrimitive const& primitive, GMANMatrix4 const& cameraToWorld,
                                                 std::optional<gman::ShadedHit> const& shaded) {
  if (!shaded) {
    return gman::blockerTransmittance(ray, hit, primitive.getAppearance(), cameraToWorld);
  }
  auto factor = gman::kWhite - shaded->coverage;
  factor = factor + shaded->coverage * shaded->bsdf.shadowTransmittance(ray.getDirection());
  const auto finite = [](GMANColor::ColorSampleType v) {
    if (!std::isfinite(v)) {
      return GMANColor::ColorSampleType{0};
    }
    return v;
  };
  return {shaded->coverage, GMANColor(finite(factor.getRed()), finite(factor.getGreen()), finite(factor.getBlue()))};
}

} // namespace

namespace gman {

StraightWalkStart straightWalkStart(SurfacePoint const& point, GMANVector const& wi) {
  const auto start = shadowStart(point, wi);
  return {offsetOrigin(start.origin, point.Ng, wi, point.surfaceMagnitude), start.terminatorOrigin,
          start.origin == point.P};
}

std::optional<ShadowWalkResult> straightWalk(GMANRayBVH const& bvh, std::vector<Emitter> const& emitters,
                                             GMANMatrix4 const& cameraToWorld, GMANPoint origin, GMANVector const& wi,
                                             GMANPrimitive const* terminatorOrigin,
                                             std::optional<ShadedHit> const& first, LampVisit const& visit) {
  auto crossed = ShadowWalkResult();
  for (auto crossing = 0;; ++crossing) {
    const auto shaded = crossing == 0 ? first : std::nullopt;
    const auto ray = GMANRay(origin, wi);
    auto hit = GMANHit();
    auto const* primitive = static_cast<GMANRayPrimitive const*>(nullptr);
    if (shaded) {
      hit = shaded->hit;
      primitive = &shaded->primitive;
    } else if (!bvh.nearestHit(ray, hit, primitive)) {
      return crossed;
    }

    if (primitive->getAppearance().areaLight != nullptr && hit.normal.dot(-wi) > 0.0f) {
      if (const auto lamp = emitterIndex(emitters, primitive)) {
        visit(*lamp, hit, crossed);
      }
    }
    if (crossing == kMaxCompositeLayers) {
      return std::nullopt;
    }

    const auto exits =
        crossing == 0 && terminatorOrigin != nullptr && passesTerminatorExit(hit, *primitive, wi, *terminatorOrigin);
    if (!exits) {
      const auto blocker = crossingTransmittance(ray, hit, *primitive, cameraToWorld, shaded);
      crossed.v = crossed.v * blocker.transmittance;
      crossed.p = crossed.p * (kWhite - blocker.coverage);
      if (isBlack(crossed.v)) {
        return std::nullopt;
      }
    }
    origin = offsetOrigin(hit.point, hit.normal, wi, primitive->getMagnitude());
  }
}

GMANColor straightWalkLight(GMANRayBVH const& bvh, std::vector<Emitter> const& emitters,
                            GMANMatrix4 const& cameraToWorld, Departure const& departure, GMANPoint const& origin,
                            GMANVector const& wi, GMANPrimitive const* terminatorOrigin,
                            std::optional<ShadedHit> const& first, std::vector<Real>& lightWeight) {
  auto light = kBlack;
  const auto add = [&](std::size_t j, GMANColor const& share, Real solidAnglePdf) {
    const auto pLight =
        lightChoiceProbability(emitters, *departure.scope, departure.point, departure.primitive, j, lightWeight) *
        solidAnglePdf;
    light = light + emitters[j].light->getCl() * share * emitterHitWeight(false, true, departure.pdf, pLight);
  };
  const auto addLamp = [&](std::size_t j, GMANHit const& hit, ShadowWalkResult const& crossed) {
    const auto share = crossed.v - crossed.p;
    if (!isBlack(share)) {
      const auto normal = GMANNormal(hit.normal.getX(), hit.normal.getY(), hit.normal.getZ());
      add(j, share, lightSolidAnglePdf(emitters[j], departure.point, hit.point, normal));
    }
  };
  const auto escape =
      straightWalk(bvh, emitters, cameraToWorld, origin, wi, terminatorOrigin, first, std::ref(addLamp));
  if (!escape || isBlack(escape->v - escape->p)) {
    return light;
  }
  for (auto j = std::size_t{0}; j < emitters.size(); ++j) {
    if (isDome(emitters[j]) && (*departure.scope)[j]) {
      add(j, escape->v - escape->p, uniformSpherePdf());
    }
  }
  return light;
}

} // namespace gman

GMANPathtraceRenderer::GMANPathtraceRenderer() : GMANRenderer() {};

GMANPathtraceRenderer::~GMANPathtraceRenderer() = default;

void GMANPathtraceRenderer::setMultipleImportanceSampling(bool enabled) { multipleImportanceSamplingEnabled = enabled; }

void GMANPathtraceRenderer::setWorkers(int workers) { requestedWorkers = workers; }

void GMANPathtraceRenderer::render(GMANWorld const& world, GMANFrameBuffer* frameBuffer, GMANViewingSystem* viewingSys,
                                   GMANOptions const& options, GMANAttributes const& /*attributes*/) {
  info("Rendering with gmanpathtracer");
  bvh.build(world);
  warnOfRemovedAmbientOption(options);
  warnOfRemovedFresnelOption(options);
  auto ambientLights = std::vector<GMANLight const*>();
  emitters = gman::emitters(world, &ambientLights);
  const auto scopes = buildEmitterScopes(world, emitters);
  const auto ambientPresent = !ambientLights.empty();
  droppedPaths = 0;
  guided = gman::GuidedImage();
  const auto denoise = denoiseRequested(options);

  const auto width = frameBuffer->getWidth();
  const auto height = frameBuffer->getHeight();

  const auto raster = options.getRasterInfo();
  auto const& ps = options.getPixelSamples();
  const auto xsamples = GMANMax(1, (int)GMANRound(ps.xsamples));
  const auto ysamples = GMANMax(1, (int)GMANRound(ps.ysamples));
  const auto N = (std::uint32_t)GMANMax(1, options.getPathtracerSamples());
  const auto pixelVariance = options.getPixelVariance();
  const auto plan = SamplingPlan{pixelVariance, pilotSize(options, N)};
  verbose("gmanpathtracer: samples {}, minsamples {}, denoise {}", N, plan.pilotSize,
          denoise ? kDenoiseAtrous : kDenoiseNone);

  const auto background = options.getBackground();
  sampleBuffer = std::make_unique<GMANSampleBuffer>(width, height, xsamples, ysamples, background);
  auto albedoSamples = std::unique_ptr<GMANSampleBuffer>();
  auto normalSamples = std::unique_ptr<GMANSampleBuffer>();
  if (denoise) {
    albedoSamples = std::make_unique<GMANSampleBuffer>(width, height, xsamples, ysamples, gman::kBlack);
    normalSamples = std::make_unique<GMANSampleBuffer>(width, height, xsamples, ysamples, gman::kBlack);
  }
  const auto guides = GuideSamples{albedoSamples.get(), normalSamples.get()};

  auto const& cameraToWorld = options.getCameraToWorld();
  const auto misEnabled = multipleImportanceSamplingEnabled;

  auto droppedPerRow = std::vector<std::size_t>(static_cast<std::size_t>(height), 0);
  rowWorker.assign(static_cast<std::size_t>(height), 0);
  const auto slotCount = static_cast<std::size_t>(width * xsamples) * static_cast<std::size_t>(height * ysamples);
  slotPaths.assign(slotCount, 0);

  auto const renderRowAt = [&](int row, int worker) {
    auto const rowIndex = static_cast<std::size_t>(row);
    rowWorker[rowIndex] = worker;
    renderRow(bvh, emitters, scopes, viewingSys, cameraToWorld, raster, width, xsamples, ysamples, N, plan, background,
              row, *sampleBuffer, guides, slotPaths, droppedPerRow[rowIndex], misEnabled, ambientPresent);
  };
  if (gman::progressRequested(options)) {
    auto progress = gman::RowProgress("gmanpathtracer", "rows", height);
    gman::parallelFor(height, renderRowAt, requestedWorkers, std::ref(progress));
  } else {
    gman::parallelFor(height, renderRowAt, requestedWorkers);
  }

  for (auto const rowDropped : droppedPerRow) {
    droppedPaths += rowDropped;
  }

  if (droppedPaths != 0) {
    warning("gmanpathtracer: dropped {} path(s) for a non-finite channel.", droppedPaths);
  }
  if (pixelVariance > 0.0f) {
    const auto traced = std::accumulate(slotPaths.begin(), slotPaths.end(), std::size_t{0});
    info("gmanpathtracer: traced {} of {} paths.", traced, static_cast<std::size_t>(N) * slotCount);
  }
  if (!options.getIndirectPass().empty()) {
    warning("gmanpathtracer: the path tracer computes indirect light itself; indirect pass \"{}\" not loaded.",
            options.getIndirectPass());
  }

  auto const& pf = options.getPixelFilter();
  if (!denoise) {
    sampleBuffer->resolve(frameBuffer, pf.filterfunc, pf.xwidth, pf.ywidth);
    return;
  }

  guided = resolveGuided(frameBuffer, pf, *sampleBuffer, *albedoSamples, *normalSamples, background);
  denoiseFrame(frameBuffer, atrousParameters(options));
}

void GMANPathtraceRenderer::denoiseFrame(GMANFrameBuffer* frameBuffer, gman::AtrousParameters const& parameters) {
  const auto filtered = gman::atrousDenoise(guided, parameters, requestedWorkers);
  for (auto y = 0; y < guided.height; ++y) {
    for (auto x = 0; x < guided.width; ++x) {
      frameBuffer->setPixel(x, y, filtered[static_cast<std::size_t>(y) * static_cast<std::size_t>(guided.width) + x]);
    }
  }
  info("gmanpathtracer: denoised with the a-trous filter: {} iterations, sigma color {}, normal {}, albedo {}.",
       parameters.iterations, gman::atrousColorSigma(guided, parameters), parameters.sigmaNormal,
       parameters.sigmaAlbedo);
}

GMANPrimitiveFactory* GMANPathtraceRenderer::getPrimitiveFactory(void) { return &primitiveFactory; }
