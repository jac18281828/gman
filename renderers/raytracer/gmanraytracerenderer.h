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

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "gman/export.h"
#include "gmanattributes.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmancomposite.h"
#include "gmanemitter.h"
#include "gmanframebuffer.h"
#include "gmanindirectpass.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanpoint.h"
#include "gmanprimitivefactory.h"
#include "gmanray.h"
#include "gmanraybvh.h"
#include "gmanrayoccluder.h"
#include "gmanrayprimitive.h"
#include "gmanrayprimitivefactory.h"
#include "gmanreal.h"
#include "gmanrenderer.h"
#include "gmansamplebuffer.h"
#include "gmansampling.h"
#include "gmanshading.h"
#include "gmantexturearea.h"
#include "gmantrace.h"
#include "gmanvector.h"
#include "gmanviewingsystem.h"
#include "gmanworld.h"
#include "ri.h"

namespace gman {

// The default of lightsamples for an area light: the draws on each at a shading point.
inline constexpr std::uint32_t kDefaultAreaLightSamples = 4;

// The default of gathersamples: the directions of each gather.
inline constexpr std::uint32_t kDefaultGatherSamples = 16;

// The default of cutoff: the share of a pixel below which, in every channel, a
// ray through glass or off a mirror is not traced.
inline constexpr Real kDefaultWeightCutoff = 0.005f;

// The counts per shading point that the options of the ray tracer set: area,
// the draws on each area emitter, and dome, the shadow rays to each dome light,
// both from Option "raytracer" "integer lightsamples", and gather, the
// directions of each gather, from Option "raytracer" "integer gathersamples".
struct LightSamples {
  std::uint32_t area = kDefaultAreaLightSamples;
  std::uint32_t dome = kDefaultDomeLightSamples;
  std::uint32_t gather = kDefaultGatherSamples;
};

// The counts of options. A lightsamples below 1, a gathersamples below 0, and
// for either an empty array or a type other than integer, logs one warning and
// keeps the default.
LightSamples lightSamples(GMANOptions const& options);

// Option "raytracer" "float cutoff" of options, the share of a pixel below which
// a ray through glass or off a mirror is not traced. It is above 0 and at most
// 1: another value, another type or an empty array logs one warning and gives
// the default.
Real weightCutoff(GMANOptions const& options);

// Whether some primitive of world passes light diffusely: the BSDF of its
// appearance, at one point and under a white Cs, has a tauD() that is not
// black. A shader whose diffuse transmission vanishes at that point is not
// found.
bool holdsDiffuseTransmitter(GMANWorld const& world, GMANMatrix4 const& cameraToWorld);

} // namespace gman

/*
 * The area emitters a render lights every shading point from, the draws on
 * each emitter at a point and what its gathers take. The draw count is Option
 * "raytracer" "integer lightsamples", with a default of 4. A value below 1 or
 * one that is not an integer logs one warning and sets the count to the
 * default. emitters holds area emitters only.
 */
struct GMANAreaLights {
  std::vector<gman::Emitter> emitters;
  std::uint32_t drawsPerEmitter = 0;
  // The directions of each gather; 0 turns the gather off.
  std::uint32_t gatherSamples = gman::kDefaultGatherSamples;
  // Whether a surface of the scene passes light diffusely, as
  // gman::holdsDiffuseTransmitter answers. Only then does a shadow walk that
  // ends black add to a gather, and does a hit under an indirect pass gather
  // every light.
  bool diffuseTransmitters = true;
};

/*
 * The draws of one camera sample on the area emitters of a render. Each
 * shading point the sample reaches, a composite layer or a hit that the
 * trace() of a shader shades, has drawsPerEmitter points on every emitter but
 * the one it lies on, drawn as one stratified pattern per shading point. A hit
 * whose BSDF holds only mirror and dielectric lobes takes its place in the
 * order of shading and draws none. The pattern is a pure function of the
 * absolute sample-grid coordinate of the camera sample, the emitter and the
 * place of the shading point in the order of the shading of that sample, so no
 * worker count or row order changes a draw. A shading point also has a
 * stratified pattern of drawsPerEmitter points, shared by the emitters, for the
 * directions drawn from its ggx and coat lobes. Those patterns come from a seed
 * of their own, and the patterns of the sample's gathers from a seed and a count
 * of their own, so neither moves a draw on an emitter. Only one thread works on
 * a sample.
 */
class GMANAreaLightSample {
public:
  GMANAreaLightSample(GMANAreaLights const& lights, int gridX, int gridY)
      : lights(lights), gridX(gridX), gridY(gridY) {}

  // The point lights of this sample's next shading point, at P on
  // hitPrimitive: one per draw on each emitter but hitPrimitive itself,
  // except a draw whose density is not positive and finite, whose radiance is
  // black or whose colour is not finite. A light is at the shadow target of
  // its draw, with colour the radiance of the emitter divided by pi, the
  // solid-angle density of the draw and the draw count, times the squared
  // distance from P. The inverse-square falloff of GMANLight::sample therefore
  // gives a shader's diffuse() the irradiance of the emitter over pi, and
  // gman::sample, which multiplies by pi, gives a BSDF the radiance of the draw
  // over its density and the draw count.
  std::vector<GMANLight> draw(GMANPoint const& P, GMANRayPrimitive const& hitPrimitive) {
    return draw(P, hitPrimitive, claimShadingPoint());
  }

  // The same lights for the shading point at place site.
  std::vector<GMANLight> draw(GMANPoint const& P, GMANRayPrimitive const& hitPrimitive, std::uint32_t site) const;

  // The place of this sample's next shading point in the order of shading.
  std::uint32_t claimShadingPoint() { return nextSite++; }

  // Draw index, below drawsPerEmitter(), on emitters()[emitter] at P for the
  // shading point at place site: one light of draw(), empty where the draw
  // gives none.
  std::optional<GMANLight> drawOn(GMANPoint const& P, std::uint32_t site, std::uint32_t emitter,
                                  std::uint32_t index) const;

  // The light of one draw on an emitter and the density of the draw per unit
  // solid angle at the receiving point.
  struct AreaDraw {
    GMANLight light;
    gman::Real pdf;
  };

  // The light of drawOn() with the density of its draw.
  std::optional<AreaDraw> areaDrawOn(GMANPoint const& P, std::uint32_t site, std::uint32_t emitter,
                                     std::uint32_t index) const;

  // Point index of the stratified pattern of drawsPerEmitter() points that the
  // shading point at place site draws directions from its ggx and coat lobes
  // with. index < drawsPerEmitter().
  gman::Sample2D glossPoint(std::uint32_t site, std::uint32_t index) const;

  std::uint32_t drawsPerEmitter() const { return lights.drawsPerEmitter; }

  // The first of the two dimensions of this sample's next gather: its
  // directions take that one and its draws on an area emitter the next.
  std::uint32_t claimGather() {
    const auto first = nextGatherDimension;
    nextGatherDimension += 2;
    return first;
  }

  std::uint32_t gatherSamples() const { return lights.gatherSamples; }

  bool holdsDiffuseTransmitters() const { return lights.diffuseTransmitters; }

  // Point index of the stratified pattern of gatherSamples() points at
  // dimension, one that claimGather() claimed. index < gatherSamples().
  gman::Sample2D gatherPoint(std::uint32_t dimension, std::uint32_t index) const;

  std::vector<gman::Emitter> const& emitters() const { return lights.emitters; }

private:
  GMANAreaLights const& lights;
  int gridX;
  int gridY;
  std::uint32_t nextSite = 0;
  std::uint32_t nextGatherDimension = 0;
};

/*
 * The gman::Tracer of the ray tracer. It casts R from P, offset off Ng by the
 * same self-shadow rule that compositeLayers and GMANRayOccluder::transmission
 * use. It composites the layers along the ray front to back, each shaded at
 * depth + 1, and returns that colour plus background through the transmission
 * left, the colour that a miss returns. A ray that crosses partly opaque
 * surfaces and leaves the scene therefore composites them over the same
 * background as a camera ray.
 *
 * A tracer holds the weight its hits have reached the camera ray with, and
 * trace() multiplies it by the weight of the call, channel by channel. The
 * hits of a composite layer also take the transmission left in front of the
 * layer, so that partly opaque layers do not each trace at full weight.
 * trace() returns background, without casting a ray or using bvh, when the
 * product is below the tracer's cutoff in every channel and when depth is past
 * kMaxTraceDepth. A tracer hands its cutoff to the tracers of the hits it
 * shades. At kMaxTraceDepth the ray goes straight on, unshaded and
 * unattenuated, through each surface whose BSDF has a shadowTransmittance that
 * is not black along it, and composites the first other surface. It returns
 * background when no other surface follows or after gman::kMaxCompositeLayers
 * such surfaces.
 *
 * A tracer at depth 0 given the width of a camera sample publishes at each hit
 * it shades what the sample covers there, over which a texture is read and the
 * width of which its shadow rays carry. A tracer at any other depth holds no
 * width, so a ray that trace() casts, and the shadow rays from its hits, read at
 * a point. So does what a gather reads, whatever the depth.
 *
 * A public, standalone class so a unit test can
 * build one directly, against a GMANRayBVH and GMANRayOccluder that the test
 * builds. Not GMAN_EXPORT: only tests of this plugin use it, and they compile
 * the sources of the plugin directly rather than linking the installed
 * library.
 *
 * A hit of a shader whose definesBSDF() is true takes every light that has a
 * direction through the shader's BSDF and everything else through computeCi
 * (gman::shadeWithBSDF). Any other hit shades whole through gman::shade, every
 * light in the illuminance loop of its shader. Bound to a GMANAreaLightSample,
 * it also lights every hit it shades from the area emitters of that sample:
 * each draw is one more point light among the lights of the hit, shadowed
 * through the area walk of the path tracer (gman::shadowWalk), and a hit on an
 * emitter adds the radiance of that emitter to the colour of the hit when the
 * hit faces the ray. A BSDF-lit hit whose lobes are all mirror or dielectric
 * reflects nothing of a draw, so none is made on it. Bound to none, it shades
 * through the lights of its hits alone.
 *
 * A BSDF-lit hit with a ggx or coat lobe, and an emitter it does not lie on,
 * also draws drawsPerEmitter directions from those lobes alone. Each direction
 * takes the radiance of every point that faces the hit along it, up to
 * gman::kMaxCompositeLayers points of each such emitter, through the shadow walk
 * of a draw on the emitter. gman::powerHeuristic weighs that direction density
 * against the density of the draws on the emitter, and both kinds of draw carry
 * their weight. Every other hit draws no such direction.
 *
 * Bound to an indirect pass, every hit hands its shader the pass's irradiance
 * on the side of the ray. A BSDF-lit hit also gains Oi times tauD() of its BSDF
 * times the pass's irradiance on the far side, irradiance(hit, -I).
 *
 * The shadow ray of a BSDF-lit hit toward a light with a direction passes each
 * blocker as the path tracer's does, by its straight-through transmittance
 * alone, and looks past an opaque blocker for a diffuse transmitter, a blocker
 * whose BSDF passes light diffusely. Bound to no indirect pass, a hit also
 * gathers each light: whole where its shadow ray crosses one, for an area
 * emitter the ray of any of its draws, and otherwise, in a scene that holds
 * one, by the share of its shadow rays that end black, for an area emitter
 * those of the draws that the hit reflects. The glow of an area emitter so
 * blends across the penumbra of an opaque blocker, while a light without a
 * shape, of one shadow ray, is gathered whole or not at all. For a gather the
 * BSDF of the hit, frozen toward the viewer, draws as many directions as the
 * sample's gatherSamples(). Each direction passes clear coverage and glass as
 * the shadow ray does, and adds what every diffuse transmitter along it passes
 * toward the hit of that light, when the light arrives on the far side of that
 * surface and, for a light without a shape, is among its lights. The gather
 * drops light through two opaque sheets in series. Where the receiver is lit,
 * the glow steps at the rim of a sheet's straight shadow, for an area emitter
 * where its draws first cross the sheet, and, for a light without a shape, at
 * the rim of an opaque blocker's shadow.
 *
 * Bound to an indirect pass, in a scene that holds a diffuse transmitter and
 * at a gatherSamples() above 0, a BSDF-lit hit whose lobes are not all mirror
 * or dielectric instead gathers once for every light together: each direction
 * adds what every diffuse transmitter along it passes of every light with a
 * direction among that surface's lights and of every area emitter. The glow so
 * gathered does not depend on the lights of the hit, its facing or its shadow
 * rays, and the pass reports the light that goes through further transmitters.
 *
 * Where gatherSamples() is 0 nothing is gathered: the shadow ray also passes a
 * diffuse transmitter's diffuse transmittance, straight on. A tracer bound to
 * no GMANAreaLightSample has no count and gathers nothing. A hit of a shader
 * without definesBSDF() takes a diffuse transmitter's light along the shadow
 * ray at any count, as does every dome light's ray.
 */
class GMANRayTracer : public gman::Tracer {
public:
  // The depth from which a ray goes straight on through glass instead of
  // bending and reflecting. A primary ray shades at depth 0, and each trace()
  // call that the shader of a hit makes recurses at depth + 1. Each level takes
  // stack, of which a macOS worker thread has 512 KB. Independent of
  // gman::kMaxCompositeLayers, which bounds the layers along one ray.
  static constexpr int kMaxTraceDepth = 32;

  GMANRayTracer(GMANRayBVH const& bvh, GMANRayOccluder const& occluder, GMANMatrix4 const& cameraToWorld,
                GMANColor const& background, int depth, gman::IndirectPass const* indirectPass = nullptr,
                GMANAreaLightSample* areaSample = nullptr, gman::Real cutoff = gman::kDefaultWeightCutoff,
                GMANColor const& weight = gman::kWhite, gman::SampleWidth const& sampleWidth = {})
      : bvh(bvh), occluder(occluder), cameraToWorld(cameraToWorld), background(background), depth(depth),
        indirectPass(indirectPass), areaSample(areaSample), cutoff(cutoff), pathWeight(weight),
        sampleWidth(depth == 0 ? sampleWidth : gman::SampleWidth{}) {}

  GMANColor trace(GMANPoint const& P, GMANVector const& R, GMANVector const& Ng, gman::Real surfaceMagnitude,
                  GMANColor const& weight) const override;

  // Shades hit, the nearest hit of ray on hitPrimitive, with this tracer as
  // the tracer for the trace() calls of the shader. Returns the Ci of the
  // hit, plus the radiance of the emitter where hitPrimitive is an area
  // emitter whose face is toward the origin of ray, with its Oi unchanged.
  gman::Shading shadeHit(GMANRayPrimitive const& hitPrimitive, GMANRay const& ray, GMANHit const& hit) const;

  // The front-to-back composite, the "over" of the RISpec, of the layers along
  // ray, whose nearest hit is hit on hitPrimitive: each layer adds its Ci
  // through the transmission left and reduces that transmission by its
  // opacity. The Ci of every shipped shader already carries its Os factor, so
  // no second Oi multiplies the running colour. Stops once the transmission is
  // negligible, so an opaque layer casts no further ray, or after
  // gman::kMaxCompositeLayers layers. Every layer shades through a tracer of
  // this depth, so a layer adds no depth, and of this weight times the
  // transmission left in front of it. The background is in neither result: the
  // caller adds it through the transmission left.
  gman::Composite compositeLayers(GMANRay const& ray, GMANHit const& hit, GMANRayPrimitive const& hitPrimitive) const;

private:
  // This tracer at atDepth, its hits reaching the camera ray with reached.
  GMANRayTracer derived(int atDepth, GMANColor const& reached) const {
    return GMANRayTracer(bvh, occluder, cameraToWorld, background, atDepth, indirectPass, areaSample, cutoff, reached,
                         sampleWidth);
  }

  // Moves ray, hit and primitive, the nearest hit of ray, on past each surface
  // whose BSDF passes light straight through along ray. False when no other
  // surface follows, or after gman::kMaxCompositeLayers such surfaces.
  bool passTransmitters(GMANRay& ray, GMANHit& hit, GMANRayPrimitive const*& primitive) const;

  gman::Shading shadeLit(GMANRayPrimitive const& hitPrimitive, GMANHit const& hit, gman::SurfacePoint const& point,
                         GMANColor const* indirect) const;

  // The hit of a shader that defines its BSDF: parts.Ci plus, scaled by
  // parts.Oi, what parts.bsdf reflects toward the viewer of every light of
  // hitPrimitive that has a direction and of every area draw of the shading
  // point at place site, together with what each gathered light adds and the
  // pass's light behind hit.
  gman::Shading litThroughBSDF(gman::BSDFShading const& parts, GMANRayPrimitive const& hitPrimitive, GMANHit const& hit,
                               gman::SurfacePoint const& point, std::uint32_t site) const;

  // What bsdf passes of the indirect pass's irradiance on the side of hit that
  // faces away from a ray along I: black with no pass and where tauD() is black.
  GMANColor lightBehind(gman::BSDF const& bsdf, GMANHit const& hit, GMANVector const& I) const;

  // direct plus what bsdf reflects toward the viewer of every area emitter but
  // hitPrimitive itself at point, of the shading point at place site: the draws
  // on each emitter, the directions drawn from the ggx and coat lobes of bsdf
  // and each emitter's share of its gather.
  GMANColor withAreaLights(GMANColor direct, gman::SurfacePoint const& point, gman::BSDF const& bsdf,
                           GMANRayPrimitive const& hitPrimitive, std::uint32_t site) const;

  // direct plus what view reflects of the light that the directions drawn from
  // gloss, the ggx and coat lobes of the hit, meet on the emitters but
  // hitPrimitive itself.
  GMANColor withGlossDraws(GMANColor direct, gman::BSDFView const& view, gman::BSDFView const& gloss,
                           gman::SurfacePoint const& point, GMANRayPrimitive const& hitPrimitive,
                           std::uint32_t site) const;

  // The radiance of emitter that reaches point along wi, a direction of density
  // pdf: summed over the points of emitter along wi that face point, at most
  // gman::kMaxCompositeLayers of them met, each through its shadow walk and
  // weighed by gman::powerHeuristic of pdf against the density of a draw on the
  // emitter. Black where the radiance of the emitter is not finite.
  GMANColor lightAlong(gman::SurfacePoint const& point, GMANVector const& wi, gman::Real pdf,
                       gman::Emitter const& emitter) const;

  // What the draws on one emitter give a hit: its direct light and the share of
  // the emitter's gather to add.
  struct EmitterDraws {
    GMANColor direct;
    gman::Real gatherShare;
  };

  // direct plus what view reflects of the draws on emitters()[emitter] at
  // point, of the shading point at place site. Where gloss holds the view of the
  // hit's ggx and coat lobes, gman::powerHeuristic weighs each draw against the
  // density of that view.
  EmitterDraws withDraws(GMANColor direct, gman::BSDFView const& view, std::optional<gman::BSDFView> const& gloss,
                         gman::SurfacePoint const& point, std::uint32_t site, std::uint32_t emitter) const;

  // The share of a light's gather to add, crossed true where a shadow ray of the
  // light crosses a diffuse transmitter and black of its cast shadow rays ending
  // black: 1 where crossed, else black over cast in a scene that holds a diffuse
  // transmitter, else 0. Always 0 with no GMANAreaLightSample, where
  // gatherOff() and where gathersEveryLight().
  gman::Real gatherShare(bool crossed, std::uint32_t black, std::uint32_t cast) const;

  // direct plus share of what gather() returns for light alone. A share of 0
  // casts no gather ray.
  GMANColor withGather(GMANColor const& direct, gman::Real share, gman::BSDFView const& view,
                       gman::SurfacePoint const& point, gman::Emitter const& light) const;

  // Whether a count of 0 turned the gather off.
  bool gatherOff() const { return areaSample != nullptr && areaSample->gatherSamples() == 0; }

  // Whether a hit gathers once for every light together rather than once per
  // light.
  bool gathersEveryLight() const {
    return indirectPass != nullptr && areaSample != nullptr && !gatherOff() && areaSample->holdsDiffuseTransmitters();
  }

  // The transmission mode of the shadow walks: straightThrough, and
  // straightAndDiffuse where gatherOff().
  gman::ShadowTransmissionMode walkMode() const;

  // What view reflects at point of the light that the diffuse transmitters
  // about point pass it from light, or from every light where light is null, a
  // mean over the directions view draws. Requires a GMANAreaLightSample whose
  // gatherSamples() is above 0.
  GMANColor gather(gman::BSDFView const& view, gman::SurfacePoint const& point, gman::Emitter const* light) const;

  // The radiance that the diffuse transmitters met from point along wi pass
  // toward point of light, or of every light where light is null, over the
  // density of each light's draws at them, which uv picks. Each passes through
  // the straight-through transmittance of the surfaces before it. The walk ends
  // at a miss, at a negligible transmittance or after gman::kMaxCompositeLayers
  // surfaces.
  GMANColor passedAlong(gman::SurfacePoint const& point, GMANVector const& wi, gman::Emitter const* light,
                        gman::Sample2D const& uv) const;

  // The radiance that the diffuse transmitter of coverage coverage at hit, the
  // nearest hit of ray on primitive, passes back along ray of light, over the
  // density of light's draw at it, which uv picks: black on light's own shape,
  // where light does not arrive on the far side of the surface and, for a
  // light without a shape, where it is not among the surface's lights.
  GMANColor passedThrough(GMANRay const& ray, GMANHit const& hit, GMANRayPrimitive const& primitive,
                          GMANColor const& coverage, gman::Emitter const& light, gman::Sample2D const& uv) const;

  // The sum of passedThrough() over every light with a direction among those of
  // primitive and over every area emitter.
  GMANColor passedFromEveryLight(GMANRay const& ray, GMANHit const& hit, GMANRayPrimitive const& primitive,
                                 GMANColor const& coverage, gman::Sample2D const& uv) const;

  // The shadow walk, in walkMode(), from point toward a light without a shape,
  // along arriving. pastOpaque is as in gman::shadowWalk.
  gman::ShadowWalkResult walkToLight(gman::SurfacePoint const& point, gman::EmitterSample const& arriving,
                                     bool pastOpaque) const;

  // The shadow walk, in walkMode(), from point along towardLight to target, a
  // point on an area emitter. pastOpaque is as in gman::shadowWalk.
  gman::ShadowWalkResult walkToArea(gman::SurfacePoint const& point, GMANVector const& towardLight,
                                    GMANPoint const& target, bool pastOpaque) const;

  std::optional<GMANColor> emitterRadiance(GMANRayPrimitive const& hitPrimitive, GMANRay const& ray,
                                           GMANHit const& hit) const;

  GMANRayBVH const& bvh;
  GMANRayOccluder const& occluder;
  GMANMatrix4 const& cameraToWorld;
  GMANColor background;
  int depth;

  // Null when the scene sets no indirect pass, in which case every hit this tracer
  // shades passes null indirect light to gman::shade. Carried into every
  // child GMANRayTracer trace() builds, so a reflected or refracted hit
  // gets indirect light too.
  gman::IndirectPass const* indirectPass;

  // The camera sample whose area emitters light this tracer's hits; null
  // means none do. Passed to every child GMANRayTracer that trace() builds,
  // so the draws of a reflected or refracted hit come from the same sample.
  // The tracer does not free it, and the caller keeps it alive.
  GMANAreaLightSample* areaSample;

  // A ray whose weight to the camera ray is below this in every channel is not
  // cast.
  gman::Real cutoff;

  // The weight this tracer's hits have reached the camera ray with.
  GMANColor pathWeight;

  // The width of a camera sample at a depth, 0 unless depth is 0.
  gman::SampleWidth sampleWidth{};
};

/*
 * RenderMan API GMANRaytraceRenderer
 *
 * A renderer implementing a ray tracing model.
 *
 */

class GMAN_PLUGIN_EXPORT GMANRaytraceRenderer : public GMANRenderer {
private:
  GMANRayPrimitiveFactory primitiveFactory;

  // Rebuilt from the world that render() borrows, at the top of every render()
  // call (see the comment of render()).
  GMANRayBVH bvh;

  // The depth getDepth returns for each pixel, depthWidth pixels to a row;
  // empty before the first frame.
  std::vector<gman::Real> depths;
  int depthWidth = 0;

  // The width of each camera sample, set by render() before its rows run and
  // read by all of them.
  gman::SampleWidth sampleWidth{};

  // The nearest ray-primitive hit and the ray primitive it lies on; both
  // null (hit.primitive null, primitive null) when nothing is hit. Carrying
  // the ray primitive here, rather than re-deriving it from hit.primitive
  // afterward, keeps the downcast to GMANRayPrimitive to the loop of
  // GMANRayBVH::build.
  struct RayHit {
    GMANHit hit;
    GMANRayPrimitive const* primitive = nullptr;
  };

  // The worker count that render() passes to gman::parallelFor; 0 selects the
  // hardware's concurrency. Set only through setWorkers.
  int requestedWorkers = 0;

  // The worker that rendered each pixel row of the last render(), one entry
  // per row. The body of each row writes the element of its row, so no two
  // workers touch the same one.
  std::vector<int> rowWorker;

  // Finds the ray primitive nearest ray's origin, through bvh. Uses only
  // state that no render() call changes after it builds bvh.
  RayHit nearestHit(GMANRay const& ray) const;

  // Traces, shades and stores one sample: the per-sample body of render().
  // background is the seed colour of the sample buffer (the corner pixel of
  // frameBuffer), the colour that remains after the transmission of every
  // layer composites over. indirectPass is null when the scene sets none.
  // shadingOccluder is the occluder every shadow ray of the sample goes
  // through. The sample writes only its slot of sampleBuffer, so rows shaded
  // on different workers have no state in common. areaSample holds the draws of
  // this sample on the area emitters of the render, which every shading point
  // the sample reaches draws from. cutoff is that of the sample's tracers.
  void shadeSample(GMANViewingSystem* viewingSys, GMANMatrix4 const& cameraToWorld, GMANColor const& background,
                   gman::Real rasterX, gman::Real rasterY, int sampleX, int sampleY, GMANSampleBuffer& sampleBuffer,
                   gman::IndirectPass const* indirectPass, GMANRayOccluder const& shadingOccluder,
                   GMANAreaLightSample& areaSample, gman::Real cutoff) const;

  // Shades every sample of pixel row py, in raster order, through
  // shadingOccluder: one gman::parallelFor body. Writes only the sample rows
  // of py. Each sample draws on areaLights, keyed by its absolute sample-grid
  // coordinate.
  void shadeRow(GMANViewingSystem* viewingSys, GMANMatrix4 const& cameraToWorld, GMANColor const& background,
                GMANOptions::RasterInfo const& raster, int width, int xsamples, int ysamples, int py,
                GMANSampleBuffer& sampleBuffer, gman::IndirectPass const* indirectPass,
                GMANRayOccluder const& shadingOccluder, GMANAreaLights const& areaLights, gman::Real cutoff) const;

public:
  GMANRaytraceRenderer(); // default constructor

  ~GMANRaytraceRenderer(); // default destructor

  // Not copyable: Windows emits the copy of an exported class into every file
  // that includes this header, and each would have to link the whole renderer.
  GMANRaytraceRenderer(GMANRaytraceRenderer const&) = delete;
  GMANRaytraceRenderer& operator=(GMANRaytraceRenderer const&) = delete;

  void illuminance(int /*i*/, GMANPoint const& /*p*/, GMANVector const& /*axis*/, gman::Real /*angle*/) {}
  void illuminate(int /*i*/, GMANPoint const& /*p*/, GMANVector const& /*axis*/, gman::Real /*angle*/) {}
  void solar(int /*i*/, GMANVector const& /*axis*/, gman::Real /*angle*/) {}

  /*
   * Apply a ray-tracing environment to the objects in world
   * to generate a frameBuffer output. Pixel rows render through
   * gman::parallelFor, every worker shading through one GMANRayOccluder;
   * every sample's value depends on the scene alone, so the image is
   * byte-identical at any worker count.
   *
   * An area light lights every shading point as point lights do: each emitter
   * that gman::emitters lists gets Option "raytracer" "integer lightsamples"
   * draws at a point (default 4), each a point light on the surface of the
   * emitter whose shadow passes glass and cut-outs as the shadow of the path
   * tracer does, and a ray that meets an emitter adds its radiance. A light
   * with a direction, a draw included, reaches a hit through the BSDF of a
   * shader whose definesBSDF() is true and through the illuminance loop of any
   * other shader. A BSDF-lit hit with a ggx or coat lobe draws as many
   * directions from those lobes, which gman::powerHeuristic weighs against the
   * points on the emitters, so that a narrow highlight under a wide emitter
   * stays smooth. A scene with no area emitter shades through its delta lights
   * alone. A warning about an emitter that gman::emitters skips as ineligible
   * or unsupported is logged once.
   *
   * A diffuse transmitter such as a translucent sheet lights a BSDF-lit hit
   * with its glow, gathered over the directions of the hit's BSDF, through any
   * clear coverage and glass before it. With no indirect pass, a light is
   * gathered where its shadow ray crosses the sheet or ends black, and an area
   * light none of whose rays crosses it adds its glow by the share of its rays
   * that end black. Under an indirect pass every BSDF-lit hit but a mirror or
   * glass gathers, for every light at once. Option "raytracer" "integer
   * gathersamples" sets the number of those directions, with a default of 16. At
   * 0 nothing is gathered and the shadow ray passes the sheet's light straight
   * on, as it does at any count for any other hit. A negative value or one that
   * is not an integer logs one warning and sets the default.
   *
   * Under an indirect pass such as radiosity, a BSDF-lit hit also shows the
   * pass's light that reaches its far side and passes diffusely through it.
   *
   * The lightsamples option also sets the number of shadow rays to each dome light at a
   * point, with a default of 16: a dome light is shaded through the
   * illuminance loop of its shader, and the direct light of the radiosity pass
   * uses the same count. A value below 1 or one that is not an integer
   * logs one warning and sets both counts to their defaults.
   *
   * Option "raytracer" "float cutoff" sets the smallest share of a pixel, in
   * every channel, for which a ray through glass or off a mirror is traced,
   * 0.005 by default. A value that is not above 0 and at most 1, or is not a
   * float, logs one warning and sets the default.
   */
  virtual void render(GMANWorld const& world, GMANFrameBuffer* frameBuffer, GMANViewingSystem* viewingSys,
                      const GMANOptions& options, const GMANAttributes& attributes);

  // The worker count that render() passes to gman::parallelFor; 0, the
  // default, selects the hardware's concurrency. Takes effect on the next
  // render(); the image is the same at any worker count.
  void setWorkers(int workers);

  // The worker that rendered each pixel row of the last render(), one entry
  // per row; empty before the first. For a test to check how rows spread over
  // workers.
  std::vector<int> const& rowWorkers() const { return rowWorker; }

  // Camera-space z of the nearest sample at (x, y), RI_INFINITY where none
  // hit, which is the uncovered value of the sample buffer. Unlike getDepth of
  // the z-buffer, this is not post-projection z.
  gman::Real getDepth(int x, int y) const {
    return depths.empty() ? RI_INFINITY : depths[static_cast<std::size_t>(y) * depthWidth + x];
  }

  // return its primitive factory
  virtual GMANPrimitiveFactory* getPrimitiveFactory(void);
};
