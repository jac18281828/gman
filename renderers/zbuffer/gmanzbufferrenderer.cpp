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

// The sample grid of the full frame, the raster space that maps onto it and the crop rectangle's part of the grid,
// which the frame draws.
struct SampleGrid {
  GMANViewingSystem const* viewing;
  int firstColumn; // the crop rectangle's first column and row of samples
  int firstRow;
  int fullResX; // the full (uncropped) Format's resolution, in pixels
  int fullResY;
  int xsamples; // samples per pixel along each axis
  int ysamples;
  int width; // the crop rectangle's size, in samples
  int height;
};

// A clipped vertex in the full frame's sample grid: posn's x and y count samples and its z is the depth the sample test
// reads.
struct ScreenVertex {
  GMANPoint posn;
  GMANColor color; // vertex color
  GMANAlpha alpha; // vertex alpha
};

// A clipped face ready to scan convert: its vertices in clip order, and the rows of the crop rectangle whose centres
// they span, firstRow to lastRow inclusive. numVerts is 0 for a face that draws nothing.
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
  // How many of isect[] this row received: an even number, as a row crosses a
  // closed outline an even number of times. drawEdgeList draws them in pairs.
  int nisect;

  std::array<ScanInfo, kMaxClippedVerts> isect; // scan line intersection array
};

// The first sample of a row or column whose centre stands at or after position, in samples.
int firstSampleAt(gman::Real position) { return static_cast<int>(std::ceil(position - gman::sampleCentre(0, 0, 1))); }

// The value that lies the fraction along of the way from start to end.
gman::Real between(gman::Real start, gman::Real end, gman::Real along) { return start + (end - start) * along; }

// Color and alpha are unbounded, so each channel is computed in WideReal, where the difference of two finite channels
// is finite.
template <GMANColorValue Value> Value between(Value const& start, Value const& end, gman::Real along) {
  const auto channel = [along](gman::WideReal from, gman::WideReal to) {
    return static_cast<gman::Real>(from + (to - from) * along);
  };
  return Value(channel(start.getRed(), end.getRed()), channel(start.getGreen(), end.getGreen()),
               channel(start.getBlue(), end.getBlue()));
}

// x, depth, color and alpha the fraction along of the way from start to end.
ScanInfo between(ScanInfo const& start, ScanInfo const& end, gman::Real along) {
  return {between(start.x, end.x, along), between(start.z, end.z, along), between(start.color, end.color, along),
          between(start.alpha, end.alpha, along)};
}

// Fills polygon from the clipped face out. polygon.numVerts stays 0 for a face that draws nothing, among them one with
// a vertex whose raster position is non-finite or wildly out of frame: near-zero-distance geometry (e.g. an unclipped
// point arbitrarily close to the near plane) can still produce a finite but enormous NDC coordinate after perspective
// divide.
void setUpPolygon(GMANOutputPolygon& out, SampleGrid const& grid, ScreenPolygon& polygon) {

  // y axis, in samples
  auto lastRow = grid.firstRow - 1;
  auto firstRow = grid.firstRow + grid.height;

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
  // crop rectangle: this is purely a numerical-sanity test, so it accepts
  // or rejects the same near-singular vertex identically no matter how
  // tight a crop the caller asked for. Windowing to the crop rectangle
  // itself is a separate concern, handled by the rows and columns drawn.
  // The margin is at least two pixels, since the clip planes stand one
  // pixel outside the frame and rounding can carry a crossing past them.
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
    // Scale pixel space up to sample space: every downstream user of
    // vert.posn rasterizes at sample resolution.
    x *= grid.xsamples;
    y *= grid.ysamples;
    vert.posn = GMANPoint(x, y, posn.getZ());

    // update y axis limits for polygon -- clamped to the crop rectangle below,
    // so the scan converters stay inside the rows the sample buffer holds even
    // if a vertex landed just inside the margin above but still outside the
    // visible frame.
    const auto row = firstSampleAt(vert.posn.getY());
    firstRow = std::min(firstRow, row);
    lastRow = std::max(lastRow, row - 1);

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
  // crop rectangle's rows.
  firstRow = std::max(firstRow, grid.firstRow);
  lastRow = std::min(lastRow, grid.firstRow + grid.height - 1);
  if (firstRow > lastRow) {
    return;
  }

  polygon.numVerts = numVerts;
  polygon.firstRow = firstRow;
  polygon.lastRow = lastRow;
}

// Adds the intersections of the edge from the upper vertex sv to the lower vertex ev to the rows firstRow to lastRow
// that it owns, those whose centre lies at or below sv and above ev, held at edges[row - firstRow]. Each is taken at
// the row's centre from the edge's own ends, so a row holds the same values wherever its band starts.
void scanEdge(ScreenVertex const& sv, ScreenVertex const& ev, int firstRow, int lastRow, EdgeInfo* edges) {
  const auto top = sv.posn.getY();
  const auto bottom = ev.posn.getY();
  const auto end = std::min(firstSampleAt(bottom), lastRow + 1);
  const auto upper = ScanInfo{sv.posn.getX(), sv.posn.getZ(), sv.color, sv.alpha};
  const auto lower = ScanInfo{ev.posn.getX(), ev.posn.getZ(), ev.color, ev.alpha};

  for (auto row = std::max(firstSampleAt(top), firstRow); row < end; row++) {
    const auto along = (gman::sampleCentre(0, row, 1) - top) / (bottom - top);

    auto& edge = edges[row - firstRow];
    edge.isect[edge.nisect++] = between(upper, lower, along);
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

    if (sv->posn.getY() > ev->posn.getY()) {
      std::swap(sv, ev);
    }
    scanEdge(*sv, *ev, firstRow, lastRow, edges);
  }
}

// Draws into the sample buffer the columns of row that the span from left to right owns inside the crop rectangle,
// those whose centre lies at or right of left and left of right, taking depth, color and alpha at each column's centre.
void drawSpan(ScanInfo left, ScanInfo right, int row, SampleGrid const& grid, GMANSampleBuffer& samples) {
  // Polygons are clipped one pixel outside the full frame, so span columns
  // fall on either side of the crop rectangle.
  const auto first = std::max(firstSampleAt(left.x), grid.firstColumn);
  const auto end = std::min(firstSampleAt(right.x), grid.firstColumn + grid.width);

  for (auto column = first; column < end; column++) {
    const auto along = (gman::sampleCentre(0, column, 1) - left.x) / (right.x - left.x);

    // The real per-sample visibility test: a closer opaque fragment
    // overwrites the sample, a farther one is dropped, and a partly
    // opaque one in front of the sample's opaque surface is kept for
    // the sample buffer to composite at resolve.
    const auto sample = between(left, right, along);
    samples.addFragment(column - grid.firstColumn, row - grid.firstRow, sample.z, sample.color, sample.alpha);
  }
}

// draw the scanned edges of rows firstRow to lastRow, a span from each pair of a row's intersections in order of x
void drawEdgeList(int firstRow, int lastRow, EdgeInfo* edges, SampleGrid const& grid, GMANSampleBuffer& samples) {
  for (auto row = firstRow; row <= lastRow; row++) {
    auto& edge = edges[row - firstRow];
    std::ranges::sort(edge.isect.begin(), edge.isect.begin() + edge.nisect, {}, &ScanInfo::x);

    for (auto i = 0; i + 1 < edge.nisect; i += 2) {
      drawSpan(edge.isect[i], edge.isect[i + 1], row, grid, samples);
    }
  }
}

// Scan converts the polygon's part inside one band of sample rows.
void drawBand(ScreenPolygon const& polygon, int bandFirstRow, std::array<EdgeInfo, kBandRows>& edges,
              SampleGrid const& grid, GMANSampleBuffer& samples) {
  const auto firstRow = std::max(polygon.firstRow, bandFirstRow);
  const auto lastRow = std::min(polygon.lastRow, bandFirstRow + kBandRows - 1);
  scanEdges(polygon, firstRow, lastRow, edges.data());
  drawEdgeList(firstRow, lastRow, edges.data(), grid, samples);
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
    const auto lastBand = (polygon.lastRow - grid.firstRow) / kBandRows;
    for (auto band = (polygon.firstRow - grid.firstRow) / kBandRows; band <= lastBand; band++) {
      bins[band].push_back(k);
    }
  }
}

void BandedRasterizer::drawBands() {
  gman::parallelFor(bandCount, [&](int band, int worker) {
    auto& edges = workers[worker].edges;
    for (const auto k : bins[band]) {
      drawBand(polygons[k], grid.firstRow + band * kBandRows, edges, grid, samples);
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
  // screenToRaster still returns positions in the full raster grid, so the
  // scan conversion works there and needs this rectangle's own origin to
  // bound what it draws.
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
  const auto grid = SampleGrid{viewingSys,
                               rasterOriginX * xsamples,
                               rasterOriginY * ysamples,
                               fullResX,
                               fullResY,
                               xsamples,
                               ysamples,
                               sampleWidth,
                               sampleHeight};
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
