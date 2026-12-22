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
#include <memory>
#include <vector>

#include "gman/export.h"
#include "gmanattributes.h"
#include "gmanframebuffer.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanpolygonmesh.h"
#include "gmanprimitive.h"
#include "gmanprimitivefactory.h"
#include "gmanrasterprimitivefactory.h"
#include "gmanreal.h"
#include "gmanrenderer.h"
#include "gmansamplebuffer.h"
#include "gmantransform.h"
#include "gmanvector.h"
#include "gmanviewingsystem.h"
#include "gmanworld.h"
#include "ri.h"

/*
 * RenderMan API GMANZBufferRenderer
 *
 * A ZBuffer renderer.
 *
 */

class GMAN_PLUGIN_EXPORT GMANZBufferRenderer : public GMANRenderer {
private:
  // private data
  std::vector<gman::Real> zbuffer; // the depth buffer.

  int width;  // display width, in pixels
  int height; // display height, in pixels

  // PixelSamples, and the sample-resolution grid they imply
  // (width*xsamples, height*ysamples) -- every face is rasterized at this
  // resolution; zbuffer/getDepth below stay at pixel resolution regardless.
  int xsamples;
  int ysamples;
  int sampleWidth;
  int sampleHeight;

  // Each sample's nearest opaque surface and the partly opaque surfaces in
  // front of it, composited and resolved into frameBuffer, and into zbuffer
  // below, at the end of render().
  std::unique_ptr<GMANSampleBuffer> sampleBuffer;

  // The frame buffer holds only the CropWindow rectangle, but
  // GMANViewingSystem::screenToRaster (built from the full, uncropped
  // Format) always returns a position in the *full* raster grid.
  // setUpPolygon subtracts these -- the crop rectangle's own origin, from
  // GMANOptions::RasterInfo -- to land in this buffer's local space; the scan
  // conversion that follows reads positions with that offset applied.
  int rasterOriginX;
  int rasterOriginY;

  // The full (uncropped) Format's resolution, for setUpPolygon's
  // numerical-stability margin -- that margin has to stay a
  // property of the frame's geometry, not of how large a CropWindow the
  // caller happened to ask for, or the same scene's near-singular
  // vertices pass in one crop and fail in another.
  int fullResX;
  int fullResY;

  // GMANObject, this primitive factory's own tessellated primitive, carries
  // no Appearance -- unlike a ray primitive, it has nowhere to hold one
  // past its own declaring RiXxxV call, where attr is always the current
  // GMANAttributes (gmanrendermanimpl.cpp's RiSphereV, RiDiskV and every
  // other geometry request all pass getAttributes()).
  // Counting a pending area light here, before tessellation discards it,
  // is this renderer's only chance to see one, so every geometry request
  // that can carry one is overridden; GMANRasterPrimitiveFactory's own
  // getRSBlobby/getRSPoints/getRSCurves/getRSSubdivisionMesh already
  // return an empty owner, rendering no geometry to count.
  class AreaLightCountingPrimitiveFactory : public GMANRasterPrimitiveFactory {
  public:
    gman::Owned<GMANPrimitive> getRSPolygonMesh(GMANPolygonMesh const& mesh, GMANOptions const& opt,
                                                GMANAttributes const& attr, GMANTransform const& t) override;
    gman::Owned<GMANPrimitive> getRSPatch(RtToken type, GMANParameterList pl, GMANOptions const& opt,
                                          GMANAttributes const& attr, GMANTransform const& t) override;
    gman::Owned<GMANPrimitive> getRSPatchMesh(RtToken type, int nu, RtToken uwrap, int nv, RtToken vwrap,
                                              GMANParameterList pl, GMANOptions const& opt, GMANAttributes const& attr,
                                              GMANTransform const& t) override;
    gman::Owned<GMANPrimitive> getRSNuPatch(int nu, int uorder, gman::Real uknot[], gman::Real umin, gman::Real umax,
                                            int nv, int vorder, gman::Real vknot[], gman::Real vmin, gman::Real vmax,
                                            GMANParameterList pl, GMANOptions const& opt, GMANAttributes const& attr,
                                            GMANTransform const& t) override;
    gman::Owned<GMANPrimitive> getRSSphere(gman::Real radius, gman::Real zmin, gman::Real zmax, gman::Real tmax,
                                           GMANParameterList pl, GMANOptions const& opt, GMANAttributes const& attr,
                                           GMANTransform const& t) override;
    gman::Owned<GMANPrimitive> getRSCone(gman::Real height, gman::Real radius, gman::Real tmax, GMANParameterList pl,
                                         GMANOptions const& opt, GMANAttributes const& attr,
                                         GMANTransform const& t) override;
    gman::Owned<GMANPrimitive> getRSCylinder(gman::Real radius, gman::Real zmin, gman::Real zmax, gman::Real tmax,
                                             GMANParameterList pl, GMANOptions const& opt, GMANAttributes const& attr,
                                             GMANTransform const& t) override;
    gman::Owned<GMANPrimitive> getRSHyperboloid(RtPoint point1, RtPoint point2, gman::Real tmax, GMANParameterList pl,
                                                GMANOptions const& opt, GMANAttributes const& attr,
                                                GMANTransform const& t) override;
    gman::Owned<GMANPrimitive> getRSParaboloid(gman::Real rmax, gman::Real zmin, gman::Real zmax, gman::Real tmax,
                                               GMANParameterList pl, GMANOptions const& opt, GMANAttributes const& attr,
                                               GMANTransform const& t) override;
    gman::Owned<GMANPrimitive> getRSDisk(gman::Real height, gman::Real radius, gman::Real tmax, GMANParameterList pl,
                                         GMANOptions const& opt, GMANAttributes const& attr,
                                         GMANTransform const& t) override;
    gman::Owned<GMANPrimitive> getRSTorus(gman::Real majrad, gman::Real minrad, gman::Real phimin, gman::Real phimax,
                                          gman::Real tmax, GMANParameterList pl, GMANOptions const& opt,
                                          GMANAttributes const& attr, GMANTransform const& t) override;

    std::size_t areaLightCount = 0;

  private:
    // Counts once when attr's own appearance carries a pending, illuminated
    // area light -- every override above calls this before tessellating.
    void countIfAreaLight(GMANAttributes const& attr);
  };

  AreaLightCountingPrimitiveFactory primitiveFactory;

  // private methods

  inline void setDepth(int x, int y, gman::Real f) { zbuffer[y * width + x] = f; }

  bool initZBuffer(void);

  void setZBuffer(int x, int y, gman::Real val);

  gman::Real getZBuffer(int x, int y) const;

public:
  GMANZBufferRenderer(int w, int h);

  GMANZBufferRenderer(); // default constructor

  ~GMANZBufferRenderer(); // default destructor

  void illuminance(int /*i*/, GMANPoint const& /*p*/, GMANVector const& /*axis*/, gman::Real /*angle*/) {}
  void illuminate(int /*i*/, GMANPoint const& /*p*/, GMANVector const& /*axis*/, gman::Real /*angle*/) {}
  void solar(int /*i*/, GMANVector const& /*axis*/, gman::Real /*angle*/) {}

  inline gman::Real getDepth(int x, int y) const { return zbuffer[y * width + x]; }

  /*
   * Apply a zbuffer environment to the objects in world
   * to generate a frameBuffer output.
   */
  virtual void render(GMANWorld const& world, GMANFrameBuffer* frameBuffer, GMANViewingSystem* viewingSys,
                      const GMANOptions& options, const GMANAttributes& attributes);

  void setHeight(int h) { height = h; };

  int getHeight(void) { return height; };

  void setWidth(int w) { width = w; };

  int getWidth(void) { return width; };

  // return its primitive factory
  virtual GMANPrimitiveFactory* getPrimitiveFactory(void);
};
