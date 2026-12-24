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

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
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
#include "gmanrayprimitive.h"
#include "gmanraytracerenderer.h"
#include "gmanreal.h"
#include "gmanrenderer.h"
#include "gmanrenderprogress.h"
#include "gmansamplebuffer.h"
#include "gmansampling.h"
#include "gmanshading.h"
#include "gmanvector.h"
#include "gmanviewingsystem.h"
#include "gmanworld.h"
#include "ri.h"

// The recursion bound of GMANRayTracer::trace(), independent of
// gman::kMaxCompositeLayers (gmanrayoccluder.h), which bounds
// semi-transparent layers along the path of one ray, not recursion
// branching. A primary ray shades at depth 0, and each trace() call that the
// shader of a hit makes recurses at depth + 1.
constexpr int kMaxTraceDepth = 4;

namespace {

// The draws per emitter and shading point when no Option names a count.
constexpr std::uint32_t kDefaultAreaLightSamples = 4;

// Seeds every area-light draw of this renderer. Changing it changes every
// image with an area emitter in it.
constexpr std::uint32_t kAreaLightSeed = 0x2f6b1d93u;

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

// The shading occluder of a point, which may have area draws. A light among
// draws is shadowed by the area walk, aimed at the position of the light from an
// origin offset off the point and re-aimed after every blocker, as a target
// offset off the surface of an emitter requires. Every other light, a delta light
// or a dome light, goes to deltaOccluder unchanged, which also supplies the ray
// count of the dome light. draws outlives the occluder.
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
    const auto origin = gman::offsetOrigin(P, Ng, towardLight, surfaceMagnitude);
    auto const& target = light.getPosition();
    auto toTarget = GMANVector(origin, target);
    const auto distance = gman::magnitude(toTarget);
    toTarget = gman::normalized(toTarget).value_or(toTarget);
    return gman::shadowWalk(bvh, origin, toTarget, distance, false, target, cameraToWorld, terminatorOrigin,
                            gman::ShadowTransmissionMode::straightAndDiffuse)
        .v;
  }

  GMANRayOccluder const& deltaOccluder;
  GMANRayBVH const& bvh;
  GMANMatrix4 const& cameraToWorld;
  std::vector<GMANLight> const& draws;
};

// What view reflects at point of the light that arrives from light:
// view.eval(wi) * pi * Cl * T, wi and pi * Cl those of gman::sample and T the transmission of shadowOccluder
// along the shadow ray. Black, with no ray cast, where the view is black toward
// the light.
GMANColor reflectedLight(gman::BSDFView const& view, GMANLight const& light, gman::SurfacePoint const& point,
                         gman::Occluder const& shadowOccluder) {
  const auto emitter = gman::Emitter{&light, nullptr, gman::Real{0}};
  const auto arriving = gman::sample(emitter, point.P, gman::Real{0}, gman::Real{0});
  const auto response = view.eval(arriving.wi);
  if (gman::isBlack(response)) {
    return gman::kBlack;
  }
  const auto T = gman::shadowTransmission(shadowOccluder, light, point, arriving.wi, arriving.distance);
  return response * arriving.Cl * T;
}

// The hit of a shader that defines its BSDF: parts.Ci plus, scaled by
// parts.Oi, what parts.bsdf reflects toward the viewer of every light among
// lights that has a direction and of every draw.
gman::Shading litThroughBSDF(gman::BSDFShading const& parts, std::vector<GMANLight const*> const& lights,
                             std::vector<GMANLight> const& draws, gman::SurfacePoint const& point,
                             gman::Occluder const& shadowOccluder) {
  const auto view = parts.bsdf.toward(-point.I);
  auto direct = gman::kBlack;
  for (auto const* light : lights) {
    if (light->hasDirection()) {
      direct = direct + reflectedLight(view, *light, point, shadowOccluder);
    }
  }
  for (auto const& draw : draws) {
    direct = direct + reflectedLight(view, draw, point, shadowOccluder);
  }
  return {parts.Ci + parts.Oi * direct, parts.Oi};
}

} // namespace

std::vector<GMANLight> GMANAreaLightSample::draw(GMANPoint const& P, GMANRayPrimitive const& hitPrimitive) {
  auto const& emitters = lights.emitters;
  const auto emitterCount = static_cast<std::uint32_t>(emitters.size());
  const auto site = nextSite++;
  auto draws = std::vector<GMANLight>();
  for (auto e = std::uint32_t{0}; e < emitterCount; ++e) {
    if (emitters[e].shape == &hitPrimitive) {
      continue;
    }
    const auto dimension = site * emitterCount + e;
    for (auto i = std::uint32_t{0}; i < lights.drawsPerEmitter; ++i) {
      const auto uv = gman::sample2D(kAreaLightSeed, gridX, gridY, i, lights.drawsPerEmitter, dimension);
      const auto light = drawnLight(gman::sample(emitters[e], P, uv.u1, uv.u2), P, lights.drawsPerEmitter);
      if (light) {
        draws.push_back(*light);
      }
    }
  }
  return draws;
}

GMANColor GMANRayTracer::trace(GMANPoint const& P, GMANVector const& R, GMANVector const& Ng,
                               gman::Real surfaceMagnitude) const {
  if (depth >= kMaxTraceDepth) {
    // The cheapest possible bound: no ray cast, bvh untouched.
    return background;
  }

  const auto origin = gman::offsetOrigin(P, Ng, R, surfaceMagnitude);
  const auto ray = GMANRay(origin, R, RI_EPSILON, RI_INFINITY);
  auto hit = GMANHit();
  auto hitPrimitive = static_cast<GMANRayPrimitive const*>(nullptr);
  if (!bvh.nearestHit(ray, hit, hitPrimitive)) {
    return background;
  }

  const auto child = GMANRayTracer(bvh, occluder, cameraToWorld, background, depth + 1, indirectPass, areaSample);
  const auto composited = child.compositeLayers(ray, hit, *hitPrimitive);
  auto result = composited.colour;
  result = result + composited.transmission * background;
  return result;
}

gman::Shading GMANRayTracer::shadeLit(GMANRayPrimitive const& hitPrimitive, gman::SurfacePoint const& point,
                                      GMANColor const* indirect) const {
  auto const& appearance = hitPrimitive.getAppearance();
  auto draws = std::vector<GMANLight>();
  if (areaSample != nullptr) {
    draws = areaSample->draw(point.P, hitPrimitive);
  }
  const auto drawOccluder = AreaDrawOccluder(occluder, bvh, cameraToWorld, draws);
  const auto parts = gman::shadeWithBSDF(appearance, point, cameraToWorld, &occluder, this, indirect);
  if (parts) {
    return litThroughBSDF(*parts, appearance.lights, draws, point, drawOccluder);
  }
  if (draws.empty()) {
    return gman::shade(appearance, point, cameraToWorld, &occluder, this, indirect);
  }

  auto lit = appearance;
  for (auto const& draw : draws) {
    lit.lights.push_back(&draw);
  }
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
  auto shading = shadeLit(hitPrimitive, gman::hitSurfacePoint(ray, hit), indirect.ptr);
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
    const auto shading = shadeHit(*layerPrimitive, layerRay, layerHit);
    running = gman::composeBehind(running, shading.Ci, shading.Oi);
    if (gman::transmissionNegligible(running.transmission)) {
      break;
    }

    // Offset along Ng rather than the ray direction: offsetting along the
    // direction gives a perpendicular clearance of offset * |Ng . D|,
    // which vanishes at a grazing hit and lets a silhouette-grazing
    // surface composite itself repeatedly. The M of the hit primitive, not that
    // of the previous layer: each layer composited here can be a different
    // surface.
    const auto magnitude = layerHit.primitive->getMagnitude();
    const auto origin = gman::offsetOrigin(layerHit.point, layerHit.normal, layerRay.getDirection(), magnitude);
    layerRay = GMANRay(origin, layerRay.getDirection(), RI_EPSILON, RI_INFINITY);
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
                                       int sampleY, gman::IndirectPass const* indirectPass,
                                       GMANRayOccluder const& shadingOccluder, GMANAreaLightSample& areaSample) const {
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
  const auto tracer = GMANRayTracer(bvh, shadingOccluder, cameraToWorld, background, 0, indirectPass, &areaSample);

  const auto composited = tracer.compositeLayers(ray, hit.hit, *hit.primitive);
  auto accumulated = composited.colour;
  const auto coverage = gman::kWhite - composited.transmission;
  const auto alpha = GMANAlpha(coverage.getRed(), coverage.getGreen(), coverage.getBlue());
  accumulated = accumulated + composited.transmission * background;
  sampleBuffer->zTestAndSet(sampleX, sampleY, sampleDepth, accumulated, alpha);
}

void GMANRaytraceRenderer::shadeRow(GMANViewingSystem* viewingSys, GMANMatrix4 const& cameraToWorld,
                                    GMANColor const& background, GMANOptions::RasterInfo const& raster, int width,
                                    int xsamples, int ysamples, int py, gman::IndirectPass const* indirectPass,
                                    GMANRayOccluder const& shadingOccluder, GMANAreaLights const& areaLights) const {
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
        shadeSample(viewingSys, cameraToWorld, background, rasterX, rasterY, sampleX, sampleY, indirectPass,
                    shadingOccluder, areaSample);
      }
    }
  }
}

namespace {

// Loads the pass that options names and prepares it over world, or returns an
// empty pointer when no Option names one. The caller's BVH must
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

// The number of shadow rays per shading point for every light with extent:
// the draws on each area emitter and the rays to each dome light.
struct LightSamples {
  std::uint32_t area = kDefaultAreaLightSamples;
  std::uint32_t dome = gman::kDefaultDomeLightSamples;
};

// The first integer of named, when it holds one of at least 1.
std::optional<std::uint32_t> countOf(GMANOptions::NamedOptionValue const& named) {
  auto const* const integers = std::get_if<std::vector<int>>(&named);
  if (integers == nullptr || integers->empty() || integers->front() < 1) {
    return std::nullopt;
  }
  return static_cast<std::uint32_t>(integers->front());
}

// Logs one warning when options holds the unsupported option that the warning
// names, whatever its value. That option sets no count.
void warnOfUnsupportedOption(GMANOptions const& options) {
  if (options.getNamedOption("raytracer", "arealightsamples") == nullptr) {
    return;
  }
  warning("gmanraytracer: Option \"raytracer\" \"arealightsamples\" is no longer supported; use \"lightsamples\".");
}

// The area light and dome light counts for options. Option "raytracer" "integer
// lightsamples", at least 1, sets both. A value below 1, an empty array or
// another type logs one warning and sets both counts to their defaults.
LightSamples lightSamples(GMANOptions const& options) {
  auto samples = LightSamples();
  warnOfUnsupportedOption(options);
  auto const* const named = options.getNamedOption("raytracer", "lightsamples");
  if (named == nullptr) {
    return samples;
  }
  const auto count = countOf(*named);
  if (!count) {
    warning("gmanraytracer: Option \"raytracer\" \"lightsamples\" must be an integer of at least 1; using {} for area "
            "lights and {} for the dome.",
            kDefaultAreaLightSamples, gman::kDefaultDomeLightSamples);
    return samples;
  }
  samples.area = *count;
  samples.dome = *count;
  return samples;
}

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
  info("Rendering with gmanraytracer, {}", indirectPassLabel(options));

  // Rebuilt every call, discarding any tree a prior call built: simpler
  // than tracking whether a stale tree needs invalidating, and a render
  // pass over the whole frame already costs far more than one extra tree
  // build.
  bvh.build(world);

  // Gathered once per render() call from the same world bvh was built from,
  // so the emitters name primitives the tree holds.
  const auto samples = lightSamples(options);
  const auto areaLights = areaLightsOf(world, samples.area);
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
  // and clamps to [1,16]; GMANMax here is the floor that this renderer uses
  // for a default-constructed GMANOptions.
  auto const& ps = options.getPixelSamples();
  const auto xsamples = GMANMax(1, (int)GMANRound(ps.xsamples));
  const auto ysamples = GMANMax(1, (int)GMANRound(ps.ysamples));

  // Every sample starts at the frame's background colour and infinite
  // depth, so an uncovered sample resolves to background rather than to
  // indeterminate or black; frameBuffer is already erased to background
  // at construction. shadeSample composites the same colour under
  // whatever transmission remains after the layers of a sample.
  const auto background = frameBuffer->getPixel(0, 0);
  sampleBuffer = std::make_unique<GMANSampleBuffer>(width, height, xsamples, ysamples, background);

  auto const& cameraToWorld = options.getCameraToWorld();

  const auto shadingOccluder = GMANRayOccluder(bvh, cameraToWorld, samples.dome);
  rowWorker.assign(static_cast<std::size_t>(height), 0);

  auto const shadeRowAt = [&](int row, int worker) {
    rowWorker[static_cast<std::size_t>(row)] = worker;
    shadeRow(viewingSys, cameraToWorld, background, raster, width, xsamples, ysamples, row, indirectPass,
             shadingOccluder, areaLights);
  };
  if (gman::progressRequested(options)) {
    auto progress = gman::RowProgress("gmanraytracer", "rows", height);
    gman::parallelFor(height, shadeRowAt, requestedWorkers, std::ref(progress));
  } else {
    gman::parallelFor(height, shadeRowAt, requestedWorkers);
  }

  auto const& pf = options.getPixelFilter();
  sampleBuffer->resolve(frameBuffer, pf.filterfunc, pf.xwidth, pf.ywidth);
}

void GMANRaytraceRenderer::setWorkers(int workers) { requestedWorkers = workers; }

// return its primitive factory
GMANPrimitiveFactory* GMANRaytraceRenderer::getPrimitiveFactory(void) { return &primitiveFactory; }
