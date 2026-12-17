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

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "gman/export.h"
#include "gmancolor.h"
#include "gmancomposite.h"
#include "gmanemitter.h"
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
#include "gmanrenderer.h"
#include "gmansamplebuffer.h"
#include "gmanshading.h"
#include "gmantrace.h"
#include "gmanvector.h"
#include "gmanviewingsystem.h"
#include "gmanworld.h"
#include "ri.h"

namespace gman {
class IndirectPass;
} // namespace gman

/*
 * The area emitters a render lights every shading point from, and the draws
 * on each emitter at a point. The draw count is Option "raytracer" "integer
 * lightsamples", with a default of 4. A value below 1 or one that is not an
 * integer logs one warning and sets the count to the default. emitters holds
 * area emitters only.
 */
struct GMANAreaLights {
  std::vector<gman::Emitter> emitters;
  std::uint32_t drawsPerEmitter = 0;
};

/*
 * The draws of one camera sample on the area emitters of a render. Each
 * shading point the sample reaches, a composite layer or a hit that the
 * trace() of a shader shades, has drawsPerEmitter points on every emitter but
 * the one it lies on, drawn as one stratified pattern per shading point. The
 * pattern is a pure function of the absolute sample-grid coordinate of the
 * camera sample, the emitter and the place of the shading point in the order
 * of the shading of that sample, so no worker count or row order changes a
 * draw. Only one thread works on a sample.
 */
class GMANAreaLightSample {
public:
  GMANAreaLightSample(GMANAreaLights const& lights, RtInt gridX, RtInt gridY)
      : lights(lights), gridX(gridX), gridY(gridY) {}

  // The point lights of this sample's next shading point, at P on
  // hitPrimitive: one per draw on each emitter but hitPrimitive itself,
  // except a draw whose density is not positive and finite, whose radiance is
  // black or whose colour is not finite. A light is at the shadow target of
  // its draw, with colour the radiance of the emitter divided by pi, the
  // solid-angle density of the draw and the draw count, times the squared
  // distance from P, so the inverse-square falloff of GMANLight::sample gives
  // a shader's diffuse the irradiance of the emitter over pi.
  std::vector<GMANLight> draw(GMANPoint const& P, GMANRayPrimitive const& hitPrimitive);

  std::vector<gman::Emitter> const& emitters() const { return lights.emitters; }

private:
  GMANAreaLights const& lights;
  RtInt gridX;
  RtInt gridY;
  std::uint32_t nextSite = 0;
};

/*
 * The gman::Tracer of the ray tracer. It casts R from P, offset off Ng by the
 * same self-shadow rule that compositeLayers and GMANRayOccluder::transmission
 * use. It composites the layers along the ray front to back, each shaded at
 * depth + 1, and returns that colour plus background through the transmission
 * left, the colour that a miss returns. A ray that crosses partly opaque
 * surfaces and leaves the scene therefore composites them over the same
 * background as a camera ray. Returns background alone on a miss or once depth
 * reaches kMaxTraceDepth (gmanraytracerenderer.cpp), without casting a ray or
 * using bvh in that last case. A public, standalone class so a unit test can
 * build one directly, against a GMANRayBVH and GMANRayOccluder that the test
 * builds. Not GMAN_EXPORT: only tests of this plugin use it, and they compile
 * the sources of the plugin directly rather than linking the installed
 * library.
 *
 * Bound to a GMANAreaLightSample, it lights every hit it shades from the area
 * emitters of that sample through the shader of the hit: each draw is one more
 * point light in the illuminance loop of the shader, shadowed through the area
 * walk of the path tracer (gman::shadowWalk), and a hit on an emitter adds the
 * radiance of that emitter to the colour of the hit when the hit faces the
 * ray. Bound to none, it shades through the lights of its hits alone.
 */
class GMANRayTracer : public gman::Tracer {
public:
  GMANRayTracer(GMANRayBVH const& bvh, GMANRayOccluder const& occluder, GMANMatrix4 const& cameraToWorld,
                GMANColor const& background, int depth, gman::IndirectPass const* indirectPass = nullptr,
                gman::TextureCache* textureCache = nullptr, GMANAreaLightSample* areaSample = nullptr)
      : bvh(bvh), occluder(occluder), cameraToWorld(cameraToWorld), background(background), depth(depth),
        indirectPass(indirectPass), textureCache(textureCache), areaSample(areaSample) {}

  GMANColor trace(GMANPoint const& P, GMANVector const& R, GMANVector const& Ng,
                  RtFloat surfaceMagnitude) const override;

  // Shades hit, the nearest hit of ray on hitPrimitive, with this tracer as
  // the tracer for the trace() calls of the shader. Returns the Ci of the
  // shader, plus the radiance of the emitter where hitPrimitive is an area
  // emitter whose face is toward the origin of ray, with its Oi unchanged.
  gman::Shading shadeHit(GMANRayPrimitive const& hitPrimitive, GMANRay const& ray, GMANHit const& hit) const;

  // The front-to-back composite, the "over" of the RISpec, of the layers along
  // ray, whose nearest hit is hit on hitPrimitive: each layer adds its Ci
  // through the transmission left and reduces that transmission by its
  // opacity. The Ci of every shipped shader already carries its Os factor, so
  // no second Oi multiplies the running colour. Stops once the transmission is
  // negligible, so an opaque layer casts no further ray, or after
  // gman::kMaxCompositeLayers layers. Every layer shades through this tracer,
  // so a layer adds no depth. The background is in neither result: the caller
  // adds it through the transmission left.
  gman::Composite compositeLayers(GMANRay const& ray, GMANHit const& hit, GMANRayPrimitive const& hitPrimitive) const;

private:
  gman::Shading shadeLit(GMANRayPrimitive const& hitPrimitive, gman::SurfacePoint const& point,
                         GMANColor const* indirect) const;
  std::optional<GMANColor> emitterRadiance(GMANRayPrimitive const& hitPrimitive, GMANRay const& ray,
                                           GMANHit const& hit) const;

  GMANRayBVH const& bvh;
  GMANRayOccluder const& occluder;
  GMANMatrix4 const& cameraToWorld;
  GMANColor background;
  int depth;

  // Null when no Option named a pass, in which case every hit this tracer
  // shades passes null indirect light to gman::shade. Carried into every
  // child GMANRayTracer trace() builds, so a reflected or refracted hit
  // gets indirect light too.
  gman::IndirectPass const* indirectPass;

  // The cache through which a hit of this tracer samples textures; null means
  // the process cache of gman::textureCache(). Passed to every child
  // GMANRayTracer that trace() builds, so a reflected or refracted hit samples
  // through the cache of the tracer that cast it. The cache locks its table,
  // so tracers on several threads share it. The tracer does not free it, and
  // the caller keeps it alive.
  gman::TextureCache* textureCache;

  // The camera sample whose area emitters light this tracer's hits; null
  // means none do. Passed to every child GMANRayTracer that trace() builds,
  // so the draws of a reflected or refracted hit come from the same sample.
  // The tracer does not free it, and the caller keeps it alive.
  GMANAreaLightSample* areaSample;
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

  // The real per-sample visibility test and colour store; resolved into
  // frameBuffer at the end of render(). getDepth returns its resolved depth.
  std::unique_ptr<GMANSampleBuffer> sampleBuffer;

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
  RtInt requestedWorkers = 0;

  // The worker that rendered each pixel row of the last render(), one entry
  // per row. The body of each row writes the element of its row, so no two
  // workers touch the same one.
  std::vector<RtInt> rowWorker;

  // Finds the ray primitive nearest ray's origin, through bvh. Uses only
  // state that no render() call changes after it builds bvh.
  RayHit nearestHit(GMANRay const& ray) const;

  // Traces, shades and stores one sample: the per-sample body of render().
  // background is the seed colour of the sample buffer (the corner pixel of
  // frameBuffer), the colour that remains after the transmission of every
  // layer composites over. indirectPass is null when no Option names one.
  // textureCache is the cache that every worker shares and shadingOccluder the
  // occluder built on it, which every shadow ray of the sample goes through.
  // The sample writes only its slot of sampleBuffer, so rows shaded on
  // different workers have no state in common. areaSample holds the draws of
  // this sample on the area emitters of the render, which every shading point
  // the sample reaches draws from.
  void shadeSample(GMANViewingSystem* viewingSys, GMANMatrix4 const& cameraToWorld, GMANColor const& background,
                   RtFloat rasterX, RtFloat rasterY, int sampleX, int sampleY, gman::IndirectPass const* indirectPass,
                   GMANRayOccluder const& shadingOccluder, gman::TextureCache* textureCache,
                   GMANAreaLightSample& areaSample) const;

  // Shades every sample of pixel row py, in raster order, through
  // shadingOccluder and textureCache: one gman::parallelFor body. Writes only
  // the sample rows of py. Each sample draws on areaLights, keyed by its
  // absolute sample-grid coordinate.
  void shadeRow(GMANViewingSystem* viewingSys, GMANMatrix4 const& cameraToWorld, GMANColor const& background,
                GMANOptions::RasterInfo const& raster, int width, int xsamples, int ysamples, int py,
                gman::IndirectPass const* indirectPass, GMANRayOccluder const& shadingOccluder,
                gman::TextureCache* textureCache, GMANAreaLights const& areaLights) const;

public:
  GMANRaytraceRenderer(); // default constructor

  ~GMANRaytraceRenderer(); // default destructor

  RtVoid illuminance(RtInt /*i*/, GMANPoint const& /*p*/, GMANVector const& /*axis*/, RtFloat /*angle*/) {}
  RtVoid illuminate(RtInt /*i*/, GMANPoint const& /*p*/, GMANVector const& /*axis*/, RtFloat /*angle*/) {}
  RtVoid solar(RtInt /*i*/, GMANVector const& /*axis*/, RtFloat /*angle*/) {}

  /*
   * Apply a ray-tracing environment to the objects in world
   * to generate a frameBuffer output. Pixel rows render through
   * gman::parallelFor, sharing gman::textureCache() and one shading
   * GMANRayOccluder; every sample's
   * value depends on the scene alone, so the image is byte-identical at
   * any worker count.
   *
   * An area light lights every shading point through the illuminance loop of
   * its shader: each emitter that gman::emitters lists gets Option "raytracer"
   * "integer lightsamples" draws at a point (default 4), each a point light on
   * the surface of the emitter whose shadow passes glass and cut-outs as the
   * shadow of the path tracer does, and a ray that meets an emitter adds its
   * radiance. A scene with no area emitter shades through its delta lights
   * alone. A warning about an emitter that gman::emitters skips as ineligible
   * or unsupported is logged once.
   *
   * The same option sets the number of shadow rays to each dome light at a
   * point, with a default of 16: a dome light is shaded through the
   * illuminance loop of its shader too, and the direct light of the radiosity
   * pass uses the same count. A value below 1 or one that is not an integer
   * logs one warning and sets both counts to their defaults.
   */
  virtual void render(GMANWorld const& world, GMANFrameBuffer* frameBuffer, GMANViewingSystem* viewingSys,
                      const GMANOptions& options, const GMANAttributes& attributes);

  // The worker count that render() passes to gman::parallelFor; 0, the
  // default, selects the hardware's concurrency. Takes effect on the next
  // render(); the image is the same at any worker count.
  void setWorkers(RtInt workers);

  // The worker that rendered each pixel row of the last render(), one entry
  // per row; empty before the first. For a test to check how rows spread over
  // workers.
  std::vector<RtInt> const& rowWorkers() const { return rowWorker; }

  // Camera-space z of the nearest sample at (x, y), RI_INFINITY where none
  // hit, which is the uncovered value of the sample buffer. Unlike getDepth of
  // the z-buffer, this is not post-projection z.
  RtFloat getDepth(int x, int y) const { return sampleBuffer ? sampleBuffer->getResolvedDepth(x, y) : RI_INFINITY; }

  // return its primitive factory
  virtual GMANPrimitiveFactory* getPrimitiveFactory(void);
};
