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
#include <iterator>
#include <memory>
#include <optional>

#include "gmanarealightwarning.h"
#include "gmanattributes.h"
#include "gmancolor.h"
#include "gmancomposite.h"
#include "gmanface.h"
#include "gmanframebuffer.h"
#include "gmanlog.h"
#include "gmanmath.h"
#include "gmanobject.h"
#include "gmanoptions.h"
#include "gmanoutputpolygon.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanprimitive.h"
#include "gmanprimitivefactory.h"
#include "gmanrasterprimitivefactory.h"
#include "gmanrenderer.h"
#include "gmanrenderprogress.h"
#include "gmanshading.h"
#include "gmantransform.h"
#include "gmantypes.h"
#include "gmanworld.h"
#include "gmanzbufferrenderer.h"
#include "ri.h"

// A pending area light is tagged only when RiIlluminate leaves it on
// (gman::appearanceOf's own rule); attr is always the current GMANAttributes
// (gmanrendermanimpl.cpp's RiSphereV, RiDiskV and every other geometry
// request all pass getAttributes()).
void GMANZBufferRenderer::AreaLightCountingPrimitiveFactory::countIfAreaLight(GMANAttributes const& attr) {
  if (gman::appearanceOf(attr).areaLight != nullptr) {
    ++areaLightCount;
  }
}

gman::Owned<GMANPrimitive> GMANZBufferRenderer::AreaLightCountingPrimitiveFactory::getRSPolygonMesh(
    GMANPolygonMesh const& mesh, GMANOptions const& opt, GMANAttributes const& attr, GMANTransform const& t) {
  countIfAreaLight(attr);
  return GMANRasterPrimitiveFactory::getRSPolygonMesh(mesh, opt, attr, t);
}

gman::Owned<GMANPrimitive> GMANZBufferRenderer::AreaLightCountingPrimitiveFactory::getRSPatch(
    RtToken type, GMANParameterList pl, GMANOptions const& opt, GMANAttributes const& attr, GMANTransform const& t) {
  countIfAreaLight(attr);
  return GMANRasterPrimitiveFactory::getRSPatch(type, pl, opt, attr, t);
}

gman::Owned<GMANPrimitive> GMANZBufferRenderer::AreaLightCountingPrimitiveFactory::getRSPatchMesh(
    RtToken type, RtInt nu, RtToken uwrap, RtInt nv, RtToken vwrap, GMANParameterList pl, GMANOptions const& opt,
    GMANAttributes const& attr, GMANTransform const& t) {
  countIfAreaLight(attr);
  return GMANRasterPrimitiveFactory::getRSPatchMesh(type, nu, uwrap, nv, vwrap, pl, opt, attr, t);
}

gman::Owned<GMANPrimitive> GMANZBufferRenderer::AreaLightCountingPrimitiveFactory::getRSNuPatch(
    RtInt nu, RtInt uorder, RtFloat uknot[], RtFloat umin, RtFloat umax, RtInt nv, RtInt vorder, RtFloat vknot[],
    RtFloat vmin, RtFloat vmax, GMANParameterList pl, GMANOptions const& opt, GMANAttributes const& attr,
    GMANTransform const& t) {
  countIfAreaLight(attr);
  return GMANRasterPrimitiveFactory::getRSNuPatch(nu, uorder, uknot, umin, umax, nv, vorder, vknot, vmin, vmax, pl, opt,
                                                  attr, t);
}

gman::Owned<GMANPrimitive> GMANZBufferRenderer::AreaLightCountingPrimitiveFactory::getRSSphere(
    RtFloat radius, RtFloat zmin, RtFloat zmax, RtFloat tmax, GMANParameterList pl, GMANOptions const& opt,
    GMANAttributes const& attr, GMANTransform const& t) {
  countIfAreaLight(attr);
  return GMANRasterPrimitiveFactory::getRSSphere(radius, zmin, zmax, tmax, pl, opt, attr, t);
}

gman::Owned<GMANPrimitive>
GMANZBufferRenderer::AreaLightCountingPrimitiveFactory::getRSCone(RtFloat height, RtFloat radius, RtFloat tmax,
                                                                  GMANParameterList pl, GMANOptions const& opt,
                                                                  GMANAttributes const& attr, GMANTransform const& t) {
  countIfAreaLight(attr);
  return GMANRasterPrimitiveFactory::getRSCone(height, radius, tmax, pl, opt, attr, t);
}

gman::Owned<GMANPrimitive> GMANZBufferRenderer::AreaLightCountingPrimitiveFactory::getRSCylinder(
    RtFloat radius, RtFloat zmin, RtFloat zmax, RtFloat tmax, GMANParameterList pl, GMANOptions const& opt,
    GMANAttributes const& attr, GMANTransform const& t) {
  countIfAreaLight(attr);
  return GMANRasterPrimitiveFactory::getRSCylinder(radius, zmin, zmax, tmax, pl, opt, attr, t);
}

gman::Owned<GMANPrimitive> GMANZBufferRenderer::AreaLightCountingPrimitiveFactory::getRSHyperboloid(
    RtPoint point1, RtPoint point2, RtFloat tmax, GMANParameterList pl, GMANOptions const& opt,
    GMANAttributes const& attr, GMANTransform const& t) {
  countIfAreaLight(attr);
  return GMANRasterPrimitiveFactory::getRSHyperboloid(point1, point2, tmax, pl, opt, attr, t);
}

gman::Owned<GMANPrimitive> GMANZBufferRenderer::AreaLightCountingPrimitiveFactory::getRSParaboloid(
    RtFloat rmax, RtFloat zmin, RtFloat zmax, RtFloat tmax, GMANParameterList pl, GMANOptions const& opt,
    GMANAttributes const& attr, GMANTransform const& t) {
  countIfAreaLight(attr);
  return GMANRasterPrimitiveFactory::getRSParaboloid(rmax, zmin, zmax, tmax, pl, opt, attr, t);
}

gman::Owned<GMANPrimitive>
GMANZBufferRenderer::AreaLightCountingPrimitiveFactory::getRSDisk(RtFloat height, RtFloat radius, RtFloat tmax,
                                                                  GMANParameterList pl, GMANOptions const& opt,
                                                                  GMANAttributes const& attr, GMANTransform const& t) {
  countIfAreaLight(attr);
  return GMANRasterPrimitiveFactory::getRSDisk(height, radius, tmax, pl, opt, attr, t);
}

gman::Owned<GMANPrimitive> GMANZBufferRenderer::AreaLightCountingPrimitiveFactory::getRSTorus(
    RtFloat majrad, RtFloat minrad, RtFloat phimin, RtFloat phimax, RtFloat tmax, GMANParameterList pl,
    GMANOptions const& opt, GMANAttributes const& attr, GMANTransform const& t) {
  countIfAreaLight(attr);
  return GMANRasterPrimitiveFactory::getRSTorus(majrad, minrad, phimin, phimax, tmax, pl, opt, attr, t);
}

/*
 * RenderMan API GMANZBufferRenderer
 *
 */

// default constructor
GMANZBufferRenderer::GMANZBufferRenderer(int w, int h)
    : GMANRenderer(), width(w), height(h), xsamples(1), ysamples(1), sampleWidth(w), sampleHeight(h), rasterOriginX(0),
      rasterOriginY(0), fullResX(w), fullResY(h) {
  viewingSys = NULL;
};
GMANZBufferRenderer::GMANZBufferRenderer()
    : GMANRenderer(), width(0), height(0), xsamples(1), ysamples(1), sampleWidth(0), sampleHeight(0), rasterOriginX(0),
      rasterOriginY(0), fullResX(0), fullResY(0) {
  viewingSys = NULL;
};

// default destructor
GMANZBufferRenderer::~GMANZBufferRenderer() = default;

/*
 * Initialize the Z-buffer.
 */
bool GMANZBufferRenderer::initZBuffer(void) {

  if ((width > 0) && (height > 0)) {
    zbuffer.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), RI_INFINITY);

    // Sized to sampleHeight, not height: scanEdges/drawEdgeList walk the
    // sample grid, not the pixel grid, while zbuffer above stays at
    // pixel resolution.
    // Value-initialized: buildEdgeList sets nisect over [ymin,ymax] and
    // drawEdgeList reads no further, but zeroing here makes an
    // indeterminate EdgeInfo unreachable by construction rather than by
    // that argument holding.
    edge_list.assign(static_cast<std::size_t>(sampleHeight), EdgeInfo());

    return true;
  }
  return false;
}

// render each clipped output polygon
void GMANZBufferRenderer::render(GMANOutputPolygon& out) {

  if (!getVertexInfo(out)) {
    return;
  }
  scanEdges();
  drawEdgeList();
};

// Get vertex info
bool GMANZBufferRenderer::getVertexInfo(GMANOutputPolygon& out) {

  VertexInfo* vert;
  auto posn = GMANPoint();

  // y axis, in samples
  ymax = 0;
  ymin = sampleHeight - 1;

  num_vert = out.getNumVert();
  if (num_vert > kMaxClippedVerts) {
    warning("Clipped polygon has {} vertices, more than the {} this "
            "renderer expects from a quad; dropping the rest.",
            num_vert, kMaxClippedVerts);
    num_vert = kMaxClippedVerts;
  }

  // A raster coordinate this far outside the frame can only come from a
  // near-zero (but not clipped) w: the near plane defaults to RI_EPSILON,
  // so "in front of the camera" and "safely away from a divide blowup"
  // are not the same test, and a face straddling the near plane can put
  // an intersection vertex arbitrarily close to it. A legitimately
  // partially-offscreen polygon can land just outside the frame; one
  // this far outside cannot, so this margin discards the numerically
  // unstable case without clipping ordinary geometry short.
  //
  // Both terms here are sized from the full (uncropped) Format, not the
  // local width/height: this is purely a numerical-sanity test, run
  // before the crop origin is even subtracted below, so it accepts or
  // rejects the same near-singular vertex identically no matter how
  // tight a crop the caller asked for. Windowing to the crop rectangle
  // itself is a separate concern, already handled per pixel further down
  // (scanEdges/drawEdgeList's own x/y bounds checks) once the position
  // below has been translated into this buffer's local grid.
  const auto rasterMargin = static_cast<RtFloat>(fullResX > fullResY ? fullResX : fullResY);

  for (auto i = 0; i < num_vert; i++) {

    vert = &(v_info[i]); // get vertex info element

    // Vertex position, already projected and perspective-divided by the
    // polygon clipper (GMANPolygonClipper::clip): NDC x,y in the screen
    // window's coordinate space, z ready for a linear depth test.
    posn = out.getVertexPosn(i);

    auto x = posn.getX();
    auto y = posn.getY();
    viewingSys->screenToRaster(x, y);
    if (!std::isfinite(x) || !std::isfinite(y) || x < -rasterMargin || x > fullResX + rasterMargin ||
        y < -rasterMargin || y > fullResY + rasterMargin) {
      return false;
    }
    // Shift from the full Format's raster grid into this (possibly
    // cropped) buffer's local grid now that the sanity check above has
    // run on the untranslated, full-frame position, then scale pixel
    // space up to sample space -- every downstream user of vert->screen/
    // posn rasterizes at sample resolution.
    x -= rasterOriginX;
    y -= rasterOriginY;
    x *= xsamples;
    y *= ysamples;
    vert->posn = GMANPoint(x, y, posn.getZ());

    // convert to screen coordinates
    vert->screen.x = (int)vert->posn.getX();
    vert->screen.y = (int)vert->posn.getY();

    // update y axis limits for polygon -- clamped to the sample grid, so
    // scanEdges' edge_list[] walk (sized to `sampleHeight`) stays inside
    // the array even if a vertex landed just inside the margin above but
    // still outside the visible frame.
    if (vert->screen.y < ymin)
      ymin = vert->screen.y;

    if (vert->screen.y > ymax)
      ymax = vert->screen.y;

    // Gouraud color: computeCi already ran once per tessellated vertex,
    // in camera space, with the real inputs a shader needs (P, N, I, the
    // active lights) -- createParametric (GMANRasterPrimitiveFactory),
    // not here. A clip-introduced vertex has no u,v of its own to shade
    // with, which is why shading happens before clipping and this reads
    // the already-shaded, already-linearly-interpolated result rather
    // than calling computeCi per output vertex.
    vert->color = out.getVertexColor(i);
    vert->alpha = out.getVertexAlpha(i);
  }

  // Individual vertices can still land just outside the visible frame
  // (an ordinary partially-offscreen polygon); clamp the scan range that
  // indexes edge_list[] to what it was actually sized for.
  if (ymin < 0)
    ymin = 0;
  if (ymax > sampleHeight - 1)
    ymax = sampleHeight - 1;

  return true;
}

namespace {

// Per-channel (end - start) / dist: the step scanEdges and drawEdgeList add
// to a running color or alpha value once per scanline or pixel across a
// span.
template <class ColorT> ColorT colorDelta(ColorT const& end, ColorT const& start, RtFloat dist) {
  const auto d = (GMANColorSample)dist;
  return ColorT((end.getRed() - start.getRed()) / d, (end.getGreen() - start.getGreen()) / d,
                (end.getBlue() - start.getBlue()) / d);
}

} // namespace

// scan polygon edges
void GMANZBufferRenderer::scanEdges(void) {
  int i, j;

  auto dx = RtFloat(); // x axis delta
  auto dz = RtFloat(); // pseudodepth delta
  auto ix = RtFloat(); // x intercept
  auto iz = RtFloat(); // pseudodepth intercept

  auto y_dist = RtFloat(); // y distance

  auto dc = GMANColor(); // intersection color delta
  auto ic = GMANColor(); // intersection color

  auto da = GMANAlpha(); // intersection alpha delta
  auto ia = GMANAlpha(); // intersection alpha

  EdgeInfo* edge; // edge
  ScanInfo* scan; // scan line

  VertexInfo* sv; // start vertex
  VertexInfo* ev; // end vertex

  VertexInfo* sw; // swap vertex info

  // initialize edge list
  for (i = ymin; i <= ymax; i++)
    edge_list[i].nisect = 0;

  for (i = 0; i < num_vert; i++) {

    // get edge pointers
    sv = &(v_info[i]);
    ev = &(v_info[(i + 1) % num_vert]);

    // FIXME: Not needed if polygon clipped
    if (sv->screen.y < 0 && ev->screen.y < 0)
      continue;
    if (sv->screen.y >= sampleHeight && ev->screen.y >= sampleHeight)
      continue;
    // END FIXME

    if (sv->screen.y == ev->screen.y)
      continue;

    if (sv->screen.y > ev->screen.y) {
      sw = sv;
      sv = ev;
      ev = sw;
    }

    // get start info
    ix = sv->posn.getX();
    iz = sv->posn.getZ();
    ic = sv->color;
    ia = sv->alpha;

    // determine inverse slopes
    y_dist = (RtFloat)(ev->screen.y - sv->screen.y);

    dx = (ev->posn.getX() - ix) / y_dist;
    dz = (ev->posn.getZ() - iz) / y_dist;

    // linearly interpolate color
    // FIXME FIXME FIXME
    // FIXME -- surface shader code here
    dc = colorDelta(ev->color, sv->color, y_dist);
    da = colorDelta(ev->alpha, sv->alpha, y_dist);

    // scan convert edge
    for (j = sv->screen.y; j < ev->screen.y; j++) {

      if (j >= 0 && j < sampleHeight) { // FIXME: Not necessary if polygon is clipped
        edge = &edge_list[j];

        // determine intersection info
        if (edge->nisect < 2) {
          scan = &(edge->isect[edge->nisect++]);

        } else {
          // A third crossing cannot occur for the convex polygons the
          // clipper emits; overwrite isect[1] as this always did rather
          // than run off the end of the array.
          scan = &(edge->isect[1]);
        }

        // insert edge intersection info
        scan->x = ix;
        scan->z = iz;
        scan->color = ic;
        scan->alpha = ia;
      }

      // update intersection info
      ix += dx;
      iz += dz;
      ic = ic + dc;
      ia = ia + da;
    }
  }
}

// draw edge list into the sample buffer, sample-testing each column
void GMANZBufferRenderer::drawEdgeList(void) {
  int x, y;
  int sx, ex;
  auto dz = RtFloat();     // depth delta
  auto iz = RtFloat();     // pixel depth
  auto x_dist = RtFloat(); // x distance

  auto dc = GMANColor(); // color delta
  auto ic = GMANColor(); // pixel color

  auto da = GMANAlpha(); // alpha delta
  auto ia = GMANAlpha(); // pixel alpha

  EdgeInfo* edge; // edge info
  ScanInfo* ss;   // scan line start info
  ScanInfo* se;   // scan line end info
  ScanInfo* sw;   // scan line swap

  edge = edge_list.data() + ymin;
  for (y = ymin; y <= ymax; y++) {

    // Fewer than two intersections is no span. y == ymax always lands
    // here, and reading its isect[] before this guard was the
    // uninitialized read valgrind caught -- one per polygon, which is
    // what made the rendered image nondeterministic.
    if (edge->nisect < 2) {
      edge++;
      continue;
    }

    ss = &(edge->isect[0]);
    se = &(edge->isect[1]);

    if (ss->x > se->x) {
      sw = ss;
      ss = se;
      se = sw;
    }

    // get scan line x coord
    sx = (int)ss->x;
    ex = (int)se->x;

    if (sx < ex) {

      iz = ss->z;
      ic = ss->color;
      ia = ss->alpha;

      // Determine inverse slopes. sx<ex (integer pixel columns) only
      // guarantees se->x>ss->x, not that the gap is anywhere near a
      // whole pixel: values straddling an integer boundary from just
      // below to just above (e.g. 1.999999 and 2.000001) round to
      // different columns but leave x_dist near zero, and dividing by
      // it below produces a huge colour step per sample. Flooring
      // x_dist at 1 bounds each colour step by the endpoints'
      // difference. sx/ex already fix the number of pixels this
      // scanline covers, so a span narrower than one pixel is clamped
      // to one.
      x_dist = se->x - ss->x;
      if (x_dist < 1.0)
        x_dist = 1.0;

      dz = (se->z - iz) / x_dist;

      dc = colorDelta(se->color, ss->color, x_dist);
      da = colorDelta(se->alpha, ss->alpha, x_dist);

      // Gouraud shade scan line, one sample at a time
      for (x = sx; x <= ex; x++) {

        if (x >= 0 && x < sampleWidth) { // FIXME: poly should already be clipped?

          // Alpha is a coverage fraction, clamped to [0, 1]. Colour
          // passes unclamped in either direction: above 1 from a bright
          // shader, and past either bound where the span extrapolates
          // beyond its far end. The output pipeline clamps colour after
          // Exposure.
          auto clampedAlpha = GMANAlpha(GMANMax<GMANColorSample>(GMANMin<GMANColorSample>(ia.getRed(), 1.0), 0.0),
                                        GMANMax<GMANColorSample>(GMANMin<GMANColorSample>(ia.getGreen(), 1.0), 0.0),
                                        GMANMax<GMANColorSample>(GMANMin<GMANColorSample>(ia.getBlue(), 1.0), 0.0));
          // The real per-sample visibility test: a closer opaque fragment
          // overwrites the sample, a farther one is dropped, and a partly
          // opaque one in front of the sample's opaque surface is kept for
          // the sample buffer to composite at resolve. A partly opaque
          // fragment is not written at the span's closing column ex, so
          // facets that share an edge write its column once, from the facet
          // on its right.
          if (x < ex || !gman::partlyOpaque(clampedAlpha)) {
            sampleBuffer->addFragment(x, y, iz, ic, clampedAlpha);
          }
        }

        // update pixel info
        iz += dz;
        ic = ic + dc;
        ia = ia + da;
      }
    }

    edge++;
  }
}

namespace {

RtInt surfaceCount(GMANWorld const& world) {
  auto count = RtInt{0};
  for (auto const& object : world.ofType<GMANObject>()) {
    for (auto const& body : object.bodies()) {
      count += static_cast<RtInt>(std::ranges::distance(body.surfaces()));
    }
  }
  return count;
}

} // namespace

RtVoid GMANZBufferRenderer::render(GMANWorld const& world, GMANFrameBuffer* frameBuffer, GMANViewingSystem* viewingSys,
                                   const GMANOptions& options, const GMANAttributes& /*attributes*/) {

  info("Rendering with gmanzbuffer");

  auto outPoly = GMANOutputPolygon();

  width = frameBuffer->getWidth();
  height = frameBuffer->getHeight();

  // frameBuffer is sized to the CropWindow rectangle, not the full Format;
  // screenToRaster below still returns positions in the full raster grid,
  // so getVertexInfo needs this rectangle's own origin to land in this
  // buffer's local space.
  const auto ri = options.getRasterInfo();
  rasterOriginX = ri.rxmin;
  rasterOriginY = ri.rymin;
  fullResX = ri.xres;
  fullResY = ri.yres;

  this->viewingSys = viewingSys;

  // GMANRenderManImpl::RiPixelSamples already rounds to an integer count
  // and clamps to [1,16]; GMANMax here is just the floor this renderer
  // itself relies on for a default-constructed GMANOptions.
  auto const& ps = options.getPixelSamples();
  xsamples = GMANMax(1, (int)GMANRound(ps.xsamples));
  ysamples = GMANMax(1, (int)GMANRound(ps.ysamples));
  sampleWidth = width * xsamples;
  sampleHeight = height * ysamples;

  initZBuffer();

  // Every sample starts at the frame's background colour and infinite
  // depth: frameBuffer is already erased to background at construction,
  // so this is a plain read of known-good state, not a new ordering
  // dependency.
  sampleBuffer = std::make_unique<GMANSampleBuffer>(width, height, xsamples, ysamples, frameBuffer->getPixel(0, 0));

  debug("GMANZBufferRenderer::render");

  auto progress = std::optional<gman::RowProgress>();
  if (gman::progressRequested(options)) {
    progress.emplace("gmanzbuffer", "surfaces", surfaceCount(world));
  }
  auto surfacesDone = RtInt{0};

  // render each object
  for (auto const& object : world.ofType<GMANObject>()) {
    for (auto const& body : object.bodies()) {
      for (auto const& surface : body.surfaces()) {
        for (auto const& face : surface.faces()) {
          // do back face culling
          if (gman::faceVisible(*viewingSys, face)) {
            outPoly.reset();
            // Projects each vertex through viewingSys->getProjMatrix(),
            // clips in homogeneous space against the 6-plane frustum,
            // and perspective-divides the surviving vertices into outPoly
            // -- so near-plane clipping happens here, before rasterization
            // ever sees a point behind the camera.
            clipper.clip(&face, outPoly, viewingSys);

            // render the face into the sample buffer
            if (outPoly.getNumVert() > 0) {
              render(outPoly);
            }
          }
        }
        if (progress) {
          (*progress)(++surfacesDone);
        }
      }
    }
  }

  // Resolve() also computes, per pixel, the minimum depth among that
  // pixel's own samples; publish it into the pixel-resolution zbuffer
  // below so GMANRenderer::getDepth's existing contract keeps working
  // unchanged for any external caller. The sample buffer stays the real
  // visibility test every polygon above went through.
  auto const& pf = options.getPixelFilter();
  sampleBuffer->resolve(frameBuffer, pf.filterfunc, pf.xwidth, pf.ywidth);

  for (auto y = 0; y < height; y++) {
    for (auto x = 0; x < width; x++) {
      setZBuffer(x, y, sampleBuffer->getResolvedDepth(x, y));
    }
  }

  gman::warnAreaLightPrimitivesIgnored("gmanzbuffer", primitiveFactory.areaLightCount);
}

// return its primitive factory
GMANPrimitiveFactory* GMANZBufferRenderer::getPrimitiveFactory(void) { return &primitiveFactory; }

RtVoid GMANZBufferRenderer::setZBuffer(RtInt x, RtInt y, RtFloat val) { zbuffer[y * width + x] = val; }

RtFloat GMANZBufferRenderer::getZBuffer(RtInt x, RtInt y) const { return zbuffer[y * width + x]; }
