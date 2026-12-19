/* SPDX-License-Identifier: LGPL-2.1-or-later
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

/*
 * The z-buffer's polygon dicer puts the same vertices on a shared edge from
 * both sides. This suite calls GMANRasterPrimitiveFactory::getRSPolygonMesh
 * directly under a perspective projection (fov 60, 200 by 200) and reads the
 * vertices and facets of the returned GMANObject.
 *
 * Tessellation: a single triangle of edge counts (a, b, c), n the largest,
 * dices to at most n * n facets that cover it, wind with it, and meet edge to
 * edge: every facet edge is shared by at most two facets and exactly
 * a + b + c of them lie on the boundary. Three equal counts keep the
 * barycentric grid: every vertex at weights (a/n, b/n) of the corners and
 * every facet one of the grid's n * n cells.
 *
 * Shared edges: the vertices two triangles put on an edge they share are equal
 * in x, y and z exactly, and number m + 1 on each side, m the edge's own count
 * -- for an ear-clip diagonal, for the edge two faces of a PointsPolygons mesh
 * walk in opposite directions, for the bridge of a GeneralPolygon hole and for
 * the edge two separate Polygon requests share. Every shared edge here has a
 * count that is no power of two, since k / m and 1 - k / m are exact for a
 * power of two and a vertex counted from either end would agree by luck.
 *
 * Every triangle is at camera-space depth z=10, so the projection is affine
 * across it and a length in raster pixels is a fixed multiple of its
 * camera-space length. The fixtures are written in pixels and the oracle
 * reads the counts back from the coordinates as RtFloat stores them.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "checkertexture.h"
#include "gmanattributes.h"
#include "gmandictionary.h"
#include "gmanlightsourcemgr.h"
#include "gmanmath.h"
#include "gmanobject.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpolygonmesh.h"
#include "gmanprimitives.h"
#include "gmanrasterprimitivefactory.h"
#include "gmantexture.h"
#include "gmantransform.h"

namespace {

constexpr RtFloat kFov = 60.0f;
constexpr RtInt kXres = 200;
constexpr RtInt kYres = 200;
constexpr RtFloat kDepth = 10.0f;
constexpr int kDiceCap = 16;
constexpr RtFloat kSharedEdgeShadingRate = 100.0;
constexpr RtFloat kEdgeTolerance = 1e-4;
constexpr RtFloat kTextureColourTolerance = 1e-6;

using Vec = std::array<double, 3>;
using Facet = std::array<GMANVertex const*, 3>;
using Counts = std::array<int, 3>;
using Corners = std::array<GMANPoint, 3>;

GMANOptions makeOptions() {
  auto options = GMANOptions();
  options.setFormat(kXres, kYres, 1);

  auto dictionary = GMANDictionary();
  RtToken tokens[1] = {RI_FOV};
  auto fovValue = kFov;
  RtPointer parms[1] = {&fovValue};
  auto pl = GMANParameterList(dictionary, 1, tokens, parms);
  options.setProjection("perspective", pl);
  return options;
}

double rasterScale() {
  const auto invT = 1.0 / std::tan((kFov / 2.0) * std::numbers::pi / 180.0);
  return (kXres / 2.0) * invT / kDepth;
}

GMANPoint at(double pixelX, double pixelY) {
  return GMANPoint((RtFloat)(pixelX / rasterScale()), (RtFloat)(pixelY / rasterScale()), kDepth);
}

Vec vec(GMANPoint const& p) { return {p.getX(), p.getY(), p.getZ()}; }

Vec minus(Vec const& a, Vec const& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }

Vec plus(Vec const& a, Vec const& b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }

Vec scaled(Vec const& a, double f) { return {a[0] * f, a[1] * f, a[2] * f}; }

double dot(Vec const& a, Vec const& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

Vec cross(Vec const& a, Vec const& b) {
  return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

double length(Vec const& a) { return std::sqrt(dot(a, a)); }

int oracleCount(GMANPoint const& a, GMANPoint const& b, double shadingRate) {
  const auto pixels = rasterScale() * length(minus(vec(a), vec(b)));
  return (int)std::clamp(std::ceil(pixels / std::sqrt(shadingRate)), 1.0, (double)kDiceCap);
}

Counts oracleCounts(Corners const& corners, double shadingRate) {
  return {oracleCount(corners[0], corners[1], shadingRate), oracleCount(corners[1], corners[2], shadingRate),
          oracleCount(corners[2], corners[0], shadingRate)};
}

GMANAttributes plainAttributes(double shadingRate) {
  auto attr = GMANAttributes();
  attr.setShadingRate((RtFloat)shadingRate);
  return attr;
}

// A triangle of the given raster-pixel edge lengths: corner 0 at the origin,
// corner 1 along +x, corner 2 above.
Corners triangleOf(double e01, double e12, double e20) {
  const auto x = (e01 * e01 + e20 * e20 - e12 * e12) / (2.0 * e01);
  const auto y = std::sqrt(e20 * e20 - x * x);
  return {at(0, 0), at(e01, 0), at(x, y)};
}

std::vector<RtFloat> flatten(std::vector<GMANPoint> const& points) {
  auto p = std::vector<RtFloat>();
  for (auto const& point : points) {
    p.push_back(point.getX());
    p.push_back(point.getY());
    p.push_back(point.getZ());
  }
  return p;
}

gman::Owned<GMANPrimitive> dice(std::optional<GMANPolygonMesh> const& mesh, GMANAttributes const& attr) {
  check(mesh.has_value(), "the factory builds a mesh");
  if (!mesh.has_value()) {
    return nullptr;
  }
  const auto options = makeOptions();
  const auto transform = GMANTransform();
  auto factory = GMANRasterPrimitiveFactory();
  return factory.getRSPolygonMesh(*mesh, options, attr, transform);
}

gman::Owned<GMANPrimitive> dicePolygon(std::vector<GMANPoint> const& ring, GMANAttributes const& attr) {
  auto p = flatten(ring);
  auto dictionary = GMANDictionary();
  RtToken tokens[1] = {RI_P};
  RtPointer parms[1] = {p.data()};
  return dice(gman::polygonMesh((RtInt)ring.size(), dictionary, 1, tokens, parms, nullptr), attr);
}

gman::Owned<GMANPrimitive> diceGeneralPolygon(std::vector<std::vector<GMANPoint>> const& loops,
                                              GMANAttributes const& attr) {
  auto nverts = std::vector<RtInt>();
  auto points = std::vector<GMANPoint>();
  for (auto const& loop : loops) {
    nverts.push_back((RtInt)loop.size());
    points.insert(points.end(), loop.begin(), loop.end());
  }
  auto p = flatten(points);
  auto dictionary = GMANDictionary();
  RtToken tokens[1] = {RI_P};
  RtPointer parms[1] = {p.data()};
  return dice(gman::generalPolygonMesh((RtInt)loops.size(), nverts.data(), dictionary, 1, tokens, parms, nullptr),
              attr);
}

// verts indexes points as RiPointsPolygonsV's own "verts" does; st, when not
// empty, supplies "st" per point.
gman::Owned<GMANPrimitive> dicePointsPolygons(std::vector<RtInt> nverts, std::vector<RtInt> verts,
                                              std::vector<GMANPoint> const& points, std::vector<RtFloat> st,
                                              GMANAttributes const& attr) {
  auto p = flatten(points);
  auto dictionary = GMANDictionary();
  RtToken tokens[2] = {RI_P, const_cast<RtToken>("st")};
  RtPointer parms[2] = {p.data(), st.data()};
  const auto n = st.empty() ? 1 : 2;
  return dice(gman::pointsPolygonsMesh((RtInt)nverts.size(), nverts.data(), verts.data(), dictionary, n, tokens, parms,
                                       nullptr),
              attr);
}

std::vector<Facet> facetsOf(GMANBody const& body) {
  auto facets = std::vector<Facet>();
  for (auto const& surface : body.surfaces()) {
    for (auto const& face : surface.faces()) {
      facets.push_back({face.getVertex(0), face.getVertex(1), face.getVertex(2)});
    }
  }
  return facets;
}

std::vector<GMANVertex const*> verticesOf(std::vector<Facet> const& facets) {
  auto unique = std::set<GMANVertex const*>();
  for (auto const& facet : facets) {
    unique.insert(facet.begin(), facet.end());
  }
  return std::vector<GMANVertex const*>(unique.begin(), unique.end());
}

std::vector<GMANVertex const*> chainOf(GMANObject* object) {
  auto chain = std::vector<GMANVertex const*>();
  for (auto const& v : object->vertices()) {
    chain.push_back(&v);
  }
  return chain;
}

double facetArea(Facet const& facet) {
  const auto a = vec(facet[0]->getLocation());
  return 0.5 * length(cross(minus(vec(facet[1]->getLocation()), a), minus(vec(facet[2]->getLocation()), a)));
}

Vec facetNormal(Facet const& facet) {
  const auto a = vec(facet[0]->getLocation());
  return cross(minus(vec(facet[1]->getLocation()), a), minus(vec(facet[2]->getLocation()), a));
}

// Barycentric weights (w0, w1, w2) of p against the triangle a, b, c.
Vec barycentric(Vec const& a, Vec const& b, Vec const& c, Vec const& p) {
  const auto v0 = minus(b, a);
  const auto v1 = minus(c, a);
  const auto v2 = minus(p, a);
  const auto d00 = dot(v0, v0);
  const auto d01 = dot(v0, v1);
  const auto d11 = dot(v1, v1);
  const auto d20 = dot(v2, v0);
  const auto d21 = dot(v2, v1);
  const auto denominator = d00 * d11 - d01 * d01;
  const auto w1 = (d11 * d20 - d01 * d21) / denominator;
  const auto w2 = (d00 * d21 - d01 * d20) / denominator;
  return {1.0 - w1 - w2, w1, w2};
}

using VertexPair = std::pair<GMANVertex const*, GMANVertex const*>;

VertexPair edgeKey(GMANVertex const* a, GMANVertex const* b) {
  return std::less<GMANVertex const*>()(a, b) ? VertexPair{a, b} : VertexPair{b, a};
}

// The facets of a diced triangle with edge counts, against the triangle itself:
// the budget, area, winding, edge-to-edge meeting and, for equal counts,
// the barycentric grid.
void checkTessellation(std::string const& label, Corners const& corners, Counts const& intended) {
  const auto attr = plainAttributes(1.0);
  check(oracleCounts(corners, 1.0) == intended, label + ": the fixture's edges take their intended counts");

  auto prim = dicePolygon({corners[0], corners[1], corners[2]}, attr);
  auto* object = dynamic_cast<GMANObject*>(prim.get());
  check(object != nullptr, label + ": getRSPolygonMesh returns an object");
  if (object == nullptr) {
    return;
  }

  const auto facets = facetsOf(object->bodies().front());
  const auto vertices = verticesOf(facets);
  const auto largest = *std::max_element(intended.begin(), intended.end());
  const auto boundary = intended[0] + intended[1] + intended[2];
  const auto equalCounts = intended[0] == intended[1] && intended[1] == intended[2];
  const auto faceCount = (int)facets.size();

  check(faceCount <= largest * largest,
        label + ": at most " + std::to_string(largest * largest) + " facets (got " + std::to_string(faceCount) + ")");
  check(faceCount >= boundary - 2,
        label + ": at least " + std::to_string(boundary - 2) + " facets (got " + std::to_string(faceCount) + ")");
  check(vertices.size() == chainOf(object).size(), label + ": every vertex of the object is a corner of some facet");

  const auto a = vec(corners[0]);
  const auto b = vec(corners[1]);
  const auto c = vec(corners[2]);
  const auto triangleNormal = cross(minus(b, a), minus(c, a));
  const auto triangleArea = 0.5 * length(triangleNormal);

  auto summedArea = 0.0;
  auto windsWithTriangle = true;
  for (auto const& facet : facets) {
    summedArea += facetArea(facet);
    windsWithTriangle = windsWithTriangle && dot(facetNormal(facet), triangleNormal) > 0.0;
  }
  check(std::fabs(summedArea - triangleArea) <= 1e-4 * triangleArea,
        label + ": facet areas sum to the triangle's (got " + std::to_string(summedArea) + ", expected " +
            std::to_string(triangleArea) + ")");
  check(windsWithTriangle, label + ": every facet's normal agrees with the triangle's");

  auto inside = true;
  for (auto const* v : vertices) {
    const auto w = barycentric(a, b, c, vec(v->getLocation()));
    for (auto weight : w) {
      inside = inside && weight >= -1e-4 && weight <= 1.0 + 1e-4;
    }
  }
  check(inside, label + ": every vertex lies inside the triangle");

  auto uses = std::map<VertexPair, int>();
  for (auto const& facet : facets) {
    for (auto k = 0; k < 3; ++k) {
      ++uses[edgeKey(facet[k], facet[(k + 1) % 3])];
    }
  }
  auto onBoundary = 0;
  auto conforming = true;
  for (auto const& use : uses) {
    onBoundary += use.second == 1 ? 1 : 0;
    conforming = conforming && use.second <= 2;
  }
  check(conforming, label + ": every facet edge is shared by at most two facets");
  check(onBoundary == boundary, label + ": " + std::to_string(boundary) + " facet edges lie on the boundary (got " +
                                    std::to_string(onBoundary) + ")");

  if (!equalCounts) {
    return;
  }
  const auto n = largest;
  check(faceCount == n * n, label + ": equal counts dice to " + std::to_string(n * n) + " facets");
  check((int)vertices.size() == (n + 1) * (n + 2) / 2,
        label + ": equal counts dice to " + std::to_string((n + 1) * (n + 2) / 2) + " vertices");

  const auto longest = GMANMax(length(minus(a, b)), length(minus(b, c)), length(minus(c, a)));
  auto latticeId = std::map<GMANVertex const*, int>();
  auto claimed = std::set<int>();
  auto onLattice = true;
  for (auto const* v : vertices) {
    const auto w = barycentric(a, b, c, vec(v->getLocation()));
    const auto i = (int)std::lround(w[1] * n);
    const auto j = (int)std::lround(w[2] * n);
    const auto expected =
        plus(plus(scaled(a, 1.0 - (double)i / n - (double)j / n), scaled(b, (double)i / n)), scaled(c, (double)j / n));
    onLattice =
        onLattice && i >= 0 && j >= 0 && i + j <= n && length(minus(expected, vec(v->getLocation()))) <= 1e-5 * longest;
    latticeId[v] = i * (n + 1) + j;
    claimed.insert(i * (n + 1) + j);
  }
  check(onLattice && (int)claimed.size() == (int)vertices.size(),
        label + ": every vertex sits at the grid's weights (a/n, b/n), one per lattice point");

  auto cells = std::set<std::array<int, 3>>();
  for (auto i = 0; i < n; ++i) {
    for (auto j = 0; j < n - i; ++j) {
      auto up = std::array<int, 3>{i * (n + 1) + j, (i + 1) * (n + 1) + j, i * (n + 1) + j + 1};
      std::sort(up.begin(), up.end());
      cells.insert(up);
      if (j < n - i - 1) {
        auto down = std::array<int, 3>{(i + 1) * (n + 1) + j, (i + 1) * (n + 1) + j + 1, i * (n + 1) + j + 1};
        std::sort(down.begin(), down.end());
        cells.insert(down);
      }
    }
  }
  auto emitted = std::set<std::array<int, 3>>();
  for (auto const& facet : facets) {
    auto ids = std::array<int, 3>{latticeId[facet[0]], latticeId[facet[1]], latticeId[facet[2]]};
    std::sort(ids.begin(), ids.end());
    emitted.insert(ids);
  }
  check(emitted == cells, label + ": every facet is one of the grid's n * n cells");
}

double along(GMANVertex const* v, GMANPoint const& a, GMANPoint const& b) {
  const auto ab = minus(vec(b), vec(a));
  return dot(minus(vec(v->getLocation()), vec(a)), ab) / dot(ab, ab);
}

double distanceToSegment(GMANVertex const* v, GMANPoint const& a, GMANPoint const& b) {
  const auto ab = minus(vec(b), vec(a));
  const auto t = std::clamp(along(v, a, b), 0.0, 1.0);
  return length(minus(minus(vec(v->getLocation()), vec(a)), scaled(ab, t)));
}

// The vertices lying on the segment a-b, in order along it.
std::vector<GMANVertex const*> onSegment(std::vector<GMANVertex const*> const& vertices, GMANPoint const& a,
                                         GMANPoint const& b) {
  const auto tolerance = kEdgeTolerance * length(minus(vec(a), vec(b)));
  auto found = std::vector<GMANVertex const*>();
  for (auto const* v : vertices) {
    if (distanceToSegment(v, a, b) <= tolerance) {
      found.push_back(v);
    }
  }
  std::stable_sort(found.begin(), found.end(),
                   [&](GMANVertex const* x, GMANVertex const* y) { return along(x, a, b) < along(y, a, b); });
  return found;
}

bool sameLocation(GMANVertex const* x, GMANVertex const* y) {
  auto const& p = x->getLocation();
  auto const& q = y->getLocation();
  return p.getX() == q.getX() && p.getY() == q.getY() && p.getZ() == q.getZ();
}

// Two triangles of one object share the edge a-b, whose count is m: the
// corners a and b are shared vertex objects, and each triangle owns m - 1
// vertices strictly between them. In order along the edge those 2m - 2 come in
// pairs, one from each triangle, equal in x, y and z exactly.
void checkSharedEdgeOneObject(std::string const& label, GMANObject* object, GMANPoint const& a, GMANPoint const& b,
                              int m) {
  const auto found = onSegment(chainOf(object), a, b);
  check((int)found.size() == 2 * m, label + ": " + std::to_string(2 * m) + " vertices on the shared edge (got " +
                                        std::to_string(found.size()) + ")");
  if ((int)found.size() != 2 * m) {
    return;
  }
  auto paired = true;
  auto distinct = true;
  for (auto k = 1; k < m; ++k) {
    paired = paired && sameLocation(found[2 * k - 1], found[2 * k]);
    distinct = distinct && found[2 * k - 1] != found[2 * k];
  }
  check(paired, label + ": the two triangles' vertices on the shared edge are equal in x, y and z exactly");
  check(distinct, label + ": the two triangles own their vertices, equal by value and never shared as objects");
}

// Two bodies or objects each carry m + 1 vertices on the edge a-b, equal in x,
// y and z exactly at every position along it.
void checkSharedEdgeTwoSides(std::string const& label, std::vector<GMANVertex const*> const& sideA,
                             std::vector<GMANVertex const*> const& sideB, GMANPoint const& a, GMANPoint const& b,
                             int m) {
  const auto foundA = onSegment(sideA, a, b);
  const auto foundB = onSegment(sideB, a, b);
  check((int)foundA.size() == m + 1 && (int)foundB.size() == m + 1,
        label + ": " + std::to_string(m + 1) + " vertices on the shared edge from each side (got " +
            std::to_string(foundA.size()) + " and " + std::to_string(foundB.size()) + ")");
  if (foundA.size() != foundB.size()) {
    return;
  }
  auto equal = true;
  for (auto k = std::size_t{0}; k < foundA.size(); ++k) {
    equal = equal && sameLocation(foundA[k], foundB[k]);
  }
  check(equal, label + ": the two sides' vertices on the shared edge are equal in x, y and z exactly");
}

void checkDiagonal() {
  const auto v0 = at(0, 0);
  const auto v1 = at(120, -50);
  const auto v2 = at(62, 0);
  const auto v3 = at(50, 80);
  const auto m = oracleCount(v0, v2, kSharedEdgeShadingRate);
  check(m == 7, "diagonal: the shared edge takes 7 divisions");
  check(oracleCounts({v0, v1, v2}, kSharedEdgeShadingRate) == Counts{13, 8, 7} &&
            oracleCounts({v0, v2, v3}, kSharedEdgeShadingRate) == Counts{7, 9, 10},
        "diagonal: the two triangles' other edges take different counts");

  auto prim = dicePolygon({v0, v1, v2, v3}, plainAttributes(kSharedEdgeShadingRate));
  auto* object = dynamic_cast<GMANObject*>(prim.get());
  check(object != nullptr, "diagonal: getRSPolygonMesh returns an object");
  if (object != nullptr) {
    checkSharedEdgeOneObject("diagonal of one Polygon", object, v0, v2, m);
  }
}

// Two triangles p-q-r and q-p-s of a mesh that share the edge p-q, walked
// forward by the first and backward by the second, on opposite sides of it.
std::vector<GMANPoint> meshPoints() { return {at(20, 75), at(105, 125), at(45, 25), at(140, 155)}; }

void checkMesh() {
  const auto points = meshPoints();
  const auto p = points[0];
  const auto q = points[1];
  const auto r = points[2];
  const auto s = points[3];
  const auto m = oracleCount(p, q, kSharedEdgeShadingRate);
  check(m == 10, "mesh: the shared edge takes 10 divisions");
  check(oracleCounts({p, q, r}, kSharedEdgeShadingRate) == Counts{10, 12, 6} &&
            oracleCounts({q, p, s}, kSharedEdgeShadingRate) == Counts{10, 15, 5},
        "mesh: the two faces' other edges take different counts");

  const auto attr = plainAttributes(kSharedEdgeShadingRate);
  auto prim = dicePointsPolygons({3, 3}, {0, 1, 2, 1, 0, 3}, points, {}, attr);
  auto* object = dynamic_cast<GMANObject*>(prim.get());
  check(object != nullptr, "mesh: getRSPolygonMesh returns an object");
  if (object == nullptr) {
    return;
  }
  const auto bodies = object->bodies();
  check(bodies.size() >= 2, "mesh: two bodies, one per face");
  if (bodies.size() < 2) {
    return;
  }
  checkSharedEdgeTwoSides("mesh, faces walking the edge in opposite directions", verticesOf(facetsOf(bodies[0])),
                          verticesOf(facetsOf(bodies[1])), p, q, m);
}

void checkBridge() {
  const auto outer = std::vector<GMANPoint>{at(0, 0), at(120, 0), at(150, 60), at(120, 120), at(0, 120)};
  const auto hole = std::vector<GMANPoint>{at(66, 60), at(48, 78), at(30, 60), at(48, 42)};
  const auto bridgeOuter = at(150, 60);
  const auto bridgeHole = at(66, 60);
  const auto m = oracleCount(bridgeOuter, bridgeHole, kSharedEdgeShadingRate);
  check(m == 9, "bridge: the bridge takes 9 divisions");

  auto prim = diceGeneralPolygon({outer, hole}, plainAttributes(kSharedEdgeShadingRate));
  auto* object = dynamic_cast<GMANObject*>(prim.get());
  check(object != nullptr, "bridge: getRSPolygonMesh returns an object");
  if (object != nullptr) {
    checkSharedEdgeOneObject("bridge of a GeneralPolygon hole", object, bridgeOuter, bridgeHole, m);
  }
}

// Two Polygon requests, one equilateral so its three edges take one count and
// dice as the grid, one of mixed counts, share the edge p-q.
void checkSeparatePolygons() {
  const auto p = at(0, 0);
  const auto q = at(85, 0);
  const auto r = at(42.5, 73.612);
  const auto s = at(40, -110);
  const auto m = oracleCount(p, q, kSharedEdgeShadingRate);
  check(m == 9, "separate Polygons: the shared edge takes 9 divisions");
  check(oracleCounts({p, q, r}, kSharedEdgeShadingRate) == Counts{9, 9, 9} &&
            oracleCounts({p, q, s}, kSharedEdgeShadingRate) == Counts{9, 12, 12},
        "separate Polygons: one triangle takes equal counts and the other mixed counts");

  const auto attr = plainAttributes(kSharedEdgeShadingRate);
  auto primA = dicePolygon({p, q, r}, attr);
  auto primB = dicePolygon({p, q, s}, attr);
  auto* objectA = dynamic_cast<GMANObject*>(primA.get());
  auto* objectB = dynamic_cast<GMANObject*>(primB.get());
  check(objectA != nullptr && objectB != nullptr, "separate Polygons: both requests return an object");
  if (objectA == nullptr || objectB == nullptr) {
    return;
  }
  checkSharedEdgeTwoSides("two separate Polygon requests", chainOf(objectA), chainOf(objectB), p, q, m);
}

// The mesh case again with "st" per point under a lit, textured surface: the
// colour a vertex takes depends on its s and t, so equal colours along the
// shared edge show both sides read the same endpoint values.
void checkAttributes() {
  const auto texture = std::string("polygonedgedicing_checker.tif");
  check(writeCheckerTexture(texture), "attributes: the checker texture writes");

  auto attr = plainAttributes(kSharedEdgeShadingRate);
  static auto dictionary = GMANDictionary();
  RtToken tokens[1] = {RI_TEXTURENAME};
  char* names[1] = {const_cast<char*>(texture.c_str())};
  RtPointer parms[1] = {names};
  auto textures = gman::TextureRegistry();
  attr.setSurface(RI_PAINTEDPLASTIC, GMANParameterList(dictionary, 1, tokens, parms), textures);
  auto light = gman::make<GMANLight>(GMAN_LIGHT_AMBIENT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(), GMANVector());
  attr.setIlluminate(gmanLightSourceMgr().add(std::move(light)), RI_TRUE);

  const auto points = meshPoints();
  const auto p = points[0];
  const auto q = points[1];
  const auto st = std::vector<RtFloat>{0.1f, 0.1f, 0.9f, 0.1f, 0.4f, 0.9f, 0.6f, 0.0f};
  auto prim = dicePointsPolygons({3, 3}, {0, 1, 2, 1, 0, 3}, points, st, attr);
  auto* object = dynamic_cast<GMANObject*>(prim.get());
  check(object != nullptr, "attributes: getRSPolygonMesh returns an object");
  if (object == nullptr) {
    return;
  }
  const auto bodies = object->bodies();
  if (bodies.size() < 2) {
    check(false, "attributes: two bodies, one per face");
    return;
  }

  const auto sideA = onSegment(verticesOf(facetsOf(bodies[0])), p, q);
  const auto sideB = onSegment(verticesOf(facetsOf(bodies[1])), p, q);
  check(sideA.size() == sideB.size() && sideA.size() > 2, "attributes: both faces carry vertices on the shared edge");
  if (sideA.size() != sideB.size()) {
    return;
  }

  auto worstDifference = 0.0;
  auto spread = 0.0;
  const auto first = sideA.front()->getColor();
  for (auto k = std::size_t{0}; k < sideA.size(); ++k) {
    const auto ca = sideA[k]->getColor();
    const auto cb = sideB[k]->getColor();
    worstDifference =
        GMANMax(worstDifference, (double)std::fabs(ca.getRed() - cb.getRed()),
                (double)std::fabs(ca.getGreen() - cb.getGreen()), (double)std::fabs(ca.getBlue() - cb.getBlue()));
    spread =
        GMANMax(spread, (double)std::fabs(ca.getRed() - first.getRed()),
                (double)std::fabs(ca.getGreen() - first.getGreen()), (double)std::fabs(ca.getBlue() - first.getBlue()));
  }
  check(spread > 1e-3, "attributes: the colour varies along the shared edge, so equal colours say something");
  check(worstDifference <= kTextureColourTolerance,
        "attributes: the two faces' vertices on the shared edge agree in colour (worst difference " +
            std::to_string(worstDifference) + ")");
}

} // namespace

int main() {
  // Equal counts (n, n, n): the barycentric grid.
  checkTessellation("counts (1, 1, 1)", triangleOf(0.5, 0.5, 0.5), {1, 1, 1});
  checkTessellation("counts (2, 2, 2)", triangleOf(1.5, 1.5, 1.5), {2, 2, 2});
  checkTessellation("counts (3, 3, 3)", triangleOf(2.5, 2.5, 2.5), {3, 3, 3});
  checkTessellation("counts (6, 6, 6)", triangleOf(5.5, 5.5, 5.5), {6, 6, 6});
  checkTessellation("counts (16, 16, 16)", triangleOf(15.5, 15.5, 15.5), {16, 16, 16});

  // Two equal, all distinct, one count 1 beside larger ones, one at 16 beside
  // smaller ones, and the small largest counts 2, 3 and 4 that the stitched
  // construction handles apart.
  checkTessellation("counts (9, 9, 5)", triangleOf(8.5, 8.5, 4.5), {9, 9, 5});
  checkTessellation("counts (6, 10, 13)", triangleOf(5.5, 9.5, 12.5), {6, 10, 13});
  checkTessellation("counts (1, 12, 12)", triangleOf(0.5, 11.5, 11.5), {1, 12, 12});
  checkTessellation("counts (1, 2, 2)", triangleOf(0.5, 1.5, 1.5), {1, 2, 2});
  checkTessellation("counts (16, 9, 10)", triangleOf(15.5, 8.5, 9.5), {16, 9, 10});
  checkTessellation("counts (16, 16, 1)", triangleOf(15.5, 15.5, 0.5), {16, 16, 1});
  checkTessellation("counts (2, 1, 1)", triangleOf(1.4, 0.95, 0.95), {2, 1, 1});
  checkTessellation("counts (2, 2, 1)", triangleOf(1.4, 1.4, 0.7), {2, 2, 1});
  checkTessellation("counts (3, 2, 1)", triangleOf(2.4, 1.6, 0.9), {3, 2, 1});
  checkTessellation("counts (3, 3, 1)", triangleOf(2.4, 2.4, 0.8), {3, 3, 1});
  checkTessellation("counts (4, 4, 3)", triangleOf(3.4, 3.4, 2.4), {4, 4, 3});

  checkDiagonal();
  checkMesh();
  checkBridge();
  checkSeparatePolygons();
  checkAttributes();

  return checkSummary("polygonedgedicing holds");
}
