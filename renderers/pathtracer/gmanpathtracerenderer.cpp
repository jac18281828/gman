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
#include "gmanprimitivefactory.h"
#include "gmanray.h"
#include "gmanraybvh.h"
#include "gmanrayoccluder.h"
#include "gmanrayprimitive.h"
#include "gmanrenderer.h"
#include "gmanrenderprogress.h"
#include "gmansamplebuffer.h"
#include "gmansampling.h"
#include "gmanshading.h"
#include "gmanshadingnormal.h"
#include "gmantexture.h"
#include "gmanvector.h"
#include "gmanviewingsystem.h"
#include "gmanworld.h"
#include "ri.h"

namespace gman {

std::vector<bool> emitterScope(std::vector<gman::Emitter> const& emitters,
                               std::vector<GMANLight const*> const& lights) {
  auto scope = std::vector<bool>(emitters.size());
  for (auto j = std::size_t{0}; j < emitters.size(); ++j) {
    scope[j] = emitters[j].shape != nullptr || std::ranges::find(lights, emitters[j].light) != lights.end();
  }
  return scope;
}

RtFloat lightChoiceWeights(std::vector<gman::Emitter> const& emitters, std::vector<bool> const& scope,
                           GMANPoint const& p, GMANRayPrimitive const* primitive, std::vector<RtFloat>& lightWeight) {
  auto totalWeight = RtFloat{0};
  for (auto j = std::size_t{0}; j < emitters.size(); ++j) {
    auto w = RtFloat{0};
    if (scope[j] && emitters[j].shape != primitive) {
      w = gman::lightChoiceWeight(emitters[j], p);
    }
    lightWeight[j] = w;
    totalWeight += w;
  }
  return totalWeight;
}

RtFloat lightChoiceProbability(std::vector<gman::Emitter> const& emitters, std::vector<bool> const& scope,
                               GMANPoint const& p, GMANRayPrimitive const* primitive, std::size_t index,
                               std::vector<RtFloat>& lightWeight) {
  const auto totalWeight = lightChoiceWeights(emitters, scope, p, primitive, lightWeight);
  return (totalWeight > 0.0f) ? lightWeight[index] / totalWeight : 0.0f;
}

RtFloat nextEventWeight(bool lightIsDelta, bool misEnabled, RtFloat pLight, RtFloat pBsdf) {
  if (lightIsDelta || !misEnabled) {
    return 1.0f;
  }
  return gman::powerHeuristic(pLight, pBsdf);
}

RtFloat emitterHitWeight(bool rayEligibleForEmitterHit, bool misEnabled, RtFloat pBsdf, RtFloat pLight) {
  if (rayEligibleForEmitterHit) {
    return 1.0f;
  }
  if (!misEnabled) {
    return 0.0f;
  }
  return gman::powerHeuristic(pBsdf, pLight);
}

RtFloat escapeWeight(EmitterHitEligibility eligibility, bool hasScattered, bool misEnabled, RtFloat pBsdf,
                     RtFloat pLight) {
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

std::uint32_t requiredPaths(SlotStatistics const& pilot, RtFloat tolerance, std::uint32_t minPaths,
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

// The survival cap of Russian roulette: every path ends with probability 1.
constexpr RtFloat kRouletteCap = (RtFloat)0.95;

constexpr char const* kDenoiseAtrous = "atrous";
constexpr char const* kDenoiseNone = "none";

RtFloat meanChannel(GMANColor const& c) { return (c.getRed() + c.getGreen() + c.getBlue()) / (RtFloat)3.0; }

RtFloat maxChannel(GMANColor const& c) { return GMANMax(c.getRed(), c.getGreen(), c.getBlue()); }

bool colorFinite(GMANColor const& c) {
  return std::isfinite(c.getRed()) && std::isfinite(c.getGreen()) && std::isfinite(c.getBlue());
}

bool colorsBitwiseEqual(GMANColor const& a, GMANColor const& b) {
  return a.getRed() == b.getRed() && a.getGreen() == b.getGreen() && a.getBlue() == b.getBlue();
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
  RtFloat firstHitZ = 0.0f;
};

GMANColor finiteOrBlack(GMANColor const& c) { return colorFinite(c) ? c : gman::kBlack; }

// The guides of the first hit of the camera ray: its albedo, where shade
// would shade point, and its normal, unit length and turned to face the ray.
void recordGuides(PathResult& result, gman::Appearance const& appearance, gman::SurfacePoint const& point,
                  GMANMatrix4 const& cameraToWorld, gman::TextureCache* textureCache) {
  result.albedo = finiteOrBlack(gman::albedo(appearance, point, cameraToWorld, textureCache));
  auto facing = point.N;
  facing = gman::normalized(facing).value_or(facing);
  const auto side = facing.dot(point.I) > 0.0f ? RtFloat{-1} : RtFloat{1};
  result.normal = finiteOrBlack(GMANColor(side * facing.getX(), side * facing.getY(), side * facing.getZ()));
}

// The pass-through branch of coverage: the path continues straight along its
// direction, weighted by (1 - Os)/qPass. Returns false once a straight run of
// more than kMaxCompositeLayers such vertices ends the path.
bool passThrough(GMANHit const& hit, gman::SurfacePoint const& point, GMANColor const& os, RtFloat qPass,
                 RtFloat surfaceMagnitude, GMANColor& beta, int& passThroughRun, GMANRay& ray) {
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

// What the ambient lights in the light list of appearance add to the Ci of the
// shader: gman::shade under those lights alone less gman::shade under none, so
// whatever else the shader adds, an environment, constant or emission term,
// cancels. Black where the layer has no shader or no ambient light.
GMANColor layerAmbient(gman::Appearance const& appearance, gman::SurfacePoint const& point,
                       GMANMatrix4 const& cameraToWorld, gman::TextureCache* textureCache) {
  if (!appearance.shader || !std::ranges::any_of(appearance.lights, isAmbient)) {
    return gman::kBlack;
  }
  auto probe = appearance;
  probe.lights.clear();
  std::ranges::copy_if(appearance.lights, std::back_inserter(probe.lights), isAmbient);
  const auto lit = gman::shade(probe, point, cameraToWorld, nullptr, nullptr, textureCache, nullptr);
  probe.lights.clear();
  const auto unlit = gman::shade(probe, point, cameraToWorld, nullptr, nullptr, textureCache, nullptr);
  return lit.Ci - unlit.Ci;
}

// The ambient composite along the straight run that starts at ray, whose
// nearest hit is hit on hitPrimitive: each layer's ambient Ci, composited
// front to back as GMANRayTracer::compositeLayers composites a run, ending
// where it ends: at a layer with no transmission, at no further hit
// or after gman::kMaxCompositeLayers layers.
GMANColor ambientAlongRun(GMANRayBVH const& bvh, GMANRay const& ray, GMANHit const& hit,
                          GMANRayPrimitive const& hitPrimitive, GMANMatrix4 const& cameraToWorld,
                          gman::TextureCache* textureCache) {
  auto running = gman::Composite{};
  auto layerRay = ray;
  auto layerHit = hit;
  auto const* layerPrimitive = &hitPrimitive;
  for (auto layer = 0; layer < gman::kMaxCompositeLayers && layerPrimitive != nullptr; ++layer) {
    const auto point = gman::hitSurfacePoint(layerRay, layerHit);
    auto const& appearance = layerPrimitive->getAppearance();
    const auto oi = gman::opacity(appearance, point, cameraToWorld, textureCache);
    running = gman::composeBehind(running, layerAmbient(appearance, point, cameraToWorld, textureCache), oi);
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
                 GMANRayPrimitive const* primitive, std::uint32_t seed, RtInt sx, RtInt sy, std::uint32_t i,
                 std::uint32_t N, std::uint32_t k, std::vector<RtFloat>& lightWeight, std::size_t& chosen,
                 RtFloat& pj) {
  const auto totalWeight = lightChoiceWeights(emitters, scope, p, primitive, lightWeight);
  if (!(totalWeight > 0.0f) || !std::isfinite(totalWeight)) {
    return false;
  }

  const auto lightU = gman::sample1D(seed, sx, sy, i, N, 2u + 5u * k);
  const auto target = lightU * totalWeight;
  auto cumulative = RtFloat{0};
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
  RtFloat distance;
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

// One light sample's shadowed contribution: betaF (throughput times the
// response of the closure) scaled by cosTerm / pLight, the Cl of the light and
// the transmittance of the walk, weighted. The pass-through part p of the walk,
// which the passThrough of coverage can also reach, is multiplied by weight.
// The remainder v - p, every crossing of the shadowTransmittance of a
// dielectric, is multiplied by 1, since an emitter hit through a
// delta-transmission chain adds nothing. When weight is 1, or the walk has no
// dielectric crossing (v equal to p bitwise), weight multiplies the whole
// transmittance v at once.
GMANColor weightedShadowedTerm(GMANColor const& betaF, RtFloat cosTerm, RtFloat pLight, RtFloat weight,
                               GMANColor const& cl, gman::ShadowWalkResult const& walk) {
  if (weight == 1.0f || colorsBitwiseEqual(walk.v, walk.p)) {
    auto term = betaF * (weight * cosTerm / pLight);
    term = term * cl;
    return term * walk.v;
  }

  const auto term = betaF * (cosTerm / pLight) * cl;
  auto combined = walk.v - walk.p;
  combined = combined + walk.p * weight;
  return term * combined;
}

// Next-event estimation at a scattering vertex. Returns the shadowed
// contribution of one light sample to the radiance L of the path, scaled by the
// throughput beta of the path.
//
// closure is the BSDF at the shading point, and wo is the direction back along
// the incoming ray. k is the index of the vertex in the path. misEnabled is
// true when multiple importance sampling is enabled. scope holds one on/off flag
// per emitter for the light list of the shading point (see emitterScope).
// hitPrimitive is the primitive of the shading point. It is excluded from the
// choice, because no light from a primitive reaches a point on that primitive.
//
// chooseLight selects one emitter from scope. The direction toward it is drawn
// from the random pair (u1, u2) at dimension 3 + 5k, which is reserved for this
// draw and distinct from the fixed preview draw of chooseLight.
//
// The result is black when no emitter has positive weight, when the pdf of the
// draw is 0 or when the closure is black toward the draw.
//
// The weight of the contribution is 1 for a delta light, since a BSDF-sampled
// ray cannot reach it. It is also 1 when misEnabled is false. Otherwise the
// emitter is an area emitter or a dome light, and the weight is
// nextEventWeight: the power heuristic between the density of the draw and the
// density of the closure toward the same direction. The density of the draw is
// pj times the pdf of the sample, with pj the probability of the chosen
// emitter. A dome light draw is uniform over the sphere. Its shadow walk keeps
// that direction to infinity, like the walk of a distant light.
//
// lightWeight is the per-path buffer of the caller, sized to emitters.size() and
// overwritten in place.
GMANColor nextEventEstimation(GMANRayBVH const& bvh, std::vector<gman::Emitter> const& emitters,
                              std::vector<bool> const& scope, GMANHit const& hit, GMANRayPrimitive const* hitPrimitive,
                              gman::SurfacePoint const& point, gman::BSDF const& closure, GMANVector const& wo,
                              GMANColor const& beta, RtFloat surfaceMagnitude, GMANMatrix4 const& cameraToWorld,
                              gman::TextureCache* textureCache, std::uint32_t seed, RtInt sx, RtInt sy, std::uint32_t i,
                              std::uint32_t N, std::uint32_t k, std::vector<RtFloat>& lightWeight, bool misEnabled) {
  if (emitters.empty()) {
    return gman::kBlack;
  }

  auto chosen = std::size_t{0};
  auto pj = RtFloat{0};
  if (!chooseLight(emitters, scope, hit.point, hitPrimitive, seed, sx, sy, i, N, k, lightWeight, chosen, pj)) {
    return gman::kBlack;
  }

  const auto uv = gman::sample2D(seed, sx, sy, i, N, 3u + 5u * k);
  const auto es = gman::sample(emitters[chosen], hit.point, uv.u1, uv.u2);
  if (!(es.pdf > 0.0f) || gman::isBlack(es.Cl)) {
    return gman::kBlack;
  }

  const auto f = closure.eval(wo, es.wi) * gman::bumpShadowing(point.N, closure.shadingNormal(), es.wi);
  if (gman::isBlack(f)) {
    return gman::kBlack;
  }

  const auto pLight = pj * es.pdf;
  const auto pBsdf = closure.pdf(wo, es.wi);
  const auto weight = gman::nextEventWeight(es.isDelta, misEnabled, pLight, pBsdf);

  const auto cosTerm = std::fabs(closure.shadingNormal().dot(es.wi));
  const auto shadowStartsAtOrigin = point.shadowOrigin && es.wi.dot(point.N) > (RtFloat)0.0;
  auto shadowStart = hit.point;
  if (shadowStartsAtOrigin) {
    shadowStart = gman::smoothShadowOrigin(hit.point, *point.shadowOrigin, point.Ng, es.wi);
  }
  const auto origin = gman::offsetOrigin(shadowStart, point.Ng, es.wi, surfaceMagnitude);
  const auto keepsDirection = es.isDelta || isDome(emitters[chosen]);
  const auto walkStart = shadowWalkStart(origin, es, keepsDirection);
  const auto startsInsideFacets =
      shadowStartsAtOrigin && es.wi.dot(point.Ng) < (RtFloat)0.0 && point.primitive != nullptr;
  const auto walk = gman::shadowWalk(bvh, origin, walkStart.wi, walkStart.distance, keepsDirection, es.shadowTarget,
                                     cameraToWorld, textureCache, startsInsideFacets ? point.primitive : nullptr,
                                     gman::ShadowTransmissionMode::straightThrough);

  return weightedShadowedTerm(beta * f, cosTerm, pLight, weight, es.Cl, walk);
}

// The BSDF draw that carries a path onward: its direction, its solid-angle
// pdf (the multiple importance sampling (MIS) weight of an emitter hit uses it
// for a non-delta departure), whether the lobe sampled is a delta lobe and
// whether wi lies on the opposite side of the geometric normal from wo (a
// delta transmission; meaningless unless isDelta). The last is the input of
// the emitter-hit eligibility chain.
struct BSDFStepDraw {
  GMANVector wi;
  RtFloat pdf;
  bool isDelta;
  bool isTransmission;
};

// The BSDF step: draws a direction and updates beta by f*|wi.N|/pdf,
// tracking the etaScale of a dielectric transmission; then, from the fourth
// vertex on, Russian roulette. Returns nullopt, ending the path, on a pdf of 0
// or a lost roulette draw. A non-finite beta likewise ends the path and clears
// finite.
std::optional<BSDFStepDraw> bsdfStepAndRoulette(gman::BSDF const& closure, GMANVector const& wo,
                                                gman::SurfacePoint const& point, std::uint32_t seed, RtInt sx, RtInt sy,
                                                std::uint32_t i, std::uint32_t N, std::uint32_t k, GMANColor& beta,
                                                RtFloat& etaScale, bool& finite) {
  const auto uvBsdf = gman::sample2D(seed, sx, sy, i, N, 4u + 5u * k);
  const auto sample = closure.sample(wo, uvBsdf.u1, uvBsdf.u2);
  if (!(sample.pdf > 0.0f)) {
    return std::nullopt;
  }

  const auto cosI = std::fabs(closure.shadingNormal().dot(sample.wi));
  const auto f = sample.f * gman::bumpShadowing(point.N, closure.shadingNormal(), sample.wi);
  beta = beta * (f * (cosI / sample.pdf));
  if (!colorFinite(beta)) {
    finite = false;
    return std::nullopt;
  }

  if (sample.isDelta && closure.lobe(sample.lobeIndex).kind == gman::LobeKind::dielectric) {
    const auto woDotN = wo.dot(point.N);
    const auto wiDotN = sample.wi.dot(point.N);
    const auto transmitted = (woDotN > 0.0f) != (wiDotN > 0.0f);
    if (transmitted) {
      const auto eta = closure.lobe(sample.lobeIndex).eta;
      if (woDotN > 0.0f) {
        etaScale *= eta * eta;
      } else {
        etaScale /= eta * eta;
      }
    }
  }

  if (k >= 3) {
    const auto q = GMANMin(kRouletteCap, maxChannel(beta * etaScale));
    const auto rouletteU = gman::sample1D(seed, sx, sy, i, N, 5u + 5u * k);
    if (!(rouletteU < q)) {
      return std::nullopt;
    }
    beta = beta / q;
  }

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
// whose shadow ray already carried this light through those surfaces.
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
                       RtFloat departurePdf, std::vector<RtFloat>& lightWeight) {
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
  auto pLight = RtFloat{0};
  if (misEnabled && !rayEligible) {
    pLight = gman::lightChoiceProbability(emitters, *departureScope, departureP, departurePrimitive, j, lightWeight) *
             gman::lightSolidAnglePdf(emitters[j], departureP, point.P, geometricNormal);
  }
  const auto weight = gman::emitterHitWeight(rayEligible, misEnabled, departurePdf, pLight);
  return emitters[j].light->getCl() * weight;
}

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
  RtFloat etaScale = 1.0f;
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
  RtFloat departurePdf = 0.0f;
  std::vector<bool> const* lastScope = nullptr;
  int passThroughRun = 0;
  GMANRay ray;
  std::vector<RtFloat> lightWeight;
  bool guided;

  PathState(GMANRay const& cameraRay, std::size_t emitterCount, bool wantsGuides, bool sceneHasAmbient)
      : ambientDue(sceneHasAmbient), ambientPresent(sceneHasAmbient), ray(cameraRay), lightWeight(emitterCount),
        guided(wantsGuides) {}
};

// Adds the ambient composite along the straight run that hit starts, weighted
// by the path's delta throughput, when the run is due one.
void addRunAmbient(PathState& state, GMANRayBVH const& bvh, GMANHit const& hit, GMANRayPrimitive const& hitPrimitive,
                   GMANMatrix4 const& cameraToWorld, gman::TextureCache* textureCache) {
  if (!state.ambientDue) {
    return;
  }
  state.ambientDue = false;
  state.result.L = state.result.L + state.beta * state.etaScale *
                                        ambientAlongRun(bvh, state.ray, hit, hitPrimitive, cameraToWorld, textureCache);
}

// Ends the current straight run with a bounce: the path stays on its eye chain
// through a delta bounce alone, and the next run is due its ambient composite
// while it does.
void followEyeChain(PathState& state, bool bounceIsDelta) {
  state.onEyeChain = state.onEyeChain && bounceIsDelta;
  state.ambientDue = state.onEyeChain && state.ambientPresent;
}

// The closure a path scatters with: shaded as the shader built it, or with each coat replaced by its flat GGX lobe
// when the scene sets Option "pathtracer" "integer fresnel" [0].
gman::BSDF tracedClosure(gman::BSDF const& shaded, bool fresnelCoats) {
  if (fresnelCoats) {
    return shaded;
  }
  return shaded.withFlatCoats();
}

// The work of one vertex, once a hit is found: the ambient composite along the
// straight run that this hit starts, when one is due, then the Le of an
// eligible emitter hit, then the pass-through of coverage or scattering with
// next-event estimation, drawn from the emitters that the light list of the
// hit primitive includes, then a BSDF-sampled bounce. Updates state in place
// and returns false to end the path here.
bool tracePathVertex(GMANRayBVH const& bvh, std::vector<gman::Emitter> const& emitters, EmitterScopes const& scopes,
                     GMANMatrix4 const& cameraToWorld, gman::TextureCache* textureCache, GMANHit const& hit,
                     GMANRayPrimitive const* hitPrimitive, std::uint32_t seed, RtInt sx, RtInt sy, std::uint32_t i,
                     std::uint32_t N, std::uint32_t k, bool misEnabled, bool fresnelCoats, PathState& state) {
  const auto point = gman::hitSurfacePoint(state.ray, hit);
  auto const& appearance = hitPrimitive->getAppearance();
  const auto surfaceMagnitude = point.surfaceMagnitude;

  if (k == 0 && state.guided) {
    recordGuides(state.result, appearance, point, cameraToWorld, textureCache);
  }

  addRunAmbient(state, bvh, hit, *hitPrimitive, cameraToWorld, textureCache);

  state.result.L =
      state.result.L + state.beta * emitterHitLe(emitters, hitPrimitive, appearance, hit, point, state.eligibility,
                                                 misEnabled, state.departureP, state.departurePrimitive,
                                                 state.departureScope, state.departurePdf, state.lightWeight);

  const auto os = gman::clampCoverage(gman::opacity(appearance, point, cameraToWorld, textureCache));
  const auto qPass = meanChannel(gman::kWhite - os);
  const auto coverageU = gman::sample1D(seed, sx, sy, i, N, 1u + 5u * k);
  if (coverageU < qPass) {
    return passThrough(hit, point, os, qPass, surfaceMagnitude, state.beta, state.passThroughRun, state.ray);
  }

  // Coverage: scatter.
  state.passThroughRun = 0;
  state.hasScattered = true;
  state.beta = state.beta * (os / ((RtFloat)1.0 - qPass));
  const auto closure = tracedClosure(gman::bsdf(appearance, point, cameraToWorld, textureCache), fresnelCoats);
  const auto wo = -point.I;
  auto const& scope = scopes.at(appearance.lights);
  state.lastScope = &scope;
  state.result.L = state.result.L + nextEventEstimation(bvh, emitters, scope, hit, hitPrimitive, point, closure, wo,
                                                        state.beta, surfaceMagnitude, cameraToWorld, textureCache, seed,
                                                        sx, sy, i, N, k, state.lightWeight, misEnabled);
  const auto draw =
      bsdfStepAndRoulette(closure, wo, point, seed, sx, sy, i, N, k, state.beta, state.etaScale, state.result.finite);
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
// 1, because no competing technique exists there. A suppressed chain adds 0. A
// dome light that the scope excludes also adds 0, because next-event estimation
// never samples it.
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
    auto pLight = RtFloat{0};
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
// includes. It then samples a BSDF bounce, with Russian roulette.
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
                     GMANMatrix4 const& cameraToWorld, GMANColor const& background, gman::TextureCache* textureCache,
                     GMANRay cameraRay, std::uint32_t seed, RtInt sx, RtInt sy, std::uint32_t i, std::uint32_t N,
                     bool misEnabled, bool guided, bool ambientPresent, bool fresnelCoats) {
  auto state = PathState(cameraRay, emitters.size(), guided, ambientPresent);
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
    if (!tracePathVertex(bvh, emitters, scopes, cameraToWorld, textureCache, hit, hitPrimitive, seed, sx, sy, i, N, k,
                         misEnabled, fresnelCoats, state)) {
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
// estimatePaths is the number of paths that the sums average, and paths the
// number the slot traced in all, a pilot's included.
struct SlotResult {
  GMANColor sumL = gman::kBlack;
  GMANColor sumAlpha = gman::kBlack;
  GMANColor sumAlbedo = gman::kBlack;
  GMANColor sumNormal = gman::kBlack;
  RtFloat minZ = RI_INFINITY;
  bool anyHit = false;
  std::size_t dropped = 0;
  std::uint32_t paths = 0;
  std::uint32_t estimatePaths = 0;
};

// How a slot spends its paths: under a positive pixelVariance a pilot of
// pilotSize paths sizes a fresh batch, unless two pilots would reach the
// maximum.
struct SamplingPlan {
  RtFloat pixelVariance;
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
  gman::TextureCache* textureCache;
  RtInt sx;
  RtInt sy;
  int xsamples;
  int ysamples;
  bool misEnabled;
  bool guided;
  bool ambientPresent;
  bool fresnelCoats;
};

// The sample buffers the guides accumulate into, both null when the render
// runs no denoise stage.
struct GuideSamples {
  GMANSampleBuffer* albedo = nullptr;
  GMANSampleBuffer* normal = nullptr;
};

PathResult tracePathInSlot(SlotTrace const& slot, std::uint32_t seed, std::uint32_t i, std::uint32_t patternSize) {
  const auto uv0 = gman::sample2D(seed, slot.sx, slot.sy, i, patternSize, 0u);
  const auto rasterX = ((RtFloat)slot.sx + uv0.u1) / (RtFloat)slot.xsamples;
  const auto rasterY = ((RtFloat)slot.sy + uv0.u2) / (RtFloat)slot.ysamples;
  const auto cameraRay = slot.viewingSys->cameraRay(rasterX, rasterY);
  return tracePath(slot.bvh, slot.emitters, slot.scopes, slot.cameraToWorld, slot.background, slot.textureCache,
                   cameraRay, seed, slot.sx, slot.sy, i, patternSize, slot.misEnabled, slot.guided, slot.ambientPresent,
                   slot.fresnelCoats);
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
  auto const* const integers = std::get_if<std::vector<RtInt>>(named);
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

std::string describeNamedOption(GMANOptions::NamedOptionValue const& value) {
  return std::visit(
      [](auto const& values) {
        auto listed = std::string();
        for (auto const& each : values) {
          if (!listed.empty()) {
            listed += ' ';
          }
          listed += std::format("{}", each);
        }
        return "[" + listed + "]";
      },
      value);
}

bool fresnelCoatsRequested(GMANOptions const& options) {
  auto const* const named = options.getNamedOption("pathtracer", "fresnel");
  if (named == nullptr) {
    return true;
  }
  auto const* const integers = std::get_if<std::vector<RtInt>>(named);
  if (integers != nullptr && !integers->empty() && (integers->front() == 0 || integers->front() == 1)) {
    return integers->front() == 1;
  }
  warning("gmanpathtracer: Option \"pathtracer\" \"fresnel\" must be the integer 0 or 1, not {}; rendering with "
          "Fresnel coats.",
          describeNamedOption(*named));
  return true;
}

void warnOfRemovedAmbientOption(GMANOptions const& options) {
  if (options.getNamedOption("pathtracer", "ambient") == nullptr) {
    return;
  }
  warning("gmanpathtracer: Option \"pathtracer\" \"ambient\" is removed; an ambientlight renders as the shader's "
          "ambient term.");
}

int denoiseIterations(GMANOptions const& options, int fallback) {
  auto const* const named = options.getNamedOption("pathtracer", "denoiseiterations");
  if (named == nullptr) {
    return fallback;
  }
  auto const* const integers = std::get_if<std::vector<RtInt>>(named);
  if (integers == nullptr || integers->empty() || integers->front() < 1) {
    warning("gmanpathtracer: Option \"pathtracer\" \"denoiseiterations\" must be an integer of at least 1; using {}.",
            fallback);
    return fallback;
  }
  return integers->front();
}

std::optional<RtFloat> denoiseSigma(GMANOptions const& options, char const* parameter, std::string const& fallback) {
  auto const* const named = options.getNamedOption("pathtracer", parameter);
  if (named == nullptr) {
    return std::nullopt;
  }
  auto const* const floats = std::get_if<std::vector<RtFloat>>(named);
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

std::vector<GMANColor> resolvePixels(GMANSampleBuffer& samples, GMANFrameBuffer* frameBuffer,
                                     GMANOptions::PixelFilterStruct const& pf) {
  samples.resolve(frameBuffer, pf.filterfunc, pf.xwidth, pf.ywidth);
  return readPixels(*frameBuffer);
}

gman::GuidedImage resolveGuided(GMANFrameBuffer* frameBuffer, GMANOptions::PixelFilterStruct const& pf,
                                GMANSampleBuffer& colorSamples, GMANSampleBuffer& albedoSamples,
                                GMANSampleBuffer& normalSamples) {
  auto image = gman::GuidedImage();
  image.width = frameBuffer->getWidth();
  image.height = frameBuffer->getHeight();
  image.albedo = resolvePixels(albedoSamples, frameBuffer, pf);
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
// its slots of sampleBuffer and slotPaths, the dropped count and the texture
// cache it is given. It uses the BVH, the light set, its scopes, the viewing
// system and the raster data it is given as const. render() runs one row per
// gman::parallelFor body, giving each row the cache of the worker that runs
// it.
void renderRow(GMANRayBVH const& bvh, std::vector<gman::Emitter> const& emitters, EmitterScopes const& scopes,
               GMANViewingSystem const* viewingSys, GMANMatrix4 const& cameraToWorld,
               GMANOptions::RasterInfo const& raster, RtInt width, int xsamples, int ysamples, std::uint32_t N,
               SamplingPlan const& plan, GMANColor const& background, gman::TextureCache& textureCache, int py,
               GMANSampleBuffer& sampleBuffer, GuideSamples const& guides, std::vector<std::uint32_t>& slotPaths,
               std::size_t& dropped, bool misEnabled, bool ambientPresent, bool fresnelCoats) {
  const auto subsPerColumn = xsamples * ysamples;
  for (auto px = 0; px < width; ++px) {
    for (auto sub = 0; sub < subsPerColumn; ++sub) {
      const auto subX = sub % xsamples;
      const auto subY = sub / xsamples;
      const auto sampleX = px * xsamples + subX;
      const auto sampleY = py * ysamples + subY;
      const auto sx = raster.rxmin * xsamples + sampleX;
      const auto sy = raster.rymin * ysamples + sampleY;

      const auto trace = SlotTrace{bvh,
                                   emitters,
                                   scopes,
                                   viewingSys,
                                   cameraToWorld,
                                   background,
                                   &textureCache,
                                   sx,
                                   sy,
                                   xsamples,
                                   ysamples,
                                   misEnabled,
                                   guides.albedo != nullptr,
                                   ambientPresent,
                                   fresnelCoats};
      const auto slot = renderSlot(trace, N, plan);
      slotPaths[static_cast<std::size_t>(sampleY) * static_cast<std::size_t>(width * xsamples) +
                static_cast<std::size_t>(sampleX)] = slot.paths;
      dropped += slot.dropped;
      if (!slot.anyHit) {
        continue;
      }
      const auto meanL = slot.sumL / (RtFloat)slot.estimatePaths;
      const auto meanAlpha = slot.sumAlpha / (RtFloat)slot.estimatePaths;
      const auto alpha = GMANAlpha(meanAlpha.getRed(), meanAlpha.getGreen(), meanAlpha.getBlue());
      sampleBuffer.zTestAndSet(sampleX, sampleY, slot.minZ, meanL, alpha);
      if (guides.albedo != nullptr) {
        guides.albedo->zTestAndSet(sampleX, sampleY, slot.minZ, slot.sumAlbedo / (RtFloat)slot.estimatePaths, alpha);
        guides.normal->zTestAndSet(sampleX, sampleY, slot.minZ, slot.sumNormal / (RtFloat)slot.estimatePaths, alpha);
      }
    }
  }
}

} // namespace

GMANPathtraceRenderer::GMANPathtraceRenderer() : GMANRenderer() {};

GMANPathtraceRenderer::~GMANPathtraceRenderer() = default;

void GMANPathtraceRenderer::setMultipleImportanceSampling(bool enabled) { multipleImportanceSamplingEnabled = enabled; }

void GMANPathtraceRenderer::setWorkers(RtInt workers) { requestedWorkers = workers; }

void GMANPathtraceRenderer::render(GMANWorld const& world, GMANFrameBuffer* frameBuffer, GMANViewingSystem* viewingSys,
                                   GMANOptions const& options, GMANAttributes const& /*attributes*/) {
  info("Rendering with gmanpathtracer");
  bvh.build(world);
  warnOfRemovedAmbientOption(options);
  auto ambientLights = std::vector<GMANLight const*>();
  emitters = gman::emitters(world, &ambientLights);
  const auto scopes = buildEmitterScopes(world, emitters);
  const auto ambientPresent = !ambientLights.empty();
  droppedPaths = 0;
  guided = gman::GuidedImage();
  const auto denoise = denoiseRequested(options);
  const auto fresnelCoats = fresnelCoatsRequested(options);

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

  auto textureCaches =
      std::vector<gman::TextureCache>(static_cast<std::size_t>(gman::parallelWorkers(height, requestedWorkers)));
  auto droppedPerRow = std::vector<std::size_t>(static_cast<std::size_t>(height), 0);
  rowWorker.assign(static_cast<std::size_t>(height), 0);
  const auto slotCount = static_cast<std::size_t>(width * xsamples) * static_cast<std::size_t>(height * ysamples);
  slotPaths.assign(slotCount, 0);

  auto const renderRowAt = [&](RtInt row, RtInt worker) {
    auto const rowIndex = static_cast<std::size_t>(row);
    rowWorker[rowIndex] = worker;
    renderRow(bvh, emitters, scopes, viewingSys, cameraToWorld, raster, width, xsamples, ysamples, N, plan, background,
              textureCaches[static_cast<std::size_t>(worker)], row, *sampleBuffer, guides, slotPaths,
              droppedPerRow[rowIndex], misEnabled, ambientPresent, fresnelCoats);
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

  guided = resolveGuided(frameBuffer, pf, *sampleBuffer, *albedoSamples, *normalSamples);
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
