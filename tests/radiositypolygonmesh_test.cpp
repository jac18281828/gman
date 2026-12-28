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
 *
 * The groups of a mesh's small faces: their number and area under grids and
 * cameras, the angle that parts two, their centre and normal, the light a hit
 * takes from another side of a cube and across a crease, a hit that no cell
 * around it holds, the bounce round a ball, the energy in a closed ball and in
 * closed cubes and octahedra, samples on bent quads, the covered points of a group, the mean
 * reflectance and transmittance of a group of two kinds and where a group's
 * points lie: on a flat square however it is cut, on overlapping sheets, over
 * an empty part of its box and on the faces they name.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <fstream>
#include <memory>
#include <numbers>
#include <numeric>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanattributes.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmandictionary.h"
#include "gmanlightsourcemgr.h"
#include "gmanlog.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanpolygonmesh.h"
#include "gmanpolygonmeshfactory.h"
#include "gmanradiositymesh.h"
#include "gmanradiositypass.h"
#include "gmanradiositysolver.h"
#include "gmanray.h"
#include "gmanraybvh.h"
#include "gmanrayoccluder.h"
#include "gmanraypolygon.h"
#include "gmanraypolygonmesh.h"
#include "gmanrayprimitive.h"
#include "gmanrayprimitivefactory.h"
#include "gmanshaderenvironment.h"
#include "gmansurfaceshader.h"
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

// The most that nodes of other sides of a cube weigh together at a hit, and the most that a hit's
// weights may miss 1 by.
constexpr gman::WideReal kOtherSideShare = 1e-6;
constexpr gman::WideReal kWeightSumTolerance = 1e-5;

// The most that the nodes across a crease of 60 degrees weigh together at its edge.
constexpr gman::WideReal kCreaseShare = 0.15;

// The largest step of the bounce between hits a degree apart round a ball, as a share of its range.
constexpr gman::WideReal kBallStep = 0.04;

// A closed cube's bounce against its closed form, and the most its readings differ by over the orders
// its faces list their corners in.
constexpr gman::WideReal kCubeBounceTolerance = 0.05;
constexpr gman::WideReal kCubeOrderSpread = 0.03;

// The sum of A_i H_ind of a closed ball of reflectance 0.5 against its sum of A_i H_d.
constexpr gman::WideReal kClosedBallTolerance = 0.03;

// How far a sample may lie from its face's plane, and the least H_d of an element of a bent sheet as a
// share of the greatest.
constexpr RtFloat kPlaneTolerance = 1e-4f;
constexpr gman::WideReal kBentEvenness = 0.9;

// The dark square's bounce under a half black mesh against half of that under a white one.
constexpr gman::WideReal kHalfBounceTolerance = 0.01;

// A group's bounce under a camera that moved against that under one that did not.
constexpr gman::WideReal kCameraBounceTolerance = 1e-3;

// The bounce of a flat square's group against that of the square as one quad.
constexpr gman::WideReal kFlatSquareTolerance = 0.01;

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
  const auto nverts = (int)outer.size();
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
  const auto nloops = (int)loops.size();
  auto nverts = std::vector<int>(nloops);
  auto flat = std::vector<GMANPoint>();
  for (auto i = 0; i < nloops; ++i) {
    nverts[i] = (int)loops[i].size();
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
                                              std::vector<std::vector<int>> const& faces) {
  const auto p = flattenPoints(points);

  const auto npolys = (int)faces.size();
  auto nverts = std::vector<int>(npolys);
  auto verts = std::vector<int>();
  for (auto i = 0; i < npolys; ++i) {
    nverts[i] = (int)faces[i].size();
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
                                                      std::vector<std::vector<std::vector<int>>> const& faces) {
  const auto p = flattenPoints(points);

  const auto npolys = (int)faces.size();
  auto nloops = std::vector<int>(npolys);
  auto nverts = std::vector<int>();
  auto verts = std::vector<int>();
  for (auto i = 0; i < npolys; ++i) {
    nloops[i] = (int)faces[i].size();
    for (auto const& loop : faces[i]) {
      nverts.push_back((int)loop.size());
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

std::vector<std::vector<int>> unitCubeFaces() {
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

  const auto faces = std::vector<std::vector<std::vector<int>>>{{{0, 1, 2, 3}, {4, 5, 6, 7}}};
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
        maxPositionError = std::max(maxPositionError, error);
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

// ---------------------------------------------------------------------
// D. Groups of small faces.
// ---------------------------------------------------------------------

using Faces = std::vector<gman::Owned<GMANRayPolygon>>;

void addFace(Faces& faces, std::vector<GMANPoint> loop, std::vector<GMANVector> normals = {}) {
  auto texCoords = std::vector<std::pair<gman::Real, gman::Real>>(loop.size());
  faces.push_back(gman::make<GMANRayPolygon>(std::move(loop), std::vector<std::vector<GMANPoint>>{},
                                             std::move(texCoords), std::move(normals)));
}

// The parallelogram from corner along u and v, facing u x v, cut n by n into two triangles a cell.
void addTriangles(Faces& faces, GMANPoint const& corner, GMANVector const& u, GMANVector const& v, int n) {
  const auto at = [&](int i, int j) {
    return corner + u * (static_cast<RtFloat>(i) / n) + v * (static_cast<RtFloat>(j) / n);
  };
  for (auto i = 0; i < n; ++i) {
    for (auto j = 0; j < n; ++j) {
      addFace(faces, {at(i, j), at(i + 1, j), at(i + 1, j + 1)});
      addFace(faces, {at(i, j), at(i + 1, j + 1), at(i, j + 1)});
    }
  }
}

// The same parallelogram cut into quads, the corners where i + j is odd raised by lift.
void addQuads(Faces& faces, GMANPoint const& corner, GMANVector const& u, GMANVector const& v, int n,
              GMANVector const& lift = GMANVector()) {
  const auto at = [&](int i, int j) {
    return corner + u * (static_cast<RtFloat>(i) / n) + v * (static_cast<RtFloat>(j) / n) +
           lift * static_cast<RtFloat>((i + j) % 2);
  };
  for (auto i = 0; i < n; ++i) {
    for (auto j = 0; j < n; ++j) {
      addFace(faces, {at(i, j), at(i + 1, j), at(i + 1, j + 1), at(i, j + 1)});
    }
  }
}

// A cube by its centre and its half edges, a right-handed set of three.
struct Cube {
  GMANPoint centre;
  std::array<GMANVector, 3> half;
};

Cube cubeAlong(GMANPoint const& centre, GMANVector const& x, GMANVector const& y, RtFloat halfEdge) {
  const auto unitX = gman::normalized(x).value_or(x);
  const auto unitY = gman::normalized(y).value_or(y);
  return {centre, {unitX * halfEdge, unitY * halfEdge, unitX.cross(unitY) * halfEdge}};
}

// The six faces of cube, facing outward, each cut n by n by add.
template <class Add> Faces cubeFaces(Cube const& cube, Add add) {
  auto const& [x, y, z] = cube.half;
  const auto low = cube.centre + (-x - y - z);
  const auto high = cube.centre + (x + y + z);
  const auto two = RtFloat{2};
  auto faces = Faces();
  add(faces, low, y * two, x * two);
  add(faces, low, x * two, z * two);
  add(faces, low, z * two, y * two);
  add(faces, high, -x * two, -y * two);
  add(faces, high, -z * two, -x * two);
  add(faces, high, -y * two, -z * two);
  return faces;
}

Faces triangleCube(Cube const& cube, int n) {
  return cubeFaces(cube, [n](Faces& faces, GMANPoint const& corner, GMANVector const& u, GMANVector const& v) {
    addTriangles(faces, corner, u, v, n);
  });
}

// The vertex normals of a ball's triangles.
enum class Normals { none, outward, inward };

// A ball of 4 n (n - 1) triangles, n bands from pole to pole.
Faces ball(GMANPoint const& centre, RtFloat radius, int n, Normals vertexNormals) {
  const auto direction = [n](int band, int sector) {
    const auto theta = std::numbers::pi_v<RtFloat> * static_cast<RtFloat>(band) / n;
    const auto phi = std::numbers::pi_v<RtFloat> * static_cast<RtFloat>(sector % (2 * n)) / n;
    return GMANVector(std::sin(theta) * std::cos(phi), -std::cos(theta), std::sin(theta) * std::sin(phi));
  };
  auto faces = Faces();
  const auto add = [&](std::array<std::pair<int, int>, 3> const& corners) {
    auto loop = std::vector<GMANPoint>();
    auto normals = std::vector<GMANVector>();
    for (auto const& [band, sector] : corners) {
      loop.push_back(centre + direction(band, sector) * radius);
      if (vertexNormals != Normals::none) {
        const auto outward = direction(band, sector);
        normals.push_back(vertexNormals == Normals::outward ? outward : -outward);
      }
    }
    addFace(faces, std::move(loop), std::move(normals));
  };
  for (auto a = 0; a < n; ++a) {
    for (auto b = 0; b < 2 * n; ++b) {
      if (a > 0) {
        add({{{a, b}, {a + 1, b}, {a, b + 1}}});
      }
      if (a < n - 1) {
        add({{{a, b + 1}, {a + 1, b}, {a + 1, b + 1}}});
      }
    }
  }
  return faces;
}

gman::Appearance opaque(std::vector<GMANLight const*> lights = {}) {
  auto appearance = gman::Appearance();
  appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  appearance.lights = std::move(lights);
  return appearance;
}

gman::Appearance white(std::vector<GMANLight const*> lights) {
  auto appearance = opaque(std::move(lights));
  appearance.Cs = GMANColor(1.0f, 1.0f, 1.0f);
  return appearance;
}

gman::Owned<GMANPrimitive> meshOf(Faces faces, gman::Appearance const& appearance = opaque()) {
  for (auto const& face : faces) {
    face->setAppearance(appearance);
  }
  auto mesh = gman::make<GMANRayPolygonMesh>(std::move(faces));
  mesh->setAppearance(appearance);
  return mesh;
}

// The faces' addresses, which stay where they are when a mesh takes the faces.
std::vector<GMANRayPolygon const*> addresses(Faces const& faces) {
  auto result = std::vector<GMANRayPolygon const*>();
  for (auto const& face : faces) {
    result.push_back(face.get());
  }
  return result;
}

// A world, its BVH and its radiosity mesh.
class Scene {
public:
  Scene(gman::WorldBuilder builder, RtFloat elementSize, GMANMatrix4 const& cameraToWorld = GMANMatrix4())
      : world(std::move(builder).freeze()) {
    bvh.build(world);
    mesh.build(world, elementSize, cameraToWorld);
  }

  GMANWorld const& getWorld() const { return world; }
  GMANRayBVH const& getBvh() const { return bvh; }
  GMANRadiosityMesh const& getMesh() const { return mesh; }

  GMANRadiositySolution solve(gman::Real rho) const {
    const auto occluder = GMANRayOccluder(bvh);
    const auto reflectance = std::vector<GMANColor>(mesh.getElementCount(), GMANColor(rho, rho, rho));
    return GMANRadiositySolver().solve(mesh, occluder, reflectance, GMANRadiositySolver::kDefaultSamples, 1);
  }

private:
  GMANWorld world;
  GMANRayBVH bvh;
  GMANRadiosityMesh mesh;
};

Scene sceneOf(Faces faces, RtFloat elementSize, gman::Appearance const& appearance = opaque(),
              GMANMatrix4 const& cameraToWorld = GMANMatrix4()) {
  auto builder = gman::WorldBuilder();
  builder.add(meshOf(std::move(faces), appearance));
  return Scene(std::move(builder), elementSize, cameraToWorld);
}

gman::WideReal sumAreas(GMANRadiosityMesh const& mesh) {
  auto total = gman::WideReal{0};
  for (auto e = std::size_t{0}; e < mesh.getElementCount(); ++e) {
    total += mesh.getElement(e).area;
  }
  return total;
}

void testCubeCount() {
  const auto cube = cubeAlong(GMANPoint(0.37f, 0.37f, 8.37f), GMANVector(1, 0, 0), GMANVector(0, 1, 0), 1.0f);
  for (const auto n : {4, 48}) {
    const auto scene = sceneOf(triangleCube(cube, n), 1.0f);
    const auto elements = scene.getMesh().getElementCount();
    const auto area = sumAreas(scene.getMesh());
    std::printf("groups: cube of %d triangles, %zu elements, area %.6f\n", 12 * n * n, elements, area);
    check(elements == 54, "groups: a cube of side 2 across the grid has 9 elements a face at any density");
    check(std::fabs(area - 24) < 1e-4, "groups: the elements' areas sum to the cube's");
  }
}

// The camera space of the camera that toWorld places.
GMANMatrix4 cameraSpace(GMANMatrix4 const& toWorld) { return GMANMatrix4(toWorld.inverted().value_or(GMANMatrix4())); }

// The faces, their corners taken by toCamera.
Faces seenBy(Faces const& faces, GMANMatrix4 const& toCamera) {
  auto result = Faces();
  for (auto const& face : faces) {
    auto loop = std::vector<GMANPoint>();
    for (auto const& corner : face->getOuterLoop()) {
      loop.push_back(gman::transformPoint(toCamera, corner));
    }
    addFace(result, std::move(loop));
  }
  return result;
}

// The element count of a ball of radius 1, seen by the camera that toWorld places.
std::size_t ballElements(GMANMatrix4 const& toWorld, RtFloat elementSize) {
  auto faces = seenBy(ball(GMANPoint(0.2f, 0.1f, 8.0f), 1.0f, 24, Normals::none), cameraSpace(toWorld));
  return sceneOf(std::move(faces), elementSize, opaque(), toWorld).getMesh().getElementCount();
}

void testCameraLeavesElements() {
  const auto still = ballElements(GMANMatrix4(), 0.7f);
  const auto moved = ballElements(gman::trans<RtFloat>(-0.31f, 0.23f, -0.4f), 0.7f);
  const auto turned = ballElements(gman::rot<RtFloat>(0.5f, 0.0f, 1.0f, 0.0f), 0.7f);
  const auto scaled = ballElements(gman::scale<RtFloat>(10.0f, 10.0f, 10.0f), 0.07f);
  std::printf("groups: ball elements %zu, moved %zu, turned %zu, scaled %zu\n", still, moved, turned, scaled);
  check(moved == still && turned == still, "groups: a camera that moves or turns leaves the elements alone");
  check(scaled == still, "groups: a camera that scales, with the size scaled too, leaves the elements alone");
}

// The hit of ray, or nothing.
std::optional<GMANHit> hitOf(GMANRayBVH const& bvh, GMANRay const& ray) {
  auto hit = GMANHit();
  auto const* primitive = static_cast<GMANRayPrimitive const*>(nullptr);
  if (!bvh.nearestHit(ray, hit, primitive)) {
    return std::nullopt;
  }
  return hit;
}

// The weight that location's nodes whose normals have a dot product below limit with normal take
// together.
gman::WideReal shareBeyond(GMANRadiosityMesh const& mesh, GMANRadiosityLocation const& location,
                           GMANVector const& normal, RtFloat limit) {
  auto share = gman::WideReal{0};
  for (auto k = std::size_t{0}; k < location.corners.size(); ++k) {
    if (mesh.getNode(location.corners[k]).normal.dot(normal) < limit) {
      share += location.weights[k];
    }
  }
  return share;
}

struct OtherSides {
  std::size_t missed = 0;
  gman::WideReal share = 0;
  gman::WideReal sumError = 0;
};

// Over a 15 by 15 grid of rays at each side of cube, the most that nodes of other sides weigh
// together at a hit and the most that a hit's weights miss 1 by.
void rayAtSides(Scene const& scene, Cube const& cube, OtherSides& worst) {
  auto const& mesh = scene.getMesh();
  for (auto axis = std::size_t{0}; axis < 3; ++axis) {
    for (const auto sign : {RtFloat{-1}, RtFloat{1}}) {
      for (auto i = 0; i < 15; ++i) {
        for (auto j = 0; j < 15; ++j) {
          const auto a = (static_cast<RtFloat>(i) - 7) / 7 * 0.999f;
          const auto b = (static_cast<RtFloat>(j) - 7) / 7 * 0.999f;
          const auto out = cube.half[axis] * sign;
          const auto on = cube.centre + (out + cube.half[(axis + 1) % 3] * a + cube.half[(axis + 2) % 3] * b);
          const auto hit = hitOf(scene.getBvh(), GMANRay(on + out, -out));
          auto location = GMANRadiosityLocation();
          if (!hit || !mesh.locate(*hit, location)) {
            ++worst.missed;
            continue;
          }
          const auto sum = std::accumulate(location.weights.begin(), location.weights.end(), gman::WideReal{0});
          worst.share = std::max(worst.share, shareBeyond(mesh, location, hit->normal, 0.9f));
          worst.sumError = std::max(worst.sumError, std::fabs(sum - 1));
        }
      }
    }
  }
}

void checkOtherSides(std::string const& what, OtherSides const& worst) {
  std::printf("groups: %s: missed %zu, other sides %.3g, weight sum off by %.3g\n", what.c_str(), worst.missed,
              worst.share, worst.sumError);
  check(worst.missed == 0, what + ": every hit is located");
  check(worst.sumError < kWeightSumTolerance, what + ": a hit's weights sum to 1");
  check(worst.share < kOtherSideShare, what + ": a hit takes no light from another side");
}

void testDenseCubeSides() {
  const auto centre = GMANPoint(0.13f, 0.21f, 8.07f);
  const auto turned = [&](RtFloat degrees) {
    const auto radians = degrees * std::numbers::pi_v<RtFloat> / 180;
    return cubeAlong(centre, GMANVector(std::cos(radians), 0, -std::sin(radians)), GMANVector(0, 1, 0), 1.0f);
  };
  const auto tumbled = cubeAlong(centre, GMANVector(1, 0.8f, 0.8f), GMANVector(1, -0.625f, -0.625f), 1.0f);
  auto worst = OtherSides();
  for (auto const& cube : {turned(0), turned(40), turned(45), tumbled}) {
    rayAtSides(sceneOf(triangleCube(cube, 24), 1.0f), cube, worst);
  }
  checkOtherSides("dense cube", worst);
}

void testSixQuadCubeSides() {
  auto worst = OtherSides();
  for (auto place = 0; place < 20; ++place) {
    const auto k = static_cast<RtFloat>(place);
    const auto centre =
        GMANPoint(std::fmod(k * 0.1618f, 1.0f), std::fmod(k * 0.2718f, 1.0f), 8 + std::fmod(k * 0.3141f, 1.0f));
    const auto cube = cubeAlong(centre, GMANVector(1, 0.8f, 0.8f), GMANVector(1, -0.625f, -0.625f), 0.49f);
    auto quads = cubeFaces(cube, [](Faces& faces, GMANPoint const& corner, GMANVector const& u, GMANVector const& v) {
      addQuads(faces, corner, u, v, 1);
    });
    rayAtSides(sceneOf(std::move(quads), 1.0f), cube, worst);
  }
  checkOtherSides("six quad cube", worst);
}

// Two dense squares that meet along z, their normals 60 degrees apart, at several turns about the edge.
void testCreaseShare() {
  const auto edge = GMANPoint(0.13f, 0.21f, 7.07f);
  const auto along = GMANVector(0, 0, 2);
  auto most = gman::WideReal{0};
  auto missed = 0;
  for (const auto base : {5.0f, 25.0f, 50.0f, 80.0f}) {
    const auto direction = [](RtFloat degrees) {
      const auto radians = degrees * std::numbers::pi_v<RtFloat> / 180;
      return GMANVector(std::cos(radians), std::sin(radians), 0);
    };
    const auto first = direction(base);
    const auto second = direction(base + 120);
    auto faces = Faces();
    addTriangles(faces, edge, first * RtFloat{2}, along, 24);
    addTriangles(faces, edge, along, second * RtFloat{2}, 24);
    const auto scene = sceneOf(std::move(faces), 1.0f);
    auto const& mesh = scene.getMesh();
    for (auto const& [across, normal] :
         {std::pair(first, first.cross(along)), std::pair(second, along.cross(second))}) {
      const auto out = gman::normalized(normal).value_or(normal);
      for (auto k = 0; k < 40; ++k) {
        const auto on = edge + across * 0.002f + along * ((static_cast<RtFloat>(k) + 0.5f) / 40);
        const auto hit = hitOf(scene.getBvh(), GMANRay(on + out, -out));
        auto location = GMANRadiosityLocation();
        if (!hit || !mesh.locate(*hit, location)) {
          ++missed;
          continue;
        }
        most = std::max(most, shareBeyond(mesh, location, hit->normal, 0.75f));
      }
    }
  }
  std::printf("groups: crease of 60 degrees, from across it %.3f, missed %d\n", most, missed);
  check(missed == 0 && most < kCreaseShare, "groups: little light crosses a crease of 60 degrees");
}

// A square whose mean corner lies just short of a cell's wall, with a corner far enough past it that
// none of the eight cells around a hit there holds the square.
void testLoneSquareBeyondItsCells() {
  const auto centre = GMANPoint(0.95f, 0.45f, 7.45f);
  const auto reach = 0.98f / std::numbers::sqrt2_v<RtFloat>;
  auto faces = Faces();
  addFace(faces, {centre + GMANPoint(reach, 0, 0), centre + GMANPoint(0, reach, 0), centre + GMANPoint(-reach, 0, 0),
                  centre + GMANPoint(0, -reach, 0)});
  auto const* const square = faces.front().get();
  const auto scene = sceneOf(std::move(faces), 1.0f);

  auto everyHitLocates = true;
  auto hit = GMANHit();
  hit.normal = square->getPlaneNormal();
  hit.primitive = square;
  auto location = GMANRadiosityLocation();
  for (auto k = -9; k <= 9; ++k) {
    hit.point = centre + GMANPoint(reach * static_cast<RtFloat>(k) / 10, 0, 0);
    everyHitLocates = everyHitLocates && scene.getMesh().locate(hit, location);
  }
  check(everyHitLocates, "groups: every hit on a lone square is located");
  check(scene.getMesh().getElementCount() == 1 && location.corners.size() == 1 &&
            location.corners[0] == scene.getMesh().getElement(0).corners[0] && location.weights[0] == 1,
        "groups: a hit that no cell around it holds takes its own group's node");
}

void testBallBounceIsSmooth(Normals vertexNormals) {
  const auto light =
      GMANLight(GMAN_LIGHT_POINT, GMANColor(6.0f, 6.0f, 6.0f), GMANPoint(2.5f, -0.5f, 8.0f), GMANVector());
  auto grey = opaque({&light});
  grey.Cs = GMANColor(0.7f, 0.7f, 0.7f);
  const auto centre = GMANPoint(0.03f, 0.07f, 8.11f);
  auto builder = gman::WorldBuilder();
  builder.add(meshOf(ball(centre, 1.0f, 12, vertexNormals), grey));
  for (auto const& wall : {std::vector<GMANPoint>{GMANPoint(-4, -1.2f, 4), GMANPoint(4, -1.2f, 4),
                                                  GMANPoint(4, -1.2f, 12), GMANPoint(-4, -1.2f, 12)},
                           std::vector<GMANPoint>{GMANPoint(-4, -1.2f, 11), GMANPoint(4, -1.2f, 11),
                                                  GMANPoint(4, 5, 11), GMANPoint(-4, 5, 11)}}) {
    auto face = gman::make<GMANRayPolygon>(wall, GMANParameterList());
    face->setAppearance(grey);
    builder.add(std::move(face));
  }
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto options = GMANOptions();
  options.setRadiosityElementSize(0.8f);
  auto pass = GMANRadiosityPass();
  pass.prepare(world, occluder, options);

  auto step = gman::WideReal{0};
  auto low = gman::WideReal{1e9};
  auto high = gman::WideReal{0};
  for (auto ring = 0; ring < 12; ++ring) {
    const auto k = static_cast<RtFloat>(ring);
    const auto u = gman::normalized(GMANVector(std::sin(k * 1.3f + 1), std::cos(k * 2.1f), std::sin(k * 0.7f + 2)))
                       .value_or(GMANVector(1, 0, 0));
    const auto across = u.cross(GMANVector(0.2f, 0.5f, 0.9f));
    const auto v = gman::normalized(across).value_or(across);
    auto bounce = std::vector<gman::WideReal>();
    for (auto degree = 0; degree < 360; ++degree) {
      const auto radians = static_cast<RtFloat>(degree) * std::numbers::pi_v<RtFloat> / 180;
      const auto out = u * std::cos(radians) + v * std::sin(radians);
      if (const auto hit = hitOf(bvh, GMANRay(centre + out * RtFloat{1.15f}, -out))) {
        bounce.push_back(pass.irradiance(*hit, -out).getRed());
      }
    }
    for (auto i = std::size_t{0}; i < bounce.size(); ++i) {
      step = std::max(step, std::fabs(bounce[i] - bounce[(i + 1) % bounce.size()]));
      low = std::min(low, bounce[i]);
      high = std::max(high, bounce[i]);
    }
  }
  std::printf("groups: ball bounce from %.4f to %.4f, largest step %.4f\n", low, high, step);
  check(high > low && step <= kBallStep * (high - low),
        vertexNormals == Normals::inward ? "groups: the bounce round a ball with inward vertex normals has no step"
                                         : "groups: the bounce round a ball has no step");
}

// The bounce of a closed scene of reflectance rho over its closed form, H_d rho / (1 - rho).
gman::WideReal overClosedForm(GMANRadiositySolution const& solution, gman::Real rho) {
  auto direct = gman::WideReal{0};
  auto indirect = gman::WideReal{0};
  for (auto e = std::size_t{0}; e < solution.getElementCount(); ++e) {
    for (const auto side : {GMANRadiositySide::front, GMANRadiositySide::back}) {
      direct += solution.getArea(e) * solution.getDirect(e, side).getRed();
      indirect += solution.getArea(e) * solution.getIndirect(e, side).getRed();
    }
  }
  return indirect * (1 - rho) / (direct * rho);
}

void testClosedBallKeepsItsBounce() {
  const auto centre = GMANPoint(0.0f, 0.0f, 5.0f);
  const auto light = GMANLight(GMAN_LIGHT_POINT, GMANColor(1.0f, 1.0f, 1.0f), centre, GMANVector());
  const auto scene = sceneOf(ball(centre, 1.0f, 48, Normals::none), 0.42f, opaque({&light}));
  const auto solution = scene.solve(0.5f);
  const auto bounce = overClosedForm(solution, 0.5f);
  std::printf("groups: closed ball of %zu elements, bounce %.4f of the closed form, %zu shots\n",
              solution.getElementCount(), bounce, solution.getShotCount());
  check(std::fabs(bounce - 1) < kClosedBallTolerance, "groups: a closed ball keeps its bounce light");
}

// The faces, each loop listed from order places on, the loop reversed first for an order of 4 or more.
Faces listedFrom(Faces const& faces, int order) {
  auto result = Faces();
  for (auto const& face : faces) {
    auto loop = face->getOuterLoop();
    if (order >= 4) {
      std::reverse(loop.begin(), loop.end());
    }
    std::rotate(loop.begin(), loop.begin() + order % static_cast<int>(loop.size()), loop.end());
    addFace(result, std::move(loop));
  }
  return result;
}

// A closed cube of six sides, each n by n quads, lit from its centre: its bounce over the closed form
// H_d rho / (1 - rho), for reflectance 0.5.
gman::WideReal cubeBounce(RtFloat edge, int n, int order) {
  const auto centre = GMANPoint(0.1f, 0.2f, 5.0f);
  const auto light = GMANLight(GMAN_LIGHT_POINT, GMANColor(1.0f, 1.0f, 1.0f), centre, GMANVector());
  const auto cube = cubeAlong(centre, GMANVector(1, 0, 0), GMANVector(0, 1, 0), edge / 2);
  const auto faces = cubeFaces(cube, [n](Faces& side, GMANPoint const& corner, GMANVector const& u,
                                         GMANVector const& v) { addQuads(side, corner, u, v, n); });
  return overClosedForm(sceneOf(listedFrom(faces, order), 1.0f, opaque({&light})).solve(0.5f), 0.5f);
}

// A cube of six lone faces, and one of 6 x 64 faces whose groups each hold many.
void testCubeBounceByCornerOrder() {
  auto low = gman::WideReal{2};
  auto high = gman::WideReal{0};
  for (auto const& [edge, n] : {std::pair(0.98f, 1), std::pair(1.9f, 8)}) {
    for (auto order = 0; order < 8; ++order) {
      const auto bounce = cubeBounce(edge, n, order);
      low = std::min(low, bounce);
      high = std::max(high, bounce);
    }
  }
  std::printf("groups: closed cubes over eight corner orders: bounce %.4f to %.4f of the closed form\n", low, high);
  check(low > 1 - kCubeBounceTolerance && high < 1 + kCubeBounceTolerance,
        "groups: a closed cube keeps its bounce light in any corner order");
  check(high - low < kCubeOrderSpread, "groups: a closed cube's bounce does not follow its corner order");
}

// The triangle from a over b and c, cut into n * n triangles.
void addSide(Faces& faces, GMANPoint const& a, GMANPoint const& b, GMANPoint const& c, int n) {
  const auto at = [&](int i, int j) {
    return a * (static_cast<RtFloat>(n - i - j) / n) + b * (static_cast<RtFloat>(i) / n) +
           c * (static_cast<RtFloat>(j) / n);
  };
  for (auto i = 0; i < n; ++i) {
    for (auto j = 0; i + j < n; ++j) {
      addFace(faces, {at(i, j), at(i + 1, j), at(i, j + 1)});
      if (i + j + 1 < n) {
        addFace(faces, {at(i + 1, j), at(i + 1, j + 1), at(i, j + 1)});
      }
    }
  }
}

// The sides of an octahedron leave half of each group's box empty, so places share the faces' middles.
void testClosedOctahedronGainsNoLight() {
  const auto centre = GMANPoint(0.1f, 0.2f, 5.0f);
  const auto light = GMANLight(GMAN_LIGHT_POINT, GMANColor(1.0f, 1.0f, 1.0f), centre, GMANVector());
  auto faces = Faces();
  for (const auto x : {-1.0f, 1.0f}) {
    for (const auto y : {-1.0f, 1.0f}) {
      for (const auto z : {-1.0f, 1.0f}) {
        const auto first = centre + GMANPoint(x, 0, 0);
        const auto second = centre + GMANPoint(0, y, 0);
        const auto third = centre + GMANPoint(0, 0, z);
        const auto outward = x * y * z > 0;
        addSide(faces, first, outward ? third : second, outward ? second : third, 3);
      }
    }
  }
  const auto solution = sceneOf(std::move(faces), 1.0f, opaque({&light})).solve(0.9f);
  const auto bounce = overClosedForm(solution, 0.9f);
  std::printf("groups: closed octahedron of %zu elements, bounce %.4f of the closed form\n", solution.getElementCount(),
              bounce);
  check(bounce > 0 && bounce < 1 + kCubeBounceTolerance, "groups: a closed octahedron gains no light");
}

void testBentQuads() {
  const auto light =
      GMANLight(GMAN_LIGHT_POINT, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(0.0f, 0.0f, 6.37f), GMANVector());
  auto faces = Faces();
  addQuads(faces, GMANPoint(-1.0f, -1.0f, 8.37f), GMANVector(2, 0, 0), GMANVector(0, 2, 0), 16, GMANVector(0, 0, 0.1f));
  const auto scene = sceneOf(std::move(faces), 1.0f, opaque({&light}));
  auto const& mesh = scene.getMesh();
  const auto solution = scene.solve(0.5f);

  auto farthest = RtFloat{0};
  auto low = gman::WideReal{1e9};
  auto high = gman::WideReal{0};
  for (auto e = std::size_t{0}; e < mesh.getElementCount(); ++e) {
    const auto area = mesh.getElement(e).area;
    for (auto const& sample : gman::placeRadiositySamples(mesh, e, area, GMANRadiositySolver::kDefaultSamples)) {
      auto const& face = dynamic_cast<GMANRayPolygon const&>(*sample.primitive);
      const auto height = GMANVector(face.getOuterLoop()[0], sample.P).dot(face.getPlaneNormal());
      farthest = std::max(farthest, std::fabs(height));
    }
    const auto facing = GMANVector(mesh.getElement(e).centre, light.getPosition());
    const auto side = mesh.getElement(e).normal.dot(facing) > 0 ? GMANRadiositySide::front : GMANRadiositySide::back;
    const auto direct = static_cast<gman::WideReal>(solution.getDirect(e, side).getRed());
    low = std::min(low, direct);
    high = std::max(high, direct);
  }
  std::printf("groups: bent quads: a sample %.3g off its plane, H_d from %.4f to %.4f\n", farthest, low, high);
  check(farthest < kPlaneTolerance, "groups: every sample of a bent quad lies on its plane");
  check(low >= kBentEvenness * high, "groups: the elements of a bent sheet take even direct light");
}

void testMixedMesh() {
  auto faces = Faces();
  addQuads(faces, GMANPoint(0.05f, 0.05f, 8.5f), GMANVector(1, 0, 0), GMANVector(0, 1, 0), 4);
  addQuads(faces, GMANPoint(2.1f, 0.05f, 8.5f), GMANVector(3, 0, 0), GMANVector(0, 3, 0), 1);
  const auto holed = std::vector<GMANPoint>{GMANPoint(6.2f, 0.1f, 8.5f), GMANPoint(7.0f, 0.1f, 8.5f),
                                            GMANPoint(7.0f, 0.9f, 8.5f), GMANPoint(6.2f, 0.9f, 8.5f)};
  const auto hole = std::vector<GMANPoint>{GMANPoint(6.4f, 0.3f, 8.5f), GMANPoint(6.8f, 0.3f, 8.5f),
                                           GMANPoint(6.8f, 0.7f, 8.5f), GMANPoint(6.4f, 0.7f, 8.5f)};
  faces.push_back(gman::make<GMANRayPolygon>(holed, std::vector<std::vector<GMANPoint>>{hole}, GMANParameterList()));
  const auto kinds = addresses(faces);
  const auto scene = sceneOf(std::move(faces), 1.0f);

  const auto area = sumAreas(scene.getMesh());
  std::printf("groups: mixed mesh of %zu elements, area %.5f\n", scene.getMesh().getElementCount(), area);
  check(std::fabs(area - 10.48) < 1e-4, "groups: the elements of small, large and holed faces sum to their area");

  auto everyKindLocates = true;
  for (auto const& [face, point] :
       {std::pair(kinds.front(), GMANPoint(0.1f, 0.1f, 8.5f)), std::pair(kinds[16], GMANPoint(3.0f, 1.0f, 8.5f)),
        std::pair(kinds.back(), GMANPoint(6.3f, 0.2f, 8.5f))}) {
    auto hit = GMANHit();
    hit.point = point;
    hit.normal = face->getPlaneNormal();
    hit.primitive = face;
    auto location = GMANRadiosityLocation();
    everyKindLocates = everyKindLocates && scene.getMesh().locate(hit, location);
  }
  check(everyKindLocates, "groups: a hit on each kind of face is located");
}

// A 2 by 1 floor of small quads, two groups, under a distant light, with a card just before x < edge
// that passes 1 - opacity of the light: H_d of the first group on the side the light reaches.
gman::WideReal groupUnderACard(RtFloat edge, RtFloat opacity) {
  const auto distant = GMANLight(GMAN_LIGHT_DISTANT, gman::kWhite, GMANPoint(), GMANVector(0, 0, 1));
  auto floor = Faces();
  addQuads(floor, GMANPoint(0, 0, 5), GMANVector(2, 0, 0), GMANVector(0, 1, 0), 8);
  auto builder = gman::WorldBuilder();
  builder.add(meshOf(std::move(floor), opaque({&distant})));
  auto card = gman::make<GMANRayPolygon>(std::vector<GMANPoint>{GMANPoint(-1, -1, 4.996f), GMANPoint(edge, -1, 4.996f),
                                                                GMANPoint(edge, 2, 4.996f), GMANPoint(-1, 2, 4.996f)},
                                         GMANParameterList());
  auto appearance = opaque();
  appearance.Os = GMANColor(opacity, opacity, opacity);
  card->setAppearance(appearance);
  builder.add(std::move(card));
  const auto scene = Scene(std::move(builder), 1.0f);
  const auto solution = scene.solve(0.0f);
  auto const& element = scene.getMesh().getElement(0);
  const auto side = element.normal.getZ() < 0 ? GMANRadiositySide::front : GMANRadiositySide::back;
  return solution.getDirect(0, side).getRed();
}

void testGroupUnderACard() {
  const auto part = groupUnderACard(0.55f, 1.0f);
  const auto whole = groupUnderACard(1.0f, 0.6f);
  std::printf("groups: H_d under a card over part %.5f, over the whole %.5f\n", part, whole);
  check(std::fabs(part - 1) < 1e-4, "groups: a card just before part of a group leaves the H_d of the open points");
  check(std::fabs(whole - 0.4) < 1e-4, "groups: a group with every point covered takes the mean over them all");
}

// Black left of x = 0.5 and white from there on.
class HalfWhiteShader : public GMANSurfaceShader {
public:
  explicit HalfWhiteShader(bool allWhite) : allWhite(allWhite) {}
  GMANColor computeCi(GMANSurfaceEnv const&) const override { return GMANColor(); }
  GMANColor computeOi(GMANSurfaceEnv const& env) const override { return env.Os; }
  GMANColor albedo(GMANSurfaceEnv const& env) const override {
    const auto rho = allWhite || env.P.getX() >= 0.5f ? 1.0f : 0.0f;
    return GMANColor(rho, rho, rho);
  }

private:
  bool allWhite;
};

struct Bounce {
  gman::WideReal dark = 0;
  std::size_t warnings = 0;
};

// The bounce on a black square that faces the faces of lit, a mesh of the given shader's colour.
Bounce bounceOfSquare(bool allWhite, Faces faces) {
  const auto light =
      GMANLight(GMAN_LIGHT_POINT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(0.5f, 0.5f, 5.95f), GMANVector());
  auto lit = opaque({&light});
  lit.shader = std::make_shared<HalfWhiteShader const>(allWhite);
  auto black = opaque({&light});
  black.shader = std::make_shared<HalfWhiteShader const>(false);
  auto builder = gman::WorldBuilder();
  builder.add(meshOf(std::move(faces), lit));
  auto square = gman::make<GMANRayPolygon>(
      std::vector<GMANPoint>{GMANPoint(-0.45f, 0.05f, 6.45f), GMANPoint(0.45f, 0.05f, 6.45f),
                             GMANPoint(0.45f, 0.95f, 6.45f), GMANPoint(-0.45f, 0.95f, 6.45f)},
      GMANParameterList());
  square->setAppearance(black);
  builder.add(std::move(square));
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);

  const auto logPath = std::string("radiositypolygonmesh_half.log");
  std::remove(logPath.c_str());
  setLogFile(logPath.c_str());
  setScreenOutput(false);
  auto options = GMANOptions();
  options.setRadiosityElementSize(1.0f);
  auto pass = GMANRadiosityPass();
  pass.prepare(world, occluder, options);
  setLogFile("/dev/null");
  setScreenOutput(true);

  auto log = std::ifstream(logPath);
  auto bounce = Bounce();
  for (auto line = std::string(); std::getline(log, line);) {
    bounce.warnings += line.find("Radiosity:") != std::string::npos ? 1 : 0;
  }
  const auto ray = GMANRay(GMANPoint(0.3f, 0.5f, 5.95f), GMANVector(0, 0, 1));
  if (const auto hit = hitOf(bvh, ray)) {
    bounce.dark = pass.irradiance(*hit, ray.getDirection()).getRed();
  }
  return bounce;
}

// A square of 256 faces, one element.
Faces squareOfFaces() {
  auto faces = Faces();
  addQuads(faces, GMANPoint(0.05f, 0.05f, 5.45f), GMANVector(0.9f, 0, 0), GMANVector(0, 0.9f, 0), 16);
  return faces;
}

// A lone face whose outline holds 10 of the 16 places over its box.
void testLoneWhiteFace() {
  const auto at = [](RtFloat x, RtFloat y) { return GMANPoint(0.05f + 0.9f * x, 0.05f + 0.9f * y, 5.45f); };
  auto faces = Faces();
  addFace(faces, {at(0, 0), at(1, 0), at(1, 0.1f), at(0.1f, 1), at(0, 1)});
  const auto white = bounceOfSquare(true, std::move(faces));
  std::printf("groups: bounce off a lone white face %.5f, warnings %zu\n", white.dark, white.warnings);
  check(white.dark > 0 && white.warnings == 0, "groups: a lone white face bounces light and raises no warning");

  auto alone = Faces();
  addFace(alone, {at(0, 0), at(1, 0), at(1, 0.1f), at(0.1f, 1), at(0, 1)});
  const auto scene = sceneOf(std::move(alone), 1.0f);
  auto const& mesh = scene.getMesh();
  const auto samples = gman::placeRadiositySamples(mesh, 0, mesh.getElement(0).area, 16);
  check(samples.size() == 10, "groups: a lone face has no sample outside its outline");
}

void testGroupMeanReflectance() {
  const auto white = bounceOfSquare(true, squareOfFaces());
  const auto half = bounceOfSquare(false, squareOfFaces());
  std::printf("groups: bounce off a white square %.5f, off a half white one %.5f\n", white.dark, half.dark);
  check(white.dark > 0 && white.warnings == 0, "groups: a white group bounces light and raises no warning");
  check(std::fabs(half.dark - white.dark / 2) < kHalfBounceTolerance * white.dark / 2,
        "groups: a half black group bounces half the light of a white one");
}

// A square of side 0.3 in the plane z = 5.5, and another beside it turned by degrees about x.
std::size_t elementsOfTwoSquares(RtFloat degrees) {
  const auto radians = degrees * std::numbers::pi_v<RtFloat> / 180;
  auto faces = Faces();
  addQuads(faces, GMANPoint(0.1f, 0.1f, 5.5f), GMANVector(0.3f, 0, 0), GMANVector(0, 0.3f, 0), 1);
  addQuads(faces, GMANPoint(0.6f, 0.1f, 5.5f), GMANVector(0.3f, 0, 0),
           GMANVector(0, 0.3f * std::cos(radians), 0.3f * std::sin(radians)), 1);
  return sceneOf(std::move(faces), 1.0f).getMesh().getElementCount();
}

void testAngleThatPartsGroups() {
  check(elementsOfTwoSquares(38) == 1, "groups: faces 38 degrees apart share an element");
  check(elementsOfTwoSquares(44) == 2, "groups: faces 44 degrees apart do not");
}

void testMeshesKeepTheirOwnGroups() {
  auto builder = gman::WorldBuilder();
  for (auto mesh = 0; mesh < 2; ++mesh) {
    auto faces = Faces();
    addQuads(faces, GMANPoint(0.1f, 0.1f, 5.5f), GMANVector(0.5f, 0, 0), GMANVector(0, 0.5f, 0), 1);
    builder.add(meshOf(std::move(faces)));
  }
  const auto scene = Scene(std::move(builder), 1.0f);
  check(scene.getMesh().getElementCount() == 2, "groups: two meshes in one place keep a group each");
}

void testCentreAndNormalByArea() {
  const auto radians = 20 * std::numbers::pi_v<RtFloat> / 180;
  const auto slope = GMANVector(0, std::cos(radians), std::sin(radians));
  auto faces = Faces();
  addQuads(faces, GMANPoint(0.7f, 0.1f, 5.5f), GMANVector(0.1f, 0, 0), GMANVector(0, 0.1f, 0), 1);
  addQuads(faces, GMANPoint(0.1f, 0.3f, 5.5f), GMANVector(0.5f, 0, 0), slope * 0.5f, 1);
  const auto scene = sceneOf(std::move(faces), 1.0f);

  const auto small = GMANVector(0.75f, 0.15f, 5.5f);
  const auto large = GMANVector(0.35f, 0.3f, 5.5f) + slope * 0.25f;
  const auto smallArea = 0.01f;
  const auto largeArea = 0.25f;
  const auto centre = (small * smallArea + large * largeArea) * (1 / (smallArea + largeArea));
  const auto tilted = GMANVector(0, -std::sin(radians), std::cos(radians));
  const auto sum = GMANVector(0, 0, 1) * smallArea + tilted * largeArea;
  const auto normal = gman::normalized(sum).value_or(sum);

  auto const& element = scene.getMesh().getElement(0);
  check(scene.getMesh().getElementCount() == 1 && pointDistance(element.centre, GMANPoint(centre)) < 1e-5f &&
            pointDistance(GMANPoint(element.normal), GMANPoint(normal)) < 1e-5f,
        "groups: a group's centre and normal are its faces' means by area");
}

// A square of side 0.9, n by n quads or twice as many triangles.
Faces flatSquare(int n, bool triangles) {
  const auto corner = GMANPoint(0.05f, 0.05f, 5.45f);
  const auto u = GMANVector(0.9f, 0, 0);
  const auto v = GMANVector(0, 0.9f, 0);
  auto faces = Faces();
  if (triangles) {
    addTriangles(faces, corner, u, v, n);
  } else {
    addQuads(faces, corner, u, v, n);
  }
  return faces;
}

Faces shuffled(Faces faces) {
  std::ranges::shuffle(faces, std::minstd_rand(1));
  return faces;
}

// The bounce at two ends of square, a mesh that faces a lit white wall set to one side of it, all
// seen by the camera that toWorld places.
std::array<gman::WideReal, 2> bounceUnderCamera(Faces const& square, GMANMatrix4 const& toWorld) {
  const auto toCamera = cameraSpace(toWorld);
  const auto at = [&](RtFloat x, RtFloat y, RtFloat z) { return gman::transformPoint(toCamera, GMANPoint(x, y, z)); };
  const auto light = GMANLight(GMAN_LIGHT_POINT, GMANColor(1.0f, 1.0f, 1.0f), at(0.1f, 0.5f, 5.95f), GMANVector());
  auto builder = gman::WorldBuilder();
  builder.add(meshOf(seenBy(square, toCamera), opaque({&light})));
  auto wall = gman::make<GMANRayPolygon>(std::vector<GMANPoint>{at(-0.45f, 0.05f, 6.45f), at(0.45f, 0.05f, 6.45f),
                                                                at(0.45f, 0.95f, 6.45f), at(-0.45f, 0.95f, 6.45f)},
                                         GMANParameterList());
  wall->setAppearance(white({&light}));
  builder.add(std::move(wall));
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto options = GMANOptions();
  options.setRadiosityElementSize(1.0f);
  options.setCameraToWorld(toWorld);
  auto pass = GMANRadiosityPass();
  pass.prepare(world, occluder, options);

  const auto towards = gman::transformDirection(toCamera, GMANVector(0, 0, -1));
  auto bounce = std::array<gman::WideReal, 2>{};
  for (auto end = std::size_t{0}; end < bounce.size(); ++end) {
    const auto ray = GMANRay(at(end == 0 ? 0.1f : 0.9f, 0.5f, 5.95f), towards);
    if (const auto hit = hitOf(bvh, ray)) {
      bounce[end] = pass.irradiance(*hit, ray.getDirection()).getRed();
    }
  }
  return bounce;
}

void testFlatSquareBounce() {
  const auto whole = bounceUnderCamera(flatSquare(1, false), GMANMatrix4());
  const auto turned = gman::trans<RtFloat>(-0.5f, 0.0f, 0.0f) * gman::rot<RtFloat>(0.5f, 0.0f, 0.0f, 1.0f);
  struct Case {
    char const* what;
    Faces faces;
    GMANMatrix4 toWorld;
  };
  Case cases[] = {{"64 quads", flatSquare(8, false), GMANMatrix4()},
                  {"256 quads", flatSquare(16, false), GMANMatrix4()},
                  {"256 quads in shuffled order", shuffled(flatSquare(16, false)), GMANMatrix4()},
                  {"128 triangles in shuffled order", shuffled(flatSquare(8, true)), GMANMatrix4()},
                  {"256 quads under a moved and turned camera", flatSquare(16, false), turned}};
  for (auto const& [what, faces, toWorld] : cases) {
    const auto bounce = bounceUnderCamera(faces, toWorld);
    std::printf("groups: flat square, %s: bounce %.5f and %.5f, one quad %.5f and %.5f\n", what, bounce[0], bounce[1],
                whole[0], whole[1]);
    check(whole[0] > 0 && std::fabs(bounce[0] - whole[0]) < kFlatSquareTolerance * whole[0] &&
              std::fabs(bounce[1] - whole[1]) < kFlatSquareTolerance * whole[1],
          std::string("groups: a flat square of ") + what + " bounces the light of one quad");
  }
}

void testMovedCameraLeavesTheBounce() {
  const auto still = bounceUnderCamera(flatSquare(16, false), GMANMatrix4());
  const auto moved = bounceUnderCamera(flatSquare(16, false), gman::trans<RtFloat>(-0.5f, 0.0f, 0.0f));
  std::printf("groups: bounce at the mesh's ends %.5f and %.5f, under a moved camera %.5f and %.5f\n", still[0],
              still[1], moved[0], moved[1]);
  check(still[0] > 0 && std::fabs(moved[0] - still[0]) < kCameraBounceTolerance * still[0] &&
            std::fabs(moved[1] - still[1]) < kCameraBounceTolerance * still[0],
        "groups: a camera that moved leaves a group's bounce as it was");
}

void testSheetsShareThePoints() {
  auto faces = Faces();
  for (const auto depth : {5.45f, 5.55f}) {
    addQuads(faces, GMANPoint(0.1f, 0.1f, depth), GMANVector(0.8f, 0, 0), GMANVector(0, 0.8f, 0), 1);
  }
  const auto sheets = addresses(faces);
  const auto scene = sceneOf(std::move(faces), 1.0f);
  auto const& mesh = scene.getMesh();
  check(mesh.getElementCount() == 1, "groups: two sheets in one cell share an element");
  for (const auto count : {std::size_t{16}, std::size_t{4}}) {
    const auto samples = gman::placeRadiositySamples(mesh, 0, mesh.getElement(0).area, count);
    const auto lower = std::ranges::count(samples, sheets[0], &gman::RadiositySample::primitive);
    const auto upper = std::ranges::count(samples, sheets[1], &gman::RadiositySample::primitive);
    check(lower == static_cast<std::ptrdiff_t>(count / 2) && upper == lower,
          "groups: two overlapping sheets take half of a group's points each");
  }
}

// Three squares in an L, which leave a quarter of their group's box empty.
void testEmptyPartOfABox() {
  auto faces = Faces();
  for (auto const& [x, y] : {std::pair(0, 0), std::pair(1, 0), std::pair(0, 1)}) {
    addQuads(faces, GMANPoint(0.1f + 0.2f * x, 0.1f + 0.2f * y, 5.45f), GMANVector(0.2f, 0, 0), GMANVector(0, 0.2f, 0),
             1);
  }
  const auto scene = sceneOf(std::move(faces), 1.0f);
  auto const& mesh = scene.getMesh();
  const auto area = mesh.getElement(0).area;
  check(gman::placeRadiositySamples(mesh, 0, area, 4).size() == 4, "groups: every receiving point answers");

  const auto samples = gman::placeRadiositySamples(mesh, 0, area, 16);
  const auto beside = std::array{GMANPoint(0.4f, 0.2f, 5.45f), GMANPoint(0.2f, 0.4f, 5.45f)};
  const auto atMiddle = std::ranges::count_if(samples, [&](gman::RadiositySample const& sample) {
    return pointDistance(sample.P, beside[0]) < 1e-5f || pointDistance(sample.P, beside[1]) < 1e-5f;
  });
  check(samples.size() == 16 && atMiddle == 4,
        "groups: a place with no face over it takes the middle of the nearest face");
}

// The places of a tilted grid fall on its faces' edges.
void testSamplesMeetTheirFaces() {
  auto faces = Faces();
  addQuads(faces, GMANPoint(0.05f, 0.05f, 20.45f), GMANVector(0.9f, 0, 0), GMANVector(0, 0.72f, 0.54f), 128);
  const auto scene = sceneOf(std::move(faces), 1.0f);
  auto const& mesh = scene.getMesh();
  auto missed = 0;
  for (auto e = std::size_t{0}; e < mesh.getElementCount(); ++e) {
    for (auto const& sample : gman::placeRadiositySamples(mesh, e, mesh.getElement(e).area, 16)) {
      auto hit = GMANHit();
      const auto ray = GMANRay(sample.P + sample.N, -sample.N);
      missed += sample.primitive->intersect(ray, hit) ? 0 : 1;
    }
  }
  std::printf("groups: tilted grid: %d samples off the face they name\n", missed);
  check(missed == 0, "groups: a ray along its normal meets the face a sample names");
}

// Black, passing light through diffusely from x = 0.5 on, or everywhere.
class HalfClearShader : public GMANSurfaceShader {
public:
  explicit HalfClearShader(bool allClear) : allClear(allClear) {}
  GMANColor computeCi(GMANSurfaceEnv const&) const override { return GMANColor(); }
  GMANColor computeOi(GMANSurfaceEnv const& env) const override { return env.Os; }
  GMANColor albedo(GMANSurfaceEnv const&) const override { return GMANColor(); }
  gman::BSDF bsdf(GMANSurfaceEnv const& env) const override {
    const auto tau = allClear || env.P.getX() >= 0.5f ? 1.0f : 0.0f;
    auto builder = gman::BSDFBuilder(GMANVector(0, 0, 1));
    builder.addDiffuseTransmission(GMANColor(tau, tau, tau));
    return builder.build();
  }

private:
  bool allClear;
};

// The bounce on a black square that a lit white one reaches through a mesh of 256 faces between them.
gman::WideReal bounceThroughSheet(bool allClear) {
  const auto light =
      GMANLight(GMAN_LIGHT_POINT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(0.5f, 0.5f, 4.95f), GMANVector());
  auto sheet = opaque({&light});
  sheet.shader = std::make_shared<HalfClearShader const>(allClear);
  auto dark = opaque({&light});
  dark.shader = std::make_shared<HalfWhiteShader const>(false);
  auto builder = gman::WorldBuilder();
  builder.add(meshOf(squareOfFaces(), sheet));
  for (auto const& [depth, appearance] : {std::pair(4.45f, white({&light})), std::pair(6.45f, dark)}) {
    // Black left of x = 0.5 under dark's shader, so both ends of the far square lie there.
    const auto left = depth > 5 ? 0.1f : 0.3f;
    auto square = gman::make<GMANRayPolygon>(
        std::vector<GMANPoint>{GMANPoint(left, 0.3f, depth), GMANPoint(left + 0.39f, 0.3f, depth),
                               GMANPoint(left + 0.39f, 0.7f, depth), GMANPoint(left, 0.7f, depth)},
        GMANParameterList());
    square->setAppearance(appearance);
    builder.add(std::move(square));
  }
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto options = GMANOptions();
  options.setRadiosityElementSize(1.0f);
  auto pass = GMANRadiosityPass();
  pass.prepare(world, occluder, options);

  const auto ray = GMANRay(GMANPoint(0.3f, 0.5f, 5.95f), GMANVector(0, 0, 1));
  const auto hit = hitOf(bvh, ray);
  return hit ? pass.irradiance(*hit, ray.getDirection()).getRed() : 0;
}

void testGroupMeanTransmittance() {
  const auto clear = bounceThroughSheet(true);
  const auto half = bounceThroughSheet(false);
  std::printf("groups: bounce through a clear sheet %.5f, through a half clear one %.5f\n", clear, half);
  check(clear > 0 && std::fabs(half - clear / 2) < kHalfBounceTolerance * clear / 2,
        "groups: a half clear group passes half the light of a clear one");
}

} // namespace

int main() {
  testHoledSquareArea();
  testConcaveLShapeArea();

  testPointsPolygonCubeArea();
  testPointsGeneralPolygonsHoleArea();

  testMeshLookupThroughBVH();

  testCubeCount();
  testCameraLeavesElements();
  testDenseCubeSides();
  testSixQuadCubeSides();
  testCreaseShare();
  testLoneSquareBeyondItsCells();
  testBallBounceIsSmooth(Normals::outward);
  testBallBounceIsSmooth(Normals::inward);
  testClosedBallKeepsItsBounce();
  testCubeBounceByCornerOrder();
  testClosedOctahedronGainsNoLight();
  testBentQuads();
  testMixedMesh();
  testGroupUnderACard();
  testGroupMeanReflectance();
  testGroupMeanTransmittance();
  testLoneWhiteFace();
  testAngleThatPartsGroups();
  testMeshesKeepTheirOwnGroups();
  testCentreAndNormalByArea();
  testMovedCameraLeavesTheBounce();
  testFlatSquareBounce();
  testSheetsShareThePoints();
  testEmptyPartOfABox();
  testSamplesMeetTheirFaces();

  return checkSummary("GMANRadiosityMesh dices polygon holes and polygon mesh faces and groups the small ones");
}
