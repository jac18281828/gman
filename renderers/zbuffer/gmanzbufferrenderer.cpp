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
#include <array>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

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
#include "gmanparallel.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanpolygonclipper.h"
#include "gmanpolygonmesh.h"
#include "gmanprimitive.h"
#include "gmanprimitivefactory.h"
#include "gmanrasterprimitivefactory.h"
#include "gmanreal.h"
#include "gmanrenderer.h"
#include "gmanrenderprogress.h"
#include "gmansamplebuffer.h"
#include "gmanshading.h"
#include "gmansurface.h"
#include "gmantransform.h"
#include "gmantypes.h"
#include "gmanviewingsystem.h"
#include "gmanworld.h"
#include "gmanzbufferrenderer.h"
#include "ri.h"

namespace {

// Sutherland-Hodgman clipping a convex n-gon (faces are always
// GMAN_NFACE_VERTS==4) against a convex region of k half-planes (the
// clipper's 6) produces at most n+k vertices -- 10 here. Sized well
// past that; setUpPolygon still clamps defensively.
constexpr int kMaxClippedVerts = 16;

// A batch is kChunksPerBatch chunks of kChunkFaces faces: a chunk is the unit
// of work for clipping, a band of kBandRows sample rows the unit for
// rasterizing.
constexpr int kChunkFaces = 512;
constexpr int kChunksPerBatch = 128;
constexpr std::size_t kBatchFaces = static_cast<std::size_t>(kChunksPerBatch) * kChunkFaces;
constexpr int kBandRows = 16;

} // namespace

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
    RtToken type, int nu, RtToken uwrap, int nv, RtToken vwrap, GMANParameterList pl, GMANOptions const& opt,
    GMANAttributes const& attr, GMANTransform const& t) {
  countIfAreaLight(attr);
  return GMANRasterPrimitiveFactory::getRSPatchMesh(type, nu, uwrap, nv, vwrap, pl, opt, attr, t);
}

gman::Owned<GMANPrimitive> GMANZBufferRenderer::AreaLightCountingPrimitiveFactory::getRSNuPatch(
    int nu, int uorder, RtFloat uknot[], gman::Real umin, gman::Real umax, int nv, int vorder, RtFloat vknot[],
    gman::Real vmin, gman::Real vmax, GMANParameterList pl, GMANOptions const& opt, GMANAttributes const& attr,
    GMANTransform const& t) {
  countIfAreaLight(attr);
  return GMANRasterPrimitiveFactory::getRSNuPatch(nu, uorder, uknot, umin, umax, nv, vorder, vknot, vmin, vmax, pl, opt,
                                                  attr, t);
}

gman::Owned<GMANPrimitive> GMANZBufferRenderer::AreaLightCountingPrimitiveFactory::getRSSphere(
    gman::Real radius, gman::Real zmin, gman::Real zmax, gman::Real tmax, GMANParameterList pl, GMANOptions const& opt,
    GMANAttributes const& attr, GMANTransform const& t) {
  countIfAreaLight(attr);
  return GMANRasterPrimitiveFactory::getRSSphere(radius, zmin, zmax, tmax, pl, opt, attr, t);
}

gman::Owned<GMANPrimitive>
GMANZBufferRenderer::AreaLightCountingPrimitiveFactory::getRSCone(gman::Real height, gman::Real radius, gman::Real tmax,
                                                                  GMANParameterList pl, GMANOptions const& opt,
                                                                  GMANAttributes const& attr, GMANTransform const& t) {
  countIfAreaLight(attr);
  return GMANRasterPrimitiveFactory::getRSCone(height, radius, tmax, pl, opt, attr, t);
}

gman::Owned<GMANPrimitive> GMANZBufferRenderer::AreaLightCountingPrimitiveFactory::getRSCylinder(
    gman::Real radius, gman::Real zmin, gman::Real zmax, gman::Real tmax, GMANParameterList pl, GMANOptions const& opt,
    GMANAttributes const& attr, GMANTransform const& t) {
  countIfAreaLight(attr);
  return GMANRasterPrimitiveFactory::getRSCylinder(radius, zmin, zmax, tmax, pl, opt, attr, t);
}

gman::Owned<GMANPrimitive> GMANZBufferRenderer::AreaLightCountingPrimitiveFactory::getRSHyperboloid(
    RtPoint point1, RtPoint point2, gman::Real tmax, GMANParameterList pl, GMANOptions const& opt,
    GMANAttributes const& attr, GMANTransform const& t) {
  countIfAreaLight(attr);
  return GMANRasterPrimitiveFactory::getRSHyperboloid(point1, point2, tmax, pl, opt, attr, t);
}

gman::Owned<GMANPrimitive> GMANZBufferRenderer::AreaLightCountingPrimitiveFactory::getRSParaboloid(
    gman::Real rmax, gman::Real zmin, gman::Real zmax, gman::Real tmax, GMANParameterList pl, GMANOptions const& opt,
    GMANAttributes const& attr, GMANTransform const& t) {
  countIfAreaLight(attr);
  return GMANRasterPrimitiveFactory::getRSParaboloid(rmax, zmin, zmax, tmax, pl, opt, attr, t);
}

gman::Owned<GMANPrimitive>
GMANZBufferRenderer::AreaLightCountingPrimitiveFactory::getRSDisk(gman::Real height, gman::Real radius, gman::Real tmax,
                                                                  GMANParameterList pl, GMANOptions const& opt,
                                                                  GMANAttributes const& attr, GMANTransform const& t) {
  countIfAreaLight(attr);
  return GMANRasterPrimitiveFactory::getRSDisk(height, radius, tmax, pl, opt, attr, t);
}

gman::Owned<GMANPrimitive> GMANZBufferRenderer::AreaLightCountingPrimitiveFactory::getRSTorus(
    gman::Real majrad, gman::Real minrad, gman::Real phimin, gman::Real phimax, gman::Real tmax, GMANParameterList pl,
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
      rasterOriginY(0), fullResX(w), fullResY(h) {};
GMANZBufferRenderer::GMANZBufferRenderer()
    : GMANRenderer(), width(0), height(0), xsamples(1), ysamples(1), sampleWidth(0), sampleHeight(0), rasterOriginX(0),
      rasterOriginY(0), fullResX(0), fullResY(0) {};

// default destructor
GMANZBufferRenderer::~GMANZBufferRenderer() = default;

/*
 * Initialize the Z-buffer.
 */
bool GMANZBufferRenderer::initZBuffer(void) {

  if ((width > 0) && (height > 0)) {
    zbuffer.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), RI_INFINITY);
    return true;
  }
  return false;
}

namespace {

// The sample grid a frame rasterizes onto and the raster space that maps onto it.
struct SampleGrid {
  GMANViewingSystem const* viewing;
  int originX; // the crop rectangle's origin in the full raster grid, in pixels
  int originY;
  int fullResX; // the full (uncropped) Format's resolution, in pixels
  int fullResY;
  int xsamples; // samples per pixel along each axis
  int ysamples;
  int width; // the grid's size, in samples
  int height;
};

// A clipped vertex in sample space, relative to the crop rectangle: posn's x and y count samples and its z is the
// depth the sample test reads.
struct ScreenVertex {
  GMANPoint posn;
  int row;         // the sample row posn's y falls in
  GMANColor color; // vertex color
  GMANAlpha alpha; // vertex alpha
};

// A clipped face ready to scan convert: its vertices in clip order, and the sample rows they span from firstRow to
// lastRow inclusive, clamped to the grid. numVerts is 0 for a face that draws nothing.
struct ScreenPolygon {
  int numVerts = 0;
  int firstRow = 0;
  int lastRow = 0;
  std::array<ScreenVertex, kMaxClippedVerts> verts;
};

struct ScanInfo // a scan line intersection
{
  gman::Real x;    //  x coord
  gman::Real z;    //  pseudo-depth
  GMANColor color; //  color
  GMANAlpha alpha; //  alpha
};

struct EdgeInfo {
  // How many of isect[] this scanline actually received, not merely
  // whether it received any. Edges are scan-converted over a half-open
  // y range, so the bottom scanline of every polygon gets none at all;
  // drawEdgeList needs both entries to have a span.
  int nisect;

  ScanInfo isect[2]; // scan line intersection array
};

// Per-channel (end - start) / dist: the step scanEdge and drawEdgeList add
// to a running color or alpha value once per scanline or pixel across a
// span.
template <class ColorT> ColorT colorDelta(ColorT const& end, ColorT const& start, gman::Real dist) {
  const auto d = (GMANColorSample)dist;
  return ColorT((end.getRed() - start.getRed()) / d, (end.getGreen() - start.getGreen()) / d,
                (end.getBlue() - start.getBlue()) / d);
}

// Fills polygon from the clipped face out. polygon.numVerts stays 0 for a face that draws nothing, among them one with
// a vertex whose raster position is non-finite or wildly out of frame: near-zero-distance geometry (e.g. an unclipped
// point arbitrarily close to the near plane) can still produce a finite but enormous NDC coordinate after perspective
// divide.
void setUpPolygon(GMANOutputPolygon& out, SampleGrid const& grid, ScreenPolygon& polygon) {

  // y axis, in samples
  auto lastRow = 0;
  auto firstRow = grid.height - 1;

  auto numVerts = out.getNumVert();
  if (numVerts > kMaxClippedVerts) {
    warning("Clipped polygon has {} vertices, more than the {} this "
            "renderer expects from a quad; dropping the rest.",
            numVerts, kMaxClippedVerts);
    numVerts = kMaxClippedVerts;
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
  // (scanEdge/drawEdgeList's own bounds checks) once the position
  // below has been translated into this buffer's local grid. The margin is
  // at least two pixels, since the clip planes stand one pixel outside the
  // frame and rounding can carry a crossing past them.
  const auto rasterMargin = static_cast<gman::Real>(std::max({grid.fullResX, grid.fullResY, 2}));

  for (auto i = 0; i < numVerts; i++) {

    auto& vert = polygon.verts[i];

    // Vertex position, already projected and perspective-divided by the
    // polygon clipper (GMANPolygonClipper::clip): NDC x,y in the screen
    // window's coordinate space, z ready for a linear depth test.
    const auto posn = out.getVertexPosn(i);

    auto x = posn.getX();
    auto y = posn.getY();
    grid.viewing->screenToRaster(x, y);
    if (!std::isfinite(x) || !std::isfinite(y) || x < -rasterMargin || x > grid.fullResX + rasterMargin ||
        y < -rasterMargin || y > grid.fullResY + rasterMargin) {
      return;
    }
    // Shift from the full Format's raster grid into this (possibly
    // cropped) buffer's local grid now that the sanity check above has
    // run on the untranslated, full-frame position, then scale pixel
    // space up to sample space -- every downstream user of vert.posn
    // rasterizes at sample resolution.
    x -= grid.originX;
    y -= grid.originY;
    x *= grid.xsamples;
    y *= grid.ysamples;
    vert.posn = GMANPoint(x, y, posn.getZ());

    // the sample row the vertex falls in
    vert.row = static_cast<int>(std::floor(vert.posn.getY()));

    // update y axis limits for polygon -- clamped to the sample grid below,
    // so the scan converters stay inside the rows the grid holds even if a
    // vertex landed just inside the margin above but still outside the
    // visible frame.
    firstRow = std::min(firstRow, vert.row);
    lastRow = std::max(lastRow, vert.row);

    // Gouraud color: computeCi already ran once per tessellated vertex,
    // in camera space, with the real inputs a shader needs (P, N, I, the
    // active lights) -- createParametric (GMANRasterPrimitiveFactory),
    // not here. A clip-introduced vertex has no u,v of its own to shade
    // with, which is why shading happens before clipping and this reads
    // the already-shaded, already-linearly-interpolated result rather
    // than calling computeCi per output vertex.
    vert.color = out.getVertexColor(i);
    vert.alpha = out.getVertexAlpha(i);
  }

  // Individual vertices can still land just outside the visible frame
  // (an ordinary partially-offscreen polygon); clamp the scan range to the
  // rows the grid holds.
  firstRow = std::max(firstRow, 0);
  lastRow = std::min(lastRow, grid.height - 1);
  if (firstRow > lastRow) {
    return;
  }

  polygon.numVerts = numVerts;
  polygon.firstRow = firstRow;
  polygon.lastRow = lastRow;
}

// Scan converts the edge from the upper vertex sv to the lower vertex ev into the intersections of rows firstRow
// to lastRow, held at edges[row - firstRow]. The running x, z, color and alpha step one row at a time from sv's own
// row, whichever rows the caller keeps, so each kept row holds what scanning the whole polygon gives it.
void scanEdge(ScreenVertex const& sv, ScreenVertex const& ev, int firstRow, int lastRow, EdgeInfo* edges) {
  // get start info
  auto ix = sv.posn.getX();
  auto iz = sv.posn.getZ();
  auto ic = sv.color;
  auto ia = sv.alpha;

  // determine inverse slopes
  const auto y_dist = (gman::Real)(ev.row - sv.row);

  const auto dx = (ev.posn.getX() - ix) / y_dist;
  const auto dz = (ev.posn.getZ() - iz) / y_dist;

  // linearly interpolate color
  const auto dc = colorDelta(ev.color, sv.color, y_dist);
  const auto da = colorDelta(ev.alpha, sv.alpha, y_dist);

  // scan convert edge
  for (auto j = sv.row; j < ev.row && j <= lastRow; j++) {

    if (j >= firstRow) {
      auto& edge = edges[j - firstRow];

      // determine intersection info. A third crossing cannot occur for the
      // convex polygons the clipper emits; overwrite isect[1] rather than run
      // off the end of the array.
      auto* scan = &(edge.isect[1]);
      if (edge.nisect < 2) {
        scan = &(edge.isect[edge.nisect++]);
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

// Scans the edges of polygon into edges[0 .. lastRow - firstRow], the intersections of rows firstRow to lastRow.
void scanEdges(ScreenPolygon const& polygon, int firstRow, int lastRow, EdgeInfo* edges) {
  // initialize edge list
  for (auto i = 0; i <= lastRow - firstRow; i++) {
    edges[i].nisect = 0;
  }

  for (auto i = 0; i < polygon.numVerts; i++) {

    // get edge pointers
    auto const* sv = &(polygon.verts[i]);
    auto const* ev = &(polygon.verts[(i + 1) % polygon.numVerts]);

    if (sv->row > ev->row) {
      std::swap(sv, ev);
    }
    if (sv->row == ev->row || ev->row <= firstRow || sv->row > lastRow) {
      continue;
    }
    scanEdge(*sv, *ev, firstRow, lastRow, edges);
  }
}

// draw the scanned edges of rows firstRow to lastRow into the sample buffer, sample-testing each column
void drawEdgeList(int firstRow, int lastRow, EdgeInfo const* edges, int sampleWidth, GMANSampleBuffer& samples) {
  for (auto y = firstRow; y <= lastRow; y++) {
    auto const* edge = edges + (y - firstRow);

    // Fewer than two intersections is no span. The bottom scanline of a
    // polygon always lands here, and reading its isect[] before this guard
    // was the uninitialized read valgrind caught -- one per polygon, which
    // is what made the rendered image nondeterministic.
    if (edge->nisect < 2) {
      continue;
    }

    auto const* ss = &(edge->isect[0]); // scan line start info
    auto const* se = &(edge->isect[1]); // scan line end info

    if (ss->x > se->x) {
      std::swap(ss, se);
    }

    // get scan line x coord
    const auto sx = static_cast<int>(std::floor(ss->x));
    const auto ex = static_cast<int>(std::floor(se->x));

    if (sx >= ex) {
      continue;
    }

    auto iz = ss->z; // pixel depth
    auto ic = ss->color;
    auto ia = ss->alpha;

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
    auto x_dist = se->x - ss->x;
    if (x_dist < 1.0)
      x_dist = 1.0;

    const auto dz = (se->z - iz) / x_dist;

    const auto dc = colorDelta(se->color, ss->color, x_dist);
    const auto da = colorDelta(se->alpha, ss->alpha, x_dist);

    // Gouraud shade scan line, one sample at a time
    for (auto x = sx; x <= ex; x++) {

      // Polygons are clipped one pixel outside the full frame, so span columns
      // fall on either side of the grid, further under a crop window.
      if (x >= 0 && x < sampleWidth) {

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
          samples.addFragment(x, y, iz, ic, clampedAlpha);
        }
      }

      // update pixel info
      iz += dz;
      ic = ic + dc;
      ia = ia + da;
    }
  }
}

// Scan converts the polygon's part inside one band of sample rows.
void drawBand(ScreenPolygon const& polygon, int bandFirstRow, std::array<EdgeInfo, kBandRows>& edges, int sampleWidth,
              GMANSampleBuffer& samples) {
  const auto firstRow = std::max(polygon.firstRow, bandFirstRow);
  const auto lastRow = std::min(polygon.lastRow, bandFirstRow + kBandRows - 1);
  scanEdges(polygon, firstRow, lastRow, edges.data());
  drawEdgeList(firstRow, lastRow, edges.data(), sampleWidth, samples);
}

// Clips faces and rasterizes them into a sample buffer in batches of at most kBatchFaces. A batch's faces are
// clipped and set up in parallel, each worker with a clipper of its own, then binned by the bands of kBandRows sample
// rows they cover; the bands rasterize in parallel, each walking its faces in the order the batch lists them. A
// sample therefore receives its fragments in the order a serial walk of the faces gives them, and a batch's
// fragments reach every sample before the next batch's.
class BandedRasterizer {
public:
  BandedRasterizer(SampleGrid const& grid, GMANSampleBuffer& samples);

  BandedRasterizer(BandedRasterizer const&) = delete;
  BandedRasterizer& operator=(BandedRasterizer const&) = delete;

  // Rasterizes faces, at most kBatchFaces of them, in order.
  void rasterize(std::vector<GMANFace const*> const& faces);

private:
  // One worker's own state: a clipper links its planes to its own members, so a worker's clipper is built in place and
  // never copied or moved.
  struct WorkerScratch {
    WorkerScratch() = default;
    WorkerScratch(WorkerScratch const&) = delete;
    WorkerScratch(WorkerScratch&&) = delete;
    WorkerScratch& operator=(WorkerScratch const&) = delete;
    WorkerScratch& operator=(WorkerScratch&&) = delete;
    ~WorkerScratch() = default;

    GMANPolygonClipper clipper;
    GMANOutputPolygon clipped;
    std::array<EdgeInfo, kBandRows> edges{};
  };

  void setUpPolygons(std::vector<GMANFace const*> const& faces);
  void binPolygons(int count);
  void drawBands();

  SampleGrid grid;
  GMANSampleBuffer& samples;
  int bandCount;
  std::vector<WorkerScratch> workers;
  std::vector<ScreenPolygon> polygons;
  std::vector<std::vector<int>> bins;
};

BandedRasterizer::BandedRasterizer(SampleGrid const& g, GMANSampleBuffer& s)
    : grid(g), samples(s), bandCount((g.height + kBandRows - 1) / kBandRows),
      workers(static_cast<std::size_t>(gman::parallelWorkers(std::max(kChunksPerBatch, bandCount)))),
      bins(static_cast<std::size_t>(bandCount)) {}

void BandedRasterizer::rasterize(std::vector<GMANFace const*> const& faces) {
  if (faces.empty()) {
    return;
  }
  if (polygons.size() < faces.size()) {
    polygons.resize(faces.size());
  }
  setUpPolygons(faces);
  binPolygons(static_cast<int>(faces.size()));
  drawBands();
}

void BandedRasterizer::setUpPolygons(std::vector<GMANFace const*> const& faces) {
  const auto count = static_cast<int>(faces.size());
  const auto chunks = (count + kChunkFaces - 1) / kChunkFaces;
  gman::parallelFor(chunks, [&](int chunk, int worker) {
    auto& scratch = workers[worker];
    const auto end = std::min(count, (chunk + 1) * kChunkFaces);
    for (auto k = chunk * kChunkFaces; k < end; k++) {
      auto& polygon = polygons[k];
      polygon.numVerts = 0;

      // do back face culling
      auto const* face = faces[k];
      if (!gman::faceVisible(*grid.viewing, *face)) {
        continue;
      }

      // Projects each vertex through the viewing system's projection matrix, clips in homogeneous space against the
      // 6-plane frustum, and perspective-divides the surviving vertices -- so near-plane clipping happens here,
      // before rasterization ever sees a point behind the camera.
      scratch.clipped.reset();
      scratch.clipper.clip(face, scratch.clipped, grid.viewing);
      if (scratch.clipped.getNumVert() > 0) {
        setUpPolygon(scratch.clipped, grid, polygon);
      }
    }
  });
}

void BandedRasterizer::binPolygons(int count) {
  for (auto& bin : bins) {
    bin.clear();
  }
  for (auto k = 0; k < count; k++) {
    auto const& polygon = polygons[k];
    if (polygon.numVerts == 0) {
      continue;
    }
    for (auto band = polygon.firstRow / kBandRows; band <= polygon.lastRow / kBandRows; band++) {
      bins[band].push_back(k);
    }
  }
}

void BandedRasterizer::drawBands() {
  gman::parallelFor(bandCount, [&](int band, int worker) {
    auto& edges = workers[worker].edges;
    for (const auto k : bins[band]) {
      drawBand(polygons[k], band * kBandRows, edges, grid.width, samples);
    }
  });
}

// Where the next batch's faces start: the surface, and the face within it.
struct FaceCursor {
  std::size_t surface = 0;
  std::size_t face = 0;
};

// Appends the faces from cursor on to faces until it holds kBatchFaces or the surfaces run out, and returns how many
// surfaces had their last face appended.
int takeFaces(std::vector<GMANSurface const*> const& surfaces, FaceCursor& cursor,
              std::vector<GMANFace const*>& faces) {
  auto finished = 0;
  while (cursor.surface < surfaces.size()) {
    const auto surfaceFaces = surfaces[cursor.surface]->faces();
    const auto count = static_cast<std::size_t>(std::ranges::distance(surfaceFaces));
    while (cursor.face < count && faces.size() < kBatchFaces) {
      faces.push_back(&surfaceFaces[static_cast<std::ptrdiff_t>(cursor.face)]);
      cursor.face++;
    }
    if (cursor.face < count) {
      break;
    }
    cursor.surface++;
    cursor.face = 0;
    finished++;
  }
  return finished;
}

std::vector<GMANSurface const*> surfacesOf(GMANWorld const& world) {
  auto surfaces = std::vector<GMANSurface const*>();
  for (auto const& object : world.ofType<GMANObject>()) {
    for (auto const& body : object.bodies()) {
      for (auto const& surface : body.surfaces()) {
        surfaces.push_back(&surface);
      }
    }
  }
  return surfaces;
}

} // namespace

void GMANZBufferRenderer::render(GMANWorld const& world, GMANFrameBuffer* frameBuffer, GMANViewingSystem* viewingSys,
                                 const GMANOptions& options, const GMANAttributes& /*attributes*/) {

  info("Rendering with gmanzbuffer");

  width = frameBuffer->getWidth();
  height = frameBuffer->getHeight();

  // frameBuffer is sized to the CropWindow rectangle, not the full Format;
  // screenToRaster below still returns positions in the full raster grid,
  // so setUpPolygon needs this rectangle's own origin to land in this
  // buffer's local space.
  const auto ri = options.getRasterInfo();
  rasterOriginX = ri.rxmin;
  rasterOriginY = ri.rymin;
  fullResX = ri.xres;
  fullResY = ri.yres;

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

  const auto surfaces = surfacesOf(world);
  auto progress = std::optional<gman::RowProgress>();
  if (gman::progressRequested(options)) {
    progress.emplace("gmanzbuffer", "surfaces", static_cast<int>(surfaces.size()));
  }
  auto surfacesDone = int{0};

  // render each object's faces into the sample buffer, a batch at a time; a
  // surface counts as done once the batch holding its last face is drawn
  const auto grid = SampleGrid{viewingSys, rasterOriginX, rasterOriginY, fullResX,    fullResY,
                               xsamples,   ysamples,      sampleWidth,   sampleHeight};
  auto rasterizer = BandedRasterizer(grid, *sampleBuffer);
  auto faces = std::vector<GMANFace const*>();
  auto cursor = FaceCursor();
  while (cursor.surface < surfaces.size()) {
    faces.clear();
    const auto finished = takeFaces(surfaces, cursor, faces);
    rasterizer.rasterize(faces);
    if (progress) {
      for (auto i = 0; i < finished; i++) {
        (*progress)(++surfacesDone);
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

void GMANZBufferRenderer::setZBuffer(int x, int y, gman::Real val) { zbuffer[y * width + x] = val; }

gman::Real GMANZBufferRenderer::getZBuffer(int x, int y) const { return zbuffer[y * width + x]; }
