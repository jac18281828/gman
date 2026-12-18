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
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "gmanattributes.h"
#include "gmanbasis.h"
#include "gmanbody.h"
#include "gmancolor.h"
#include "gmanerror.h"
#include "gmanface.h"
#include "gmanlog.h"
#include "gmanmath.h"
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
#include "gmanshading.h"
#include "gmansurface.h"
#include "gmantransform.h"
#include "gmanvector.h"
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
const RtFloat kTriangulationTolerance = (RtFloat)1.0e-6;

// buildPolygonObject's own dicing resolution: the most divisions one polygon
// edge takes. diceCountFor sizes an edge to its own raster-space length and
// the current ShadingRate; this is both the cap that sizing clamps against and
// the fallback when no projection can be resolved -- the same fixed count
// gman::kParametricDiceCount gives createParametric's quadrics.
const RtInt kPolygonDiceN = 16;

// getRSPatchMesh's own corners: RiTextureCoordinates spans a single
// parametric surface's unit square, and a PatchMesh's sub-patches already
// share one such square end to end. getRSPatchMesh passes this identity
// mapping rather than resolving RiTextureCoordinates or "s"/"t"/"st" itself
// -- see its own comment.
const GMANTextureCoordinates kIdentityCorners = {0, 0, 1, 0, 0, 1, 1, 1};

// buildPolygonObject's own per-call dicing inputs: a viewing system built
// from the same resolved projection RiWorldBegin's own uses, whether that
// projection is perspective (orthographic's projection is affine and defined
// everywhere, so only perspective checks a corner's position), and the
// current ShadingRate.
struct RasterProjection {
  std::unique_ptr<GMANViewingSystem> projector;
  bool perspective;
  RtFloat shadingRate;
};

// Resolved once per getRSPolygonMesh call, not once per ear-clipped
// triangle: the projection and ShadingRate are constant across every face
// one such call dices. worldToCamera is left identity -- diceCountFor only
// ever calls project(), which reads none of a GMANViewingSystem's
// world-to-camera or camera-to-world state.
RasterProjection rasterProjectionFor(GMANOptions const& opt, GMANAttributes const& attr) {
  const auto shadingRate = attr.getShadingRate();
  // standardDictionary(), not the renderer's own dictionary: no getRS*
  // signature carries one in, and none may change to add it. "fov"
  // resolves the same as RiWorldBegin's unless a scene redeclares it,
  // which changes the dicing granularity, and so the shading resolution,
  // but not coverage.
  const auto vsi = gman::resolveViewingSystemInputs(opt, gman::standardDictionary());
  const auto perspective = vsi.projectionName != "orthographic";
  const auto worldToCamera = GMANMatrix4();
  return RasterProjection{gman::makeViewingSystem(vsi, worldToCamera), perspective, shadingRate};
}

// The raster-space distance between two of project()'s own return points --
// only their x, y are meaningful (see GMANViewingSystem::project).
RtFloat rasterDistance(GMANPoint const& a, GMANPoint const& b) {
  const auto dx = a.getX() - b.getX();
  const auto dy = a.getY() - b.getY();
  return std::sqrt(dx * dx + dy * dy);
}

bool sameLocation(GMANPoint const& a, GMANPoint const& b) {
  return a.getX() == b.getX() && a.getY() == b.getY() && a.getZ() == b.getZ();
}

bool locationPrecedes(GMANPoint const& a, GMANPoint const& b) {
  if (a.getX() != b.getX()) {
    return a.getX() < b.getX();
  }
  if (a.getY() != b.getY()) {
    return a.getY() < b.getY();
  }
  return a.getZ() < b.getZ();
}

// One polygon edge's own divisions: clamp(ceil(L / sqrt(ShadingRate)), 1,
// kPolygonDiceN), L the edge's raster-space length. The count depends on the
// edge's two endpoints alone, whichever order they arrive in, so every
// triangle that shares the edge splits it into the same pieces. Two equal
// endpoints make a zero-length edge of one division. Falls back to the cap --
// today's fixed behaviour -- whenever the rule cannot be evaluated: no
// projection resolved, a non-positive ShadingRate, a non-finite L, or
// (perspective only) an endpoint at or behind the eye, where a projection is
// meaningless.
RtInt diceCountFor(GMANPoint const& a, GMANPoint const& b, RasterProjection const& dicing) {
  if (sameLocation(a, b)) {
    return 1;
  }
  if (!dicing.projector || !(dicing.shadingRate > (RtFloat)0.0)) {
    return kPolygonDiceN;
  }
  if (dicing.perspective && (a.getZ() <= (RtFloat)0.0 || b.getZ() <= (RtFloat)0.0)) {
    return kPolygonDiceN;
  }

  const auto length = rasterDistance(dicing.projector->project(a), dicing.projector->project(b));
  if (!std::isfinite(length)) {
    return kPolygonDiceN;
  }

  // Clamped in real (double) arithmetic before ever becoming an RtInt: L
  // can be finite and still project past what an int can hold (a huge
  // scale, or a screen window narrow enough to blow up the raster scale),
  // and converting an out-of-range double to int is undefined behaviour.
  const auto n = std::ceil((double)length / std::sqrt((double)dicing.shadingRate));
  return (RtInt)GMANClamp(n, 1.0, (double)kPolygonDiceN);
}

// The bilinear interpolation RiTextureCoordinates' own corner rule spells
// out: corner order (0,0), (1,0), (0,1), (1,1), the same order
// GMANTextureCoordinates' s1..t4 already carry.
RtFloat bilerpCorner(double u, double v, RtFloat c00, RtFloat c10, RtFloat c01, RtFloat c11) {
  return (RtFloat)((1.0 - u) * (1.0 - v) * c00 + u * (1.0 - v) * c10 + (1.0 - u) * v * c01 + u * v * c11);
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
                                      GMANNormal const& faceNormal, RtFloat u, RtFloat v, RtFloat s, RtFloat t,
                                      PolygonVertexColor const& own) {
  auto const& face = static_cast<GMANVector const&>(faceNormal);
  const auto geometric = face.dot(shadingNormal) < (RtFloat)0.0 ? -face : face;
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

// A shaded vertex's Oi, read as the GMANAlpha a vertex's alpha channel
// stores: both share GMANColorBase's own floating-point sample type, so
// this is a plain repackaging of the same three numbers.
GMANAlpha vertexAlpha(GMANColor const& oi) {
  auto const channel = [](GMANColor::ColorSampleType v) {
    if (std::isfinite(v)) {
      return v;
    }
    return GMANMax<GMANColor::ColorSampleType>(GMANMin<GMANColor::ColorSampleType>(v, 1.0), 0.0);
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
RtFloat dimensionlessCross(GMANVector a, GMANVector b, const GMANVector& normal) {
  auto lenA = gman::magnitude(a);
  auto lenB = gman::magnitude(b);
  if (lenA == (RtFloat)0.0 || lenB == (RtFloat)0.0) {
    return (RtFloat)0.0;
  }
  return a.cross(b).dot(normal) / (lenA * lenB);
}

// A ring vertex's turning direction relative to the polygon's own normal:
// positive is convex, negative reflex, zero for a collinear or duplicate
// vertex. Testing against this normal, rather than against the ring's own
// winding, keeps the result correct whichever way the ring winds --
// normal already followed that winding when Newell's method built it.
RtFloat turnOrientation(const GMANPoint& prev, const GMANPoint& cur, const GMANPoint& next, const GMANVector& normal) {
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
RtFloat sideOf(const GMANPoint& from, const GMANPoint& to, const GMANPoint& p, const GMANVector& normal) {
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
std::size_t findEar(std::vector<GMANPoint> const& ring, std::vector<RtInt> const& remaining,
                    std::vector<RtFloat> const& orient, std::vector<RtInt> const& reflex, GMANVector const& normal) {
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
std::vector<std::array<RtInt, 3>> triangulateEarClipping(const std::vector<GMANPoint>& ring, const GMANVector& normal) {
  auto triangles = std::vector<std::array<RtInt, 3>>();
  const auto n = (RtInt)ring.size();
  if (n < 3) {
    return triangles;
  }
  triangles.reserve(n - 2);

  auto remaining = std::vector<RtInt>(n);
  for (auto i = 0; i < n; i++) {
    remaining[i] = i;
  }

  for (auto m = remaining.size(); m > 3; m = remaining.size()) {
    auto reflex = std::vector<RtInt>();
    auto orient = std::vector<RtFloat>(m);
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
  RtFloat u, v, s, t;
};

// p is the vertex's own flat "P" array (3 floats per vertex, object space,
// before the CTM); nverts is also "s"/"t"/"st"'s own declared length, so
// index i reads the same vertex from every one of them. s and t come from
// polygonTexCoords, gman's one s/t rule.
std::vector<PolygonVertexTexCoord> resolvePolygonTextureCoordinates(GMANParameterList const& pl, RtInt nverts,
                                                                    RtFloat const* p) {
  const auto st = gman::polygonTexCoords(pl, p, (std::size_t)nverts);

  auto coords = std::vector<PolygonVertexTexCoord>(nverts);
  for (auto i = 0; i < nverts; i++) {
    coords[i] = {p[3 * i], p[3 * i + 1], st[i].first, st[i].second};
  }
  return coords;
}

// Row-major index into a triangle's own (n+1)(n+2)/2-point barycentric grid
// of n divisions per side: row a (0..n) holds n-a+1 points (b = 0..n-a), so
// row a starts right after every shorter row before it.
RtInt dicedGridIndex(RtInt a, RtInt b, RtInt n) { return a * (n + 1) - a * (a - 1) / 2 + b; }

// Shades vertex at its own stored location (the caller sets that first)
// with shadingNormal, faceNormal, (u, v, s, t) and own, its own "Cs" and "Os",
// through vertexSurfacePoint and gman::shade. Stores only the result's Ci and
// Oi (as a GMANAlpha).
void shadeVertex(GMANVertex& vertex, GMANNormal const& shadingNormal, GMANNormal const& faceNormal, RtFloat u,
                 RtFloat v, RtFloat s, RtFloat t, PolygonVertexColor const& own, gman::Appearance const& appearance,
                 GMANMatrix4 const& cameraToWorld) {
  const auto point = vertexSurfacePoint(vertex.getLocation(), shadingNormal, faceNormal, u, v, s, t, own);
  const auto shading = gman::shade(appearance, point, cameraToWorld);
  vertex.setColor(shading.Ci);
  vertex.setAlpha(vertexAlpha(shading.Oi));
}

GMANNormal shadingNormalOf(GMANVector blend, GMANNormal const& faceNormal) {
  const auto magnitude = gman::magnitude(blend);
  if (!(magnitude > (RtFloat)0.0) || !std::isfinite(magnitude)) {
    return faceNormal;
  }
  const auto unit = blend / magnitude;
  return GMANNormal(unit.getX(), unit.getY(), unit.getZ());
}

// Appends one new GMANFace over corners on surface to faces, after
// calcNormal(), setSides(sides) and setOrientation(orientation), in that
// order. Contrast appendFace: this adds a single face to a face list;
// appendFace joins a whole face's already-built body and vertices onto a
// mesh.
void addFace(std::vector<gman::Owned<GMANFace>>& faces, GMANVertex* corners[GMAN_NFACE_VERTS], GMANSurface* surface,
             RtInt sides, RtToken orientation) {
  auto face = gman::make<GMANFace>(corners, surface);
  face->calcNormal();
  face->setSides(sides);
  face->setOrientation(orientation);
  faces.push_back(std::move(face));
}

// Hands every face in faces to surface, in order, leaving faces empty owners.
void adoptFaces(GMANSurface& surface, std::vector<gman::Owned<GMANFace>>& faces) {
  for (auto& face : faces) {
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

gman::Owned<GMANVertex> newShadedVertex(GMANPoint const& location, GMANNormal const& shadingNormal,
                                        GMANNormal const& normal, GMANVector const& normalVec, RtFloat u, RtFloat v,
                                        RtFloat s, RtFloat t, PolygonVertexColor const& own,
                                        gman::Appearance const& appearance, GMANMatrix4 const& cameraToWorld) {
  auto vertex = gman::make<GMANVertex>();
  vertex->setLocation(location);
  vertex->setNormal(normalVec);
  shadeVertex(*vertex, shadingNormal, normal, u, v, s, t, own, appearance, cameraToWorld);
  return vertex;
}

std::optional<GMANColor> blendedColor(std::optional<GMANColor> const& c0, std::optional<GMANColor> const& c1,
                                      std::optional<GMANColor> const& c2, RtFloat w0, RtFloat w1, RtFloat w2) {
  if (!c0 || !c1 || !c2) {
    return std::nullopt;
  }
  return *c0 * w0 + *c1 * w1 + *c2 * w2;
}

PolygonVertexColor blendedVertexColor(PolygonVertexColor const& c0, PolygonVertexColor const& c1,
                                      PolygonVertexColor const& c2, RtFloat w0, RtFloat w1, RtFloat w2) {
  return {blendedColor(c0.Cs, c1.Cs, c2.Cs, w0, w1, w2), blendedColor(c0.Os, c1.Os, c2.Os, w0, w1, w2)};
}

// One new, freshly shaded interior vertex at barycentric weights (w0, w1, w2)
// against a diced triangle's own three corners -- P, u, v, s, t and the vertex's
// own "Cs" and "Os" each the same affine combination of those three corners'
// own values. The shading normal is the normalised blend of cornerNormals by
// the same weights, or the face's own normal when cornerNormals is empty or the
// blend fails.
gman::Owned<GMANVertex>
dicedGridVertex(GMANPoint const& p0, GMANPoint const& p1, GMANPoint const& p2, PolygonVertexTexCoord const& tc0,
                PolygonVertexTexCoord const& tc1, PolygonVertexTexCoord const& tc2, PolygonVertexColor const& vc0,
                PolygonVertexColor const& vc1, PolygonVertexColor const& vc2, RtFloat w0, RtFloat w1, RtFloat w2,
                std::optional<std::array<GMANVector, 3>> const& cornerNormals, GMANNormal const& normal,
                GMANVector const& normalVec, gman::Appearance const& appearance, GMANMatrix4 const& cameraToWorld) {
  const auto u = tc0.u * w0 + tc1.u * w1 + tc2.u * w2;
  const auto v = tc0.v * w0 + tc1.v * w1 + tc2.v * w2;
  const auto s = tc0.s * w0 + tc1.s * w1 + tc2.s * w2;
  const auto t = tc0.t * w0 + tc1.t * w1 + tc2.t * w2;
  const auto shadingNormal =
      cornerNormals
          ? shadingNormalOf((*cornerNormals)[0] * w0 + (*cornerNormals)[1] * w1 + (*cornerNormals)[2] * w2, normal)
          : normal;
  return newShadedVertex(p0 * w0 + p1 * w1 + p2 * w2, shadingNormal, normal, normalVec, u, v, s, t,
                         blendedVertexColor(vc0, vc1, vc2, w0, w1, w2), appearance, cameraToWorld);
}

RtFloat edgeBlend(RtFloat lo, RtFloat hi, RtFloat loWeight, RtFloat hiWeight) {
  return std::fma(hi, hiWeight, lo * loWeight);
}

std::optional<GMANColor> edgeBlendedColor(std::optional<GMANColor> const& lo, std::optional<GMANColor> const& hi,
                                          RtFloat loWeight, RtFloat hiWeight) {
  if (!lo || !hi) {
    return std::nullopt;
  }
  return GMANColor(edgeBlend(lo->getRed(), hi->getRed(), loWeight, hiWeight),
                   edgeBlend(lo->getGreen(), hi->getGreen(), loWeight, hiWeight),
                   edgeBlend(lo->getBlue(), hi->getBlue(), loWeight, hiWeight));
}

// One new, freshly shaded vertex: the k-th of m division points of the edge
// between the vertices lo and hi, which the caller orders by camera-space
// (x, y, z), lo first. P, u, v, s, t and the shading-normal blend are each the
// affine combination of those two vertices' own values at weights (m - k) / m
// and k / m, as are the vertex's own "Cs" and "Os". This one function computes
// every edge vertex, with std::fma fixing each sum's rounding, so two triangles
// that share an edge get bit-identical vertices on it whatever the compiler's
// contraction setting.
gman::Owned<GMANVertex> dicedEdgeVertex(RtInt lo, RtInt hi, RtInt k, RtInt m,
                                        std::vector<GMANPoint> const& vertexLocations,
                                        std::vector<PolygonVertexTexCoord> const& texCoords,
                                        std::vector<PolygonVertexColor> const& vertexColors,
                                        std::vector<GMANVector> const& vertexNormals, GMANNormal const& normal,
                                        GMANVector const& normalVec, gman::Appearance const& appearance,
                                        GMANMatrix4 const& cameraToWorld) {
  const auto hiWeight = (RtFloat)k / (RtFloat)m;
  const auto loWeight = (RtFloat)(m - k) / (RtFloat)m;
  const auto blend = [loWeight, hiWeight](RtFloat a, RtFloat b) { return edgeBlend(a, b, loWeight, hiWeight); };

  auto const& p0 = vertexLocations[lo];
  auto const& p1 = vertexLocations[hi];
  auto const& tc0 = texCoords[lo];
  auto const& tc1 = texCoords[hi];
  const auto location =
      GMANPoint(blend(p0.getX(), p1.getX()), blend(p0.getY(), p1.getY()), blend(p0.getZ(), p1.getZ()));

  auto shadingNormal = normal;
  if (!vertexNormals.empty()) {
    auto const& n0 = vertexNormals[lo];
    auto const& n1 = vertexNormals[hi];
    const auto blended =
        GMANVector(blend(n0.getX(), n1.getX()), blend(n0.getY(), n1.getY()), blend(n0.getZ(), n1.getZ()));
    shadingNormal = shadingNormalOf(blended, normal);
  }
  const auto color = PolygonVertexColor{edgeBlendedColor(vertexColors[lo].Cs, vertexColors[hi].Cs, loWeight, hiWeight),
                                        edgeBlendedColor(vertexColors[lo].Os, vertexColors[hi].Os, loWeight, hiWeight)};
  return newShadedVertex(location, shadingNormal, normal, normalVec, blend(tc0.u, tc1.u), blend(tc0.v, tc1.v),
                         blend(tc0.s, tc1.s), blend(tc0.t, tc1.t), color, appearance, cameraToWorld);
}

using VertexRow = std::vector<GMANVertex*>;

VertexRow diceEdge(RtInt from, RtInt to, RtInt count, std::vector<GMANPoint> const& vertexLocations,
                   std::vector<PolygonVertexTexCoord> const& texCoords,
                   std::vector<PolygonVertexColor> const& vertexColors, std::vector<GMANVector> const& vertexNormals,
                   GMANNormal const& normal, GMANVector const& normalVec, gman::Appearance const& appearance,
                   GMANMatrix4 const& cameraToWorld, std::vector<gman::Owned<GMANVertex>>& vertices) {
  auto row = VertexRow(count + 1);
  row.front() = vertices[from].get();
  row.back() = vertices[to].get();

  const auto fromIsLesser = !locationPrecedes(vertexLocations[to], vertexLocations[from]);
  const auto lo = fromIsLesser ? from : to;
  const auto hi = fromIsLesser ? to : from;
  for (auto k = 1; k < count; k++) {
    const auto fromLo = fromIsLesser ? k : count - k;
    vertices.push_back(dicedEdgeVertex(lo, hi, fromLo, count, vertexLocations, texCoords, vertexColors, vertexNormals,
                                       normal, normalVec, appearance, cameraToWorld));
    row[k] = vertices.back().get();
  }
  return row;
}

struct FacetSink {
  std::vector<gman::Owned<GMANFace>>& faces;
  GMANSurface* surface;
  RtInt sides;
  RtToken orientation;

  void add(GMANVertex* a, GMANVertex* b, GMANVertex* c) const {
    auto corners = std::array<GMANVertex*, GMAN_NFACE_VERTS>{a, b, c, c};
    addFace(faces, corners.data(), surface, sides, orientation);
  }
};

// Splits each unit cell of an n-division triangular grid into an "up"
// triangle (a,b), (a+1,b), (a,b+1) and, unless it is the row's last cell, a
// "down" triangle (a+1,b), (a+1,b+1), (a,b+1) -- the standard triangulated
// grid, n*n facets total. GMANFace's fixed 4-vertex shape repeats the 3rd slot
// in the 4th, the same idiom every quadric's pole face already uses for a
// degenerate triangle.
void addGridFacets(std::vector<GMANVertex*> const& grid, RtInt n, FacetSink const& sink) {
  for (auto a = 0; a < n; a++) {
    for (auto b = 0; b < n - a; b++) {
      sink.add(grid[dicedGridIndex(a, b, n)], grid[dicedGridIndex(a + 1, b, n)], grid[dicedGridIndex(a, b + 1, n)]);
      if (b < n - a - 1) {
        sink.add(grid[dicedGridIndex(a + 1, b, n)], grid[dicedGridIndex(a + 1, b + 1, n)],
                 grid[dicedGridIndex(a, b + 1, n)]);
      }
    }
  }
}

void stitchBand(VertexRow const& outer, VertexRow const& inner, FacetSink const& sink) {
  const auto outerSteps = (RtInt)outer.size() - 1;
  const auto innerSteps = (RtInt)inner.size() - 1;
  auto i = 0;
  auto j = 0;
  while (i < outerSteps || j < innerSteps) {
    const auto advanceOuter = j == innerSteps || (i < outerSteps && (i + 1) * innerSteps <= (j + 1) * outerSteps);
    if (advanceOuter) {
      sink.add(outer[i], outer[i + 1], inner[j]);
      i++;
    } else {
      sink.add(outer[i], inner[j + 1], inner[j]);
      j++;
    }
  }
}

RtInt longestCount(std::array<RtInt, 3> const& counts) { return std::max({counts[0], counts[1], counts[2]}); }

bool equalCounts(std::array<RtInt, 3> const& counts) { return counts[0] == counts[1] && counts[1] == counts[2]; }

RtInt diceFacetCount(std::array<RtInt, 3> const& counts) {
  const auto n = longestCount(counts);
  if (equalCounts(counts)) {
    return n * n;
  }
  const auto boundary = counts[0] + counts[1] + counts[2];
  if (n == 2) {
    return boundary - 2;
  }
  const auto inner = n - 3;
  return inner * inner + 3 * inner + boundary;
}

// Three equal counts n: the barycentric grid, its boundary slots the edges'
// own vertices and every other slot an interior vertex at weights (a/n, b/n).
void addEqualCountFacets(std::array<VertexRow, 3> const& edges, RtInt n, auto const& interiorVertex,
                         FacetSink const& sink) {
  auto grid = std::vector<GMANVertex*>((n + 1) * (n + 2) / 2);
  for (auto a = 0; a <= n; a++) {
    for (auto b = 0; b <= n - a; b++) {
      auto& slot = grid[dicedGridIndex(a, b, n)];
      if (b == 0) {
        slot = edges[0][a];
      } else if (a == 0) {
        slot = edges[2][n - b];
      } else if (a + b == n) {
        slot = edges[1][b];
      } else {
        slot = interiorVertex(a, b, n);
      }
    }
  }
  addGridFacets(grid, n, sink);
}

// Largest count 2: the boundary ring fanned from the midpoint of a divided
// edge, its vertex count less two facets.
void addFannedFacets(std::array<VertexRow, 3> const& edges, std::array<RtInt, 3> const& counts, FacetSink const& sink) {
  auto ring = VertexRow();
  for (auto const& edge : edges) {
    ring.insert(ring.end(), edge.begin(), edge.end() - 1);
  }
  const auto divided = std::find(counts.begin(), counts.end(), 2) - counts.begin();
  std::rotate(ring.begin(), std::find(ring.begin(), ring.end(), edges[divided][1]), ring.end());
  for (auto t = std::size_t{1}; t + 1 < ring.size(); t++) {
    sink.add(ring[0], ring[t], ring[t + 1]);
  }
}

// Largest count n of 3 or more: the vertices of the grid's lattice off the
// boundary ring form an inner grid of n - 3 divisions, and a band on each side
// of the triangle is stitched from its boundary row to the inner grid's
// parallel one (stitchBand): (n-3)^2 facets inside plus one per step of either
// row of each band.
void addStitchedFacets(std::array<VertexRow, 3> const& edges, RtInt n, auto const& interiorVertex,
                       FacetSink const& sink) {
  const auto inner = n - 3;
  auto grid = std::vector<GMANVertex*>((inner + 1) * (inner + 2) / 2);
  for (auto a = 0; a <= inner; a++) {
    for (auto b = 0; b <= inner - a; b++) {
      grid[dicedGridIndex(a, b, inner)] = interiorVertex(a + 1, b + 1, n);
    }
  }
  addGridFacets(grid, inner, sink);

  auto innerEdges = std::array<VertexRow, 3>{VertexRow(inner + 1), VertexRow(inner + 1), VertexRow(inner + 1)};
  for (auto k = 0; k <= inner; k++) {
    innerEdges[0][k] = grid[dicedGridIndex(k, 0, inner)];
    innerEdges[1][k] = grid[dicedGridIndex(inner - k, k, inner)];
    innerEdges[2][k] = grid[dicedGridIndex(0, inner - k, inner)];
  }
  for (auto e = 0; e < 3; e++) {
    stitchBand(edges[e], innerEdges[e], sink);
  }
}

// Dices one ear-clipped triangle (corners i0, i1, i2, indexing
// vertexLocations/texCoords/vertexColors/vertexNormals/vertices) into facets,
// counts the divisions of its edges i0-i1, i1-i2 and i2-i0, appending every
// newly shaded vertex to vertices and every facet to faceList. The facets'
// corners borrow from vertices, which owns each vertex. Each edge takes its
// vertices from diceEdge, so two triangles that share an edge, an ear-clip
// diagonal or an edge between two faces, put the same vertices on it whichever
// way each walks it. The triangle's own three corners reuse their GMANVertex
// objects; every other vertex is the triangle's own, even along a common
// diagonal.
//
// Three equal counts n keep the barycentric grid (addEqualCountFacets): n*n
// facets. Unequal counts, n the largest, emit at most n*n facets, every one
// wound as the grid's are and every facet edge either on the triangle's
// boundary or shared with exactly one other facet: stitched bands for n of 3
// or more (addStitchedFacets), a fan for n of 2 (addFannedFacets).
void dicePolygonTriangle(RtInt i0, RtInt i1, RtInt i2, std::vector<GMANPoint> const& vertexLocations,
                         std::vector<PolygonVertexTexCoord> const& texCoords,
                         std::vector<PolygonVertexColor> const& vertexColors,
                         std::vector<GMANVector> const& vertexNormals, GMANNormal const& normal,
                         GMANVector const& normalVec, gman::Appearance const& appearance,
                         GMANMatrix4 const& cameraToWorld, RtInt sides, RtToken orientation, GMANSurface* surface,
                         std::vector<gman::Owned<GMANVertex>>& vertices, std::vector<gman::Owned<GMANFace>>& faceList,
                         std::array<RtInt, 3> const& counts) {
  auto const& p0 = vertexLocations[i0];
  auto const& p1 = vertexLocations[i1];
  auto const& p2 = vertexLocations[i2];
  auto const& tc0 = texCoords[i0];
  auto const& tc1 = texCoords[i1];
  auto const& tc2 = texCoords[i2];
  auto const& vc0 = vertexColors[i0];
  auto const& vc1 = vertexColors[i1];
  auto const& vc2 = vertexColors[i2];
  auto cornerNormals = std::optional<std::array<GMANVector, 3>>();
  if (!vertexNormals.empty()) {
    cornerNormals = std::array<GMANVector, 3>{vertexNormals[i0], vertexNormals[i1], vertexNormals[i2]};
  }

  const auto interiorVertex = [&](RtInt a, RtInt b, RtInt n) {
    const auto w1 = (RtFloat)a / (RtFloat)n;
    const auto w2 = (RtFloat)b / (RtFloat)n;
    const auto w0 = (RtFloat)1.0 - w1 - w2;
    vertices.push_back(dicedGridVertex(p0, p1, p2, tc0, tc1, tc2, vc0, vc1, vc2, w0, w1, w2, cornerNormals, normal,
                                       normalVec, appearance, cameraToWorld));
    return vertices.back().get();
  };

  const auto ends = std::array<std::array<RtInt, 2>, 3>{{{i0, i1}, {i1, i2}, {i2, i0}}};
  auto edges = std::array<VertexRow, 3>();
  for (auto e = 0; e < 3; e++) {
    edges[e] = diceEdge(ends[e][0], ends[e][1], counts[e], vertexLocations, texCoords, vertexColors, vertexNormals,
                        normal, normalVec, appearance, cameraToWorld, vertices);
  }

  const auto sink = FacetSink{faceList, surface, sides, orientation};
  const auto n = longestCount(counts);
  if (equalCounts(counts)) {
    addEqualCountFacets(edges, n, interiorVertex, sink);
    return;
  }
  if (n == 2) {
    addFannedFacets(edges, counts, sink);
    return;
  }
  addStitchedFacets(edges, n, interiorVertex, sink);
}

// One polygon face's own body and vertices, built apart from the mesh and
// handed on by value. body owns its surface, which owns the face's facets;
// vertices owns every vertex those facets borrow as corners. appendFace moves
// both into the mesh's object.
struct FaceNodes {
  std::vector<gman::Owned<GMANVertex>> vertices;
  gman::Owned<GMANBody> body;
};

// buildFace's own tail, one face at a time: one GMANVertex per entry in
// vertexLocations, triangulated over ring (which may repeat an
// entry at a bridge -- triangulateEarClipping's own comment already covers
// the resulting duplicate position and zero-area corner), each ear-clipped
// triangle then diced and shaded across its own face (dicePolygonTriangle).
// Each triangle's three edges are sized one by one (diceCountFor), so the
// triangle carries no count of its own and any two triangles that share an
// edge, the diagonal of one polygon or the edge between two faces, divide it
// alike.
// ring indexes vertexLocations rather than a face's own vertex array, so the
// two ring slots a bridge duplicates share one GMANVertex and one shaded
// colour instead of splitting the surface. texCoords is index-aligned with
// vertexLocations, not with ring. vertexColors, index-aligned the same way,
// holds each vertex's own "Cs" and "Os". vertexNormals, index-aligned the same
// way, holds each vertex's own "N" and shades it; empty, every vertex shades
// with normalVec. Returns the face's body and its vertices, as FaceNodes.
FaceNodes buildPolygonObject(std::vector<GMANPoint> const& vertexLocations, std::vector<RtInt> const& ring,
                             GMANVector const& normalVec, RtInt sides, RtToken orientation,
                             gman::Appearance const& appearance, GMANMatrix4 const& cameraToWorld,
                             std::vector<PolygonVertexTexCoord> const& texCoords,
                             std::vector<PolygonVertexColor> const& vertexColors,
                             std::vector<GMANVector> const& vertexNormals, RasterProjection const& dicing) {
  auto normal = GMANNormal(normalVec.getX(), normalVec.getY(), normalVec.getZ());

  auto body = gman::make<GMANBody>(GMANColor(), GMANColor());
  auto* surface = body->addSurface(gman::make<GMANSurface>(body.get()));

  const auto nverts = (RtInt)vertexLocations.size();
  auto vertices = std::vector<gman::Owned<GMANVertex>>(nverts);
  for (auto i = 0; i < nverts; i++) {
    vertices[i] = gman::make<GMANVertex>();
    vertices[i]->setLocation(vertexLocations[i]);
    vertices[i]->setNormal(normalVec);

    auto const& tc = texCoords[i];
    const auto shadingNormal = vertexNormals.empty() ? normal : shadingNormalOf(vertexNormals[i], normal);
    shadeVertex(*vertices[i], shadingNormal, normal, tc.u, tc.v, tc.s, tc.t, vertexColors[i], appearance,
                cameraToWorld);
  }

  auto ringPoints = std::vector<GMANPoint>(ring.size());
  for (auto i = std::size_t{0}; i < ring.size(); i++) {
    ringPoints[i] = vertexLocations[ring[i]];
  }
  auto triangles = triangulateEarClipping(ringPoints, normalVec);

  // Each triangle's edge counts, found before any dicing so faceList reserves
  // its exact total instead of every triangle's worst case at the cap.
  auto diceCounts = std::vector<std::array<RtInt, 3>>(triangles.size());
  auto totalFaces = std::size_t{0};
  for (auto i = std::size_t{0}; i < triangles.size(); i++) {
    auto const& tri = triangles[i];
    auto const& a = vertexLocations[ring[tri[0]]];
    auto const& b = vertexLocations[ring[tri[1]]];
    auto const& c = vertexLocations[ring[tri[2]]];
    diceCounts[i] = {diceCountFor(a, b, dicing), diceCountFor(b, c, dicing), diceCountFor(c, a, dicing)};
    totalFaces += (std::size_t)diceFacetCount(diceCounts[i]);
  }

  auto faceList = std::vector<gman::Owned<GMANFace>>();
  faceList.reserve(totalFaces);
  for (auto i = std::size_t{0}; i < triangles.size(); i++) {
    auto const& tri = triangles[i];
    dicePolygonTriangle(ring[tri[0]], ring[tri[1]], ring[tri[2]], vertexLocations, texCoords, vertexColors,
                        vertexNormals, normal, normalVec, appearance, cameraToWorld, sides, orientation, surface,
                        vertices, faceList, diceCounts[i]);
  }
  adoptFaces(*surface, faceList);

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
  RtFloat projU(GMANPoint const& pt) const { return GMANVector(origin, pt).dot(uDir); }
  RtFloat projV(GMANPoint const& pt) const { return GMANVector(origin, pt).dot(vDir); }
};

// A hole's own points stay in "P" order until it is actually bridged (see
// spliceHole): assigning ids and appending to vertexPositions before
// knowing whether the hole's ray meets the ring at all would strand an
// unused GMANVertex for a dropped hole -- one no triangle ever references,
// failing the coverage property every kept vertex must satisfy.
struct Hole {
  std::vector<GMANPoint> points;
  std::vector<RtInt> slots;
  bool reversed;
  RtInt rightmostLocal;
  RtFloat rightmostU;
  RtInt loopIndex;
};

// The outer loop's own frame: uDir is the first edge of non-zero length, so
// the frame rotates with the polygon rather than sitting on a fixed world
// axis a rotated placement would then bridge differently. The longest edge
// seen is kept as a fallback only for an outer loop whose every edge falls
// under the tolerance floor relative to its own bounding box --
// unreachable once the caller's own degeneracy guard has passed, since
// that guard already requires a non-negligible area, but cheap insurance
// against a zero uDir all the same.
PlanarFrame outerFrame(std::vector<GMANPoint> const& outer, GMANVector const& normalVec, RtFloat outerBboxSide) {
  auto uDir = GMANVector();
  auto foundEdge = false;
  auto longestEdge = (RtFloat)0.0;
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
  if (!foundEdge && longestEdge > (RtFloat)0.0) {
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
                               std::vector<std::vector<RtInt>> const& loopSlots, GMANVector const& normalVec,
                               PlanarFrame const& frame) {
  auto holes = std::vector<Hole>();

  for (auto loopIndex = std::size_t{1}; loopIndex < loops.size(); loopIndex++) {
    auto const& loop = loops[loopIndex];
    if (gman::isDegeneratePolygon(loop)) {
      continue; // too few points, or degenerate against its own extent: dropped
    }
    auto holeNewell = gman::newellNormal(loop);

    auto hole = Hole();
    hole.loopIndex = (RtInt)loopIndex;
    hole.points = loop;
    hole.slots = loopSlots[loopIndex];
    // A hole wound the same way as the outer loop would add its area
    // instead of removing it; reversing its traversal order in spliceHole
    // is what turns the bridge into a cut.
    hole.reversed = holeNewell.dot(normalVec) > (RtFloat)0.0;

    hole.rightmostLocal = 0;
    hole.rightmostU = frame.projU(loop[0]);
    for (auto j = std::size_t{1}; j < loop.size(); j++) {
      auto u = frame.projU(loop[j]);
      if (u > hole.rightmostU) {
        hole.rightmostU = u;
        hole.rightmostLocal = (RtInt)j;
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
RtInt nearestCrossedEdge(std::vector<GMANPoint> const& vertexPositions, std::vector<RtInt> const& ring,
                         PlanarFrame const& frame, GMANPoint const& m) {
  const auto mu = frame.projU(m);
  const auto mv = frame.projV(m);
  auto edgeStart = -1;
  auto nearestU = RtFloat{0};
  const auto ringSize = (RtInt)ring.size();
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
RtInt chooseBridgeTarget(std::vector<GMANPoint> const& vertexPositions, std::vector<RtInt> const& ring, RtInt edgeStart,
                         GMANPoint const& m, PlanarFrame const& frame, GMANVector const& normalVec,
                         RtFloat outerBboxSide) {
  const auto ringSize = (RtInt)ring.size();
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
  auto bestCos = RtFloat{0};
  auto bestDist = RtFloat{0};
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
    if (dist == (RtFloat)0.0) {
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
RtInt chooseBridgeSlot(std::vector<GMANPoint> const& vertexPositions, std::vector<RtInt> const& ring, RtInt target,
                       GMANPoint const& m, GMANVector const& normalVec) {
  const auto ringSize = (RtInt)ring.size();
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
void spliceHole(Hole const& hole, RtInt targetSlot, std::vector<GMANPoint>& vertexPositions,
                std::vector<RtInt>& vertexSlots, std::vector<RtInt>& ring) {
  const auto n = (RtInt)hole.points.size();
  const auto ringSize = (RtInt)ring.size();
  const auto bridgeTarget = ring[targetSlot];

  auto base = (RtInt)vertexPositions.size();
  auto ids = std::vector<RtInt>(n);
  for (auto j = 0; j < n; j++) {
    ids[j] = base + j;
  }
  vertexPositions.insert(vertexPositions.end(), hole.points.begin(), hole.points.end());
  vertexSlots.insert(vertexSlots.end(), hole.slots.begin(), hole.slots.end());
  const auto mId = ids[hole.rightmostLocal];

  auto bridged = std::vector<RtInt>();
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
void bridgeHoles(const std::vector<std::vector<GMANPoint>>& loops, const std::vector<std::vector<RtInt>>& loopSlots,
                 const GMANVector& normalVec, RtFloat outerBboxSide, std::vector<GMANPoint>& vertexPositions,
                 std::vector<RtInt>& vertexSlots, std::vector<RtInt>& ring) {
  auto const& outer = loops[0];
  const auto frame = outerFrame(outer, normalVec, outerBboxSide);

  // Outer vertices keep ids 0..outer.size()-1, in "P" order -- the mapping
  // a one-loop face's own vertex chain relies on.
  vertexPositions = outer;
  vertexSlots = loopSlots[0];
  ring.resize(outer.size());
  for (auto i = std::size_t{0}; i < outer.size(); i++) {
    ring[i] = (RtInt)i;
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
                                        std::vector<RtInt> const& vertexSlots) {
  auto vertexNormals = std::vector<GMANVector>();
  if (!pointNormals.empty()) {
    vertexNormals.reserve(vertexSlots.size());
    for (const auto slot : vertexSlots) {
      vertexNormals.push_back(pointNormals[slot]);
    }
  }
  return vertexNormals;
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
// Returns nothing for a degenerate or under-three-point outer loop -- the
// caller skips the face rather than treating it as fatal.
std::optional<FaceNodes> buildFace(std::vector<std::vector<GMANPoint>> const& loops,
                                   std::vector<std::vector<RtInt>> const& loopSlots,
                                   std::vector<PolygonVertexTexCoord> const& pointTexCoords,
                                   std::vector<GMANVector> const& pointNormals, std::size_t face,
                                   gman::PolygonColors const& pointCs, gman::PolygonColors const& pointOs, RtInt sides,
                                   RtToken orientation, gman::Appearance const& appearance,
                                   GMANMatrix4 const& cameraToWorld, RasterProjection const& dicing) {
  auto const& outer = loops[0];
  if (gman::isDegeneratePolygon(outer)) {
    return std::nullopt; // fully degenerate: no plane worth shading or filling
  }
  auto outerBboxSide = gman::boundingBoxExtent(outer);
  auto normalVec = gman::newellNormal(outer);
  normalVec = gman::normalized(normalVec).value_or(normalVec);

  auto vertexLocations = std::vector<GMANPoint>();
  auto vertexSlots = std::vector<RtInt>();
  auto ring = std::vector<RtInt>();
  bridgeHoles(loops, loopSlots, normalVec, outerBboxSide, vertexLocations, vertexSlots, ring);

  auto texCoords = std::vector<PolygonVertexTexCoord>(vertexLocations.size());
  for (auto i = std::size_t{0}; i < vertexSlots.size(); i++) {
    texCoords[i] = pointTexCoords[vertexSlots[i]];
  }

  auto vertexColors = std::vector<PolygonVertexColor>(vertexLocations.size());
  for (auto i = std::size_t{0}; i < vertexSlots.size(); i++) {
    const auto point = (std::size_t)vertexSlots[i];
    vertexColors[i] = {pointCs.at(face, point), pointOs.at(face, point)};
  }

  return buildPolygonObject(vertexLocations, ring, normalVec, sides, orientation, appearance, cameraToWorld, texCoords,
                            vertexColors, vertexNormalsAt(pointNormals, vertexSlots), dicing);
}

// Appends one surviving face's body and vertices onto a mesh's object, which
// takes ownership of both, so one object owns every face's worth: one
// primitive, many bodies. Contrast addFace: that adds a single face to a face
// list; appendFace joins a whole face's already-built body and vertices onto
// a mesh. A face contributes more than one vertex, unlike the object's single
// body per face.
void appendFace(GMANObject& object, FaceNodes face) {
  object.addBody(std::move(face.body));
  adoptVertices(object, face.vertices);
}

std::vector<int> weldRepresentatives(gman::ParametricEdges const& edges) {
  constexpr auto last = gman::kParametricDiceCount;
  constexpr auto side = last + 1;
  auto representative = std::vector<int>(side * side);
  for (auto index = 0; index < side * side; index++) {
    representative[index] = index;
  }

  const auto root = [&representative](int index) {
    while (representative[index] != index) {
      index = representative[index];
    }
    return index;
  };
  const auto join = [&representative, &root](int a, int b) {
    const auto rootA = root(a);
    const auto rootB = root(b);
    representative[std::max(rootA, rootB)] = std::min(rootA, rootB);
  };

  for (auto i = 0; i <= last; i++) {
    for (auto j = 0; j <= last; j++) {
      const auto index = side * i + j;
      if (edges.uClosed && i == last) {
        join(index, j);
      }
      if (edges.vClosed && j == last) {
        join(index, side * i);
      }
      if (edges.vMinCollapsed && j == 0) {
        join(index, 0);
      }
      if (edges.vMaxCollapsed && j == last) {
        join(index, last);
      }
    }
  }

  for (auto index = 0; index < side * side; index++) {
    representative[index] = root(index);
  }
  return representative;
}

// The corners of grid face (i, j) in winding order. A face on a collapsed v = 1
// edge has its second and third corners at one point; rotating its corners puts
// the triangle's three distinct vertices first and keeps the winding, so
// GMANFace::calcNormal crosses two real edges instead of rounding noise.
std::array<GMANVertex*, GMAN_NFACE_VERTS> faceCorners(std::vector<gman::Owned<GMANVertex>> const& vertices, int i,
                                                      int j, gman::ParametricEdges const& edges) {
  constexpr auto side = gman::kParametricDiceCount + 1;
  auto corners = std::array<GMANVertex*, GMAN_NFACE_VERTS>{
      vertices[side * i + j].get(), vertices[side * i + (j + 1)].get(), vertices[side * (i + 1) + (j + 1)].get(),
      vertices[side * (i + 1) + j].get()};
  const auto collapsedFan = edges.vMaxCollapsed && j == gman::kParametricDiceCount - 1 &&
                            corners[1]->getLocation() == corners[2]->getLocation();
  if (collapsedFan) {
    std::rotate(corners.begin(), corners.end() - 1, corners.end());
  }
  return corners;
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
  const auto pointCount = (RtInt)(p.size() / 3);

  auto pointTexCoords = resolvePolygonTextureCoordinates(mesh.parameters(), pointCount, p.data());
  const auto pointNormals = gman::cameraSpacePointNormals(mesh.parameters(), (std::size_t)pointCount, t);
  const auto pointCs = gman::polygonColors(mesh.parameters(), RI_CS, (std::size_t)pointCount, mesh.faceCount());
  const auto pointOs = gman::polygonColors(mesh.parameters(), RI_OS, (std::size_t)pointCount, mesh.faceCount());

  auto sides = attr.getSides();
  auto orientation = attr.getOrientation();
  const auto appearance = gman::appearanceOf(attr);
  const auto cameraToWorld = opt.getCameraToWorld();
  const auto dicing = rasterProjectionFor(opt, attr);

  auto object = gman::make<GMANObject>();

  for (auto i = std::size_t{0}; i < mesh.faceCount(); i++) {
    const auto faceLoops = mesh.face(i);
    auto loops = std::vector<std::vector<GMANPoint>>(faceLoops.size());
    auto loopSlots = std::vector<std::vector<RtInt>>(faceLoops.size());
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
gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSPatchMesh(RtToken type, RtInt nu, RtToken uwrap, RtInt nv,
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
gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSNuPatch(RtInt nu, RtInt uorder, RtFloat uknot[],
                                                                    RtFloat umin, RtFloat umax, RtInt nv, RtInt vorder,
                                                                    RtFloat vknot[], RtFloat vmin, RtFloat vmax,
                                                                    GMANParameterList pl, GMANOptions const& opt,
                                                                    GMANAttributes const& attr,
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

gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSSphere(RtFloat radius, RtFloat zmin, RtFloat zmax,
                                                                   RtFloat tmax, GMANParameterList pl,
                                                                   GMANOptions const& opt, GMANAttributes const& attr,
                                                                   GMANTransform const& t) {
  auto sphere = GMANSphere(radius, zmin, zmax, tmax, pl);
  return createParametric(&sphere, t, attr, gman::resolveParametricCorners(pl, attr), opt);
};

gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSCone(RtFloat height, RtFloat radius, RtFloat tmax,
                                                                 GMANParameterList pl, GMANOptions const& opt,
                                                                 GMANAttributes const& attr, GMANTransform const& t) {
  auto cone = GMANCone(height, radius, tmax, pl);
  return createParametric(&cone, t, attr, gman::resolveParametricCorners(pl, attr), opt);
};

gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSCylinder(RtFloat radius, RtFloat zmin, RtFloat zmax,
                                                                     RtFloat tmax, GMANParameterList pl,
                                                                     GMANOptions const& opt, GMANAttributes const& attr,
                                                                     GMANTransform const& t) {
  auto cylinder = GMANCylinder(radius, zmin, zmax, tmax, pl);
  return createParametric(&cylinder, t, attr, gman::resolveParametricCorners(pl, attr), opt);
};

gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSHyperboloid(RtPoint point1, RtPoint point2, RtFloat tmax,
                                                                        GMANParameterList pl, GMANOptions const& opt,
                                                                        GMANAttributes const& attr,
                                                                        GMANTransform const& t) {
  auto hyperboloid = GMANHyperboloid(point1, point2, tmax, pl);
  return createParametric(&hyperboloid, t, attr, gman::resolveParametricCorners(pl, attr), opt);
};

gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSParaboloid(RtFloat rmax, RtFloat zmin, RtFloat zmax,
                                                                       RtFloat tmax, GMANParameterList pl,
                                                                       GMANOptions const& opt,
                                                                       GMANAttributes const& attr,
                                                                       GMANTransform const& t) {
  auto paraboloid = GMANParaboloid(rmax, zmin, zmax, tmax, pl);
  return createParametric(&paraboloid, t, attr, gman::resolveParametricCorners(pl, attr), opt);
};

gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSDisk(RtFloat height, RtFloat radius, RtFloat tmax,
                                                                 GMANParameterList pl, GMANOptions const& opt,
                                                                 GMANAttributes const& attr, GMANTransform const& t) {
  auto disk = GMANDisk(height, radius, tmax, pl);
  return createParametric(&disk, t, attr, gman::resolveParametricCorners(pl, attr), opt);
};

gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSTorus(RtFloat majrad, RtFloat minrad, RtFloat phimin,
                                                                  RtFloat phimax, RtFloat tmax, GMANParameterList pl,
                                                                  GMANOptions const& opt, GMANAttributes const& attr,
                                                                  GMANTransform const& t) {
  auto torus = GMANTorus(majrad, minrad, phimin, phimax, tmax, pl);
  return createParametric(&torus, t, attr, gman::resolveParametricCorners(pl, attr), opt);
};

gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSBlobby(RtInt /*nleaf*/, RtInt /*ncode*/, RtInt /*code*/[],
                                                                   RtInt /*nflt*/, RtFloat /*flt*/[], RtInt /*nstr*/,
                                                                   RtToken /*str*/[], GMANParameterList /*pl*/,
                                                                   GMANOptions const& /*opt*/,
                                                                   GMANAttributes const& /*attr*/,
                                                                   GMANTransform const& /*t*/) {
  return nullptr;
};

gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSPoints(RtInt /*npoints*/, GMANParameterList /*pl*/,
                                                                   GMANOptions const& /*opt*/,
                                                                   GMANAttributes const& /*attr*/,
                                                                   GMANTransform const& /*t*/) {
  return nullptr;
};

gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSCurves(RtToken /*type*/, RtInt /*ncurves*/,
                                                                   RtInt /*nvertices*/[], RtToken /*wrap*/,
                                                                   GMANParameterList /*pl*/, GMANOptions const& /*opt*/,
                                                                   GMANAttributes const& /*attr*/,
                                                                   GMANTransform const& /*t*/) {
  return nullptr;
};

gman::Owned<GMANPrimitive> GMANRasterPrimitiveFactory::getRSSubdivisionMesh(
    RtToken /*mask*/, RtInt /*nf*/, RtInt /*nverts*/[], RtInt /*verts*/[], RtInt /*ntags*/, RtToken /*tags*/[],
    RtInt /*numargs*/[], RtInt /*intargs*/[], RtFloat /*floatargs*/[], GMANParameterList /*pl*/,
    GMANOptions const& /*opt*/, GMANAttributes const& /*attr*/, GMANTransform const& /*t*/) {
  return nullptr;
};

gman::Owned<GMANObject> GMANRasterPrimitiveFactory::createParametric(GMANParametric* p, GMANTransform const& t,
                                                                     GMANAttributes const& attr,
                                                                     GMANTextureCoordinates const& corners,
                                                                     GMANOptions const& opt) {
  auto sides = attr.getSides();
  auto orientation = attr.getOrientation();

  // The vertex shading normal is object-space (p->getNormal), unlike the
  // face's geometric normal below, which gets to camera space for free as
  // a side effect of crossing already-transformed edges. A plain normal
  // does not get that gift: it needs the CTM's inverse transpose, computed
  // once per primitive rather than once per vertex. Row-vector convention
  // (p*M, translation in row 3) makes the inverse-transpose of M's linear
  // part exactly Minv's own upper-left 3x3 block used as n*Minv.
  const auto ctmInverse = t.interpolate(0.0).inverted();
  if (!ctmInverse) {
    auto error = GMANError(RIE_MATH, RIE_ERROR, "Cannot invert matrix");
    throw error;
  }
  auto const& ctmInv = *ctmInverse;

  // Shading setup, resolved once per primitive rather than once per vertex.
  const auto appearance = gman::appearanceOf(attr);
  const auto cameraToWorld = opt.getCameraToWorld();

  const auto edges = p->edges();
  const auto representatives = weldRepresentatives(edges);

  auto vertices =
      std::vector<gman::Owned<GMANVertex>>((gman::kParametricDiceCount + 1) * (gman::kParametricDiceCount + 1));
  auto faces = std::vector<gman::Owned<GMANFace>>();
  faces.reserve((std::size_t)gman::kParametricDiceCount * (std::size_t)gman::kParametricDiceCount);
  auto body = gman::make<GMANBody>(GMANColor(), GMANColor());
  auto* surface = body->addSurface(gman::make<GMANSurface>(body.get()));

  for (auto i = 0; i < (gman::kParametricDiceCount + 1) * (gman::kParametricDiceCount + 1); i++) {
    vertices[i] = gman::make<GMANVertex>();
  }

  for (auto i = 0; i <= gman::kParametricDiceCount; i++) {
    for (auto j = 0; j <= gman::kParametricDiceCount; j++) {
      // Create a vertex
      auto u = i / (double)gman::kParametricDiceCount;
      auto v = j / (double)gman::kParametricDiceCount;
      const auto objectNormal = p->getNormal(u, v);
      auto normal = GMANVector(
          ctmInv[0][0] * objectNormal.getX() + ctmInv[0][1] * objectNormal.getY() + ctmInv[0][2] * objectNormal.getZ(),
          ctmInv[1][0] * objectNormal.getX() + ctmInv[1][1] * objectNormal.getY() + ctmInv[1][2] * objectNormal.getZ(),
          ctmInv[2][0] * objectNormal.getX() + ctmInv[2][1] * objectNormal.getY() + ctmInv[2][2] * objectNormal.getZ());
      normal = gman::normalized(normal).value_or(normal);
      const auto index = (gman::kParametricDiceCount + 1) * i + j;
      auto* vertex = vertices[index].get();
      if (representatives[index] == index) {
        vertex->setLocation(t.apply(p->getLocation(u, v)));
      } else {
        vertex->setLocation(vertices[representatives[index]]->getLocation());
      }
      vertex->setNormal(normal);

      auto shadingNormal = GMANNormal(normal.getX(), normal.getY(), normal.getZ());
      auto s = bilerpCorner(u, v, corners.s1, corners.s2, corners.s3, corners.s4);
      auto texT = bilerpCorner(u, v, corners.t1, corners.t2, corners.t3, corners.t4);
      shadeVertex(*vertex, shadingNormal, shadingNormal, (RtFloat)u, (RtFloat)v, s, texT, PolygonVertexColor(),
                  appearance, cameraToWorld);
    }
  }

  // A second pass, now that every vertex in the grid has a finalized
  // location: face(i,j) touches vertices (i,j+1) and (i+1,*), which are
  // not visited yet when (i,j) is, so calcNormal() run in the same pass
  // as vertex creation would cross-product against up to three
  // still-default-constructed (0,0,0) vertices. The renderer's own
  // rasterization always reads vertex positions fresh at render time,
  // long after this function returns, so geometry is unaffected either
  // way -- only RiSides 1 culling would read the resulting near-zero,
  // direction-free normal and cull or keep faces at random.
  for (auto i = 0; i < gman::kParametricDiceCount; i++) {
    for (auto j = 0; j < gman::kParametricDiceCount; j++) {
      // Geometric normal, computed from the already-transformed (camera
      // space) vertices: cross(e1', e2') for e'=e*M is proportional to
      // (e1 x e2) transformed by M's inverse transpose, so this needs no
      // separate normal transform. RiSides/RiOrientation travel with the
      // face so gman::faceVisible can answer without depending on renderer-global
      // state that may differ across attribute blocks.
      auto corners = faceCorners(vertices, i, j, edges);
      addFace(faces, corners.data(), surface, sides, orientation);
    }
  }

  adoptFaces(*surface, faces);

  auto object = gman::make<GMANObject>();
  adoptVertices(*object, vertices);
  object->addBody(std::move(body));

  return object;
}
