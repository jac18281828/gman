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

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "gman/export.h"
#include "gmanattributes.h"
#include "gmandenoise.h"
#include "gmanemitter.h"
#include "gmanframebuffer.h"
#include "gmanoptions.h"
#include "gmanpoint.h"
#include "gmanprimitivefactory.h"
#include "gmanraybvh.h"
#include "gmanrayprimitivefactory.h"
#include "gmanreal.h"
#include "gmanrenderer.h"
#include "gmanvector.h"
#include "gmanviewingsystem.h"
#include "gmanworld.h"
#include "ri.h"

/*
 * RenderMan API GMANPathtraceRenderer
 *
 * Unidirectional path tracing with next-event estimation over the point, spot,
 * distant, area and dome lights of the scene, through the shared gman::Emitter
 * interface.
 *
 * A path carries a throughput beta (initially white) and a radiance L
 * (initially black). At each hit on an eligible area-light primitive (one that
 * gman::emitters lists), the path first adds beta times the emitter radiance Le
 * times gman::emitterHitWeight, the weight of the hit under multiple importance
 * sampling. Nothing is added when the eligibility of the hit is suppressed (see
 * gman::EmitterHitEligibility in gmanpathtracerweights.h) or the surface faces
 * away from the ray. The path then either passes straight through (coverage)
 * or scatters. A scattering vertex evaluates next-event estimation against one
 * emitter, chosen with probability proportional to gman::lightChoiceWeight
 * (see gmanemitter.h). It then samples the BSDF of the surface
 * (gman::bsdf) for the next direction, with Russian roulette from the fourth
 * vertex on: a path survives with the probability of the largest channel of its
 * throughput times its eta scale, at most 1 up to the 64th vertex and at most
 * 0.99 beyond (gman::rouletteSurvival). After a non-delta draw, a straight walk
 * along that direction, through the surfaces that a shadow ray crosses, adds the
 * light of each area light and dome light beyond them, weighted against
 * next-event estimation. An escaped ray ends the path and adds beta times the
 * background. Once the path has scattered, an escaped ray also adds the dome
 * light term described below.
 *
 * Until a path scatters, a texture is read over what its sample covers of the
 * surface: the pixel's width over the square root of the paths that share the
 * pixel, PixelSamples times Option "pathtracer" "integer samples", times Option
 * "texture" "float width". A shadow ray from such a vertex carries that width,
 * narrowing toward the light. From the first scatter on, textures are read at a
 * point.
 *
 * The emitter set is gman::emitters(world), built once at the top of render().
 * An ambientlight is not an emitter. A surface receives direct light only from
 * the emitters that its light list includes, as in the ray tracer. RiIlluminate
 * and the scope of a LightSource declared inside an attribute block therefore
 * determine which point, spot, distant and dome lights are candidates for
 * next-event estimation at each vertex. An area light illuminates every
 * surface, as in the ray tracer. The light reflected from another surface is
 * the radiance of that surface: a light that the list of a surface excludes
 * still reaches it by the bounce off a surface that the light illuminates.
 *
 * A non-finite path, with a NaN or infinite channel anywhere in its throughput,
 * radiance or coverage estimate, is dropped. It contributes zero to the sums of
 * the slot and is counted rather than filtered.
 *
 * render() runs its rows through gman::parallelFor. A row is a unit of work. It
 * uses the BVH, the emitter set, the viewing system, the options and the
 * background as const. It writes only its slots of the sample buffer and its
 * dropped-path count.
 * Every random draw is a pure function of its slot, so the image, its alpha,
 * its depth and droppedPathCount() are the same at every worker count.
 *
 * A dome light (LightSource "domelight") is a uniform radiance L over the
 * sphere at infinity. Under an open dome light, the radiance is rho * L from a
 * Lambert surface of reflectance rho and Kr * Cs * L from a mirror. Inside a
 * closed shell it is 0.
 *
 * At each vertex, next-event estimation chooses one emitter from those that the
 * light list of the vertex includes. A vertex whose light list includes the
 * dome light has the dome light among the candidates. The weight of the dome
 * light in the choice is gman::lightChoiceWeight (see gmanemitter.h). When the
 * dome light is chosen, the direction is drawn uniformly over the sphere. The
 * contribution is weighted by the power heuristic against the density of the
 * BSDF.
 *
 * A path that escapes straight after a non-delta bounce adds the dome light
 * term with the complementary weight. The two weights sum to 1, so the
 * contribution of the dome light enters the estimate once. Through glass, the
 * straight walk of the bounce adds the dome light in place of the path. After a
 * delta chain (a mirror or glass reflecting the dome light), the escape adds
 * the dome light with weight 1 where the light list of the last delta vertex
 * includes it.
 *
 * The dome light term is 0 where the light list of the last scattering vertex
 * excludes the dome light. It is also 0 after one or more delta transmissions
 * that come immediately after a non-delta bounce, because the shadow ray and
 * the straight walk of that bounce include the contribution of the dome light
 * through the transmitting surfaces. A camera ray that escapes before its path
 * scatters returns the background with coverage 1 - beta, so Option
 * "background" sets the backdrop. The escape term uses no random number.
 *
 * Option "pathtracer" "integer samples" is the pattern size of each slot and
 * its maximum path count. With PixelVariance 0 every slot traces that many
 * paths. With a positive PixelVariance a slot is sampled in two stages. A pilot
 * of m paths estimates the largest per-channel variance of the radiance and the
 * coverage. That variance sizes a fresh batch of n paths, with n from m to the
 * maximum less m, whose standard error is strictly below PixelVariance per
 * channel and in absolute value. The fresh batch is the whole estimate of the
 * slot, and the pilot contributes nothing to its colour, alpha or depth. The
 * estimate is unbiased because n is fixed before the fresh paths are drawn.
 * m is Option "pathtracer" "integer minsamples" when that is an integer of at
 * least 2, otherwise the smallest integer whose square reaches the maximum, but
 * not below 2. The samples option bounds the paths of a slot, the pilot
 * included. The pilot is skipped when 2m reaches that bound, and the slot then
 * traces what a PixelVariance of 0 traces. The image and the path count of each
 * slot are the same at every worker count.
 *
 * An ambientlight renders as the RenderMan ambient term, as in the ray tracer.
 * The term is the Ka * ambient() of the shader, lit only by the ambient lights
 * in the light list of the hit primitive. The eye chain of a path is its camera
 * ray's straight run together with every straight run reached from it by delta
 * scattering alone (a mirror or glass reflection or refraction). It ends at the
 * first non-delta bounce of the path.
 *
 * On the eye chain, the path adds the ambient composite of each straight run
 * once, however the coverage draw falls. The composite is the one that
 * GMANRayTracer computes: the Os-premultiplied ambient Ci of each layer along
 * the run, weighted by the transmission of the layers in front of it. The path
 * adds it times beta and the dielectric etaScale entering the run.
 *
 * The ambient Ci of a layer is gman::shade on a copy of its Appearance that
 * holds only its ambient lights, less gman::shade on a copy that holds none. A
 * term that the shader adds beside the ambient lights, such as the environment
 * term of shinymetal, therefore cancels. A layer with no ambient light or no
 * shader adds no ambient term, and a mirror adds none. The term uses no random
 * number, so a scene with an ambientlight and one without trace the same
 * paths. It illuminates no surface that a bounce reaches: there is no ambient
 * after a non-delta bounce, in next-event estimation or as an emitter. A run
 * behind a partly opaque layer, through glass, past the trace depth of the ray
 * tracer or weighted by Russian roulette is right on average rather than per
 * path. Option "pathtracer" "string ambient" is removed. One warning that names
 * the option is logged when a scene sets it, and the scene renders as if the
 * option were absent.
 *
 * Option "pathtracer" "string denoise" ["atrous"] filters the resolved image
 * through gman::atrousDenoise, the edge-avoiding a-trous wavelet filter. The
 * filter is the last step of the frame, before exposure, the imager and
 * quantization. It is off by default. With an absent value or "none", no guide
 * is computed and the image equals an unfiltered render. Any other value is
 * reported in one warning, and the render proceeds without the filter. The
 * first hit of every camera ray supplies two guides: its albedo (from
 * gman::albedo) and its normal (in camera space, facing the camera). Both
 * guides resolve through the pixel filter beside the colour, and so does the
 * coverage, the fraction of the camera rays that hit a surface. A dropped path
 * counts as no hit. The paths of a pilot add nothing to a guide or to the
 * coverage. The filter averages the rays that hit: it filters each covered
 * pixel's surface colour under its surface guides and lays the result over the
 * background by the coverage, so a silhouette keeps its colour and a pixel of
 * coverage 0 is unchanged.
 *
 * Option "pathtracer" "integer denoiseiterations" is the level count, 5 by
 * default and at least 1. "float denoisecolor", "float denoisenormal" and
 * "float denoisealbedo" are the sigmas of the three weights, each finite and
 * positive. The defaults are 0.5 for the normal, 0.2 for the albedo and, for
 * the colour, the lower median of the positive norms of the surface colour
 * over the covered pixels. An invalid value is reported in one warning, and
 * the default applies. The parameters used by the filter, the colour sigma
 * included, appear in one verbose line. Alpha and depth are unchanged from the
 * sampling stage.
 *
 * A plastic, paintedplastic or translucent surface scatters through a coat
 * (gman::BSDFBuilder::addCoat): a GGX reflection weighted by the dielectric
 * Fresnel reflectance F of the surface's "float eta" at the half vector. The
 * coat scales the lobes beneath it by 1 - tint * F, with F at the view angle. At
 * eta 1.5, F is 0.04 facing the viewer and 1 at grazing incidence. Option
 * "pathtracer" "integer fresnel" is removed. One warning that names the option is
 * logged when a scene sets it, and the scene renders as if the option were
 * absent.
 */
class GMAN_PLUGIN_EXPORT GMANPathtraceRenderer : public GMANRenderer {
private:
  GMANRayPrimitiveFactory primitiveFactory;

  // Rebuilt from the world that render() borrows, at the top of every render()
  // call, as the bvh of GMANRaytraceRenderer is.
  GMANRayBVH bvh;

  // The depth getDepth returns for each pixel, depthWidth pixels to a row;
  // empty before the first frame.
  std::vector<gman::Real> depths;
  int depthWidth = 0;

  // The emitters of the scene, gman::emitters(world): every delta light, dome
  // light and eligible area light. They are built once at the top of
  // render(). A vertex chooses among the emitters that the light list of its hit
  // primitive includes, and every vertex includes the area lights.
  std::vector<gman::Emitter> emitters;

  // The last render() call's count of paths dropped for a non-finite
  // channel.
  std::size_t droppedPaths = 0;

  // When true, next-event estimation and an emitter hit are weighted by the
  // power heuristic where both can reach the same area light. False is
  // light-only sampling: next-event estimation alone at weight 1. Not a RIB
  // option: a switch for correctness and variance proofs, set only through
  // setMultipleImportanceSampling.
  bool multipleImportanceSamplingEnabled = true;

  // The worker count that render() passes to gman::parallelFor; 0 selects the
  // hardware's concurrency. Not a RIB option or an environment variable: a
  // switch for determinism proofs, set only through setWorkers.
  int requestedWorkers = 0;

  // The worker that rendered each row of the last render() call, indexed
  // by row. render() sizes it to the frame's height before its rows run
  // and each row writes only its element, so no two threads write one
  // location.
  std::vector<int> rowWorker;

  // The paths each slot traced in the last render() call, indexed by
  // sampleY * (width * xsamples) + sampleX. render() sizes it before its
  // rows run and each row writes only its slots.
  std::vector<std::uint32_t> slotPaths;

  // The last render() call's resolved colour, albedo, normal and coverage and
  // the background, when it ran the denoise stage; empty otherwise.
  gman::GuidedImage guided;

  // Filters guided.color through gman::atrousDenoise, writes the result into
  // the pixels of frameBuffer with its alpha unchanged and logs the parameters
  // used.
  void denoiseFrame(GMANFrameBuffer* frameBuffer, gman::AtrousParameters const& parameters);

public:
  GMANPathtraceRenderer(); // default constructor

  ~GMANPathtraceRenderer(); // default destructor

  // Not copyable: Windows emits the copy of an exported class into every file
  // that includes this header, and each would have to link the whole renderer.
  GMANPathtraceRenderer(GMANPathtraceRenderer const&) = delete;
  GMANPathtraceRenderer& operator=(GMANPathtraceRenderer const&) = delete;

  void illuminance(int /*i*/, GMANPoint const& /*p*/, GMANVector const& /*axis*/, gman::Real /*angle*/) {}
  void illuminate(int /*i*/, GMANPoint const& /*p*/, GMANVector const& /*axis*/, gman::Real /*angle*/) {}
  void solar(int /*i*/, GMANVector const& /*axis*/, gman::Real /*angle*/) {}

  virtual void render(GMANWorld const& world, GMANFrameBuffer* frameBuffer, GMANViewingSystem* viewingSys,
                      GMANOptions const& options, GMANAttributes const& attributes);

  // Camera-space z of the nearest sample at (x, y), RI_INFINITY where no
  // path's camera ray ever hit anything.
  gman::Real getDepth(int x, int y) const {
    return depths.empty() ? RI_INFINITY : depths[static_cast<std::size_t>(y) * depthWidth + x];
  }

  // The last render() call's count of dropped paths, as getDepth reports
  // its resolved depth.
  std::size_t droppedPathCount() const { return droppedPaths; }

  // Exported with GMANPathtraceRenderer itself, in every build: a
  // correctness/variance switch, for a test that constructs this renderer
  // by hand; RIB cannot set it. This header is not installed, so no
  // out-of-tree consumer reaches it regardless.
  void setMultipleImportanceSampling(bool enabled);

  // Exported with GMANPathtraceRenderer itself, in every build: the worker
  // count for the next render() call, 0 for the hardware's concurrency. For
  // a test that constructs this renderer by hand; RIB cannot set it. This
  // header is not installed, so no out-of-tree consumer reaches it
  // regardless.
  void setWorkers(int workers);

  // The last render() call's worker for each row, one entry per row of the
  // frame; every entry is 0 when one worker ran them all. Exported as
  // setWorkers is, and for the same tests.
  std::vector<int> const& rowWorkers() const { return rowWorker; }

  // The last render() call's path count for each slot of the sample grid,
  // indexed by sampleY * (width * xsamples) + sampleX, the coordinates a
  // slot is stored under. A count includes the slot's pilot. Exported as
  // setWorkers is, and for the same tests.
  std::vector<std::uint32_t> const& slotPathCounts() const { return slotPaths; }

  // The last render() call's resolved colour, as it stood before the filter,
  // with the albedo and normal guides, the coverage and the background beside
  // it; empty after a render that ran no denoise stage. Exported as setWorkers
  // is, and for the same tests.
  gman::GuidedImage const& guidedImage() const { return guided; }

  virtual GMANPrimitiveFactory* getPrimitiveFactory(void);
};
