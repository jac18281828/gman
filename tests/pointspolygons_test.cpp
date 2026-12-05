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
 * PointsPolygons and PointsGeneralPolygons: every face is the equivalent
 * Polygon/GeneralPolygon, gathered through "verts" out of a shared "P"
 * instead of carrying its own. This suite proves that equivalence three
 * ways: direct primitive-factory calls (mirroring
 * tests/generalpolygon_test.cpp's own runGetRSGeneralPolygon), twin-RIB
 * renders compared pixel by pixel (tests/goldenimage.h), and malformed
 * request fixtures (tests/paramclamp_test.cpp's own Fixture shape).
 */

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "check.h"
#include "checkertexture.h"
#include "cropwindow.h"
#include "gmanattributes.h"
#include "gmandictionary.h"
#include "gmanobject.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanpolygonmesh.h"
#include "gmanpolygonmeshfactory.h"
#include "gmanprimitives.h"
#include "gmanrasterprimitivefactory.h"
#include "gmantransform.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

// ---- geometry oracle, independent of the implementation under test ----

std::array<double, 3> newellNormal(std::vector<GMANPoint> const& ring) {
  auto nx = 0.0;
  auto ny = 0.0;
  auto nz = 0.0;
  const auto n = ring.size();
  for (auto i = std::size_t{0}; i < n; ++i) {
    auto const& cur = ring[i];
    auto const& next = ring[(i + 1) % n];
    auto cx = static_cast<double>(cur.getX());
    auto cy = static_cast<double>(cur.getY());
    auto cz = static_cast<double>(cur.getZ());
    auto nxp = static_cast<double>(next.getX());
    auto nyp = static_cast<double>(next.getY());
    auto nzp = static_cast<double>(next.getZ());
    nx += (cy - nyp) * (cz + nzp);
    ny += (cz - nzp) * (cx + nxp);
    nz += (cx - nxp) * (cy + nyp);
  }
  return {nx, ny, nz};
}

double ringArea(std::vector<GMANPoint> const& ring) {
  auto n = newellNormal(ring);
  return 0.5 * std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
}

double triangleArea(GMANPoint const& a, GMANPoint const& b, GMANPoint const& c) {
  auto e1x = static_cast<double>(b.getX() - a.getX());
  auto e1y = static_cast<double>(b.getY() - a.getY());
  auto e1z = static_cast<double>(b.getZ() - a.getZ());
  auto e2x = static_cast<double>(c.getX() - a.getX());
  auto e2y = static_cast<double>(c.getY() - a.getY());
  auto e2z = static_cast<double>(c.getZ() - a.getZ());
  auto cx = e1y * e2z - e1z * e2y;
  auto cy = e1z * e2x - e1x * e2z;
  auto cz = e1x * e2y - e1y * e2x;
  return 0.5 * std::sqrt(cx * cx + cy * cy + cz * cz);
}

// The concave rings tests/generalpolygon_test.cpp already defines, at unit
// scale, z=0 -- reused here rather than shared through a header, since no
// such header exists yet and adding one is outside this task's scope.
std::vector<GMANPoint> concaveL() { return {{1, -1, 0}, {1, 0, 0}, {0, 0, 0}, {0, 1, 0}, {-1, 1, 0}, {-1, -1, 0}}; }

std::vector<GMANPoint> fourPointedStar() {
  return {{1.0f, 0.0f, 0},  {0.2475f, 0.2475f, 0},   {0.0f, 1.0f, 0},  {-0.2475f, 0.2475f, 0},
          {-1.0f, 0.0f, 0}, {-0.2475f, -0.2475f, 0}, {0.0f, -1.0f, 0}, {0.2475f, -0.2475f, 0}};
}

// ---- primitive-factory call helpers ----

gman::Owned<GMANPrimitive> runGetRSPolygonDirect(std::vector<GMANPoint> const& ring) {
  const auto nverts = (RtInt)ring.size();
  auto p = std::vector<RtFloat>(3 * nverts);
  for (auto i = RtInt{0}; i < nverts; ++i) {
    p[3 * i] = ring[i].getX();
    p[3 * i + 1] = ring[i].getY();
    p[3 * i + 2] = ring[i].getZ();
  }
  auto dictionary = GMANDictionary();
  RtToken tokens[1] = {RI_P};
  RtPointer parms[1] = {p.data()};
  const auto mesh = gman::polygonMesh(nverts, dictionary, 1, tokens, parms, nullptr);
  auto options = GMANOptions();
  auto attr = GMANAttributes();
  auto transform = GMANTransform();
  auto factory = GMANRasterPrimitiveFactory();
  check(mesh.has_value(), "runGetRSPolygonDirect: the factory builds a mesh");
  if (!mesh.has_value()) {
    return nullptr;
  }
  return factory.getRSPolygonMesh(*mesh, options, attr, transform);
}

gman::Owned<GMANPrimitive> runGetRSGeneralPolygonDirect(std::vector<std::vector<GMANPoint>> const& loops) {
  const auto nloops = (RtInt)loops.size();
  auto nverts = std::vector<RtInt>(nloops);
  auto total = RtInt{0};
  for (auto i = RtInt{0}; i < nloops; ++i) {
    nverts[i] = (RtInt)loops[i].size();
    total += nverts[i];
  }
  auto p = std::vector<RtFloat>(3 * total);
  auto k = RtInt{0};
  for (auto i = RtInt{0}; i < nloops; ++i) {
    for (auto const& pt : loops[i]) {
      p[3 * k] = pt.getX();
      p[3 * k + 1] = pt.getY();
      p[3 * k + 2] = pt.getZ();
      ++k;
    }
  }
  auto dictionary = GMANDictionary();
  RtToken tokens[1] = {RI_P};
  RtPointer parms[1] = {p.data()};
  const auto mesh = gman::generalPolygonMesh(nloops, nverts.data(), dictionary, 1, tokens, parms, nullptr);
  auto options = GMANOptions();
  auto attr = GMANAttributes();
  auto transform = GMANTransform();
  auto factory = GMANRasterPrimitiveFactory();
  check(mesh.has_value(), "runGetRSGeneralPolygonDirect: the factory builds a mesh");
  if (!mesh.has_value()) {
    return nullptr;
  }
  return factory.getRSPolygonMesh(*mesh, options, attr, transform);
}

// points is the shared "P" -- point i lands at p[3*i..3*i+2] -- and verts
// indexes into it exactly as RiPointsPolygonsV's own "verts" does.
gman::Owned<GMANPrimitive> runGetRSPointsPolygon(RtInt npolys, std::vector<RtInt> nverts, std::vector<RtInt> verts,
                                                 std::vector<GMANPoint> const& points) {
  const auto pointCount = (RtInt)points.size();
  auto p = std::vector<RtFloat>(3 * pointCount);
  for (auto i = RtInt{0}; i < pointCount; ++i) {
    p[3 * i] = points[i].getX();
    p[3 * i + 1] = points[i].getY();
    p[3 * i + 2] = points[i].getZ();
  }
  auto dictionary = GMANDictionary();
  RtToken tokens[1] = {RI_P};
  RtPointer parms[1] = {p.data()};
  const auto mesh =
      gman::pointsPolygonsMesh(npolys, nverts.data(), verts.data(), dictionary, 1, tokens, parms, nullptr);
  auto options = GMANOptions();
  auto attr = GMANAttributes();
  auto transform = GMANTransform();
  auto factory = GMANRasterPrimitiveFactory();
  check(mesh.has_value(), "runGetRSPointsPolygon: the factory builds a mesh");
  if (!mesh.has_value()) {
    return nullptr;
  }
  return factory.getRSPolygonMesh(*mesh, options, attr, transform);
}

gman::Owned<GMANPrimitive> runGetRSPointsGeneralPolygons(RtInt npolys, std::vector<RtInt> nloops,
                                                         std::vector<RtInt> nverts, std::vector<RtInt> verts,
                                                         std::vector<GMANPoint> const& points) {
  const auto pointCount = (RtInt)points.size();
  auto p = std::vector<RtFloat>(3 * pointCount);
  for (auto i = RtInt{0}; i < pointCount; ++i) {
    p[3 * i] = points[i].getX();
    p[3 * i + 1] = points[i].getY();
    p[3 * i + 2] = points[i].getZ();
  }
  auto dictionary = GMANDictionary();
  RtToken tokens[1] = {RI_P};
  RtPointer parms[1] = {p.data()};
  const auto mesh = gman::pointsGeneralPolygonsMesh(npolys, nloops.data(), nverts.data(), verts.data(), dictionary, 1,
                                                    tokens, parms, nullptr);
  auto options = GMANOptions();
  auto attr = GMANAttributes();
  auto transform = GMANTransform();
  auto factory = GMANRasterPrimitiveFactory();
  check(mesh.has_value(), "runGetRSPointsGeneralPolygons: the factory builds a mesh");
  if (!mesh.has_value()) {
    return nullptr;
  }
  return factory.getRSPolygonMesh(*mesh, options, attr, transform);
}

// ---- object-chain readers ----

int countBodies(GMANObject* object) { return (int)std::ranges::distance(object->bodies()); }

// Walks every body on the chain, unlike generalpolygon_test.cpp's own
// countFaces (which reads only the first): a GeneralPolygon produces one
// body, but a PointsPolygons/PointsGeneralPolygons mesh's faces each own
// their own.
int countFaces(GMANObject* object) {
  auto count = 0;
  for (auto const& body : object->bodies()) {
    for (auto const& surface : body.surfaces()) {
      count += (int)std::ranges::distance(surface.faces());
    }
  }
  return count;
}

std::vector<GMANVertex const*> vertexChain(GMANObject* object) {
  auto chain = std::vector<GMANVertex const*>();
  for (auto const& v : object->vertices()) {
    chain.push_back(&v);
  }
  return chain;
}

bool sameLocationOrder(std::vector<GMANVertex const*> const& a, std::vector<GMANVertex const*> const& b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (auto i = std::size_t{0}; i < a.size(); ++i) {
    auto const& pa = a[i]->getLocation();
    auto const& pb = b[i]->getLocation();
    if (pa.getX() != pb.getX() || pa.getY() != pb.getY() || pa.getZ() != pb.getZ()) {
      return false;
    }
  }
  return true;
}

std::vector<std::array<int, 3>> triangleTriples(GMANObject* object, std::map<GMANVertex const*, int> const& index) {
  auto triples = std::vector<std::array<int, 3>>();
  for (auto const& body : object->bodies()) {
    for (auto const& surface : body.surfaces()) {
      for (auto const& face : surface.faces()) {
        auto it0 = index.find(face.getVertex(0));
        auto it1 = index.find(face.getVertex(1));
        auto it2 = index.find(face.getVertex(2));
        if (it0 == index.end() || it1 == index.end() || it2 == index.end()) {
          continue;
        }
        triples.push_back({it0->second, it1->second, it2->second});
      }
    }
  }
  return triples;
}

std::map<GMANVertex const*, int> indexVertices(std::vector<GMANVertex const*> const& chain) {
  auto index = std::map<GMANVertex const*, int>();
  for (auto i = std::size_t{0}; i < chain.size(); ++i) {
    index[chain[i]] = (int)i;
  }
  return index;
}

// One body's own summed triangle area and every face normal, checked
// against an independent oracle -- the ring's own Newell normal and half
// its magnitude.
void checkFaceGeometry(std::string const& label, GMANBody const& body, double expectedArea,
                       std::array<double, 3> const& expectedNormal) {
  const auto expectedMag = std::sqrt(expectedNormal[0] * expectedNormal[0] + expectedNormal[1] * expectedNormal[1] +
                                     expectedNormal[2] * expectedNormal[2]);
  auto summedArea = 0.0;
  auto normalOk = true;
  for (auto const& surface : body.surfaces()) {
    for (auto const& face : surface.faces()) {
      auto const& v0 = face.getVertex(0)->getLocation();
      auto const& v1 = face.getVertex(1)->getLocation();
      auto const& v2 = face.getVertex(2)->getLocation();
      summedArea += triangleArea(v0, v1, v2);

      auto const& n = face.getNormal();
      auto dot = n.getX() * expectedNormal[0] + n.getY() * expectedNormal[1] + n.getZ() * expectedNormal[2];
      auto nMag = static_cast<double>(std::sqrt(n.getX() * n.getX() + n.getY() * n.getY() + n.getZ() * n.getZ()));
      if (nMag > 0.0 && expectedMag > 0.0 && dot / (nMag * expectedMag) < 0.999) {
        normalOk = false;
      }
    }
  }
  check(std::fabs(summedArea - expectedArea) <= 1e-6 * std::max(1.0, expectedArea),
        label + ": area matches its own face (got " + std::to_string(summedArea) + ", expected " +
            std::to_string(expectedArea) + ")");
  check(normalOk, label + ": every triangle's normal matches its own face");
}

// ---- Unit (commit 2) ----

// A PointsPolygons request with one face and verts = 0..n-1 produces the
// same vertex positions, triangles and area as the equivalent Polygon on
// the same "P".
void testOneFaceIdentity() {
  const auto cases = std::vector<std::pair<std::string, std::vector<GMANPoint>>>{{"concave L", concaveL()},
                                                                                 {"4-pointed star", fourPointedStar()}};

  for (auto const& namedRing : cases) {
    auto const& name = namedRing.first;
    auto const& ring = namedRing.second;
    const auto n = (RtInt)ring.size();
    auto verts = std::vector<RtInt>(n);
    for (auto i = RtInt{0}; i < n; ++i) {
      verts[i] = i;
    }

    auto polyPrim = runGetRSPolygonDirect(ring);
    auto pointsPrim = runGetRSPointsPolygon(1, {n}, verts, ring);
    auto* polyObj = dynamic_cast<GMANObject*>(polyPrim.get());
    auto* pointsObj = dynamic_cast<GMANObject*>(pointsPrim.get());
    check(polyObj != nullptr && pointsObj != nullptr,
          name + ": the Polygon and the PointsPolygons mesh both return an object");
    if (polyObj == nullptr || pointsObj == nullptr) {
      continue;
    }

    auto polyVerts = vertexChain(polyObj);
    auto pointsVerts = vertexChain(pointsObj);
    check(sameLocationOrder(polyVerts, pointsVerts), name + ": same vertex positions, same order");

    auto polyIndex = indexVertices(polyVerts);
    auto pointsIndex = indexVertices(pointsVerts);
    auto polyTriples = triangleTriples(polyObj, polyIndex);
    auto pointsTriples = triangleTriples(pointsObj, pointsIndex);
    check(polyTriples == pointsTriples, name + ": same triangle index triples");

    auto polyArea = 0.0;
    auto pointsArea = 0.0;
    for (auto const& t : polyTriples) {
      polyArea +=
          triangleArea(polyVerts[t[0]]->getLocation(), polyVerts[t[1]]->getLocation(), polyVerts[t[2]]->getLocation());
    }
    for (auto const& t : pointsTriples) {
      pointsArea += triangleArea(pointsVerts[t[0]]->getLocation(), pointsVerts[t[1]]->getLocation(),
                                 pointsVerts[t[2]]->getLocation());
    }
    check(std::fabs(polyArea - pointsArea) <= 1e-9 * std::max(1.0, polyArea), name + ": same area");
  }
}

// Two faces sharing an edge -- six points, faces [0 1 4 3] and [1 2 5 4]
// -- with "P" supplied in a scrambled order and "verts" adjusted to
// match: two bodies, each with its own four vertices, each body's area
// and normal equal to its own face's.
void testIndicesNotOrder() {
  const auto canonical = std::vector<GMANPoint>{{0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {0, 1, 0}, {1, 1, 0}, {2, 1, 0}};
  const int order[6] = {3, 1, 5, 0, 4, 2}; // scrambled[i] = canonical[order[i]]
  auto scrambled = std::vector<GMANPoint>(6);
  int newIndexOf[6];
  for (auto i = 0; i < 6; ++i) {
    scrambled[i] = canonical[order[i]];
    newIndexOf[order[i]] = i;
  }

  auto verts = std::vector<RtInt>{newIndexOf[0], newIndexOf[1], newIndexOf[4], newIndexOf[3],
                                  newIndexOf[1], newIndexOf[2], newIndexOf[5], newIndexOf[4]};

  auto prim = runGetRSPointsPolygon(2, {4, 4}, verts, scrambled);
  auto* object = dynamic_cast<GMANObject*>(prim.get());
  check(object != nullptr, "indices, not order: returns an object");
  if (object == nullptr) {
    return;
  }

  check(countBodies(object) == 2, "indices, not order: two bodies");
  // Every edge of each quad's two ear-clipped triangles projects past 16px
  // under GMANOptions' own default (orthographic, 640x480): the sides to
  // 240px and the shared diagonal to about 339px. Each edge takes the full 16
  // divisions, so both ears dice at 16 * 16 = 256: 2 * 256 = 512
  // sub-triangles per quad, 1024 total.
  check(countFaces(object) == 2 * 256 * 2, "indices, not order: 1024 diced sub-triangles total (two "
                                           "256-facet ears per quad)");
  auto chain = vertexChain(object);
  // Two ear-clipped triangles per quad, dicing independently -- neither
  // shares a grid vertex with the other along their common diagonal: each
  // triangle's own grid has (16+1)(16+2)/2 = 153 points, 3 of them its own
  // original corners, so 150 freshly built. A quad keeps its own 4 original
  // vertices and adds 2 * 150 = 300 new ones, 304 total; two quads,
  // sharing nothing with each other, give 608.
  check(chain.size() == 608, "indices, not order: 608 vertices total (4 original + 300 diced per "
                             "quad, none shared)");

  const auto faceARing = std::vector<GMANPoint>{canonical[0], canonical[1], canonical[4], canonical[3]};
  const auto faceBRing = std::vector<GMANPoint>{canonical[1], canonical[2], canonical[5], canonical[4]};

  const auto bodies = object->bodies();
  check(bodies.size() >= 2, "indices, not order: both bodies present");
  if (!bodies.empty()) {
    checkFaceGeometry("indices, not order: face A", bodies[0], ringArea(faceARing), newellNormal(faceARing));
  }
  if (bodies.size() >= 2) {
    checkFaceGeometry("indices, not order: face B", bodies[1], ringArea(faceBRing), newellNormal(faceBRing));
  }
}

// A PointsGeneralPolygons request with one face of two loops matches the
// equivalent GeneralPolygon on the gathered loops.
void testHoleThroughIndices() {
  const auto outer = std::vector<GMANPoint>{{0, 0, 0}, {4, 0, 0}, {4, 4, 0}, {0, 4, 0}};
  const auto hole = std::vector<GMANPoint>{{1, 1, 0}, {3, 1, 0}, {3, 3, 0}, {1, 3, 0}};

  auto points = outer;
  points.insert(points.end(), hole.begin(), hole.end());

  auto pointsPrim = runGetRSPointsGeneralPolygons(1, {2}, {4, 4}, {0, 1, 2, 3, 4, 5, 6, 7}, points);
  auto generalPrim = runGetRSGeneralPolygonDirect({outer, hole});

  auto* pointsObj = dynamic_cast<GMANObject*>(pointsPrim.get());
  auto* generalObj = dynamic_cast<GMANObject*>(generalPrim.get());
  check(pointsObj != nullptr && generalObj != nullptr, "hole through indices: both return an object");
  if (pointsObj == nullptr || generalObj == nullptr) {
    return;
  }

  auto pointsVerts = vertexChain(pointsObj);
  auto generalVerts = vertexChain(generalObj);
  check(sameLocationOrder(pointsVerts, generalVerts), "hole through indices: same vertex positions, same order");

  auto pointsIndex = indexVertices(pointsVerts);
  auto generalIndex = indexVertices(generalVerts);
  check(triangleTriples(pointsObj, pointsIndex) == triangleTriples(generalObj, generalIndex),
        "hole through indices: same triangle index triples as "
        "the equivalent GeneralPolygon");
}

// Three faces, the middle one collinear: two bodies survive with the
// other two faces' own area. All three degenerate: an empty owner.
void testOneBadFace() {
  const auto points = std::vector<GMANPoint>{
      {0, 0, 0}, {2, 0, 0}, {1, 2, 0}, // face 0: a valid triangle
      {3, 0, 0}, {4, 0, 0}, {5, 0, 0}, // face 1: collinear -- degenerate
      {0, 5, 0}, {2, 5, 0}, {1, 7, 0}, // face 2: a valid triangle
  };
  const auto nverts = std::vector<RtInt>{3, 3, 3};
  const auto verts = std::vector<RtInt>{0, 1, 2, 3, 4, 5, 6, 7, 8};

  auto prim = runGetRSPointsPolygon(3, nverts, verts, points);
  auto* object = dynamic_cast<GMANObject*>(prim.get());
  check(object != nullptr, "one bad face: returns an object");
  if (object != nullptr) {
    check(countBodies(object) == 2, "one bad face: the collinear middle face is skipped, the other "
                                    "two survive");
    // Every edge of both surviving triangles projects past 16px under
    // GMANOptions' own default (see the "indices, not order" case above): the
    // base to 480px and the two sides, sqrt(5) world units, to about 537px.
    // Each edge takes the full 16 divisions.
    check(countFaces(object) == 2 * 256, "one bad face: one 256-facet diced triangle per surviving face");
    const auto face0Ring = std::vector<GMANPoint>{points[0], points[1], points[2]};
    const auto face2Ring = std::vector<GMANPoint>{points[6], points[7], points[8]};
    const auto bodies = object->bodies();
    if (!bodies.empty()) {
      checkFaceGeometry("one bad face: face 0", bodies[0], ringArea(face0Ring), newellNormal(face0Ring));
    }
    if (bodies.size() >= 2) {
      checkFaceGeometry("one bad face: face 2", bodies[1], ringArea(face2Ring), newellNormal(face2Ring));
    }
  }

  // Every face degenerate: the whole mesh is an empty owner -- a mesh with
  // no surviving face, not a partially drawn one.
  const auto allDegenerate = std::vector<GMANPoint>{
      {0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {3, 0, 0}, {4, 0, 0}, {5, 0, 0}, {6, 0, 0}, {7, 0, 0}, {8, 0, 0},
  };
  auto degeneratePrim = runGetRSPointsPolygon(3, nverts, verts, allDegenerate);
  check(degeneratePrim == nullptr, "one bad face, all degenerate: the factory returns an empty owner");
}

// Unreferenced points in "P" change nothing. The extra points sit between
// two referenced indices (1-3, verts {0, 4, 5}) rather than trailing every
// referenced one: the factory sizes "P" to 1 + max(verts), so it ignores a
// trailing extra past the largest referenced index.
void testUnreferencedPoints() {
  const auto withoutExtra = std::vector<GMANPoint>{{0, 0, 0}, {2, 0, 0}, {1, 2, 0}};
  const auto withExtra = std::vector<GMANPoint>{withoutExtra[0], {99, 99, 99},    {-50, -50, -50},
                                                {0, 0, -1},      withoutExtra[1], withoutExtra[2]};

  const auto nverts = std::vector<RtInt>{3};
  const auto vertsWithoutExtra = std::vector<RtInt>{0, 1, 2};
  const auto vertsWithExtra = std::vector<RtInt>{0, 4, 5};

  auto basePrim = runGetRSPointsPolygon(1, nverts, vertsWithoutExtra, withoutExtra);
  auto extraPrim = runGetRSPointsPolygon(1, nverts, vertsWithExtra, withExtra);

  auto* baseObj = dynamic_cast<GMANObject*>(basePrim.get());
  auto* extraObj = dynamic_cast<GMANObject*>(extraPrim.get());
  check(baseObj != nullptr && extraObj != nullptr, "unreferenced points: both return an object");
  if (baseObj != nullptr && extraObj != nullptr) {
    check(sameLocationOrder(vertexChain(baseObj), vertexChain(extraObj)),
          "unreferenced points: unreferenced \"P\" entries change nothing");
  }
}

// ---- Rendering (commit 2): twin RIBs compared pixel by pixel ----

int runGman(std::string const& gman, std::string const& rib) { return ::runGman(gman, {rib}).exitStatus; }

constexpr char const* kFixtureFormat = "Format 200 200 1";
constexpr char const* kSmallFormat = "Format 100 100 1";

std::string writeSmallCopy(std::string const& ribDir, std::string const& name) {
  const auto copyPath = name + "_small.rib";
  auto text = readTextFile(ribDir + "/" + name + ".rib");
  const auto format = text.find(kFixtureFormat);
  if (format == std::string::npos) {
    return {};
  }
  text.replace(format, std::strlen(kFixtureFormat), kSmallFormat);
  auto file = std::ofstream(copyPath, std::ios::binary | std::ios::trunc);
  file << text;
  if (!file.good()) {
    return {};
  }
  return copyPath;
}

void renderAndCompare(std::string const& gman, std::string const& ribDir, std::string const& underTest,
                      std::string const& twin) {
  const auto underTestCopy = writeSmallCopy(ribDir, underTest);
  const auto twinCopy = writeSmallCopy(ribDir, twin);
  check(!underTestCopy.empty() && !twinCopy.empty(), underTest + ".rib and " + twin + ".rib write at 100 x 100");
  check(runGman(gman, underTestCopy) == 0, underTest + ".rib renders");
  check(runGman(gman, twinCopy) == 0, twin + ".rib renders");
  checkGoldenImage(underTest + ".tif", twin + ".tif", GOLDEN_CHANNEL_TOL, GOLDEN_MAX_FRACTION, underTest + "_diff.tif");
}

// ---- Requests and malformed input (commit 1) ----

// An optional "-d" so the desync check below can read the debug keyword
// trace.
GMANRunResult runCapturingOutput(std::string const& gman, std::string const& rib, int timeoutSeconds,
                                 bool debug = false) {
  auto options = GMANRunOptions();
  options.timeoutSeconds = timeoutSeconds;
  return debug ? ::runGman(gman, {"-d", rib}, options) : ::runGman(gman, {rib}, options);
}

void testMalformedFixtures(std::string const& gman, std::string const& malformedDir) {
  struct Fixture {
    char const* file;
    char const* expectedWarning;
    // The two value-rule fixtures degrade: they warn, exit 0 and keep
    // parsing the trailing Sphere. An index array whose length disagrees
    // with its count and a short "P" are RIE_CONSISTENCY errors, and a
    // non-integer array entry a token-level syntax error (RIE_SYNTAX),
    // each fatal to the whole file, so the fixtures for those override
    // both.
    int expectedExit = 0;
    bool expectsSphere = true;
  };
  const Fixture fixtures[] = {
      {"pointspolygons_short_verts.rib",
       "ERROR: RIE_CONSISTENCY -- PointsPolygons: verts length 7 does not match "
       "nverts sum 8.",
       /*expectedExit=*/1, /*expectsSphere=*/false},
      {"pointsgeneralpolygons_short_nverts.rib",
       "ERROR: RIE_CONSISTENCY -- PointsGeneralPolygons: nverts length 1 does not match nloops sum 2.",
       /*expectedExit=*/1, /*expectsSphere=*/false},
      {"pointsgeneralpolygons_long_verts.rib",
       "ERROR: RIE_CONSISTENCY -- PointsGeneralPolygons: verts length 5 does not match nverts sum 4.",
       /*expectedExit=*/1, /*expectsSphere=*/false},
      {"pointspolygons_negative_index.rib", "PointsPolygons: verts[2] = -1 is negative; ignoring."},
      {"pointsgeneralpolygons_zero_loops.rib", "PointsGeneralPolygons: nloops[0] = 0 is invalid; ignoring."},
      {"pointspolygons_short_p.rib", "RIE_CONSISTENCY -- Parameter \"P\": declared length 12, supplied length 9",
       /*expectedExit=*/1, /*expectsSphere=*/false},
      {"pointsgeneralpolygons_short_p.rib", "RIE_CONSISTENCY -- Parameter \"P\": declared length 12, supplied length 9",
       /*expectedExit=*/1,
       /*expectsSphere=*/false},
      {"pointspolygons_nonint_verts.rib", "RIE_SYNTAX -- Non-integer in array.",
       /*expectedExit=*/1, /*expectsSphere=*/false},
      {"pointsgeneralpolygons_nonint_nverts.rib", "RIE_SYNTAX -- Non-integer in array.",
       /*expectedExit=*/1, /*expectsSphere=*/false},
  };

  for (auto const& fixture : fixtures) {
    const auto rib = malformedDir + "/" + fixture.file;

    auto r = runCapturingOutput(gman, rib, 10);
    check(!r.timedOut, std::string(fixture.file) + ": does not hang (10s bound)");
    check(!r.crashed, std::string(fixture.file) + ": does not crash");
    check(r.exitStatus == fixture.expectedExit,
          std::string(fixture.file) + ": exits " + std::to_string(fixture.expectedExit));
    check(r.output.find(fixture.expectedWarning) != std::string::npos,
          std::string(fixture.file) + ": reports the rule and both values");

    auto debugRun = runCapturingOutput(gman, rib, 10, /*debug=*/true);
    const auto sphereParsed = debugRun.output.find("Keyword token: Sphere") != std::string::npos;
    if (fixture.expectsSphere) {
      check(sphereParsed, std::string(fixture.file) + ": the Sphere after it still parses (no desync)");
    } else {
      check(!sphereParsed, std::string(fixture.file) + ": the file stops before the Sphere that follows");
    }
  }
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);

  testOneFaceIdentity();
  testIndicesNotOrder();
  testHoleThroughIndices();
  testOneBadFace();
  testUnreferencedPoints();

  check(writeCheckerTexture("checker_texture.tif"), "checker_texture.tif writes into the render's working directory");

  renderAndCompare(gman, ribDir, "pointspolygons_cube", "polygons_cube");
  renderAndCompare(gman, ribDir, "pointspolygons_textured", "polygons_textured");
  renderAndCompare(gman, ribDir, "pointsgeneralpolygons_hole", "generalpolygon_hole_twin");

  testMalformedFixtures(gman, ribDir + "/malformed");

  return checkSummary("pointspolygons holds");
}
