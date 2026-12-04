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
 * GMANRadiosityMesh over a holed GeneralPolygon, a PointsPolygons mesh and
 * a PointsGeneralPolygons face with a hole: element areas against the
 * analytic outer-minus-hole area, node inside flags around a hole, and
 * locate() against hits a GMANRayBVH reports on a mesh face.
 */

#include <cmath>
#include <cstdio>
#include <optional>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanattributes.h"
#include "gmandictionary.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanpolygonmesh.h"
#include "gmanpolygonmeshfactory.h"
#include "gmanradiositymesh.h"
#include "gmanray.h"
#include "gmanraybvh.h"
#include "gmanraypolygon.h"
#include "gmanraypolygonmesh.h"
#include "gmanrayprimitive.h"
#include "gmanrayprimitivefactory.h"
#include "gmantransform.h"
#include "gmanvector.h"
#include "gmanworld.h"

namespace {

// A clipped polygon's own elements sum to its analytic area within this
// relative tolerance -- exact geometry (Sutherland-Hodgman clipping), so
// only float rounding to spend, the same bound
// tests/radiositymesh_test.cpp's own kPolygonAreaRelTolerance uses.
constexpr RtFloat kAreaRelTolerance = 1e-5f;

// The hole's half side, plus a margin for float grid coordinates at its edge.
constexpr RtFloat kHoleHalfSide = 0.5f + 1e-5f;

// A hit's own point, reproduced from its located element's four corner
// positions and weights, must match within this fraction of the cube's own
// edge length -- flat faces, so the round trip is exact up to float
// rounding.
constexpr RtFloat kRoundTripTolerance = 1e-3f;

// ---------------------------------------------------------------------
// Fixture construction, through the factory and GMANRayPrimitiveFactory's own
// getRSPolygonMesh.
// ---------------------------------------------------------------------

std::vector<RtFloat> flattenPoints(std::vector<GMANPoint> const& points) {
  auto p = std::vector<RtFloat>(3 * points.size());
  for (auto i = std::size_t{0}; i < points.size(); ++i) {
    p[3 * i] = points[i].getX();
    p[3 * i + 1] = points[i].getY();
    p[3 * i + 2] = points[i].getZ();
  }
  return p;
}

gman::Owned<GMANPrimitive> buildPolygon(std::vector<GMANPoint> const& outer) {
  const auto nverts = (RtInt)outer.size();
  const auto p = flattenPoints(outer);
  auto dictionary = GMANDictionary();
  RtToken tokens[1] = {RI_P};
  RtPointer parms[1] = {(RtPointer)p.data()};
  const auto mesh = gman::polygonMesh(nverts, dictionary, 1, tokens, parms, nullptr);
  auto options = GMANOptions();
  auto attr = GMANAttributes();
  auto transform = GMANTransform();
  auto factory = GMANRayPrimitiveFactory();
  check(mesh.has_value(), "buildPolygon: the factory builds a mesh");
  if (!mesh.has_value()) {
    return nullptr;
  }
  return factory.getRSPolygonMesh(*mesh, options, attr, transform);
}

gman::Owned<GMANPrimitive> buildGeneralPolygon(std::vector<std::vector<GMANPoint>> const& loops) {
  const auto nloops = (RtInt)loops.size();
  auto nverts = std::vector<RtInt>(nloops);
  auto flat = std::vector<GMANPoint>();
  for (auto i = 0; i < nloops; ++i) {
    nverts[i] = (RtInt)loops[i].size();
    flat.insert(flat.end(), loops[i].begin(), loops[i].end());
  }
  const auto p = flattenPoints(flat);
  auto dictionary = GMANDictionary();
  RtToken tokens[1] = {RI_P};
  RtPointer parms[1] = {(RtPointer)p.data()};
  const auto mesh = gman::generalPolygonMesh(nloops, nverts.data(), dictionary, 1, tokens, parms, nullptr);
  auto options = GMANOptions();
  auto attr = GMANAttributes();
  auto transform = GMANTransform();
  auto factory = GMANRayPrimitiveFactory();
  check(mesh.has_value(), "buildGeneralPolygon: the factory builds a mesh");
  if (!mesh.has_value()) {
    return nullptr;
  }
  return factory.getRSPolygonMesh(*mesh, options, attr, transform);
}

gman::Owned<GMANPrimitive> buildPointsPolygon(std::vector<GMANPoint> const& points,
                                              std::vector<std::vector<RtInt>> const& faces) {
  const auto p = flattenPoints(points);

  const auto npolys = (RtInt)faces.size();
  auto nverts = std::vector<RtInt>(npolys);
  auto verts = std::vector<RtInt>();
  for (auto i = 0; i < npolys; ++i) {
    nverts[i] = (RtInt)faces[i].size();
    verts.insert(verts.end(), faces[i].begin(), faces[i].end());
  }

  auto dictionary = GMANDictionary();
  RtToken tokens[1] = {RI_P};
  RtPointer parms[1] = {(RtPointer)p.data()};
  const auto mesh =
      gman::pointsPolygonsMesh(npolys, nverts.data(), verts.data(), dictionary, 1, tokens, parms, nullptr);
  auto options = GMANOptions();
  auto attr = GMANAttributes();
  auto transform = GMANTransform();
  auto factory = GMANRayPrimitiveFactory();
  check(mesh.has_value(), "buildPointsPolygon: the factory builds a mesh");
  if (!mesh.has_value()) {
    return nullptr;
  }
  return factory.getRSPolygonMesh(*mesh, options, attr, transform);
}

// One PointsGeneralPolygons request: faces holds, per face, its own loops
// (loop 0 the outer boundary, every later loop a hole), each loop a list
// of indices into points.
gman::Owned<GMANPrimitive> buildPointsGeneralPolygons(std::vector<GMANPoint> const& points,
                                                      std::vector<std::vector<std::vector<RtInt>>> const& faces) {
  const auto p = flattenPoints(points);

  const auto npolys = (RtInt)faces.size();
  auto nloops = std::vector<RtInt>(npolys);
  auto nverts = std::vector<RtInt>();
  auto verts = std::vector<RtInt>();
  for (auto i = 0; i < npolys; ++i) {
    nloops[i] = (RtInt)faces[i].size();
    for (auto const& loop : faces[i]) {
      nverts.push_back((RtInt)loop.size());
      verts.insert(verts.end(), loop.begin(), loop.end());
    }
  }

  auto dictionary = GMANDictionary();
  RtToken tokens[1] = {RI_P};
  RtPointer parms[1] = {(RtPointer)p.data()};
  const auto mesh = gman::pointsGeneralPolygonsMesh(npolys, nloops.data(), nverts.data(), verts.data(), dictionary, 1,
                                                    tokens, parms, nullptr);
  auto options = GMANOptions();
  auto attr = GMANAttributes();
  auto transform = GMANTransform();
  auto factory = GMANRayPrimitiveFactory();
  check(mesh.has_value(), "buildPointsGeneralPolygons: the factory builds a mesh");
  if (!mesh.has_value()) {
    return nullptr;
  }
  return factory.getRSPolygonMesh(*mesh, options, attr, transform);
}

// ---------------------------------------------------------------------
// Helpers shared across fixtures.
// ---------------------------------------------------------------------

RtFloat sumElementAreas(GMANRadiosityMesh const& mesh) {
  auto total = RtFloat{0};
  for (auto i = std::size_t{0}; i < mesh.getElementCount(); ++i) {
    total += mesh.getElement(i).area;
  }
  return total;
}

// The z == 0 plane's own shoelace area, independent of the mesh under
// test.
double shoelaceArea(std::vector<GMANPoint> const& loop) {
  auto area = double{0};
  const auto n = loop.size();
  for (auto i = std::size_t{0}; i < n; ++i) {
    auto const& a = loop[i];
    auto const& b = loop[(i + 1) % n];
    area += (double)a.getX() * (double)b.getY() - (double)b.getX() * (double)a.getY();
  }
  return std::fabs(area) * 0.5;
}

RtFloat pointDistance(GMANPoint const& a, GMANPoint const& b) {
  const auto v = GMANVector(a, b);
  return (RtFloat)std::sqrt(v.dot(v));
}

// outerSquare/holeSquare: side 2 and side 1, centred on the origin in the
// z == 0 plane -- the same fixture tests/raypolygonhole_test.cpp casts
// rays through.
std::vector<GMANPoint> outerSquare() {
  return {GMANPoint(-1.0, -1.0, 0.0), GMANPoint(1.0, -1.0, 0.0), GMANPoint(1.0, 1.0, 0.0), GMANPoint(-1.0, 1.0, 0.0)};
}

std::vector<GMANPoint> holeSquare() {
  return {GMANPoint(-0.5, -0.5, 0.0), GMANPoint(0.5, -0.5, 0.0), GMANPoint(0.5, 0.5, 0.0), GMANPoint(-0.5, 0.5, 0.0)};
}

// ---------------------------------------------------------------------
// A. Holes.
// ---------------------------------------------------------------------

// A maxEdgeLength of 0.35 over the outer square's own extent (2) resolves
// to a 6x6 grid, step 1/3, cell boundaries at -1, -2/3, -1/3, 0, 1/3, 2/3,
// 1 -- the hole's own edges at +-0.5 fall at the midpoint of a straddling
// cell on each side, splitting every boundary cell across the hole rather
// than aligning with it.
void testHoledSquareArea() {
  auto prim = buildGeneralPolygon({outerSquare(), holeSquare()});
  auto builder = gman::WorldBuilder();
  builder.add(std::move(prim));

  auto mesh = GMANRadiosityMesh();
  constexpr RtFloat maxEdgeLength = 0.35f;
  const auto world = std::move(builder).freeze();
  mesh.build(world, maxEdgeLength);

  constexpr RtFloat expected = 3.0f; // outer area 4 minus hole area 1
  const auto diced = sumElementAreas(mesh);
  const auto relError = std::fabs(diced - expected) / expected;
  std::printf("area: holed square elements=%zu expected=%.6f diced=%.6f relError=%.6g\n", mesh.getElementCount(),
              expected, diced, relError);
  check(relError < kAreaRelTolerance, "holed square: elements sum to outer minus hole area within 1e-5 relative");

  // A cell wholly inside the hole has all four corners within its closed
  // bounds and no surface left to dice. A straddling cell's own centroid
  // may still fall inside the hole (a concave remainder's centroid need
  // not lie in it), so corners, not centres, decide.
  auto anyElementWhollyInHole = false;
  for (auto i = std::size_t{0}; i < mesh.getElementCount(); ++i) {
    auto allCornersInHole = true;
    for (auto corner : mesh.getElement(i).corners) {
      auto const& p = mesh.getNode(corner).position;
      if (std::fabs(p.getX()) > kHoleHalfSide || std::fabs(p.getY()) > kHoleHalfSide) {
        allCornersInHole = false;
      }
    }
    if (allCornersInHole) {
      anyElementWhollyInHole = true;
    }
  }
  check(!anyElementWhollyInHole, "holed square: no element lies wholly inside the hole");

  auto everyHoleNodeOutside = true;
  for (auto i = std::size_t{0}; i < mesh.getNodeCount(); ++i) {
    auto const& node = mesh.getNode(i);
    // Strictly inside the hole's own bounds: the grid's own node
    // coordinates (a byproduct of the step above) land at 0, +-1/3, well
    // inside +-0.5 with no boundary ambiguity.
    if (std::fabs(node.position.getX()) < 0.5f && std::fabs(node.position.getY()) < 0.5f) {
      if (node.inside) {
        everyHoleNodeOutside = false;
      }
    }
  }
  check(everyHoleNodeOutside, "holed square: every node inside the hole is flagged outside");
}

// An L shape (a unit square notch cut from a 2x2 square): concave, so its
// own diced area proves clipping needs no convexity from the subject.
void testConcaveLShapeArea() {
  const auto lShape = std::vector<GMANPoint>{
      GMANPoint(0.0, 0.0, 0.0), GMANPoint(2.0, 0.0, 0.0), GMANPoint(2.0, 1.0, 0.0),
      GMANPoint(1.0, 1.0, 0.0), GMANPoint(1.0, 2.0, 0.0), GMANPoint(0.0, 2.0, 0.0),
  };
  auto prim = buildPolygon(lShape);
  auto builder = gman::WorldBuilder();
  builder.add(std::move(prim));

  auto mesh = GMANRadiosityMesh();
  const auto world = std::move(builder).freeze();
  mesh.build(world, 0.5f);

  const auto expected = (RtFloat)shoelaceArea(lShape);
  const auto diced = sumElementAreas(mesh);
  const auto relError = std::fabs(diced - expected) / expected;
  std::printf("area: concave L elements=%zu expected=%.6f diced=%.6f relError=%.6g\n", mesh.getElementCount(), expected,
              diced, relError);
  check(relError < kAreaRelTolerance, "concave L: elements sum to its own shoelace area within 1e-5 relative");
}

// ---------------------------------------------------------------------
// B. Meshes.
// ---------------------------------------------------------------------

// A unit cube (side 1, centred on the origin): six PointsPolygons faces,
// vertex order matching tests/polygonmeshbvh_test.cpp's own cubeFaces().
std::vector<GMANPoint> unitCubePoints() {
  constexpr RtFloat h = 0.5f;
  return {
      GMANPoint(-h, -h, -h), GMANPoint(h, -h, -h), GMANPoint(h, h, -h), GMANPoint(-h, h, -h),
      GMANPoint(-h, -h, h),  GMANPoint(h, -h, h),  GMANPoint(h, h, h),  GMANPoint(-h, h, h),
  };
}

std::vector<std::vector<RtInt>> unitCubeFaces() {
  return {
      {0, 1, 2, 3}, // bottom, z == -h
      {4, 5, 6, 7}, // top, z == h
      {0, 3, 7, 4}, // left, x == -h
      {1, 2, 6, 5}, // right, x == h
      {0, 1, 5, 4}, // front, y == -h
      {3, 2, 6, 7}, // back, y == h
  };
}

void testPointsPolygonCubeArea() {
  auto prim = buildPointsPolygon(unitCubePoints(), unitCubeFaces());
  auto builder = gman::WorldBuilder();
  builder.add(std::move(prim));

  auto mesh = GMANRadiosityMesh();
  const auto world = std::move(builder).freeze();
  mesh.build(world, 0.2f);

  constexpr RtFloat expected = 6.0f; // unit cube: 6 faces, area 1 each
  const auto diced = sumElementAreas(mesh);
  const auto relError = std::fabs(diced - expected) / expected;
  std::printf("area: PointsPolygons cube elements=%zu expected=%.6f diced=%.6f relError=%.6g skipped=%zu\n",
              mesh.getElementCount(), expected, diced, relError, mesh.getSkippedCount());
  check(relError < kAreaRelTolerance, "PointsPolygons cube: elements sum to 6 within 1e-5 relative");
  check(mesh.getSkippedCount() == 0, "PointsPolygons cube: the mesh primitive is diced, so none is skipped");
}

// One PointsGeneralPolygons face, outerSquare with holeSquare cut from it,
// through the shared point pool a mesh request gathers vertices from.
void testPointsGeneralPolygonsHoleArea() {
  auto points = outerSquare();
  const auto hole = holeSquare();
  points.insert(points.end(), hole.begin(), hole.end());

  const auto faces = std::vector<std::vector<std::vector<RtInt>>>{{{0, 1, 2, 3}, {4, 5, 6, 7}}};
  auto prim = buildPointsGeneralPolygons(points, faces);
  auto builder = gman::WorldBuilder();
  builder.add(std::move(prim));

  auto mesh = GMANRadiosityMesh();
  const auto world = std::move(builder).freeze();
  mesh.build(world, 0.4f);

  constexpr RtFloat expected = 3.0f; // outer area 4 minus hole area 1
  const auto diced = sumElementAreas(mesh);
  const auto relError = std::fabs(diced - expected) / expected;
  std::printf("area: PointsGeneralPolygons hole elements=%zu expected=%.6f diced=%.6f relError=%.6g\n",
              mesh.getElementCount(), expected, diced, relError);
  check(relError < kAreaRelTolerance, "PointsGeneralPolygons face with a hole: sums to outer minus hole");
}

// ---------------------------------------------------------------------
// C. Lookup through the BVH.
// ---------------------------------------------------------------------

// One axis-aligned ray toward one face of the unit cube from outside it,
// the same construction tests/polygonmeshbvh_test.cpp's own axisRay uses,
// scaled to this file's own half-extent.
GMANRay cubeAxisRay(int axis, RtFloat faceSign, RtFloat u, RtFloat v) {
  RtFloat coord[3];
  const auto other0 = (axis + 1) % 3;
  const auto other1 = (axis + 2) % 3;
  coord[axis] = faceSign * 2.0f;
  coord[other0] = u;
  coord[other1] = v;

  RtFloat dir[3] = {0, 0, 0};
  dir[axis] = -faceSign;
  return GMANRay(GMANPoint(coord[0], coord[1], coord[2]), GMANVector(dir[0], dir[1], dir[2]));
}

void testMeshLookupThroughBVH() {
  auto prim = buildPointsPolygon(unitCubePoints(), unitCubeFaces());
  auto builder = gman::WorldBuilder();
  builder.add(std::move(prim));

  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, 0.2f);

  struct FaceCase {
    int axis;
    RtFloat sign;
  };
  FaceCase const cases[] = {{2, -1.0f}, {2, 1.0f}, {0, -1.0f}, {0, 1.0f}, {1, -1.0f}, {1, 1.0f}};
  // Interior samples and the face's own edges, a hair inside the cube's
  // own +-0.5 half extent: GMANRayPolygon::intersect's even-odd test
  // excludes a ray landing exactly on its own high boundary, a
  // pre-existing property of that test, not of this dicer, so the edge
  // samples below sit in the dicing grid's own last cell without tripping
  // it.
  constexpr RtFloat kEdgeEpsilon = 1e-4f;
  RtFloat const samples[] = {-0.5f + kEdgeEpsilon, -0.3f, 0.0f, 0.3f, 0.5f - kEdgeEpsilon};

  auto everyHitLocates = true;
  auto everyRoundTripOk = true;
  auto hitCount = std::size_t{0};
  auto maxPositionError = RtFloat{0};

  for (auto const& c : cases) {
    for (auto u : samples) {
      for (auto v : samples) {
        const auto ray = cubeAxisRay(c.axis, c.sign, u, v);

        auto hit = GMANHit();
        GMANRayPrimitive const* hitPrimitive = nullptr;
        const auto found = bvh.nearestHit(ray, hit, hitPrimitive);
        if (!found) {
          continue;
        }
        ++hitCount;

        auto location = GMANRadiosityLocation();
        const auto located = mesh.locate(hit, location);
        if (!located) {
          everyHitLocates = false;
          continue;
        }

        auto blended = GMANPoint(0, 0, 0);
        for (auto k = 0; k < 4; ++k) {
          auto const& corner = mesh.getNode(location.corners[k]).position;
          blended = blended + corner * location.weights[k];
        }
        const auto error = pointDistance(blended, hit.point);
        maxPositionError = GMANMax(maxPositionError, error);
        if (error >= kRoundTripTolerance) {
          everyRoundTripOk = false;
        }
      }
    }
  }

  std::printf("lookup: cube hits=%zu maxPositionError=%.6g\n", hitCount, maxPositionError);
  check(hitCount == (std::size_t)(6 * 5 * 5), "cube: every interior and edge ray hits a face");
  check(everyHitLocates, "cube: locate() finds an element for every hit the BVH reports");
  check(everyRoundTripOk, "cube: the blended corner positions reproduce hit.point within tolerance");
}

} // namespace

int main() {
  testHoledSquareArea();
  testConcaveLShapeArea();

  testPointsPolygonCubeArea();
  testPointsGeneralPolygonsHoleArea();

  testMeshLookupThroughBVH();

  return checkSummary("GMANRadiosityMesh dices polygon holes and polygon mesh faces");
}
