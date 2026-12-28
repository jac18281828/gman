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
#include <cstring>
#include <deque>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "gmanattributes.h"
#include "gmanbasis.h"
#include "gmanbody.h"
#include "gmanclipedge.h"
#include "gmanclipplanes.h"
#include "gmancolor.h"
#include "gmanerror.h"
#include "gmanface.h"
#include "gmaninvertiblematrix.h"
#include "gmanlog.h"
#include "gmanmatrix4.h"
#include "gmannormal.h"
#include "gmanobject.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanpolygon.h"
#include "gmanpolygonmesh.h"
#include "gmanprimitive.h"
#include "gmanprimitivefactory.h"
#include "gmanprimitives.h"
#include "gmanrasterprimitivefactory.h"
#include "gmanreal.h"
#include "gmanshading.h"
#include "gmansurface.h"
#include "gmantexturearea.h"
#include "gmantransform.h"
#include "gmanvector.h"
#include "gmanvector4.h"
#include "gmanvertex.h"
#include "gmanviewingsystem.h"
#include "gmanviewingsysteminputs.h"
#include "ri.h"

namespace {

// The one tolerance shared by every classification below: a pure number,
// not an area, since every comparison it guards is a ratio (a cross-dot
// divided by the lengths that give it units) rather than a raw cross-dot.
// RI_EPSILON (a public interface constant with other callers, and an
// area rather than a ratio) does not apply. float carries about seven
// decimal digits, so a ratio built from two cross products, a dot and a
// division carries absolute error near 1e-7; this sits an order above
// that noise and far below any turn or offset a real polygon intends --
// 1e-6 radians is 0.00006 degrees.
const gman::Real kTriangulationTolerance = (gman::Real)1.0e-6;

// The pieces of an edge with an end at or behind the eye, where it has no length
// on screen.
constexpr int kPiecesWithoutScreenLength = 16;

// The most pieces an edge of a curved shape takes without showing whole.
constexpr int kPiecesToOverhang = 16;

// An edge's middle, along the edge and in u and v.
constexpr auto kHalfway = gman::Real{0.5};

// The bend of an edge reaches this many times as far from the straight line as
// the surface does at its middle.
constexpr auto kBendFactor = gman::Real{2};

// The points a curved shape may shade for each facet-sized area of the picture,
// the picture grown on every side by the length of kPiecesToOverhang pieces.
constexpr int kPointsPerArea = 8;

// Some triangles keep a half with a side that does not fit, however often they
// are halved. A triangle halved this often is filled as it stands.
constexpr int kMostHalvings = 2 * std::numeric_limits<gman::Real>::digits;

// Positions of a shape nearer each other than this many epsilons of gman::Real,
// times their distance, differ by rounding alone.
constexpr int kRoundingEpsilons = 4;

// The lines of the grid along u and along v; grid point (i, j) is at index
// kGridLines * i + j.
constexpr int kGridLines = gman::kParametricDiceCount + 1;

// The corners of one facet in winding order, and the facets of one polygon face
// or one shape, held as corners until it is known which are kept: a face takes
// three times the memory.
using FacetCorners = std::array<GMANVertex*, GMAN_NFACE_VERTS>;
using FacetList = std::deque<FacetCorners>;

// getRSPatchMesh's own corners: RiTextureCoordinates spans a single
// parametric surface's unit square, and a PatchMesh's sub-patches already
// share one such square end to end. getRSPatchMesh passes this identity
// mapping rather than resolving RiTextureCoordinates or "s"/"t"/"st" itself
// -- see its own comment.
const GMANTextureCoordinates kIdentityCorners = {0, 0, 1, 0, 0, 1, 1, 1};

// What the picture gives dicing: the renderer's camera, the length in pixels of
// one piece of an edge, the length no edge exceeds, the planes, in clip
// coordinates, that bound what the picture shows, the points a curved shape may
// shade, the width a vertex covers and the length, in camera space, no longer
// than which two of a shape's positions differ by rounding alone.
struct RasterProjection {
  std::unique_ptr<GMANViewingSystem> camera;
  bool perspective = true;
  gman::Real pieceLength = 1;
  gman::Real diagonal = 0;
  std::array<GMANVector4, GMANBOTTOM + 1> planes{};
  gman::Real pointBudget = 0;
  gman::SampleWidth sampleWidth;
  gman::Real roundingLength = 0;
};

// The side, in pixels, of the area one facet takes: ShadingRate, and no less
// than one sample, since a facet smaller than a sample adds nothing.
gman::Real pieceLengthFor(GMANOptions const& opt, GMANAttributes const& attr) {
  auto const& samples = opt.getPixelSamples();
  const auto sampleArea = 1 / (samples.xsamples * samples.ysamples);
  const auto rate = attr.getShadingRate();
  // A rate that is not above 0, NaN included, fails this comparison.
  return std::sqrt(rate > sampleArea ? rate : sampleArea);
}

gman::Real pointBudgetFor(gman::Real width, gman::Real height, gman::Real pieceLength) {
  const auto across = width / pieceLength + 2 * kPiecesToOverhang;
  const auto down = height / pieceLength + 2 * kPiecesToOverhang;
  return kPointsPerArea * across * down;
}

// Resolved once per primitive: all its facets have the same camera and
// ShadingRate. The camera is the renderer's own, so a cut leaves out only what
// the picture does. worldToCamera stays identity, since dicing reads
// camera-space points.
RasterProjection rasterProjectionFor(GMANOptions const& opt, GMANAttributes const& attr) {
  auto inputs = gman::resolveViewingSystemInputs(opt, gman::standardDictionary());
  // Reading "fov" by name finds one that the scene redeclared, which
  // standardDictionary()'s token misses.
  const auto fov = opt.getProjection().pl.floats(RI_FOV);
  if (!fov.empty() && fov.front() != 0) {
    inputs.fov = fov.front();
  }
  const auto perspective = inputs.projectionName != "orthographic";
  const auto diagonal = std::hypot((gman::Real)inputs.xres, (gman::Real)inputs.yres);
  auto camera = gman::makeViewingSystem(inputs, GMANMatrix4());
  const auto planes = gman::clipPlanes(*camera);
  const auto pieceLength = pieceLengthFor(opt, attr);
  const auto pointBudget =
      pointBudgetFor(static_cast<gman::Real>(inputs.xres), static_cast<gman::Real>(inputs.yres), pieceLength);
  // A vertex covers a pixel, or a piece where that is shorter.
  const auto verticesPerPixel = 1 / std::min(gman::Real{1}, pieceLength * pieceLength);
  const auto sampleWidth = gman::sampleWidth(*camera, opt, verticesPerPixel);
  return RasterProjection{std::move(camera), perspective, pieceLength, diagonal, planes, pointBudget, sampleWidth};
}

// The raster-space distance between two of project()'s own return points --
// only their x, y are meaningful (see GMANViewingSystem::project).
gman::Real rasterDistance(GMANPoint const& a, GMANPoint const& b) {
  const auto dx = a.getX() - b.getX();
  const auto dy = a.getY() - b.getY();
  return std::sqrt(dx * dx + dy * dy);
}

bool hasScreenPosition(GMANPoint const& p, RasterProjection const& dicing) {
  return !dicing.perspective || p.getZ() > 0;
}

gman::Real screenDistance(GMANPoint const& a, GMANPoint const& b, RasterProjection const& dicing) {
  return rasterDistance(dicing.camera->project(a), dicing.camera->project(b));
}

bool sameLocation(GMANPoint const& a, GMANPoint const& b) {
  return a.getX() == b.getX() && a.getY() == b.getY() && a.getZ() == b.getZ();
}

// Depth orders two positions first, so a blend from the earlier of the two
// starts at the nearer, where its rounding shows most.
template <typename T> bool locationPrecedes(gman::Point<T> const& a, gman::Point<T> const& b) {
  if (a.getZ() != b.getZ()) {
    return a.getZ() < b.getZ();
  }
  if (a.getX() != b.getX()) {
    return a.getX() < b.getX();
  }
  return a.getY() < b.getY();
}

// Whether a and b differ by rounding alone.
bool coincide(GMANPoint const& a, GMANPoint const& b, RasterProjection const& dicing) {
  return gman::magnitude(GMANVector(a, b)) <= dicing.roundingLength;
}

// The pieces of the edge a-b: one for each pieceLength of its length on screen,
// rounded up. The count depends on the two ends alone, in either order, so every
// facet that shares the edge splits it alike.
int pieceCount(GMANPoint const& a, GMANPoint const& b, RasterProjection const& dicing) {
  if (coincide(a, b, dicing)) {
    return 1;
  }
  if (!hasScreenPosition(a, dicing) || !hasScreenPosition(b, dicing)) {
    return kPiecesWithoutScreenLength;
  }
  // An edge cut to the picture is no longer than its diagonal: a greater length
  // is rounding beside the eye.
  const auto length = std::min(dicing.diagonal, screenDistance(a, b, dicing));
  return std::max(1, static_cast<int>(std::ceil(length / dicing.pieceLength)));
}

// The bilinear interpolation RiTextureCoordinates' own corner rule spells
// out: corner order (0,0), (1,0), (0,1), (1,1), the same order
// GMANTextureCoordinates' s1..t4 already carry.
gman::Real bilerpCorner(double u, double v, gman::Real c00, gman::Real c10, gman::Real c01, gman::Real c11) {
  return (gman::Real)((1.0 - u) * (1.0 - v) * c00 + u * (1.0 - v) * c10 + (1.0 - u) * v * c01 + u * v * c11);
}

// A Polygon/GeneralPolygon vertex's own "Cs" and "Os", empty where the request
// carries none and the attribute's colour or opacity applies.
struct PolygonVertexColor {
  std::optional<GMANColor> Cs;
  std::optional<GMANColor> Os;
};

// The gman::SurfacePoint at one vertex, in camera space -- this is what
// "shade per vertex and let [Gouraud interpolation] interpolate" means in
// practice: a clip-introduced vertex has no u,v of its own to shade with,
// but it does get a color, because GMANClipEdge::intersect already
// interpolates GMANVertex::color across a clipped edge (the same machinery
// wired up for the vertex alpha blend). Eye sits at the
// camera-space origin (gman::VSPerspective::ray), so the incident
// direction is just the normalized surface point. N is shadingNormal; Ng is
// faceNormal turned to N's side, as gman::hitSurfacePoint turns a ray hit's.
// The point carries own, the vertex's own "Cs" and "Os".
gman::SurfacePoint vertexSurfacePoint(GMANPoint const& location, GMANNormal const& shadingNormal,
                                      GMANNormal const& faceNormal, gman::Real u, gman::Real v, gman::Real s,
                                      gman::Real t, PolygonVertexColor const& own) {
  auto const& face = static_cast<GMANVector const&>(faceNormal);
  const auto geometric = face.dot(shadingNormal) < (gman::Real)0.0 ? -face : face;
  auto point = gman::SurfacePoint();
  point.P = location;
  point.N = shadingNormal;
  point.Ng = GMANNormal(geometric.getX(), geometric.getY(), geometric.getZ());
  point.I = GMANVector(location.getX(), location.getY(), location.getZ());
  point.I = gman::normalized(point.I).value_or(point.I);
  point.E = GMANPoint(0.0, 0.0, 0.0);
  point.u = u;
  point.v = v;
  point.s = s;
  point.t = t;
  point.Cs = own.Cs;
  point.Os = own.Os;
  return point;
}

// A shaded vertex's Oi as the alpha a vertex stores: a NaN channel reads as 1,
// an infinity as the nearer of 0 and 1 and a finite value as it is.
GMANAlpha vertexAlpha(GMANColor const& oi) {
  auto const channel = [](GMANColor::ColorSampleType v) {
    if (std::isnan(v)) {
      return GMANColor::ColorSampleType{1};
    }
    if (std::isfinite(v)) {
      return v;
    }
    return std::max<GMANColor::ColorSampleType>(std::min<GMANColor::ColorSampleType>(v, 1.0), 0.0);
  };
  return GMANAlpha(channel(oi.getRed()), channel(oi.getGreen()), channel(oi.getBlue()));
}

// The sine of the angle between a and b, judged against normal: a.cross(b)
// is an area (units of length squared); dividing by |a|*|b| turns it into
// a dimensionless quantity in [-1, 1] regardless of either vector's own
// scale, so a caller can compare it against a fixed tolerance wherever
// the geometry sits. normal must already be unit length -- the sine
// identity depends on it. A zero-length a or b would divide to NaN, which
// fails every comparison; returning 0 reads instead as the angle a
// vanishing vector cannot have a turn or a side of, which is what both
// callers below already treat a zero-length input as.
gman::Real dimensionlessCross(GMANVector a, GMANVector b, const GMANVector& normal) {
  auto lenA = gman::magnitude(a);
  auto lenB = gman::magnitude(b);
  if (lenA == (gman::Real)0.0 || lenB == (gman::Real)0.0) {
    return (gman::Real)0.0;
  }
  return a.cross(b).dot(normal) / (lenA * lenB);
}

// A ring vertex's turning direction relative to the polygon's own normal:
// positive is convex, negative reflex, zero for a collinear or duplicate
// vertex. Testing against this normal, rather than against the ring's own
// winding, keeps the result correct whichever way the ring winds --
// normal already followed that winding when Newell's method built it.
gman::Real turnOrientation(const GMANPoint& prev, const GMANPoint& cur, const GMANPoint& next,
                           const GMANVector& normal) {
  return dimensionlessCross(GMANVector(prev, cur), GMANVector(cur, next), normal);
}

// The sine of the angle between one triangle edge and the vector from
// that edge's start to p, the same dimensionless quantity turnOrientation
// returns, so a boundary case reads the same near-zero value wherever the
// triangle sits, at any scale or rotation. p that lands exactly on the
// line through the edge -- the common case for a ring vertex bridged by a
// diagonal of its own polygon -- gives exactly 0 in exact arithmetic;
// comparing that against literal 0 instead of a tolerance band lets
// rounding alone decide which side p falls on.
gman::Real sideOf(const GMANPoint& from, const GMANPoint& to, const GMANPoint& p, const GMANVector& normal) {
  return dimensionlessCross(GMANVector(from, to), GMANVector(from, p), normal);
}

// True when p lies inside or on the boundary of coplanar triangle
// (a, b, c): on the same side of every edge, judged by sideOf, so the
// test does not depend on which way the triangle happens to wind.
bool pointInTriangle(const GMANPoint& a, const GMANPoint& b, const GMANPoint& c, const GMANPoint& p,
                     const GMANVector& normal) {
  auto d0 = sideOf(a, b, p, normal);
  auto d1 = sideOf(b, c, p, normal);
  auto d2 = sideOf(c, a, p, normal);
  auto hasNeg = d0 < -kTriangulationTolerance || d1 < -kTriangulationTolerance || d2 < -kTriangulationTolerance;
  auto hasPos = d0 > kTriangulationTolerance || d1 > kTriangulationTolerance || d2 > kTriangulationTolerance;
  return !(hasNeg && hasPos);
}

// The position in remaining to clip next: the first whose own orient is
// non-reflex and either degenerate (a zero-area "ear" needs no containment
// test -- clipping it changes neither the polygon's shape nor its area, and
// skipping the test is what keeps a run of such vertices from stalling the
// caller's loop) or whose own candidate triangle holds no vertex of reflex
// besides its own three corners. Falls back to the position holding the
// largest orient when no candidate qualifies -- only reachable from
// malformed (self-intersecting) input, since a simple polygon always has a
// true ear; clipping the least-reflex candidate anyway degrades rather than
// hangs.
//
// Only a reflex vertex can lie inside a convex ear's triangle -- a
// standard property of simple polygons -- so each candidate's containment
// test runs against reflex alone, not every remaining position.
std::size_t findEar(std::vector<GMANPoint> const& ring, std::vector<int> const& remaining,
                    std::vector<gman::Real> const& orient, std::vector<int> const& reflex, GMANVector const& normal) {
  const auto m = remaining.size();
  auto fallbackAt = std::size_t{0};
  auto fallbackOrient = orient[0];
  for (auto i = std::size_t{0}; i < m; i++) {
    if (orient[i] > fallbackOrient) {
      fallbackOrient = orient[i];
      fallbackAt = i;
    }
    if (orient[i] < -kTriangulationTolerance) {
      continue; // a reflex vertex is no ear
    }
    const auto iPrev = remaining[(i + m - 1) % m];
    const auto iCur = remaining[i];
    const auto iNext = remaining[(i + 1) % m];

    auto degenerate = orient[i] <= kTriangulationTolerance;
    auto containsReflex = false;
    for (auto it = reflex.begin(); !degenerate && !containsReflex && it != reflex.end(); ++it) {
      auto idx = *it;
      if (idx == iPrev || idx == iCur || idx == iNext) {
        continue;
      }
      containsReflex = pointInTriangle(ring[iPrev], ring[iCur], ring[iNext], ring[idx], normal);
    }
    if (degenerate || !containsReflex) {
      return i;
    }
  }
  return fallbackAt;
}

// Ear clipping over a vertex ring: triangulates any simple planar polygon,
// concave included, into exactly ring.size() - 2 triangles. GeneralPolygon
// bridges each hole into the outer loop (bridgeHoles) and hands the
// combined ring to this same function, so it takes points and a normal
// rather than assuming any particular caller's vertex storage; the
// returned triples index into that same ring. Each pass computes every
// remaining position's own orientation and reflex set, then findEar picks
// the position to clip.
std::vector<std::array<int, 3>> triangulateEarClipping(const std::vector<GMANPoint>& ring, const GMANVector& normal) {
  auto triangles = std::vector<std::array<int, 3>>();
  const auto n = (int)ring.size();
  if (n < 3) {
    return triangles;
  }
  triangles.reserve(n - 2);

  auto remaining = std::vector<int>(n);
  for (auto i = 0; i < n; i++) {
    remaining[i] = i;
  }

  for (auto m = remaining.size(); m > 3; m = remaining.size()) {
    auto reflex = std::vector<int>();
    auto orient = std::vector<gman::Real>(m);
    for (auto i = std::size_t{0}; i < m; i++) {
      const auto iPrev = remaining[(i + m - 1) % m];
      const auto iCur = remaining[i];
      const auto iNext = remaining[(i + 1) % m];
      orient[i] = turnOrientation(ring[iPrev], ring[iCur], ring[iNext], normal);
      if (orient[i] < -kTriangulationTolerance) {
        reflex.push_back(iCur);
      }
    }

    const auto clipAt = findEar(ring, remaining, orient, reflex, normal);

    const auto iPrev = remaining[(clipAt + m - 1) % m];
    const auto iCur = remaining[clipAt];
    const auto iNext = remaining[(clipAt + 1) % m];
    triangles.push_back({iPrev, iCur, iNext});
    remaining.erase(remaining.begin() + clipAt);
  }

  triangles.push_back({remaining[0], remaining[1], remaining[2]});
  return triangles;
}

// A Polygon/GeneralPolygon vertex's u, v, s and t. u and v are its
// object-space x, y unconditionally -- the RISpec gives a non-parametric
// primitive's surface parameters as its own x, y, with no override -- and s,
// t default to that same x, y and take the highest-precedence varying value
// supplied instead: "st" first, then "s"/"t" each overriding only its own
// component. RiTextureCoordinates does not apply to a polygon (RISpec 3.2);
// getRSPolygonMesh ignores it.
struct PolygonVertexTexCoord {
  gman::Real u, v, s, t;
};

// p is the vertex's own flat "P" array (3 floats per vertex, object space,
// before the CTM); nverts is also "s"/"t"/"st"'s own declared length, so
// index i reads the same vertex from every one of them. s and t come from
// polygonTexCoords, gman's one s/t rule.
std::vector<PolygonVertexTexCoord> resolvePolygonTextureCoordinates(GMANParameterList const& pl, int nverts,
                                                                    gman::Real const* p) {
  const auto st = gman::polygonTexCoords(pl, p, (std::size_t)nverts);

  auto coords = std::vector<PolygonVertexTexCoord>(nverts);
  for (auto i = 0; i < nverts; i++) {
    coords[i] = {p[3 * i], p[3 * i + 1], st[i].first, st[i].second};
  }
  return coords;
}

// Shades vertex at its own stored location (the caller sets that first)
// with shadingNormal, faceNormal, (u, v, s, t) and own, its own "Cs" and "Os",
// through vertexSurfacePoint and gman::shade. Stores only the result's Ci and
// Oi (as a GMANAlpha).
void shadeVertex(GMANVertex& vertex, GMANNormal const& shadingNormal, GMANNormal const& faceNormal, gman::Real u,
                 gman::Real v, gman::Real s, gman::Real t, PolygonVertexColor const& own,
                 gman::Appearance const& appearance, GMANMatrix4 const& cameraToWorld) {
  const auto point = vertexSurfacePoint(vertex.getLocation(), shadingNormal, faceNormal, u, v, s, t, own);
  const auto shading = gman::shade(appearance, point, cameraToWorld);
  vertex.setColor(shading.Ci);
  vertex.setAlpha(vertexAlpha(shading.Oi));
}

GMANNormal shadingNormalOf(GMANVector blend, GMANNormal const& faceNormal) {
  const auto magnitude = gman::magnitude(blend);
  if (!(magnitude > (gman::Real)0.0) || !std::isfinite(magnitude)) {
    return faceNormal;
  }
  const auto unit = blend / magnitude;
  return GMANNormal(unit.getX(), unit.getY(), unit.getZ());
}

// Adds to surface a face over each of facets, in order, with its normal, RiSides
// and RiOrientation.
void addFaces(GMANSurface& surface, FacetList const& facets, int sides, RtToken orientation) {
  for (auto corners : facets) {
    auto face = gman::make<GMANFace>(corners.data(), &surface);
    face->calcNormal();
    face->setSides(sides);
    face->setOrientation(orientation);
    surface.addFace(std::move(face));
  }
}

// Hands every vertex in vertices to object, in order, leaving vertices empty
// owners.
void adoptVertices(GMANObject& object, std::vector<gman::Owned<GMANVertex>>& vertices) {
  for (auto& vertex : vertices) {
    object.addVertex(std::move(vertex));
  }
}

// A point of a polygon: its camera-space position, the values a shader reads
// there, the blend of the corners' "N", unnormalised until the point is shaded,
// and the vertex shaded at it, if any.
struct DicePoint {
  GMANPoint P{0, 0, 0};
  PolygonVertexTexCoord tc{};
  PolygonVertexColor own;
  GMANVector normal{0, 0, 0};
  GMANVertex* vertex = nullptr;
};

using DiceRow = std::vector<DicePoint>;
using DiceTriangle = std::array<DicePoint, 3>;
// The corners of a grid cell in winding order.
using DiceCell = std::array<DicePoint, 4>;

// lo + (hi - lo) * along, so a value equal at both ends stays exact. std::fma
// fixes the rounding whatever the compiler contracts.
template <typename T> T valueBetween(T lo, T hi, T along) { return std::fma(hi - lo, along, lo); }

template <typename T> gman::Point<T> positionBetween(gman::Point<T> const& lo, gman::Point<T> const& hi, T along) {
  return gman::Point<T>(valueBetween(lo.getX(), hi.getX(), along), valueBetween(lo.getY(), hi.getY(), along),
                        valueBetween(lo.getZ(), hi.getZ(), along));
}

std::optional<GMANColor> colorBetween(std::optional<GMANColor> const& lo, std::optional<GMANColor> const& hi,
                                      gman::Real along) {
  if (!lo || !hi) {
    return std::nullopt;
  }
  return GMANColor(valueBetween(lo->getRed(), hi->getRed(), along), valueBetween(lo->getGreen(), hi->getGreen(), along),
                   valueBetween(lo->getBlue(), hi->getBlue(), along));
}

// The unshaded point the fraction along of the way from lo to hi.
DicePoint blendedPoint(DicePoint const& lo, DicePoint const& hi, gman::Real along) {
  const auto blend = [along](gman::Real a, gman::Real b) { return valueBetween(a, b, along); };
  auto point = DicePoint();
  point.P = positionBetween(lo.P, hi.P, along);
  point.tc = {blend(lo.tc.u, hi.tc.u), blend(lo.tc.v, hi.tc.v), blend(lo.tc.s, hi.tc.s), blend(lo.tc.t, hi.tc.t)};
  point.own = {colorBetween(lo.own.Cs, hi.own.Cs, along), colorBetween(lo.own.Os, hi.own.Os, along)};
  point.normal = GMANVector(blend(lo.normal.getX(), hi.normal.getX()), blend(lo.normal.getY(), hi.normal.getY()),
                            blend(lo.normal.getZ(), hi.normal.getZ()));
  return point;
}

// The fraction of the way in space from a to b that shows at the fraction shown
// of the way on screen. A perspective divides by the depth, so pieces equal on
// screen are shorter in space at the near end. An end without a screen position
// leaves them equal in space.
gman::Real fractionInSpace(GMANPoint const& a, GMANPoint const& b, gman::Real shown, RasterProjection const& dicing) {
  if (!dicing.perspective || !hasScreenPosition(a, dicing) || !hasScreenPosition(b, dicing)) {
    return shown;
  }
  const auto towardB = shown * a.getZ();
  return towardB / (towardB + (1 - shown) * b.getZ());
}

// The k-th of count points that divide the way from a to b evenly on screen.
// The ends are taken in the order of their positions, so two facets that walk
// an edge in opposite directions get the same bits. A Shading gives the point
// between two others and shades it.
template <typename Shading>
DicePoint dividingPoint(DicePoint const& a, DicePoint const& b, int k, int count, RasterProjection const& dicing,
                        Shading const& shading) {
  const auto reversed = locationPrecedes(b.P, a.P);
  auto const& lo = reversed ? b : a;
  auto const& hi = reversed ? a : b;
  const auto shown = static_cast<gman::Real>(reversed ? count - k : k) / static_cast<gman::Real>(count);
  return shading.between(lo, hi, fractionInSpace(lo.P, hi.P, shown, dicing));
}

using WidePoint = gman::Point<gman::WideReal>;

// A corner of the outline a triangle is cut to. position stays wide through all
// the cuts and point.P holds it rounded: a position rounded between cuts passes
// the rounding of a far point on to a near one.
struct OutlinePoint {
  WidePoint position;
  DicePoint point;
};

using Outline = std::vector<OutlinePoint>;

// How far inside plane p lies, negative outside, in the precision of p. In
// gman::Real it is the value GMANClipEdge::isInside tests.
template <typename T>
T planeDistance(GMANVector4 const& plane, gman::Point<T> const& p, RasterProjection const& dicing) {
  const auto normal = gman::Vector4<T>(plane.getX(), plane.getY(), plane.getZ(), plane.getW());
  return normal.dot(gman::Vector4<T>::projTransform(p, dicing.camera->getProjMatrix()));
}

// Where the way from a to b, whose ends lie on opposite sides, crosses plane.
OutlinePoint crossingPoint(OutlinePoint const& a, OutlinePoint const& b, GMANVector4 const& plane,
                           RasterProjection const& dicing) {
  const auto reversed = locationPrecedes(b.position, a.position);
  auto const& lo = reversed ? b : a;
  auto const& hi = reversed ? a : b;
  const auto atLo = planeDistance(plane, lo.position, dicing);
  const auto atHi = planeDistance(plane, hi.position, dicing);
  // The sides are read in gman::Real. Where gman::WideReal finds the two ends
  // level, the crossing is lo.
  const auto gap = atLo - atHi;
  const auto along = gap != 0 ? std::clamp(atLo / gap, gman::WideReal{0}, gman::WideReal{1}) : gman::WideReal{0};
  const auto position = positionBetween(lo.position, hi.position, along);
  auto point = blendedPoint(lo.point, hi.point, static_cast<gman::Real>(along));
  point.P = GMANPoint(static_cast<gman::Real>(position.getX()), static_cast<gman::Real>(position.getY()),
                      static_cast<gman::Real>(position.getZ()));
  return {position, std::move(point)};
}

// The part of a convex outline inside plane, by Sutherland-Hodgman.
Outline cutBy(GMANVector4 const& plane, Outline outline, RasterProjection const& dicing) {
  const auto inside = [&](OutlinePoint const& corner) { return planeDistance(plane, corner.point.P, dicing) >= 0; };
  if (std::ranges::all_of(outline, inside)) {
    return outline;
  }
  auto kept = Outline();
  for (auto i = std::size_t{0}; i < outline.size(); i++) {
    auto const& a = outline[i];
    auto const& b = outline[(i + 1) % outline.size()];
    if (inside(a)) {
      kept.push_back(a);
    }
    if (inside(a) != inside(b)) {
      kept.push_back(crossingPoint(a, b, plane, dicing));
    }
  }
  return kept;
}

// The outline of what the picture shows of a triangle, wound as the triangle is.
DiceRow shownPart(std::array<DicePoint, 3> const& triangle, RasterProjection const& dicing) {
  auto outline = Outline();
  for (auto const& point : triangle) {
    outline.push_back({WidePoint(point.P.getX(), point.P.getY(), point.P.getZ()), point});
  }
  for (auto const& plane : dicing.planes) {
    outline = cutBy(plane, std::move(outline), dicing);
  }
  auto shown = DiceRow();
  shown.reserve(outline.size());
  for (auto& corner : outline) {
    shown.push_back(std::move(corner.point));
  }
  return shown;
}

// Two steps along a surface, which give the area a texture is averaged over.
struct TextureSteps {
  gman::TextureStep u;
  gman::TextureStep v;
};

gman::TextureStep stepBetween(DicePoint const& a, DicePoint const& b) {
  return {GMANVector(a.P, b.P), b.tc.s - a.tc.s, b.tc.t - a.tc.t};
}

// The two edges of the triangle a, b, c from a.
TextureSteps edgeSteps(DicePoint const& a, DicePoint const& b, DicePoint const& c) {
  return {stepBetween(a, b), stepBetween(a, c)};
}

// What shades the points of one face. vertices owns each vertex made, and steps
// are those of the face where the points lie.
struct FaceShading {
  GMANNormal const& faceNormal;
  gman::Appearance const& appearance;
  GMANMatrix4 const& cameraToWorld;
  std::vector<gman::Owned<GMANVertex>>& vertices;
  RasterProjection const& dicing;
  TextureSteps steps;

  DicePoint between(DicePoint const& lo, DicePoint const& hi, gman::Real along) const {
    return blendedPoint(lo, hi, along);
  }

  // A polygon has no budget.
  static bool isSpent(RasterProjection const& /*dicing*/) { return false; }

  // What the vertex at p covers.
  gman::TextureArea areaAt(GMANPoint const& p) const {
    const auto seenAlong = dicing.perspective ? GMANVector(p) : GMANVector(0, 0, 1);
    return {steps.u, steps.v, seenAlong, dicing.sampleWidth.at(p.getZ())};
  }

  void shade(DicePoint& point) const {
    auto vertex = gman::make<GMANVertex>();
    vertex->setLocation(point.P);
    vertex->setNormal(faceNormal);
    const auto area = areaAt(point.P);
    const auto areaScope = gman::TextureAreaScope(&area);
    shadeVertex(*vertex, shadingNormalOf(point.normal, faceNormal), faceNormal, point.tc.u, point.tc.v, point.tc.s,
                point.tc.t, point.own, appearance, cameraToWorld);
    point.vertex = vertex.get();
    vertices.push_back(std::move(vertex));
  }
};

// a, the shaded points that divide the way to b into its pieces, and b. A row
// takes no point once its shading is spent, since its shape is then dropped.
template <typename Shading>
DiceRow dicedRow(DicePoint const& a, DicePoint const& b, RasterProjection const& dicing, Shading const& shading) {
  const auto count = pieceCount(a.P, b.P, dicing);
  auto row = DiceRow();
  row.reserve(static_cast<std::size_t>(count) + 1);
  row.push_back(a);
  for (auto k = 1; k < count && !shading.isSpent(dicing); k++) {
    auto point = dividingPoint(a, b, k, count, dicing, shading);
    shading.shade(point);
    row.push_back(std::move(point));
  }
  row.push_back(b);
  return row;
}

bool atOnePosition(GMANVertex const* a, GMANVertex const* b) {
  return sameLocation(a->getLocation(), b->getLocation());
}

// Twice the area of the triangle a, b, c.
gman::Real doubleArea(GMANVertex const* a, GMANVertex const* b, GMANVertex const* c) {
  auto ab = GMANVector(a->getLocation(), b->getLocation());
  return gman::magnitude(ab.cross(GMANVector(a->getLocation(), c->getLocation())));
}

// Takes the facets that dicing makes.
struct FacetSink {
  FacetList& facets;

  // A face over four corners in winding order. Neighbouring corners at one
  // position leave a triangle, or nothing.
  void add(FacetCorners corners) const {
    auto end = std::unique(corners.begin(), corners.end(), atOnePosition);
    if (end - corners.begin() > 1 && atOnePosition(*(end - 1), corners.front())) {
      --end;
    }
    if (end - corners.begin() < 3) {
      return;
    }
    std::fill(end, corners.end(), *(end - 1));
    // GMANFace::calcNormal reads the first three corners, so they span the
    // larger of the two triangles.
    if (doubleArea(corners[0], corners[1], corners[2]) < doubleArea(corners[2], corners[3], corners[0])) {
      std::ranges::rotate(corners, corners.begin() + 2);
    }
    facets.push_back(corners);
  }
};

// The number of n divisions due by the k-th of steps, for k from 0 to steps and
// n no more than steps: each division from 0 to n comes up, in order.
std::size_t divisionsDue(std::size_t k, std::size_t steps, std::size_t n) { return (k * n + steps - 1) / steps; }

// The facets between two rows that run the same way: four-cornered ones, and a
// triangle where the row of fewer pieces repeats a point. A Point has a shaded
// vertex.
template <typename Point>
void addBand(std::vector<Point> const& inner, std::vector<Point> const& outer, FacetSink const& sink) {
  const auto innerPieces = inner.size() - 1;
  const auto outerPieces = outer.size() - 1;
  const auto steps = std::max(innerPieces, outerPieces);
  for (auto k = std::size_t{0}; k < steps; k++) {
    sink.add({outer[divisionsDue(k, steps, outerPieces)].vertex, outer[divisionsDue(k + 1, steps, outerPieces)].vertex,
              inner[divisionsDue(k + 1, steps, innerPieces)].vertex,
              inner[divisionsDue(k, steps, innerPieces)].vertex});
  }
}

// The facets between the rows first and last, in rows from the side left to the
// side right. left and right run from the ends of first to the ends of last.
template <typename Point, typename MakeRow>
void addRowsBetween(std::vector<Point> first, std::vector<Point> const& left, std::vector<Point> const& right,
                    std::vector<Point> const& last, MakeRow const& makeRow, FacetSink const& sink) {
  const auto steps = std::max(left.size(), right.size()) - 1;
  for (auto k = std::size_t{1}; k < steps; k++) {
    auto row = makeRow(left[divisionsDue(k, steps, left.size() - 1)], right[divisionsDue(k, steps, right.size() - 1)]);
    addBand(first, row, sink);
    first = std::move(row);
  }
  addBand(first, last, sink);
}

// The facets of a triangle whose sides run head to tail: rows along its side of
// fewest pieces, one at each piece of the longer of the other two. makeRow(a, b)
// gives the shaded row from a to b.
template <typename Point, typename MakeRow>
void addRows(std::array<std::vector<Point>, 3> sides, MakeRow const& makeRow, FacetSink const& sink) {
  const auto pieces = [](std::vector<Point> const& side) { return side.size() - 1; };
  const auto shortest = std::ranges::min_element(sides, {}, pieces) - sides.begin();
  auto const& last = sides[shortest];
  auto const& left = sides[(shortest + 2) % 3];
  auto& right = sides[(shortest + 1) % 3];
  std::ranges::reverse(right);

  // left and right now run from the corner opposite last to its two ends.
  addRowsBetween(std::vector<Point>{left.front()}, left, right, last, makeRow, sink);
}

// Whether the pieces of a triangle's sides make the corner opposite the longest
// one wider than a right angle.
bool isObtuse(std::size_t longest, std::size_t second, std::size_t third) {
  return longest * longest > second * second + third * third;
}

// The facets of a triangle whose sides run head to tail. An obtuse one is first
// cut in two, from its widest corner to the division of the opposite side nearest
// on screen, since rows across a flat triangle are nearly as long as it is. A
// Point also has a position P.
template <typename Point, typename MakeRow>
void addTriangleFacets(std::array<std::vector<Point>, 3> sides, RasterProjection const& dicing, MakeRow const& makeRow,
                       FacetSink const& sink) {
  const auto pieces = [](std::vector<Point> const& side) { return side.size() - 1; };
  const auto longest = std::ranges::max_element(sides, {}, pieces) - sides.begin();
  auto const& base = sides[longest];
  auto const& next = sides[(longest + 1) % 3];
  auto const& previous = sides[(longest + 2) % 3];
  auto const& apex = previous.front();

  const auto onScreen = [&dicing](Point const& point) { return hasScreenPosition(point.P, dicing); };
  if (!isObtuse(pieces(base), pieces(next), pieces(previous)) || !onScreen(apex) || !onScreen(base.front()) ||
      !onScreen(base.back())) {
    addRows(std::move(sides), makeRow, sink);
    return;
  }

  const auto foot = std::ranges::min_element(base.begin() + 1, base.end() - 1, {}, [&](Point const& point) {
    return screenDistance(apex.P, point.P, dicing);
  });
  auto height = makeRow(*foot, apex);
  addRows<Point>({std::vector<Point>(base.begin(), foot + 1), height, previous}, makeRow, sink);
  std::ranges::reverse(height);
  addRows<Point>({std::vector<Point>(foot, base.end()), next, std::move(height)}, makeRow, sink);
}

// Dices what the picture shows of one triangle: cuts it to the picture, shades
// the points of the cut, fans the outline from its first point and fills each
// triangle of the fan.
void diceTriangle(std::array<DicePoint, 3> const& triangle, RasterProjection const& dicing, FaceShading shading,
                  FacetSink const& sink) {
  shading.steps = edgeSteps(triangle[0], triangle[1], triangle[2]);
  auto outline = shownPart(triangle, dicing);
  for (auto& point : outline) {
    if (point.vertex == nullptr) {
      shading.shade(point);
    }
  }
  const auto makeRow = [&](DicePoint const& a, DicePoint const& b) { return dicedRow(a, b, dicing, shading); };
  for (auto i = std::size_t{2}; i < outline.size(); i++) {
    auto const& first = outline.front();
    auto const& second = outline[i - 1];
    auto const& third = outline[i];
    addTriangleFacets<DicePoint>({makeRow(first, second), makeRow(second, third), makeRow(third, first)}, dicing,
                                 makeRow, sink);
  }
}

// One polygon face's own body and vertices, built apart from the mesh and
// handed on by value. body owns its surface, which owns the face's facets;
// vertices owns every vertex those facets borrow as corners. appendFace moves
// both into the mesh's object.
struct FaceNodes {
  std::vector<gman::Owned<GMANVertex>> vertices;
  gman::Owned<GMANBody> body;
};

// The steps of each corner: two edges of the largest of the triangles of ring
// that hold it. Ear clipping cuts triangles without area from collinear
// corners, and rounding would give one a wild texture area.
std::vector<TextureSteps> cornerSteps(std::vector<DicePoint> const& corners, std::vector<int> const& ring,
                                      std::vector<std::array<int, 3>> const& triangles) {
  auto steps = std::vector<TextureSteps>(corners.size());
  auto largest = std::vector<gman::Real>(corners.size(), 0);
  for (auto const& tri : triangles) {
    const auto edges = edgeSteps(corners[ring[tri[0]]], corners[ring[tri[1]]], corners[ring[tri[2]]]);
    const auto doubleSize = gman::magnitude(edges.u.P.cross(edges.v.P));
    for (const auto at : tri) {
      const auto corner = ring[at];
      if (doubleSize > largest[corner]) {
        largest[corner] = doubleSize;
        steps[corner] = edges;
      }
    }
  }
  return steps;
}

// buildFace's own tail, one face at a time: one shaded GMANVertex per entry in
// vertexLocations, triangulated over ring (which may repeat an entry at a bridge
// -- triangulateEarClipping's own comment already covers the resulting duplicate
// position and zero-area corner), each ear-clipped triangle then cut to the
// picture and diced (diceTriangle). Two triangles that share an edge, the
// diagonal of one polygon or the edge between two faces, divide it alike. ring
// indexes vertexLocations rather than a face's own vertex array, so the two ring
// slots a bridge duplicates share one GMANVertex and one shaded colour instead
// of splitting the surface. texCoords is index-aligned with vertexLocations, not
// with ring. vertexColors, index-aligned the same way, holds each vertex's own
// "Cs" and "Os". vertexNormals, index-aligned the same way, holds each vertex's
// own "N" and shades it; empty, every vertex shades with normalVec. Returns the
// face's body and its vertices, as FaceNodes; a face the picture does not show
// has a body without facets.
FaceNodes buildPolygonObject(std::vector<GMANPoint> const& vertexLocations, std::vector<int> const& ring,
                             GMANVector const& normalVec, int sides, RtToken orientation,
                             gman::Appearance const& appearance, GMANMatrix4 const& cameraToWorld,
                             std::vector<PolygonVertexTexCoord> const& texCoords,
                             std::vector<PolygonVertexColor> const& vertexColors,
                             std::vector<GMANVector> const& vertexNormals, RasterProjection const& dicing) {
  const auto normal = GMANNormal(normalVec.getX(), normalVec.getY(), normalVec.getZ());

  auto body = gman::make<GMANBody>(GMANColor(), GMANColor());
  auto* surface = body->addSurface(gman::make<GMANSurface>(body.get()));

  auto vertices = std::vector<gman::Owned<GMANVertex>>();
  auto shading = FaceShading{normal, appearance, cameraToWorld, vertices, dicing, {}};
  auto corners = std::vector<DicePoint>(vertexLocations.size());
  for (auto i = std::size_t{0}; i < corners.size(); i++) {
    const auto cornerNormal = vertexNormals.empty() ? GMANVector(0, 0, 0) : vertexNormals[i];
    corners[i] = {vertexLocations[i], texCoords[i], vertexColors[i], cornerNormal};
  }

  auto ringPoints = std::vector<GMANPoint>(ring.size());
  for (auto i = std::size_t{0}; i < ring.size(); i++) {
    ringPoints[i] = vertexLocations[ring[i]];
  }

  const auto triangles = triangulateEarClipping(ringPoints, normalVec);
  const auto steps = cornerSteps(corners, ring, triangles);
  for (auto i = std::size_t{0}; i < corners.size(); i++) {
    shading.steps = steps[i];
    shading.shade(corners[i]);
  }

  auto facets = FacetList();
  const auto sink = FacetSink{facets};
  for (auto const& tri : triangles) {
    diceTriangle({corners[ring[tri[0]]], corners[ring[tri[1]]], corners[ring[tri[2]]]}, dicing, shading, sink);
  }
  addFaces(*surface, facets, sides, orientation);

  return FaceNodes{std::move(vertices), std::move(body)};
}

// Whether the ray from ring vertex v toward target enters the ring's
// interior, given v's own incoming (prev->v) and outgoing (v->next) edges.
// A convex v (interior angle < 180) puts the interior wedge in the
// intersection of both edges' left half-planes; a reflex v (interior angle
// > 180) puts it in their union -- the same duality pointInTriangle's own
// AND/OR split needs for a bounded triangle rather than an open wedge.
// bridgeHoles' own use: which of a bridge vertex's two ring occurrences to
// bridge to, since only one has the hole's rightmost vertex inside its
// wedge.
bool inInteriorWedge(const GMANPoint& v, const GMANPoint& prev, const GMANPoint& next, const GMANPoint& target,
                     const GMANVector& normal) {
  auto convex = turnOrientation(prev, v, next, normal) > -kTriangulationTolerance;
  auto leftOfIncoming = sideOf(prev, v, target, normal) > -kTriangulationTolerance;
  auto leftOfOutgoing = sideOf(v, next, target, normal) > -kTriangulationTolerance;
  return convex ? (leftOfIncoming && leftOfOutgoing) : (leftOfIncoming || leftOfOutgoing);
}

// The outer loop's own (u, v) frame every bridging computation below is
// judged in: origin the outer loop's own first vertex, vDir = normal x
// uDir -- outerFrame's own comment covers how uDir is chosen. projU and
// projV give a point's own coordinate along each axis, measured from
// origin -- so the bridges a rotated or rescaled placement of the same
// polygon produces are the same bridges, not an artifact of whichever way
// a fixed world axis happened to point.
struct PlanarFrame {
  GMANPoint origin;
  GMANVector uDir;
  GMANVector vDir;
  gman::Real projU(GMANPoint const& pt) const { return GMANVector(origin, pt).dot(uDir); }
  gman::Real projV(GMANPoint const& pt) const { return GMANVector(origin, pt).dot(vDir); }
};

// A hole's own points stay in "P" order until it is actually bridged (see
// spliceHole): assigning ids and appending to vertexPositions before
// knowing whether the hole's ray meets the ring at all would strand an
// unused GMANVertex for a dropped hole -- one no triangle ever references,
// failing the coverage property every kept vertex must satisfy.
struct Hole {
  std::vector<GMANPoint> points;
  std::vector<int> slots;
  bool reversed;
  int rightmostLocal;
  gman::Real rightmostU;
  int loopIndex;
};

// The outer loop's own frame: uDir is the first edge of non-zero length, so
// the frame rotates with the polygon rather than sitting on a fixed world
// axis a rotated placement would then bridge differently. The longest edge
// seen is kept as a fallback only for an outer loop whose every edge falls
// under the tolerance floor relative to its own bounding box --
// unreachable once the caller's own degeneracy guard has passed, since
// that guard already requires a non-negligible area, but cheap insurance
// against a zero uDir all the same.
PlanarFrame outerFrame(std::vector<GMANPoint> const& outer, GMANVector const& normalVec, gman::Real outerBboxSide) {
  auto uDir = GMANVector();
  auto foundEdge = false;
  auto longestEdge = (gman::Real)0.0;
  for (auto i = std::size_t{0}; i < outer.size() && !foundEdge; i++) {
    auto edge = GMANVector(outer[i], outer[(i + 1) % outer.size()]);
    auto len = gman::magnitude(edge);
    if (len > kTriangulationTolerance * outerBboxSide) {
      uDir = edge / len;
      foundEdge = true;
    } else if (len > longestEdge) {
      longestEdge = len;
      uDir = edge;
    }
  }
  if (!foundEdge && longestEdge > (gman::Real)0.0) {
    uDir = uDir / longestEdge;
  }
  auto vDir = normalVec.cross(uDir);
  return PlanarFrame{outer[0], uDir, vDir};
}

// One Hole for each loop after loops[0] that gman::isDegeneratePolygon
// does not reject, sorted by descending rightmostU (rule 1: a ray cast
// from a not-yet-bridged hole's rightmost vertex then meets only the
// boundary or a hole already bridged, since every hole still to come lies
// at or left of that vertex), ties by ascending loopIndex.
std::vector<Hole> collectHoles(std::vector<std::vector<GMANPoint>> const& loops,
                               std::vector<std::vector<int>> const& loopSlots, GMANVector const& normalVec,
                               PlanarFrame const& frame) {
  auto holes = std::vector<Hole>();

  for (auto loopIndex = std::size_t{1}; loopIndex < loops.size(); loopIndex++) {
    auto const& loop = loops[loopIndex];
    if (gman::isDegeneratePolygon(loop)) {
      continue; // too few points, or degenerate against its own extent: dropped
    }
    auto holeNewell = gman::newellNormal(loop);

    auto hole = Hole();
    hole.loopIndex = (int)loopIndex;
    hole.points = loop;
    hole.slots = loopSlots[loopIndex];
    // A hole wound the same way as the outer loop would add its area
    // instead of removing it; reversing its traversal order in spliceHole
    // is what turns the bridge into a cut.
    hole.reversed = holeNewell.dot(normalVec) > (gman::Real)0.0;

    hole.rightmostLocal = 0;
    hole.rightmostU = frame.projU(loop[0]);
    for (auto j = std::size_t{1}; j < loop.size(); j++) {
      auto u = frame.projU(loop[j]);
      if (u > hole.rightmostU) {
        hole.rightmostU = u;
        hole.rightmostLocal = (int)j;
      }
    }
    holes.push_back(hole);
  }

  std::sort(holes.begin(), holes.end(), [](const Hole& a, const Hole& b) {
    if (a.rightmostU != b.rightmostU) {
      return a.rightmostU > b.rightmostU;
    }
    return a.loopIndex < b.loopIndex;
  });
  return holes;
}

// Rule 2: the ring position e whose edge, ring[e] to ring[(e + 1) %
// size], the +u ray from m crosses nearest -- the smallest u strictly
// greater than m's own. -1 when the ray crosses no ring edge.
int nearestCrossedEdge(std::vector<GMANPoint> const& vertexPositions, std::vector<int> const& ring,
                       PlanarFrame const& frame, GMANPoint const& m) {
  const auto mu = frame.projU(m);
  const auto mv = frame.projV(m);
  auto edgeStart = -1;
  auto nearestU = gman::Real{0};
  const auto ringSize = (int)ring.size();
  for (auto e = 0; e < ringSize; e++) {
    auto const& a = vertexPositions[ring[e]];
    auto const& b = vertexPositions[ring[(e + 1) % ringSize]];
    const auto av = frame.projV(a);
    const auto bv = frame.projV(b);
    if ((av > mv) == (bv > mv)) {
      continue; // does not cross the ray's line
    }
    const auto au = frame.projU(a);
    const auto bu = frame.projU(b);
    auto crossU = au + (mv - av) / (bv - av) * (bu - au);
    if (crossU <= mu) {
      continue; // behind the ray's origin
    }
    if (edgeStart < 0 || crossU < nearestU) {
      edgeStart = e;
      nearestU = crossU;
    }
  }
  return edgeStart;
}

// The vertex id, an index into vertexPositions, that m bridges to, given
// the ring edge (edgeStart) its +u ray crosses. When the crossing point
// lies within kTriangulationTolerance * outerBboxSide of that edge's
// start, then of its end, that endpoint. Otherwise the reflex ring vertex
// inside triangle (m, crossing point, P) -- the crossed edge's own
// endpoints excluded -- with the largest cosine to uDir, the nearer on an
// equal cosine: bridging straight to P past such a vertex would cross it.
// Otherwise P itself: the crossed edge's endpoint with the larger u, the
// end on a tie.
int chooseBridgeTarget(std::vector<GMANPoint> const& vertexPositions, std::vector<int> const& ring, int edgeStart,
                       GMANPoint const& m, PlanarFrame const& frame, GMANVector const& normalVec,
                       gman::Real outerBboxSide) {
  const auto ringSize = (int)ring.size();
  const auto aId = ring[edgeStart];
  const auto bId = ring[(edgeStart + 1) % ringSize];
  auto const& a = vertexPositions[aId];
  auto const& b = vertexPositions[bId];
  const auto pId = (frame.projU(a) > frame.projU(b)) ? aId : bId;
  const auto mv = frame.projV(m);
  const auto tParam = (mv - frame.projV(a)) / (frame.projV(b) - frame.projV(a));
  const auto iPoint = a + (GMANPoint)(GMANVector(a, b) * tParam);

  const auto coincideTol = kTriangulationTolerance * outerBboxSide;
  auto distToA = GMANVector(iPoint, a);
  auto distToB = GMANVector(iPoint, b);
  if (gman::magnitude(distToA) <= coincideTol) {
    return aId;
  }
  if (gman::magnitude(distToB) <= coincideTol) {
    return bId;
  }

  auto const& pPoint = vertexPositions[pId];
  auto best = -1;
  auto bestCos = gman::Real{0};
  auto bestDist = gman::Real{0};
  for (auto e = 0; e < ringSize; e++) {
    auto vId = ring[e];
    if (vId == aId || vId == bId) {
      continue; // the crossed edge's own endpoints, already considered
    }
    auto const& v = vertexPositions[vId];
    auto const& prev = vertexPositions[ring[(e + ringSize - 1) % ringSize]];
    auto const& next = vertexPositions[ring[(e + 1) % ringSize]];
    if (turnOrientation(prev, v, next, normalVec) >= -kTriangulationTolerance) {
      continue; // only a reflex vertex can lie inside a visibility ear
    }
    if (!pointInTriangle(m, iPoint, pPoint, v, normalVec)) {
      continue;
    }
    auto toV = GMANVector(m, v);
    auto dist = gman::magnitude(toV);
    if (dist == (gman::Real)0.0) {
      continue;
    }
    auto cosAngle = toV.dot(frame.uDir) / dist;
    if (best < 0 || cosAngle > bestCos || (cosAngle == bestCos && dist < bestDist)) {
      best = vId;
      bestCos = cosAngle;
      bestDist = dist;
    }
  }
  return (best >= 0) ? best : pId;
}

// Rule 3: target may already occur twice in the ring (a previous hole's
// own bridge point); the wrong occurrence's wedge does not contain m, and
// bridging to it would cross into the wrong lobe. Returns the first ring
// position holding target whose interior wedge (inInteriorWedge) contains
// m, or the first position holding target when none does.
int chooseBridgeSlot(std::vector<GMANPoint> const& vertexPositions, std::vector<int> const& ring, int target,
                     GMANPoint const& m, GMANVector const& normalVec) {
  const auto ringSize = (int)ring.size();
  auto targetSlot = -1;
  for (auto e = 0; e < ringSize; e++) {
    if (ring[e] != target) {
      continue;
    }
    if (targetSlot < 0) {
      targetSlot = e; // first occurrence: the default if none matches
    }
    auto const& v = vertexPositions[ring[e]];
    auto const& prev = vertexPositions[ring[(e + ringSize - 1) % ringSize]];
    auto const& next = vertexPositions[ring[(e + 1) % ringSize]];
    if (inInteriorWedge(v, prev, next, m, normalVec)) {
      targetSlot = e;
      break;
    }
  }
  return targetSlot;
}

// Commits hole into the ring at targetSlot: its vertices get ids (from the
// old vertexPositions.size() up) and join vertexPositions and vertexSlots
// only on this call, once bridging is known to succeed -- a dropped hole
// skips spliceHole and so strands no id. ring becomes
// ring[0..targetSlot], the hole from its rightmost vertex (traversed
// backwards when reversed), that vertex again, ring[targetSlot], then
// ring[targetSlot + 1..] -- a doubled edge, not a split surface, since
// both occurrences of ring[targetSlot] share the same GMANVertex.
void spliceHole(Hole const& hole, int targetSlot, std::vector<GMANPoint>& vertexPositions,
                std::vector<int>& vertexSlots, std::vector<int>& ring) {
  const auto n = (int)hole.points.size();
  const auto ringSize = (int)ring.size();
  const auto bridgeTarget = ring[targetSlot];

  auto base = (int)vertexPositions.size();
  auto ids = std::vector<int>(n);
  for (auto j = 0; j < n; j++) {
    ids[j] = base + j;
  }
  vertexPositions.insert(vertexPositions.end(), hole.points.begin(), hole.points.end());
  vertexSlots.insert(vertexSlots.end(), hole.slots.begin(), hole.slots.end());
  const auto mId = ids[hole.rightmostLocal];

  auto bridged = std::vector<int>();
  bridged.reserve(ringSize + n + 2);
  for (auto e = 0; e <= targetSlot; e++) {
    bridged.push_back(ring[e]);
  }
  const auto step = hole.reversed ? -1 : 1;
  for (auto k = 0; k < n; k++) {
    auto idx = ((hole.rightmostLocal + step * k) % n + n) % n;
    bridged.push_back(ids[idx]);
  }
  bridged.push_back(mId);
  bridged.push_back(bridgeTarget);
  for (auto e = targetSlot + 1; e < ringSize; e++) {
    bridged.push_back(ring[e]);
  }
  ring = bridged;
}

// Bridges every non-degenerate loop in loops[1..] into loops[0], the outer
// boundary, by Eberly's method ("Triangulation by Ear Clipping", Geometric
// Tools S3-4): each hole becomes a doubled edge into the boundary (or an
// already-bridged hole) it cuts out, so triangulateEarClipping needs no
// change to consume the result. Judged entirely in the outer loop's own
// frame (outerFrame). collectHoles gathers and orders the holes to bridge;
// each then finds its crossed ring edge (nearestCrossedEdge), its bridge
// vertex (chooseBridgeTarget) and the ring occurrence to bridge to
// (chooseBridgeSlot), then joins the ring (spliceHole).
//
// Free of GMANOptions/GMANAttributes/GMANParameterList/GMANTransform, and
// nothing here depends on the primitive factory despite living in this file.
//
// loopSlots mirrors loops' own shape, one flat "P"-order index per point --
// plain provenance, not a texture coordinate, which is what keeps this
// function free of GMANParameterList (see above). loops[0] must already be
// checked non-degenerate by the caller. On return, vertexPositions holds one
// entry per kept vertex of every kept loop -- loops[0] first, then each
// successfully bridged hole, each still in its own loop's "P" order -- ring
// is the merged boundary as indices into vertexPositions, and vertexSlots
// (index-aligned with vertexPositions) carries each kept vertex's original
// loopSlots entry, since bridging commits holes in descending-rightmostU
// order, not input order.
void bridgeHoles(const std::vector<std::vector<GMANPoint>>& loops, const std::vector<std::vector<int>>& loopSlots,
                 const GMANVector& normalVec, gman::Real outerBboxSide, std::vector<GMANPoint>& vertexPositions,
                 std::vector<int>& vertexSlots, std::vector<int>& ring) {
  auto const& outer = loops[0];
  const auto frame = outerFrame(outer, normalVec, outerBboxSide);

  // Outer vertices keep ids 0..outer.size()-1, in "P" order -- the mapping
  // a one-loop face's own vertex chain relies on.
  vertexPositions = outer;
  vertexSlots = loopSlots[0];
  ring.resize(outer.size());
  for (auto i = std::size_t{0}; i < outer.size(); i++) {
    ring[i] = (int)i;
  }

  const auto holes = collectHoles(loops, loopSlots, normalVec, frame);

  for (auto const& hole : holes) {
    auto const& m = hole.points[hole.rightmostLocal];

    const auto edgeStart = nearestCrossedEdge(vertexPositions, ring, frame, m);
    if (edgeStart < 0) {
      continue; // the hole's ray meets no ring edge: outside the outer
                // loop, dropped
    }

    const auto bridgeTarget = chooseBridgeTarget(vertexPositions, ring, edgeStart, m, frame, normalVec, outerBboxSide);
    const auto targetSlot = chooseBridgeSlot(vertexPositions, ring, bridgeTarget, m, normalVec);

    spliceHole(hole, targetSlot, vertexPositions, vertexSlots, ring);
  }
}

std::vector<GMANVector> vertexNormalsAt(std::vector<GMANVector> const& pointNormals,
                                        std::vector<int> const& vertexSlots) {
  auto vertexNormals = std::vector<GMANVector>();
  if (!pointNormals.empty()) {
    vertexNormals.reserve(vertexSlots.size());
    for (const auto slot : vertexSlots) {
      vertexNormals.push_back(pointNormals[slot]);
    }
  }
  return vertexNormals;
}

bool isFinitePoint(GMANPoint const& p) {
  return std::isfinite(p.getX()) && std::isfinite(p.getY()) && std::isfinite(p.getZ());
}

bool allPointsFinite(std::vector<std::vector<GMANPoint>> const& loops) {
  return std::ranges::all_of(
      loops, [](std::vector<GMANPoint> const& loop) { return std::ranges::all_of(loop, isFinitePoint); });
}

// getRSPolygonMesh's own tail, one face at a time: loops[0] is the outer
// boundary, loops[1..] holes bridged into it, then triangulated and
// shaded through buildPolygonObject. loopSlots (index-aligned with loops)
// names each vertex's own entry in pointTexCoords, pointNormals, pointCs and
// pointOs, the mesh's own point index into the shared "P"; every kept vertex,
// a hole's included, shades with its own point's pointNormals entry.
// pointNormals empty, the face shades flat. face is the mesh's own index of
// this face, which a uniform pointCs or pointOs is read by; a vertex shades
// with the attribute's colour or opacity where its point's is empty.
//
// Degeneracy (gman::isDegeneratePolygon) is judged by a ratio, not an
// absolute area: twice the outer loop's area (its Newell normal's
// magnitude) against the square of its largest bounding-box side. A
// polygon a million times longer than it is wide is degenerate at any
// scale, and this ratio reads the same wherever the polygon sits.
//
// Returns nothing for a degenerate or under-three-point outer loop, or a face
// with a point that is not finite in camera space -- the caller skips the face
// rather than treating it as fatal.
std::optional<FaceNodes> buildFace(std::vector<std::vector<GMANPoint>> const& loops,
                                   std::vector<std::vector<int>> const& loopSlots,
                                   std::vector<PolygonVertexTexCoord> const& pointTexCoords,
                                   std::vector<GMANVector> const& pointNormals, std::size_t face,
                                   gman::PolygonColors const& pointCs, gman::PolygonColors const& pointOs, int sides,
                                   RtToken orientation, gman::Appearance const& appearance,
                                   GMANMatrix4 const& cameraToWorld, RasterProjection const& dicing) {
  auto const& outer = loops[0];
  if (!allPointsFinite(loops) || gman::isDegeneratePolygon(outer)) {
    return std::nullopt; // nothing to draw: no finite plane worth shading or filling
  }
  auto outerBboxSide = gman::boundingBoxExtent(outer);
  auto normalVec = gman::newellNormal(outer);
  normalVec = gman::normalized(normalVec).value_or(normalVec);

  auto vertexLocations = std::vector<GMANPoint>();
  auto vertexSlots = std::vector<int>();
  auto ring = std::vector<int>();
  bridgeHoles(loops, loopSlots, normalVec, outerBboxSide, vertexLocations, vertexSlots, ring);

  auto texCoords = std::vector<PolygonVertexTexCoord>(vertexLocations.size());
  auto vertexColors = std::vector<PolygonVertexColor>(vertexLocations.size());
  for (auto i = std::size_t{0}; i < vertexSlots.size(); i++) {
    const auto point = (std::size_t)vertexSlots[i];
    texCoords[i] = pointTexCoords[point];
    vertexColors[i] = {pointCs.at(face, point), pointOs.at(face, point)};
  }

  return buildPolygonObject(vertexLocations, ring, normalVec, sides, orientation, appearance, cameraToWorld, texCoords,
                            vertexColors, vertexNormalsAt(pointNormals, vertexSlots), dicing);
}

// Appends one surviving face's body and vertices onto a mesh's object, which
// takes ownership of both, so one object owns every face's worth: one
// primitive, many bodies. A face contributes more than one vertex, unlike the
// object's single body per face.
void appendFace(GMANObject& object, FaceNodes face) {
  object.addBody(std::move(face.body));
  adoptVertices(object, face.vertices);
}

// The points of a patch or quadric in camera space. A closed seam and a
// collapsed edge have one position, whichever parameters name it; a point keeps
// the normal and texture coordinates of its own u and v. vertices owns each
// vertex made.
struct ParametricShading {
  GMANParametric const& shape;
  GMANTransform const& objectToCamera;
  GMANMatrix4 const cameraToObject;
  GMANTextureCoordinates const& textureCorners;
  gman::ParametricEdges const edges;
  gman::Appearance const& appearance;
  GMANMatrix4 const& cameraToWorld;
  std::vector<gman::Owned<GMANVertex>>& vertices;
  RasterProjection const& dicing;
  // The steps of each cell of the grid, in the order of cellsOf.
  std::vector<TextureSteps> cellSteps;

  // The steps of the cell of the grid that holds point.
  TextureSteps const& stepsAt(DicePoint const& point) const {
    const auto lineBelow = [](gman::Real x) {
      return std::min(gman::kParametricDiceCount - 1, static_cast<int>(x * gman::kParametricDiceCount));
    };
    return cellSteps[gman::kParametricDiceCount * lineBelow(point.tc.u) + lineBelow(point.tc.v)];
  }

  GMANPoint position(gman::Real u, gman::Real v) const {
    const auto onCollapsedEdge = (edges.vMinCollapsed && v == 0) || (edges.vMaxCollapsed && v == 1);
    const auto placedU = onCollapsedEdge || (edges.uClosed && u == 1) ? gman::Real{0} : u;
    const auto placedV = edges.vClosed && v == 1 ? gman::Real{0} : v;
    return objectToCamera.apply(shape.getLocation(placedU, placedV));
  }

  DicePoint at(gman::Real u, gman::Real v) const {
    const auto normal = gman::transformNormalByInverse(cameraToObject, shape.getNormal(u, v));
    auto const& c = textureCorners;
    auto point = DicePoint();
    point.P = position(u, v);
    point.normal = gman::normalized(normal).value_or(normal);
    point.tc = {u, v, bilerpCorner(u, v, c.s1, c.s2, c.s3, c.s4), bilerpCorner(u, v, c.t1, c.t2, c.t3, c.t4)};
    return point;
  }

  DicePoint between(DicePoint const& lo, DicePoint const& hi, gman::Real along) const {
    return at(valueBetween(lo.tc.u, hi.tc.u, along), valueBetween(lo.tc.v, hi.tc.v, along));
  }

  void shade(DicePoint& point) const {
    const auto normal = GMANNormal(point.normal.getX(), point.normal.getY(), point.normal.getZ());
    FaceShading{normal, appearance, cameraToWorld, vertices, dicing, stepsAt(point)}.shade(point);
  }

  bool isSpent(RasterProjection const& dicing) const {
    return static_cast<gman::Real>(vertices.size()) > dicing.pointBudget;
  }
};

std::vector<DiceCell> cellsOf(DiceRow const& grid) {
  auto cells = std::vector<DiceCell>();
  for (auto i = 0; i < gman::kParametricDiceCount; i++) {
    for (auto j = 0; j < gman::kParametricDiceCount; j++) {
      const auto at = kGridLines * i + j;
      cells.push_back({grid[at], grid[at + 1], grid[at + kGridLines + 1], grid[at + kGridLines]});
    }
  }
  return cells;
}

// The two diagonals of each cell, which span it even at a pole, where one of its
// edges has no length.
std::vector<TextureSteps> diagonalSteps(std::vector<DiceCell> const& cells) {
  auto steps = std::vector<TextureSteps>();
  steps.reserve(cells.size());
  for (auto const& cell : cells) {
    steps.push_back({stepBetween(cell[0], cell[2]), stepBetween(cell[1], cell[3])});
  }
  return steps;
}

// The shaded points of the grid every shape starts from. All their positions
// stand before the first is shaded, since shading reads the cells.
DiceRow shadedGrid(ParametricShading& shading) {
  auto grid = DiceRow();
  grid.reserve(static_cast<std::size_t>(kGridLines) * kGridLines);
  for (auto i = 0; i < kGridLines; i++) {
    for (auto j = 0; j < kGridLines; j++) {
      const auto u = static_cast<gman::Real>(i) / gman::kParametricDiceCount;
      const auto v = static_cast<gman::Real>(j) / gman::kParametricDiceCount;
      grid.push_back(shading.at(u, v));
    }
  }
  shading.cellSteps = diagonalSteps(cellsOf(grid));
  for (auto& point : grid) {
    shading.shade(point);
  }
  return grid;
}

// The length no longer than which two positions of a shape differ by rounding
// alone, by the distance from the eye to the farthest of its grid and its own
// origin.
gman::Real roundingLengthOf(DiceRow const& grid, GMANPoint const& origin) {
  const auto eye = GMANPoint(0, 0, 0);
  auto farthest = gman::magnitude(GMANVector(eye, origin));
  for (auto const& point : grid) {
    farthest = std::max(farthest, gman::magnitude(GMANVector(eye, point.P)));
  }
  return kRoundingEpsilons * std::numeric_limits<gman::Real>::epsilon() * farthest;
}

// The point that holds the bend of the surface from a to b, as the control point
// of a parabola does.
GMANPoint bendPoint(DicePoint const& a, DicePoint const& b, ParametricShading const& shading) {
  const auto u = valueBetween(a.tc.u, b.tc.u, kHalfway);
  const auto v = valueBetween(a.tc.v, b.tc.v, kHalfway);
  const auto chordMiddle = (a.P + b.P) * kHalfway;
  return positionBetween(chordMiddle, shading.position(u, v), kBendFactor);
}

bool isShown(GMANPoint const& p, RasterProjection const& dicing) {
  return std::ranges::all_of(dicing.planes,
                             [&](GMANVector4 const& plane) { return planeDistance(plane, p, dicing) >= 0; });
}

// Whether the edge a-b is diced as it stands: its ends differ by rounding alone,
// or both stand before the eye and it takes few pieces or shows whole.
bool fits(DicePoint const& a, DicePoint const& b, RasterProjection const& dicing, ParametricShading const& shading) {
  if (coincide(a.P, b.P, dicing)) {
    return true;
  }
  if (!hasScreenPosition(a.P, dicing) || !hasScreenPosition(b.P, dicing)) {
    return false;
  }
  if (pieceCount(a.P, b.P, dicing) <= kPiecesToOverhang) {
    return true;
  }
  return isShown(a.P, dicing) && isShown(b.P, dicing) && isShown(bendPoint(a, b, shading), dicing);
}

template <std::size_t N, typename Holds> bool everySide(std::array<DicePoint, N> const& corners, Holds const& holds) {
  for (auto i = std::size_t{0}; i < N; i++) {
    if (!holds(corners[i], corners[(i + 1) % N])) {
      return false;
    }
  }
  return true;
}

// Whether the surface within corners lies wholly beyond one side of the picture:
// the corners and the bend of each side.
template <std::size_t N>
bool isOutOfSight(std::array<DicePoint, N> const& corners, RasterProjection const& dicing,
                  ParametricShading const& shading) {
  return std::ranges::any_of(dicing.planes, [&](GMANVector4 const& plane) {
    const auto beyond = [&](GMANPoint const& p) { return planeDistance(plane, p, dicing) < 0; };
    return std::ranges::all_of(corners, beyond, &DicePoint::P) &&
           everySide(corners, [&](DicePoint const& a, DicePoint const& b) { return beyond(bendPoint(a, b, shading)); });
  });
}

void addCellQuad(DiceCell const& cell, FacetSink const& sink) {
  sink.add({cell[0].vertex, cell[1].vertex, cell[2].vertex, cell[3].vertex});
}

// The facets of a cell whose edges fit, in rows that end on the two opposite
// sides of more pieces.
template <typename MakeRow>
void addCellRows(DiceCell cell, RasterProjection const& dicing, MakeRow const& makeRow, FacetSink const& sink) {
  const auto pieces = [&](std::size_t side) {
    return pieceCount(cell[side].P, cell[(side + 1) % cell.size()].P, dicing);
  };
  if (std::max(pieces(0), pieces(2)) > std::max(pieces(1), pieces(3))) {
    std::ranges::rotate(cell, cell.begin() + 1);
  }
  auto const& [farLeft, farRight, nearRight, nearLeft] = cell;
  auto first = makeRow(nearLeft, nearRight);
  const auto left = makeRow(nearLeft, farLeft);
  const auto right = makeRow(nearRight, farRight);
  const auto last = makeRow(farLeft, farRight);
  addRowsBetween(std::move(first), left, right, last, makeRow, sink);
}

// The longest side in space, among those of triangle that do not fit.
std::optional<std::size_t> sideToHalve(DiceTriangle const& triangle, RasterProjection const& dicing,
                                       ParametricShading const& shading) {
  auto longest = std::optional<std::size_t>();
  auto longestLength = gman::Real{0};
  for (auto i = std::size_t{0}; i < triangle.size(); i++) {
    auto const& a = triangle[i];
    auto const& b = triangle[(i + 1) % triangle.size()];
    const auto length = gman::magnitude(GMANVector(a.P, b.P));
    if (length > longestLength && !fits(a, b, dicing, shading)) {
      longest = i;
      longestLength = length;
    }
  }
  return longest;
}

// A triangle still to dice, and the halvings that made it.
struct PendingTriangle {
  DiceTriangle corners;
  int halvings = 0;
};

// Halves a triangle until the edges of each part fit, and fills the parts.
void diceByHalving(DiceTriangle const& triangle, RasterProjection const& dicing, ParametricShading const& shading,
                   FacetSink const& sink) {
  const auto makeRow = [&](DicePoint const& a, DicePoint const& b) { return dicedRow(a, b, dicing, shading); };
  auto pending = std::vector<PendingTriangle>{{triangle}};
  while (!pending.empty() && !shading.isSpent(dicing)) {
    const auto [part, halvings] = std::move(pending.back());
    pending.pop_back();
    if (isOutOfSight(part, dicing, shading)) {
      continue;
    }
    const auto side = halvings < kMostHalvings ? sideToHalve(part, dicing, shading) : std::nullopt;
    if (!side) {
      auto const& [a, b, c] = part;
      addTriangleFacets<DicePoint>({makeRow(a, b), makeRow(b, c), makeRow(c, a)}, dicing, makeRow, sink);
      continue;
    }
    auto const& a = part[*side];
    auto const& b = part[(*side + 1) % part.size()];
    auto const& c = part[(*side + 2) % part.size()];
    auto middle = shading.between(a, b, kHalfway);
    shading.shade(middle);
    pending.push_back({{a, middle, c}, halvings + 1});
    pending.push_back({{middle, b, c}, halvings + 1});
  }
}

// Dices what the picture shows of one cell. A cell of one piece an edge is its
// own facet.
void diceCell(DiceCell const& cell, RasterProjection const& dicing, ParametricShading const& shading,
              FacetSink const& sink) {
  const auto takesOnePiece = [&](DicePoint const& a, DicePoint const& b) { return pieceCount(a.P, b.P, dicing) == 1; };
  if (everySide(cell, takesOnePiece)) {
    addCellQuad(cell, sink);
    return;
  }
  if (isOutOfSight(cell, dicing, shading)) {
    return;
  }
  if (everySide(cell, [&](DicePoint const& a, DicePoint const& b) { return fits(a, b, dicing, shading); })) {
    const auto makeRow = [&](DicePoint const& a, DicePoint const& b) { return dicedRow(a, b, dicing, shading); };
    addCellRows(cell, dicing, makeRow, sink);
    return;
  }
  diceByHalving({cell[0], cell[1], cell[2]}, dicing, shading, sink);
  diceByHalving({cell[0], cell[2], cell[3]}, dicing, shading, sink);
}

// Dices each cell of the grid. A shape that spends its budget drops what it has
// diced and keeps the grid, whole and closed.
void diceGrid(DiceRow const& grid, RasterProjection const& dicing, ParametricShading const& shading,
              FacetSink const& sink) {
  const auto cells = cellsOf(grid);
  for (auto const& cell : cells) {
    if (shading.isSpent(dicing)) {
      break;
    }
    diceCell(cell, dicing, shading, sink);
  }
  if (!shading.isSpent(dicing)) {
    return;
  }
  sink.facets.clear();
  shading.vertices.erase(shading.vertices.begin() + static_cast<std::ptrdiff_t>(grid.size()), shading.vertices.end());
  for (auto const& cell : cells) {
    addCellQuad(cell, sink);
  }
}

} // namespace

/*
 * RenderMan API GMANRasterPrimitiveFactory
 *
 */

// default constructor
GMANRasterPrimitiveFactory::GMANRasterPrimitiveFactory() : GMANPrimitiveFactory() {};

// default destructor
GMANRasterPrimitiveFactory::~GMANRasterPrimitiveFactory() = default;

// One call for every polygon request: the mesh guarantees a non-null "P"
// and at least one loop per face, so this reads straight through to
// buildFace/appendFace over each of the mesh's own faces and loops.
gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSPolygonMesh(GMANPolygonMesh const& mesh,
                                                                        GMANOptions const& opt,
                                                                        GMANAttributes const& attr,
                                                                        GMANTransform const& t) {
  const auto p = mesh.points();
  const auto pointCount = (int)(p.size() / 3);

  auto pointTexCoords = resolvePolygonTextureCoordinates(mesh.parameters(), pointCount, p.data());
  const auto pointNormals = gman::cameraSpacePointNormals(mesh.parameters(), (std::size_t)pointCount, t);
  const auto pointCs = gman::polygonColors(mesh.parameters(), RI_CS, (std::size_t)pointCount, mesh.faceCount());
  const auto pointOs = gman::polygonColors(mesh.parameters(), RI_OS, (std::size_t)pointCount, mesh.faceCount());

  auto sides = attr.getSides();
  auto orientation = attr.getOrientation();
  const auto appearance = gman::appearanceOf(attr, t, opt.getCoordinateSystems());
  const auto cameraToWorld = opt.getCameraToWorld();
  const auto dicing = rasterProjectionFor(opt, attr);

  auto object = gman::make<GMANObject>();

  for (auto i = std::size_t{0}; i < mesh.faceCount(); i++) {
    const auto faceLoops = mesh.face(i);
    auto loops = std::vector<std::vector<GMANPoint>>(faceLoops.size());
    auto loopSlots = std::vector<std::vector<int>>(faceLoops.size());
    for (auto li = std::size_t{0}; li < faceLoops.size(); li++) {
      const auto indices = mesh.loop(i, li);
      loops[li].resize(indices.size());
      loopSlots[li].resize(indices.size());
      for (auto j = std::size_t{0}; j < indices.size(); j++) {
        const auto pointIndex = indices[j];
        loops[li][j] = t.apply(GMANPoint(p[3 * pointIndex], p[3 * pointIndex + 1], p[3 * pointIndex + 2]));
        loopSlots[li][j] = pointIndex;
      }
    }

    auto face = buildFace(loops, loopSlots, pointTexCoords, pointNormals, i, pointCs, pointOs, sides, orientation,
                          appearance, cameraToWorld, dicing);
    if (face) {
      appendFace(*object, std::move(*face));
    }
  }

  if (object->bodies().empty()) {
    return nullptr;
  }
  return object;
}

gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSPatch(RtToken type, GMANParameterList pl,
                                                                  GMANOptions const& opt, GMANAttributes const& attr,
                                                                  GMANTransform const& t) {
  auto* p = gman::floatArray(pl, RI_P);
  if (!p) {
    return nullptr;
  }

  auto corners = gman::resolveParametricCorners(pl, attr);
  if (strcmp(type, RI_BILINEAR) == 0) {
    auto patch = GMANPatch(type, p, pl);
    return createParametric(&patch, t, attr, corners, opt);
  }
  if (strcmp(type, RI_BICUBIC) == 0) {
    auto basis = attr.getUVBasis();
    auto patch = GMANPatch(type, p, basis, pl);
    return createParametric(&patch, t, attr, corners, opt);
  }
  return nullptr;
};

// Passes kIdentityCorners to createParametric rather than resolving
// RiTextureCoordinates or "s"/"t"/"st": a PatchMesh calls createParametric
// once for the whole mesh over [0, 1]^2, so per-sub-patch texture
// coordinates would need a periodic-wrap-aware (nupatches+1) x
// (nvpatches+1) grid of corners -- today's identity mapping stands until
// that grid is worth the reading.
gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSPatchMesh(RtToken type, int nu, RtToken uwrap, int nv,
                                                                      RtToken vwrap, GMANParameterList pl,
                                                                      GMANOptions const& opt,
                                                                      GMANAttributes const& attr,
                                                                      GMANTransform const& t) {
  auto* p = gman::floatArray(pl, RI_P);
  if (!p) {
    return nullptr;
  }

  if (strcmp(type, RI_BILINEAR) == 0) {
    if (!gman::validBilinearMeshDim(nu) || !gman::validBilinearMeshDim(nv)) {
      warning("PatchMesh \"bilinear\": nu={} nv={} cannot form a patch; "
              "ignoring.",
              nu, nv);
      return nullptr;
    }
    auto mesh = GMANPatchMesh(type, p, nu, uwrap, nv, vwrap, pl);
    return createParametric(&mesh, t, attr, kIdentityCorners, opt);
  }
  if (strcmp(type, RI_BICUBIC) == 0) {
    auto basis = attr.getUVBasis();
    auto uPeriodic = strcmp(uwrap, RI_PERIODIC) == 0;
    auto vPeriodic = strcmp(vwrap, RI_PERIODIC) == 0;
    if (!gman::validBicubicMeshDim(nu, uPeriodic, basis.getUStep()) ||
        !gman::validBicubicMeshDim(nv, vPeriodic, basis.getVStep())) {
      warning("PatchMesh \"bicubic\": nu={} nv={} does not align to the "
              "current basis step; ignoring.",
              nu, nv);
      return nullptr;
    }
    auto mesh = GMANPatchMesh(type, p, nu, uwrap, nv, vwrap, basis, pl);
    return createParametric(&mesh, t, attr, kIdentityCorners, opt);
  }
  return nullptr;
};

// kIdentityCorners stands in for resolveParametricCorners here, as it does
// for getRSPatchMesh: a NuPatch's varying values form a (nusegments+1) x
// (nvsegments+1) grid, which resolveParametricCorners' fixed four-corner
// shape only fits in the bilinear-equivalent case.
gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSNuPatch(int nu, int uorder, RtFloat uknot[],
                                                                    gman::Real umin, gman::Real umax, int nv,
                                                                    int vorder, RtFloat vknot[], gman::Real vmin,
                                                                    gman::Real vmax, GMANParameterList pl,
                                                                    GMANOptions const& opt, GMANAttributes const& attr,
                                                                    GMANTransform const& t) {
  // "Pw" wins over "P" when both are supplied; "P" alone means w = 1.
  auto* pw = gman::floatArray(pl, RI_PW);
  auto rational = pw != NULL;
  auto* p = rational ? pw : gman::floatArray(pl, RI_P);
  if (!p) {
    return nullptr;
  }

  auto patch = GMANNuPatch(nu, uorder, uknot, umin, umax, nv, vorder, vknot, vmin, vmax, p, rational, pl);
  return createParametric(&patch, t, attr, kIdentityCorners, opt);
};

gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSSphere(gman::Real radius, gman::Real zmin, gman::Real zmax,
                                                                   gman::Real tmax, GMANParameterList pl,
                                                                   GMANOptions const& opt, GMANAttributes const& attr,
                                                                   GMANTransform const& t) {
  auto sphere = GMANSphere(radius, zmin, zmax, tmax, pl);
  return createParametric(&sphere, t, attr, gman::resolveParametricCorners(pl, attr), opt);
};

gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSCone(gman::Real height, gman::Real radius, gman::Real tmax,
                                                                 GMANParameterList pl, GMANOptions const& opt,
                                                                 GMANAttributes const& attr, GMANTransform const& t) {
  auto cone = GMANCone(height, radius, tmax, pl);
  return createParametric(&cone, t, attr, gman::resolveParametricCorners(pl, attr), opt);
};

gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSCylinder(gman::Real radius, gman::Real zmin,
                                                                     gman::Real zmax, gman::Real tmax,
                                                                     GMANParameterList pl, GMANOptions const& opt,
                                                                     GMANAttributes const& attr,
                                                                     GMANTransform const& t) {
  auto cylinder = GMANCylinder(radius, zmin, zmax, tmax, pl);
  return createParametric(&cylinder, t, attr, gman::resolveParametricCorners(pl, attr), opt);
};

gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSHyperboloid(RtPoint point1, RtPoint point2, gman::Real tmax,
                                                                        GMANParameterList pl, GMANOptions const& opt,
                                                                        GMANAttributes const& attr,
                                                                        GMANTransform const& t) {
  auto hyperboloid = GMANHyperboloid(point1, point2, tmax, pl);
  return createParametric(&hyperboloid, t, attr, gman::resolveParametricCorners(pl, attr), opt);
};

gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSParaboloid(gman::Real rmax, gman::Real zmin,
                                                                       gman::Real zmax, gman::Real tmax,
                                                                       GMANParameterList pl, GMANOptions const& opt,
                                                                       GMANAttributes const& attr,
                                                                       GMANTransform const& t) {
  auto paraboloid = GMANParaboloid(rmax, zmin, zmax, tmax, pl);
  return createParametric(&paraboloid, t, attr, gman::resolveParametricCorners(pl, attr), opt);
};

gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSDisk(gman::Real height, gman::Real radius, gman::Real tmax,
                                                                 GMANParameterList pl, GMANOptions const& opt,
                                                                 GMANAttributes const& attr, GMANTransform const& t) {
  auto disk = GMANDisk(height, radius, tmax, pl);
  return createParametric(&disk, t, attr, gman::resolveParametricCorners(pl, attr), opt);
};

gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSTorus(gman::Real majrad, gman::Real minrad,
                                                                  gman::Real phimin, gman::Real phimax, gman::Real tmax,
                                                                  GMANParameterList pl, GMANOptions const& opt,
                                                                  GMANAttributes const& attr, GMANTransform const& t) {
  auto torus = GMANTorus(majrad, minrad, phimin, phimax, tmax, pl);
  return createParametric(&torus, t, attr, gman::resolveParametricCorners(pl, attr), opt);
};

gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSBlobby(
    int /*nleaf*/, int /*ncode*/, int /*code*/[], int /*nflt*/, RtFloat /*flt*/[], int /*nstr*/, RtToken /*str*/[],
    GMANParameterList /*pl*/, GMANOptions const& /*opt*/, GMANAttributes const& /*attr*/, GMANTransform const& /*t*/) {
  return nullptr;
};

gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSPoints(int /*npoints*/, GMANParameterList /*pl*/,
                                                                   GMANOptions const& /*opt*/,
                                                                   GMANAttributes const& /*attr*/,
                                                                   GMANTransform const& /*t*/) {
  return nullptr;
};

gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSCurves(RtToken /*type*/, int /*ncurves*/,
                                                                   int /*nvertices*/[], RtToken /*wrap*/,
                                                                   GMANParameterList /*pl*/, GMANOptions const& /*opt*/,
                                                                   GMANAttributes const& /*attr*/,
                                                                   GMANTransform const& /*t*/) {
  return nullptr;
};

gman::Owned<GMANObject> GMANRasterPrimitiveFactory::createParametric(GMANParametric* p, GMANTransform const& t,
                                                                     GMANAttributes const& attr,
                                                                     GMANTextureCoordinates const& corners,
                                                                     GMANOptions const& opt) {
  auto sides = attr.getSides();
  auto orientation = attr.getOrientation();

  // A shading normal is object-space (p->getNormal), unlike a face's geometric
  // normal, which crossing the already-transformed edges gives in camera space.
  // It needs the CTM's inverse transpose, computed once per primitive.
  const auto ctmInverse = t.interpolate(0.0).inverted();
  if (!ctmInverse) {
    auto error = GMANError(RIE_MATH, RIE_ERROR, "Cannot invert matrix");
    throw error;
  }

  // Shading setup, resolved once per primitive rather than once per vertex.
  const auto appearance = gman::appearanceOf(attr, t, opt.getCoordinateSystems());
  const auto cameraToWorld = opt.getCameraToWorld();

  auto vertices = std::vector<gman::Owned<GMANVertex>>();
  auto facets = FacetList();
  auto body = gman::make<GMANBody>(GMANColor(), GMANColor());
  auto* surface = body->addSurface(gman::make<GMANSurface>(body.get()));

  auto dicing = rasterProjectionFor(opt, attr);
  auto shading =
      ParametricShading{*p, t, *ctmInverse, corners, p->edges(), appearance, cameraToWorld, vertices, dicing, {}};
  const auto grid = shadedGrid(shading);
  dicing.roundingLength = roundingLengthOf(grid, t.apply(GMANPoint(0, 0, 0)));
  diceGrid(grid, dicing, shading, FacetSink{facets});
  addFaces(*surface, facets, sides, orientation);

  auto object = gman::make<GMANObject>();
  adoptVertices(*object, vertices);
  object->addBody(std::move(body));

  return object;
}
