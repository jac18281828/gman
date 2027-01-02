/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
 *
 * Author: John Cairns <john@2ad.com>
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
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <numbers>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "gmanattributes.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmancomposite.h"
#include "gmanemitter.h"
#include "gmanframebuffer.h"
#include "gmanindirectpass.h"
#include "gmanlightsourcemgr.h"
#include "gmanlog.h"
#include "gmanmath.h"
#include "gmanmatrix4.h"
#include "gmannormal.h"
#include "gmanocclude.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparallel.h"
#include "gmanpoint.h"
#include "gmanprimitive.h"
#include "gmanprimitivefactory.h"
#include "gmanray.h"
#include "gmanraybvh.h"
#include "gmanrayoccluder.h"
#include "gmanrayoffset.h"
#include "gmanraypolygonmesh.h"
#include "gmanrayprimitive.h"
#include "gmanraytracerenderer.h"
#include "gmanreal.h"
#include "gmanrenderer.h"
#include "gmanrenderprogress.h"
#include "gmansamplebuffer.h"
#include "gmansampling.h"
#include "gmanshading.h"
#include "gmantexturearea.h"
#include "gmanvector.h"
#include "gmanviewingsystem.h"
#include "gmanworld.h"
#include "ri.h"

namespace {

// Seeds every area-light draw of this renderer. Changing it changes every
// image with an area emitter in it.
constexpr std::uint32_t kAreaLightSeed = 0x2f6b1d93u;

// Seeds every gather of this renderer. Changing it changes every image in which
// a BSDF-lit hit has a diffuse transmitter between it and a light.
constexpr std::uint32_t kGatherSeed = 0x8c5a3e17u;

// Seeds every draw of directions from ggx and coat lobes. Changing it changes
// every image in which such a lobe lies under an area emitter.
constexpr std::uint32_t kGlossSeed = 0x5d9e8b27u;

// pass's irradiance at hit from dir, and the pointer gman::shade takes
// for it: null when pass is null, so a call site needs one line instead
// of a value-or-default plus a pointer-or-null pair.
struct PassIrradiance {
  GMANColor value;
  GMANColor const* ptr = nullptr;

  PassIrradiance(gman::IndirectPass const* pass, GMANHit const& hit, GMANVector const& dir) {
    if (pass != nullptr) {
      value = pass->irradiance(hit, dir);
      ptr = &value;
    }
  }
};

bool colorFinite(GMANColor const& c) {
  return std::isfinite(c.getRed()) && std::isfinite(c.getGreen()) && std::isfinite(c.getBlue());
}

// The point light that the draw es on an emitter gives at P, among drawCount
// draws: at the shadow target of the draw, coloured so that GMANLight::sample,
// which divides the colour of a point light by the squared distance, gives the
// radiance of the emitter over pi, the solid-angle density of the draw and
// drawCount. Summed over the draws of an emitter that is the irradiance over
// pi, which is the radiance reflected by a Lambert lobe of reflectance 1.
// Empty when the density is not positive and finite, the radiance is black or
// the colour is not finite.
std::optional<GMANLight> drawnLight(gman::EmitterSample const& es, GMANPoint const& P, std::uint32_t drawCount) {
  if (!(es.pdf > 0.0f && std::isfinite(es.pdf)) || gman::isBlack(es.Cl)) {
    return std::nullopt;
  }
  const auto toTarget = GMANVector(P, es.shadowTarget);
  const auto weight =
      toTarget.dot(toTarget) / (std::numbers::pi_v<gman::Real> * es.pdf * static_cast<gman::Real>(drawCount));
  const auto colour = GMANColor(es.Cl.getRed() * weight, es.Cl.getGreen() * weight, es.Cl.getBlue() * weight);
  if (!colorFinite(colour)) {
    return std::nullopt;
  }
  return GMANLight(GMAN_LIGHT_POINT, colour, es.shadowTarget, GMANVector());
}

// The shadow walk toward target, a point on an area emitter, from P offset off
// the surface of normal Ng, re-aimed at target after every blocker, as a target
// offset off the surface of an emitter requires.
gman::ShadowWalkResult walkToTarget(GMANRayBVH const& bvh, GMANPoint const& P, GMANVector const& towardLight,
                                    GMANVector const& Ng, gman::Real surfaceMagnitude, GMANPoint const& target,
                                    GMANMatrix4 const& cameraToWorld, GMANPrimitive const* terminatorOrigin,
                                    gman::ShadowTransmissionMode mode, bool pastOpaque) {
  const auto origin = gman::offsetOrigin(P, Ng, towardLight, surfaceMagnitude);
  auto toTarget = GMANVector(origin, target);
  const auto distance = gman::magnitude(toTarget);
  toTarget = gman::normalized(toTarget).value_or(toTarget);
  return gman::shadowWalk(bvh, origin, toTarget, distance, false, target, cameraToWorld, terminatorOrigin, mode,
                          pastOpaque);
}

// The shading occluder of a hit that shades through its illuminance loop, which
// may have area draws. A light among draws is shadowed by the area walk toward
// the position of the light. Every other light, a delta light or a dome light,
// goes to deltaOccluder unchanged, which also supplies the ray count of the
// dome light. A diffuse transmitter passes its light along either ray. draws
// outlives the occluder.
class AreaDrawOccluder : public gman::Occluder {
public:
  AreaDrawOccluder(GMANRayOccluder const& deltaOccluder, GMANRayBVH const& bvh, GMANMatrix4 const& cameraToWorld,
                   std::vector<GMANLight> const& draws)
      : deltaOccluder(deltaOccluder), bvh(bvh), cameraToWorld(cameraToWorld), draws(draws) {}

  GMANColor transmission(GMANLight const& light, GMANPoint const& P, GMANVector const& towardLight,
                         GMANVector const& Ng, gman::Real distance, gman::Real surfaceMagnitude) const override {
    if (!isDraw(light)) {
      return deltaOccluder.transmission(light, P, towardLight, Ng, distance, surfaceMagnitude);
    }
    return walkToDraw(light, P, towardLight, Ng, surfaceMagnitude, nullptr);
  }

  GMANColor transmissionFromTerminator(GMANLight const& light, GMANPoint const& P, GMANVector const& towardLight,
                                       GMANVector const& Ng, gman::Real distance, gman::Real surfaceMagnitude,
                                       GMANPrimitive const& origin) const override {
    if (!isDraw(light)) {
      return deltaOccluder.transmissionFromTerminator(light, P, towardLight, Ng, distance, surfaceMagnitude, origin);
    }
    return walkToDraw(light, P, towardLight, Ng, surfaceMagnitude, &origin);
  }

  std::uint32_t domeLightSamples() const override { return deltaOccluder.domeLightSamples(); }

private:
  bool isDraw(GMANLight const& light) const {
    const auto before = std::less<GMANLight const*>();
    auto const* const first = draws.data();
    return !before(&light, first) && before(&light, first + draws.size());
  }

  GMANColor walkToDraw(GMANLight const& light, GMANPoint const& P, GMANVector const& towardLight, GMANVector const& Ng,
                       gman::Real surfaceMagnitude, GMANPrimitive const* terminatorOrigin) const {
    return walkToTarget(bvh, P, towardLight, Ng, surfaceMagnitude, light.getPosition(), cameraToWorld, terminatorOrigin,
                        gman::ShadowTransmissionMode::straightAndDiffuse, false)
        .v;
  }

  GMANRayOccluder const& deltaOccluder;
  GMANRayBVH const& bvh;
  GMANMatrix4 const& cameraToWorld;
  std::vector<GMANLight> const& draws;
};

// A light's sample at a point and what a view reflects of its direction.
struct LitDirection {
  gman::EmitterSample arriving;
  GMANColor response;
};

// The sample of light at P, wi and pi * Cl those of gman::sample, and
// view.eval(wi). Empty where the view is black toward the light, so that no
// shadow ray is cast.
std::optional<LitDirection> litDirection(gman::BSDFView const& view, GMANLight const& light, GMANPoint const& P) {
  const auto emitter = gman::Emitter{&light, nullptr, gman::Real{0}};
  const auto arriving = gman::sample(emitter, P, gman::Real{0}, gman::Real{0});
  const auto response = view.eval(arriving.wi);
  if (gman::isBlack(response)) {
    return std::nullopt;
  }
  return LitDirection{arriving, response};
}

// Whether every lobe of bsdf is a mirror or a dielectric. Such a BSDF
// evaluates to black in every direction, so a draw on an area emitter adds
// nothing to what it reflects.
bool holdsOnlyDeltaLobes(gman::BSDF const& bsdf) {
  for (auto i = std::size_t{0}; i < bsdf.lobeCount(); ++i) {
    const auto kind = bsdf.lobe(i).kind;
    if (kind != gman::LobeKind::mirror && kind != gman::LobeKind::dielectric) {
      return false;
    }
  }
  return true;
}

// The ggx and coat lobes of bsdf alone, on its two normals, frozen toward wo.
// Empty where bsdf holds neither.
std::optional<gman::BSDFView> glossView(gman::BSDF const& bsdf, GMANVector const& wo) {
  auto builder = gman::BSDFBuilder(bsdf.shadingNormal());
  auto glossy = false;
  for (auto i = std::size_t{0}; i < bsdf.lobeCount(); ++i) {
    auto const& lobe = bsdf.lobe(i);
    if (lobe.kind == gman::LobeKind::ggx) {
      builder.addGGX(lobe.weight, lobe.alpha);
      glossy = true;
    } else if (lobe.kind == gman::LobeKind::coat) {
      builder.addCoat(lobe.weight, lobe.alpha, lobe.eta);
      glossy = true;
    }
  }
  if (!glossy) {
    return std::nullopt;
  }
  return builder.build().withBaseNormal(bsdf.baseNormal()).toward(wo);
}

// The end of the shadow walk from P toward hit, on the emitting side of
// emitter: hit.point moved along hit.normal by gman::offsetDistance of the
// largest absolute coordinate among P, hit.point and the shape of emitter. The
// shadow target of a draw on an emitter clears it by the same rule.
GMANPoint clearedTarget(gman::Emitter const& emitter, GMANPoint const& P, GMANHit const& hit) {
  const auto magnitude =
      std::max({std::fabs(P.getX()), std::fabs(P.getY()), std::fabs(P.getZ()), std::fabs(hit.point.getX()),
                std::fabs(hit.point.getY()), std::fabs(hit.point.getZ()), emitter.shape->getMagnitude()});
  const auto clearance = gman::offsetDistance(magnitude);
  return GMANPoint(hit.point.getX() + hit.normal.getX() * clearance, hit.point.getY() + hit.normal.getY() * clearance,
                   hit.point.getZ() + hit.normal.getZ() * clearance);
}

// ray carried on past hit, which lies on it. The origin is offset along the
// normal of the surface rather than along the ray: an offset along the
// direction gives a perpendicular clearance of offset * |Ng . D|, which
// vanishes at a grazing hit and lets a silhouette-grazing surface be met
// repeatedly. The magnitude is that of the surface hit, which differs from
// layer to layer.
GMANRay rayBeyond(GMANRay const& ray, GMANHit const& hit) {
  const auto origin = gman::offsetOrigin(hit.point, hit.normal, ray.getDirection(), hit.primitive->getMagnitude());
  return GMANRay(origin, ray.getDirection(), RI_EPSILON, RI_INFINITY);
}

} // namespace

std::optional<GMANAreaLightSample::AreaDraw> GMANAreaLightSample::areaDrawOn(GMANPoint const& P, std::uint32_t site,
                                                                             std::uint32_t emitter,
                                                                             std::uint32_t index) const {
  const auto dimension = site * static_cast<std::uint32_t>(lights.emitters.size()) + emitter;
  const auto uv = gman::sample2D(kAreaLightSeed, gridX, gridY, index, lights.drawsPerEmitter, dimension);
  const auto arriving = gman::sample(lights.emitters[emitter], P, uv.u1, uv.u2);
  const auto light = drawnLight(arriving, P, lights.drawsPerEmitter);
  if (!light) {
    return std::nullopt;
  }
  return AreaDraw{*light, arriving.pdf};
}

std::optional<GMANLight> GMANAreaLightSample::drawOn(GMANPoint const& P, std::uint32_t site, std::uint32_t emitter,
                                                     std::uint32_t index) const {
  const auto drawn = areaDrawOn(P, site, emitter, index);
  if (!drawn) {
    return std::nullopt;
  }
  return drawn->light;
}

std::vector<GMANLight> GMANAreaLightSample::draw(GMANPoint const& P, GMANRayPrimitive const& hitPrimitive,
                                                 std::uint32_t site) const {
  auto const& emitters = lights.emitters;
  auto draws = std::vector<GMANLight>();
  for (auto e = std::uint32_t{0}; e < emitters.size(); ++e) {
    if (emitters[e].shape == &hitPrimitive) {
      continue;
    }
    for (auto i = std::uint32_t{0}; i < lights.drawsPerEmitter; ++i) {
      const auto light = drawOn(P, site, e, i);
      if (light) {
        draws.push_back(*light);
      }
    }
  }
  return draws;
}

gman::Sample2D GMANAreaLightSample::gatherPoint(std::uint32_t dimension, std::uint32_t index) const {
  return gman::sample2D(kGatherSeed, gridX, gridY, index, lights.gatherSamples, dimension);
}

gman::Sample2D GMANAreaLightSample::glossPoint(std::uint32_t site, std::uint32_t index) const {
  return gman::sample2D(kGlossSeed, gridX, gridY, index, lights.drawsPerEmitter, site);
}

bool GMANRayTracer::passTransmitters(GMANRay& ray, GMANHit& hit, GMANRayPrimitive const*& primitive) const {
  for (auto passed = 0; passed < gman::kMaxCompositeLayers; ++passed) {
    const auto surface = gman::bsdf(primitive->getAppearance(), gman::hitSurfacePoint(ray, hit), cameraToWorld);
    if (gman::isBlack(surface.shadowTransmittance(ray.getDirection()))) {
      return true;
    }
    ray = rayBeyond(ray, hit);
    hit = GMANHit();
    primitive = nullptr;
    if (!bvh.nearestHit(ray, hit, primitive)) {
      return false;
    }
  }
  return false;
}

GMANColor GMANRayTracer::trace(GMANPoint const& P, GMANVector const& R, GMANVector const& Ng,
                               gman::Real surfaceMagnitude, GMANColor const& weight) const {
  const auto reached = pathWeight * weight;
  // GMANColor's operator< holds only when every channel is below.
  if (reached < GMANColor(cutoff, cutoff, cutoff) || depth > kMaxTraceDepth) {
    return background;
  }

  // What this ray meets is read under its own area or none, never the caller's.
  const auto noArea = gman::TextureAreaScope(nullptr);
  const auto origin = gman::offsetOrigin(P, Ng, R, surfaceMagnitude);
  auto ray = GMANRay(origin, R, RI_EPSILON, RI_INFINITY);
  auto hit = GMANHit();
  auto hitPrimitive = static_cast<GMANRayPrimitive const*>(nullptr);
  if (!bvh.nearestHit(ray, hit, hitPrimitive)) {
    return background;
  }
  if (depth == kMaxTraceDepth && !passTransmitters(ray, hit, hitPrimitive)) {
    return background;
  }

  const auto child = derived(depth + 1, reached);
  const auto composited = child.compositeLayers(ray, hit, *hitPrimitive);
  auto result = composited.colour;
  result = result + composited.transmission * background;
  return result;
}

gman::ShadowTransmissionMode GMANRayTracer::walkMode() const {
  return gatherOff() ? gman::ShadowTransmissionMode::straightAndDiffuse : gman::ShadowTransmissionMode::straightThrough;
}

gman::Real GMANRayTracer::gatherShare(bool crossed, std::uint32_t black, std::uint32_t cast) const {
  if (areaSample == nullptr || gatherOff() || gathersEveryLight()) {
    return gman::Real{0};
  }
  if (crossed) {
    return gman::Real{1};
  }
  if (black == 0 || !areaSample->holdsDiffuseTransmitters()) {
    return gman::Real{0};
  }
  return static_cast<gman::Real>(black) / static_cast<gman::Real>(cast);
}

gman::ShadowWalkResult GMANRayTracer::walkToLight(gman::SurfacePoint const& point, gman::EmitterSample const& arriving,
                                                  bool pastOpaque) const {
  const auto start = gman::shadowStart(point, arriving.wi);
  return occluder.walk(start.origin, arriving.wi, point.Ng, arriving.distance, point.surfaceMagnitude,
                       start.terminatorOrigin, walkMode(), pastOpaque);
}

gman::ShadowWalkResult GMANRayTracer::walkToArea(gman::SurfacePoint const& point, GMANVector const& towardLight,
                                                 GMANPoint const& target, bool pastOpaque) const {
  const auto start = gman::shadowStart(point, towardLight);
  return walkToTarget(bvh, start.origin, towardLight, point.Ng, point.surfaceMagnitude, target, cameraToWorld,
                      start.terminatorOrigin, walkMode(), pastOpaque);
}

GMANColor GMANRayTracer::passedThrough(GMANRay const& ray, GMANHit const& hit, GMANRayPrimitive const& primitive,
                                       GMANColor const& coverage, gman::Emitter const& light,
                                       gman::Sample2D const& uv) const {
  auto const& appearance = primitive.getAppearance();
  if (&primitive == light.shape ||
      (light.shape == nullptr && std::ranges::find(appearance.lights, light.light) == appearance.lights.end())) {
    return gman::kBlack;
  }

  const auto surface = gman::hitSurfacePoint(ray, hit);
  const auto bsdf = gman::bsdf(appearance, surface, cameraToWorld);
  const auto arriving = gman::sample(light, surface.P, uv.u1, uv.u2);
  const auto back = -ray.getDirection();
  auto const& normal = bsdf.shadingNormal();
  if (!(arriving.pdf > gman::Real{0}) || !(normal.dot(back) * normal.dot(arriving.wi) < gman::Real{0})) {
    return gman::kBlack;
  }
  const auto response = coverage * bsdf.toward(back).eval(arriving.wi);
  if (gman::isBlack(response)) {
    return gman::kBlack;
  }

  auto shadow = gman::ShadowWalkResult();
  if (light.shape == nullptr) {
    shadow = walkToLight(surface, arriving, false);
  } else {
    shadow = walkToArea(surface, arriving.wi, arriving.shadowTarget, false);
  }
  return response * arriving.Cl * shadow.v / arriving.pdf;
}

GMANColor GMANRayTracer::passedFromEveryLight(GMANRay const& ray, GMANHit const& hit, GMANRayPrimitive const& primitive,
                                              GMANColor const& coverage, gman::Sample2D const& uv) const {
  auto sum = gman::kBlack;
  for (auto const* light : primitive.getAppearance().lights) {
    if (light->hasDirection()) {
      const auto shapeless = gman::Emitter{light, nullptr, gman::Real{0}};
      sum = sum + passedThrough(ray, hit, primitive, coverage, shapeless, uv);
    }
  }
  for (auto const& emitter : areaSample->emitters()) {
    sum = sum + passedThrough(ray, hit, primitive, coverage, emitter, uv);
  }
  return sum;
}

GMANColor GMANRayTracer::passedAlong(gman::SurfacePoint const& point, GMANVector const& wi, gman::Emitter const* light,
                                     gman::Sample2D const& uv) const {
  const auto start = gman::rayStart(point, wi);
  auto origin = gman::offsetOrigin(start, point.Ng, wi, point.surfaceMagnitude);
  auto running = gman::kWhite;
  auto sum = gman::kBlack;
  for (auto layer = 0; layer < gman::kMaxCompositeLayers && !gman::transmissionNegligible(running); ++layer) {
    const auto ray = GMANRay(origin, wi, RI_EPSILON, RI_INFINITY);
    auto hit = GMANHit();
    auto const* primitive = static_cast<GMANRayPrimitive const*>(nullptr);
    if (!bvh.nearestHit(ray, hit, primitive)) {
      break;
    }
    const auto blocker = gman::blockerTransmittance(ray, hit, primitive->getAppearance(), cameraToWorld);
    if (blocker.isDiffuseTransmitter) {
      const auto passed = light != nullptr ? passedThrough(ray, hit, *primitive, blocker.coverage, *light, uv)
                                           : passedFromEveryLight(ray, hit, *primitive, blocker.coverage, uv);
      sum = sum + running * passed;
    }
    running = running * blocker.transmittance;
    origin = gman::offsetOrigin(hit.point, hit.normal, wi, primitive->getMagnitude());
  }
  return sum;
}

GMANColor GMANRayTracer::gather(gman::BSDFView const& view, gman::SurfacePoint const& point,
                                gman::Emitter const* light) const {
  // The sheets a gather meets are read at a point, not over the area of point.
  const auto noArea = gman::TextureAreaScope(nullptr);
  auto sum = gman::kBlack;
  const auto count = areaSample->gatherSamples();
  const auto dimension = areaSample->claimGather();
  for (auto i = std::uint32_t{0}; i < count; ++i) {
    const auto uv = areaSample->gatherPoint(dimension, i);
    const auto draw = view.sample(uv.u1, uv.u2);
    if (draw.isDelta || !(draw.pdf > gman::Real{0}) || gman::isBlack(draw.weight)) {
      continue;
    }
    const auto passed = passedAlong(point, draw.wi, light, areaSample->gatherPoint(dimension + 1, i));
    sum = sum + draw.weight * passed / static_cast<gman::Real>(count);
  }
  return sum;
}

GMANColor GMANRayTracer::withGather(GMANColor const& direct, gman::Real share, gman::BSDFView const& view,
                                    gman::SurfacePoint const& point, gman::Emitter const& light) const {
  if (share == gman::Real{0}) {
    return direct;
  }
  return direct + gather(view, point, &light) * share;
}

GMANRayTracer::EmitterDraws GMANRayTracer::withDraws(GMANColor direct, gman::BSDFView const& view,
                                                     std::optional<gman::BSDFView> const& gloss,
                                                     gman::SurfacePoint const& point, std::uint32_t site,
                                                     std::uint32_t emitter) const {
  auto crossed = false;
  auto black = std::uint32_t{0};
  auto cast = std::uint32_t{0};
  for (auto i = std::uint32_t{0}; i < areaSample->drawsPerEmitter(); ++i) {
    const auto draw = areaSample->areaDrawOn(point.P, site, emitter, i);
    if (!draw) {
      continue;
    }
    const auto lit = litDirection(view, draw->light, point.P);
    if (!lit) {
      continue;
    }
    const auto shadow = walkToArea(point, lit->arriving.wi, draw->light.getPosition(), !gatherOff());
    const auto weight = gloss ? gman::powerHeuristic(draw->pdf, gloss->pdf(lit->arriving.wi)) : gman::Real{1};
    direct = direct + lit->response * lit->arriving.Cl * shadow.v * weight;
    crossed = crossed || shadow.crossedDiffuseTransmitter;
    ++cast;
    if (gman::isBlack(shadow.v)) {
      ++black;
    }
  }
  return {direct, gatherShare(crossed, black, cast)};
}

GMANColor GMANRayTracer::lightAlong(gman::SurfacePoint const& point, GMANVector const& wi, gman::Real pdf,
                                    gman::Emitter const& emitter) const {
  auto const& radiance = emitter.light->getCl();
  auto sum = gman::kBlack;
  if (!colorFinite(radiance)) {
    return sum;
  }
  const auto start = gman::shadowStart(point, wi);
  const auto origin = gman::offsetOrigin(start.origin, point.Ng, wi, point.surfaceMagnitude);
  // The intersection of a mesh gives one face at a distance, and of two coincident faces only one emits toward point,
  // so each face of a mesh is met on its own.
  auto const& shape = *emitter.shape;
  auto const* const mesh = dynamic_cast<GMANRayPolygonMesh const*>(&shape);
  const auto parts = mesh != nullptr ? mesh->getFaceCount() : std::size_t{1};
  auto met = 0;
  for (auto part = std::size_t{0}; part < parts; ++part) {
    GMANRayPrimitive const& surface = mesh != nullptr ? mesh->getFace(part) : shape;
    auto nearBound = gman::Real{RI_EPSILON};
    for (; met < gman::kMaxCompositeLayers; ++met) {
      auto hit = GMANHit();
      if (!surface.intersect(GMANRay(origin, wi, nearBound, RI_INFINITY), hit)) {
        break;
      }
      // The origin stays and the near bound passes this point, so no point is met twice.
      nearBound = std::nextafter(hit.t, RI_INFINITY);
      const auto normal = GMANNormal(hit.normal.getX(), hit.normal.getY(), hit.normal.getZ());
      const auto emitterPdf = gman::lightSolidAnglePdf(emitter, point.P, hit.point, normal);
      if (!(emitterPdf > gman::Real{0})) {
        continue;
      }
      const auto shadow = walkToArea(point, wi, clearedTarget(emitter, point.P, hit), false);
      sum = sum + radiance * shadow.v * gman::powerHeuristic(pdf, emitterPdf);
    }
  }
  return sum;
}

GMANColor GMANRayTracer::withGlossDraws(GMANColor direct, gman::BSDFView const& view, gman::BSDFView const& gloss,
                                        gman::SurfacePoint const& point, GMANRayPrimitive const& hitPrimitive,
                                        std::uint32_t site) const {
  const auto count = areaSample->drawsPerEmitter();
  for (auto i = std::uint32_t{0}; i < count; ++i) {
    const auto uv = areaSample->glossPoint(site, i);
    const auto draw = gloss.sample(uv.u1, uv.u2);
    if (!(draw.pdf > gman::Real{0})) {
      continue;
    }
    const auto response = view.eval(draw.wi);
    if (gman::isBlack(response)) {
      continue;
    }
    for (auto const& emitter : areaSample->emitters()) {
      if (emitter.shape == &hitPrimitive) {
        continue;
      }
      const auto light = lightAlong(point, draw.wi, draw.pdf, emitter);
      direct = direct + response * light / (draw.pdf * static_cast<gman::Real>(count));
    }
  }
  return direct;
}

GMANColor GMANRayTracer::withAreaLights(GMANColor direct, gman::SurfacePoint const& point, gman::BSDF const& bsdf,
                                        GMANRayPrimitive const& hitPrimitive, std::uint32_t site) const {
  auto const& emitters = areaSample->emitters();
  if (std::ranges::all_of(emitters, [&](gman::Emitter const& emitter) { return emitter.shape == &hitPrimitive; })) {
    return direct;
  }
  const auto view = bsdf.toward(-point.I);
  const auto gloss = glossView(bsdf, -point.I);
  for (auto e = std::uint32_t{0}; e < emitters.size(); ++e) {
    if (emitters[e].shape == &hitPrimitive) {
      continue;
    }
    const auto drawn = withDraws(direct, view, gloss, point, site, e);
    direct = withGather(drawn.direct, drawn.gatherShare, view, point, emitters[e]);
  }
  if (!gloss) {
    return direct;
  }
  return withGlossDraws(direct, view, *gloss, point, hitPrimitive, site);
}

GMANColor GMANRayTracer::lightBehind(gman::BSDF const& bsdf, GMANHit const& hit, GMANVector const& I) const {
  const auto transmittance = bsdf.tauD();
  if (indirectPass == nullptr || gman::isBlack(transmittance)) {
    return gman::kBlack;
  }
  return transmittance * indirectPass->irradiance(hit, -I);
}

gman::Shading GMANRayTracer::litThroughBSDF(gman::BSDFShading const& parts, GMANRayPrimitive const& hitPrimitive,
                                            GMANHit const& hit, gman::SurfacePoint const& point,
                                            std::uint32_t site) const {
  const auto view = parts.bsdf.toward(-point.I);
  auto direct = gman::kBlack;
  for (auto const* light : hitPrimitive.getAppearance().lights) {
    if (!light->hasDirection()) {
      continue;
    }
    const auto lit = litDirection(view, *light, point.P);
    if (!lit) {
      continue;
    }
    const auto shadow = walkToLight(point, lit->arriving, !gatherOff());
    direct = direct + lit->response * lit->arriving.Cl * shadow.v;
    const auto black = gman::isBlack(shadow.v) ? 1U : 0U;
    const auto share = gatherShare(shadow.crossedDiffuseTransmitter, black, 1U);
    direct = withGather(direct, share, view, point, gman::Emitter{light, nullptr, gman::Real{0}});
  }
  const auto scatters = !holdsOnlyDeltaLobes(parts.bsdf);
  if (areaSample != nullptr && scatters) {
    direct = withAreaLights(direct, point, parts.bsdf, hitPrimitive, site);
  }
  if (gathersEveryLight() && scatters) {
    direct = direct + gather(view, point, nullptr);
  }
  const auto behind = lightBehind(parts.bsdf, hit, point.I);
  return {parts.Ci + parts.Oi * (direct + behind), parts.Oi};
}

gman::Shading GMANRayTracer::shadeLit(GMANRayPrimitive const& hitPrimitive, GMANHit const& hit,
                                      gman::SurfacePoint const& point, GMANColor const* indirect) const {
  auto const& appearance = hitPrimitive.getAppearance();
  // Claimed before the shader runs, whose trace() calls shade further points.
  auto site = std::uint32_t{0};
  if (areaSample != nullptr) {
    site = areaSample->claimShadingPoint();
  }
  const auto parts = gman::shadeWithBSDF(appearance, point, cameraToWorld, &occluder, this, indirect);
  if (parts) {
    return litThroughBSDF(*parts, hitPrimitive, hit, point, site);
  }

  auto draws = std::vector<GMANLight>();
  if (areaSample != nullptr) {
    draws = areaSample->draw(point.P, hitPrimitive, site);
  }
  if (draws.empty()) {
    return gman::shade(appearance, point, cameraToWorld, &occluder, this, indirect);
  }

  auto lit = appearance;
  for (auto const& draw : draws) {
    lit.lights.push_back(&draw);
  }
  const auto drawOccluder = AreaDrawOccluder(occluder, bvh, cameraToWorld, draws);
  return gman::shade(lit, point, cameraToWorld, &drawOccluder, this, indirect);
}

std::optional<GMANColor> GMANRayTracer::emitterRadiance(GMANRayPrimitive const& hitPrimitive, GMANRay const& ray,
                                                        GMANHit const& hit) const {
  if (areaSample == nullptr) {
    return std::nullopt;
  }
  auto const& emitters = areaSample->emitters();
  const auto emitter = gman::emitterIndex(emitters, &hitPrimitive);
  if (!emitter || !(hit.normal.dot(-ray.getDirection()) > 0.0f)) {
    return std::nullopt;
  }
  auto const& radiance = emitters[*emitter].light->getCl();
  if (!colorFinite(radiance)) {
    return std::nullopt;
  }
  return radiance;
}

gman::Shading GMANRayTracer::shadeHit(GMANRayPrimitive const& hitPrimitive, GMANRay const& ray,
                                      GMANHit const& hit) const {
  const auto indirect = PassIrradiance(indirectPass, hit, ray.getDirection());
  const auto area = gman::hitTextureArea(ray, hit, sampleWidth.at(hit.point.getZ()));
  const auto areaScope = gman::TextureAreaScope(&area);
  auto shading = shadeLit(hitPrimitive, hit, gman::hitSurfacePoint(ray, hit), indirect.ptr);
  const auto radiance = emitterRadiance(hitPrimitive, ray, hit);
  if (radiance) {
    shading.Ci = shading.Ci + *radiance;
  }
  return shading;
}

gman::Composite GMANRayTracer::compositeLayers(GMANRay const& ray, GMANHit const& hit,
                                               GMANRayPrimitive const& hitPrimitive) const {
  auto running = gman::Composite{};
  auto layerRay = ray;
  auto layerHit = hit;
  auto const* layerPrimitive = &hitPrimitive;

  for (auto layer = 0; layer < gman::kMaxCompositeLayers && layerPrimitive != nullptr; ++layer) {
    const auto layerTracer = derived(depth, pathWeight * running.transmission);
    const auto shading = layerTracer.shadeHit(*layerPrimitive, layerRay, layerHit);
    running = gman::composeBehind(running, shading.Ci, shading.Oi);
    if (gman::transmissionNegligible(running.transmission)) {
      break;
    }

    layerRay = rayBeyond(layerRay, layerHit);
    layerHit = GMANHit();
    layerPrimitive = nullptr;
    if (!bvh.nearestHit(layerRay, layerHit, layerPrimitive)) {
      break;
    }
  }
  return running;
}

/*
 * RenderMan API GMANRaytraceRenderer
 *
 */

// default constructor
GMANRaytraceRenderer::GMANRaytraceRenderer() : GMANRenderer() {};

// default destructor
GMANRaytraceRenderer::~GMANRaytraceRenderer() = default;

GMANRaytraceRenderer::RayHit GMANRaytraceRenderer::nearestHit(GMANRay const& ray) const {
  auto result = RayHit();
  auto hitPrimitive = static_cast<GMANRayPrimitive const*>(nullptr);
  if (bvh.nearestHit(ray, result.hit, hitPrimitive)) {
    result.primitive = hitPrimitive;
  }
  return result;
}

void GMANRaytraceRenderer::shadeSample(GMANViewingSystem* viewingSys, GMANMatrix4 const& cameraToWorld,
                                       GMANColor const& background, gman::Real rasterX, gman::Real rasterY, int sampleX,
                                       int sampleY, GMANSampleBuffer& sampleBuffer,
                                       gman::IndirectPass const* indirectPass, GMANRayOccluder const& shadingOccluder,
                                       GMANAreaLightSample& areaSample, gman::Real cutoff) const {
  const auto ray = viewingSys->cameraRay(rasterX, rasterY);
  const auto hit = nearestHit(ray);
  if (hit.primitive == nullptr) {
    return;
  }

  // Camera-space z of the hit point (see the comment of getDepth on why this
  // differs from the post-projection depth of the z-buffer). The first hit sets
  // the depth of the sample even when it is only partly opaque: getDepth
  // returns what is nearest, not what is opaque.
  const auto sampleDepth = hit.hit.point.getZ();

  // Depth 0: the hit of a primary ray. A trace() call of a shader recurses into
  // a child GMANRayTracer at depth 1 (see GMANRayTracer::trace()), passing
  // indirectPass and areaSample on so a reflected or refracted hit has
  // indirect light too and draws on the area emitters of the same sample.
  const auto tracer = GMANRayTracer(bvh, shadingOccluder, cameraToWorld, background, 0, indirectPass, &areaSample,
                                    cutoff, gman::kWhite, sampleWidth);

  const auto composited = tracer.compositeLayers(ray, hit.hit, *hit.primitive);
  auto accumulated = composited.colour;
  const auto coverage = gman::kWhite - composited.transmission;
  const auto alpha = GMANAlpha(coverage.getRed(), coverage.getGreen(), coverage.getBlue());
  accumulated = accumulated + composited.transmission * background;
  sampleBuffer.zTestAndSet(sampleX, sampleY, sampleDepth, accumulated, alpha);
}

void GMANRaytraceRenderer::shadeRow(GMANViewingSystem* viewingSys, GMANMatrix4 const& cameraToWorld,
                                    GMANColor const& background, GMANOptions::RasterInfo const& raster, int width,
                                    int xsamples, int ysamples, int py, GMANSampleBuffer& sampleBuffer,
                                    gman::IndirectPass const* indirectPass, GMANRayOccluder const& shadingOccluder,
                                    GMANAreaLights const& areaLights, gman::Real cutoff) const {
  for (auto px = 0; px < width; px++) {
    for (auto subY = 0; subY < ysamples; subY++) {
      for (auto subX = 0; subX < xsamples; subX++) {
        // The raster point at the centre of this sample, in the full
        // (uncropped) raster grid that GMANViewingSystem::cameraRay takes as
        // input. raster.rxmin and raster.rymin place the local (px, py) of
        // this (possibly cropped) buffer there, the same origin that render
        // of the z-buffer uses.
        const auto sampleX = px * xsamples + subX;
        const auto sampleY = py * ysamples + subY;
        const auto rasterX = gman::sampleCentre(raster.rxmin, sampleX, xsamples);
        const auto rasterY = gman::sampleCentre(raster.rymin, sampleY, ysamples);
        auto areaSample =
            GMANAreaLightSample(areaLights, raster.rxmin * xsamples + sampleX, raster.rymin * ysamples + sampleY);
        shadeSample(viewingSys, cameraToWorld, background, rasterX, rasterY, sampleX, sampleY, sampleBuffer,
                    indirectPass, shadingOccluder, areaSample, cutoff);
      }
    }
  }
}

namespace {

// Loads the indirect pass that options holds and prepares it over world, or
// returns an empty pointer when options holds none. The caller's BVH must
// already be built into occluder: prepare() may query transmission
// through it.
gman::Owned<gman::IndirectPass, gman::Unload<gman::IndirectPass>>
loadAndPrepareIndirectPass(GMANOptions const& options, GMANWorld const& world, GMANRayOccluder const& occluder) {
  if (options.getIndirectPass().empty()) {
    return {};
  }
  auto pass = gman::loadIndirectPass(options.getIndirectPass());
  if (pass != nullptr) {
    pass->prepare(world, occluder, options);
  }
  return pass;
}

// The first integer of named, when it holds one of at least least, which is not negative.
std::optional<std::uint32_t> countOf(GMANOptions::NamedOptionValue const& named, int least) {
  auto const* const integers = std::get_if<std::vector<int>>(&named);
  if (integers == nullptr || integers->empty() || integers->front() < least) {
    return std::nullopt;
  }
  return static_cast<std::uint32_t>(integers->front());
}

// The first real of named, when it holds one above 0 and at most 1.
std::optional<gman::Real> cutoffIn(GMANOptions::NamedOptionValue const& named) {
  auto const* const reals = std::get_if<std::vector<gman::Real>>(&named);
  if (reals == nullptr || reals->empty()) {
    return std::nullopt;
  }
  const auto cutoff = reals->front();
  if (!(cutoff > gman::Real{0} && cutoff <= gman::Real{1})) {
    return std::nullopt;
  }
  return cutoff;
}

// Logs one warning when options holds the unsupported option that the warning
// names, whatever its value. That option sets no count.
void warnOfUnsupportedOption(GMANOptions const& options) {
  if (options.getNamedOption("raytracer", "arealightsamples") == nullptr) {
    return;
  }
  warning("gmanraytracer: Option \"raytracer\" \"arealightsamples\" is no longer supported; use \"lightsamples\".");
}

// The directions of each gather for options: Option "raytracer" "integer
// gathersamples", at least 0. A negative value, an empty array or another type
// logs one warning and sets the default.
std::uint32_t gatherSamplesOf(GMANOptions const& options) {
  auto const* const named = options.getNamedOption("raytracer", "gathersamples");
  if (named == nullptr) {
    return gman::kDefaultGatherSamples;
  }
  const auto count = countOf(*named, 0);
  if (!count) {
    warning("gmanraytracer: Option \"raytracer\" \"gathersamples\" must be an integer of at least 0; using {}.",
            gman::kDefaultGatherSamples);
    return gman::kDefaultGatherSamples;
  }
  return *count;
}

} // namespace

namespace gman {

// Option "raytracer" "integer lightsamples", at least 1, sets the area and the
// dome light counts.
LightSamples lightSamples(GMANOptions const& options) {
  auto samples = LightSamples();
  samples.gather = gatherSamplesOf(options);
  warnOfUnsupportedOption(options);
  auto const* const named = options.getNamedOption("raytracer", "lightsamples");
  if (named == nullptr) {
    return samples;
  }
  const auto count = countOf(*named, 1);
  if (!count) {
    warning("gmanraytracer: Option \"raytracer\" \"lightsamples\" must be an integer of at least 1; using {} for area "
            "lights and {} for the dome.",
            kDefaultAreaLightSamples, kDefaultDomeLightSamples);
    return samples;
  }
  samples.area = *count;
  samples.dome = *count;
  return samples;
}

Real weightCutoff(GMANOptions const& options) {
  auto const* const named = options.getNamedOption("raytracer", "cutoff");
  if (named == nullptr) {
    return kDefaultWeightCutoff;
  }
  const auto cutoff = cutoffIn(*named);
  if (!cutoff) {
    warning("gmanraytracer: Option \"raytracer\" \"cutoff\" must be a float above 0 and at most 1; using {}.",
            kDefaultWeightCutoff);
    return kDefaultWeightCutoff;
  }
  return *cutoff;
}

bool holdsDiffuseTransmitter(GMANWorld const& world, GMANMatrix4 const& cameraToWorld) {
  auto point = SurfacePoint();
  point.N = GMANNormal(0, 0, -1);
  point.Ng = point.N;
  point.I = GMANVector(0, 0, 1);
  point.Cs = kWhite;
  return std::ranges::any_of(world.ofType<GMANRayPrimitive>(), [&](GMANRayPrimitive const& primitive) {
    return !isBlack(bsdf(primitive.getAppearance(), point, cameraToWorld).tauD());
  });
}

} // namespace gman

namespace {

// world's area emitters, with drawsPerEmitter draws on each: every emitter
// gman::emitters enumerates that has a shape. Warns once, through
// gman::emitters, of each area-light primitive it skips.
GMANAreaLights areaLightsOf(GMANWorld const& world, std::uint32_t drawsPerEmitter) {
  auto areaLights = GMANAreaLights();
  areaLights.emitters = gman::emitters(world);
  std::erase_if(areaLights.emitters, [](gman::Emitter const& emitter) { return emitter.shape == nullptr; });
  areaLights.drawsPerEmitter = drawsPerEmitter;
  return areaLights;
}

// How the render line names the indirect pass that options select: off when
// none, on for the radiosity pass and the name of the pass for any other.
std::string indirectPassLabel(GMANOptions const& options) {
  auto const& name = options.getIndirectPass();
  if (name.empty()) {
    return "radiosity off";
  }
  if (name == "radiosity") {
    return "radiosity on";
  }
  return std::format("indirect pass \"{}\"", name);
}

} // namespace

void GMANRaytraceRenderer::render(GMANWorld const& world, GMANFrameBuffer* frameBuffer, GMANViewingSystem* viewingSys,
                                  GMANOptions const& options, GMANAttributes const& /*attributes*/) {
  verbose("Rendering with gmanraytracer, {}", indirectPassLabel(options));

  // Rebuilt every call, discarding any tree a prior call built: simpler
  // than tracking whether a stale tree needs invalidating, and a render
  // pass over the whole frame already costs far more than one extra tree
  // build.
  bvh.build(world);

  // Gathered once per render() call from the same world bvh was built from,
  // so the emitters name primitives the tree holds.
  const auto samples = gman::lightSamples(options);
  const auto cutoff = gman::weightCutoff(options);
  auto areaLights = areaLightsOf(world, samples.area);
  areaLights.gatherSamples = samples.gather;
  areaLights.diffuseTransmitters =
      samples.gather > 0 && gman::holdsDiffuseTransmitter(world, options.getCameraToWorld());
  verbose("gmanraytracer: lightsamples area {}, dome {}", samples.area, samples.dome);

  // Loaded, prepared and released here, once per render() call: a pass kept
  // across calls would describe the scene of an earlier call, since bvh above
  // is rebuilt every time too.
  const auto indirectOccluder = GMANRayOccluder(bvh, samples.dome);
  const auto ownedIndirectPass = loadAndPrepareIndirectPass(options, world, indirectOccluder);
  auto* const indirectPass = ownedIndirectPass.get();

  const auto width = frameBuffer->getWidth();
  const auto height = frameBuffer->getHeight();

  const auto raster = options.getRasterInfo();

  // GMANRenderManImpl::RiPixelSamples already rounds to an integer count
  // and clamps to [1,16]; the floor of 1 here serves a default-constructed
  // GMANOptions.
  auto const& ps = options.getPixelSamples();
  const auto xsamples = std::max(1, (int)GMANRound(ps.xsamples));
  const auto ysamples = std::max(1, (int)GMANRound(ps.ysamples));
  sampleWidth = gman::sampleWidth(*viewingSys, options, static_cast<gman::Real>(xsamples * ysamples));

  // Every sample starts at the frame's background colour and infinite
  // depth, so an uncovered sample resolves to background rather than to
  // indeterminate or black; frameBuffer is already erased to background
  // at construction. shadeSample composites the same colour under
  // whatever transmission remains after the layers of a sample.
  const auto background = frameBuffer->getPixel(0, 0);
  auto sampleBuffer = GMANSampleBuffer(width, height, xsamples, ysamples, background);
  depths.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), RI_INFINITY);
  depthWidth = width;

  auto const& cameraToWorld = options.getCameraToWorld();

  const auto shadingOccluder = GMANRayOccluder(bvh, cameraToWorld, samples.dome);
  rowWorker.assign(static_cast<std::size_t>(height), 0);

  auto const shadeRowAt = [&](int row, int worker) {
    rowWorker[static_cast<std::size_t>(row)] = worker;
    shadeRow(viewingSys, cameraToWorld, background, raster, width, xsamples, ysamples, row, sampleBuffer, indirectPass,
             shadingOccluder, areaLights, cutoff);
  };
  if (gman::progressRequested(options)) {
    auto progress = gman::RowProgress("gmanraytracer", "rows", height);
    gman::parallelFor(height, shadeRowAt, requestedWorkers, std::ref(progress));
  } else {
    gman::parallelFor(height, shadeRowAt, requestedWorkers);
  }

  auto const& pf = options.getPixelFilter();
  sampleBuffer.resolve(frameBuffer, pf.filterfunc, pf.xwidth, pf.ywidth);
  auto depth = depths.begin();
  for (auto py = 0; py < height; ++py) {
    for (auto px = 0; px < width; ++px) {
      *depth++ = sampleBuffer.getResolvedDepth(px, py);
    }
  }
}

void GMANRaytraceRenderer::setWorkers(int workers) { requestedWorkers = workers; }

// return its primitive factory
GMANPrimitiveFactory* GMANRaytraceRenderer::getPrimitiveFactory(void) { return &primitiveFactory; }
