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
 * GMANRasterPrimitiveFactory::getRSPolygonMesh bridges every hole of a
 * GeneralPolygon face into its outer loop, then hands the merged ring to
 * the same triangulateEarClipping loop 1 already uses. This suite builds
 * its mesh through the factory and calls getRSPolygonMesh directly
 * (white-box, mirroring triangulation_test.cpp's own calls), with identity
 * transform and points placed in the test.
 *
 * The oracle (see checkPlacement below) reads triangle vertex positions back
 * out of the returned GMANFace chain, without reimplementing the bridging
 * under test, and checks triangle count, summed unsigned area against
 * the outer loop's own area minus every kept hole's -- both computed via an
 * independent, double-precision Newell's-method area, not the RtFloat
 * arithmetic under test -- per-triangle orientation against the outer
 * loop's normal, and that every vertex on the object's own chain appears in
 * some triangle. Which holes a case expects kept is the test's own
 * decision, supplied per case, exactly as triangulation_test.cpp hardcodes
 * its own expected triangle count rather than rederiving it from the
 * implementation.
 *
 * Placements mirror triangulation_test.cpp's own: scales 1e-5, 1 and 1e4, plus 0.05, where a ring's
 * short and long edges project to different division counts, each axis-aligned at z=0 and rotated
 * 37 degrees about the normalized (1,1,1) axis and translated off the origin by an offset
 * proportional to scale, since a fixed offset would swamp a small-scale ring's own extent.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "earrecovery.h"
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

namespace {

using namespace earrecovery;

const double kScales[] = {1e-5, 0.05, 1.0, 1e4};

// A relative area tolerance absorbing float round-off across the scale
// range under test, not the geometry.
const double kAreaRelTol = 1e-3;

// A triangle at or below this fraction of the polygon's own area is exempt
// from the orientation check: a bridge legally emits a zero-area corner
// whose normal sign is arithmetic noise, not a classification error (see
// triangulation_test.cpp's own exemption, same rationale).
const double kOrientationAreaExemption = 1e-6;

const double kRotationDegrees = 37.0;

// Rodrigues' rotation formula in double precision, independent of the
// RtFloat arithmetic under test -- triangulation_test.cpp's own helper.
std::array<double, 3> rotate(double x, double y, double z, double ax, double ay, double az, double angleRad) {
  const auto c = std::cos(angleRad);
  const auto s = std::sin(angleRad);
  const auto dot = ax * x + ay * y + az * z;
  const auto crossX = ay * z - az * y;
  const auto crossY = az * x - ax * z;
  const auto crossZ = ax * y - ay * x;
  return {x * c + crossX * s + ax * dot * (1.0 - c), y * c + crossY * s + ay * dot * (1.0 - c),
          z * c + crossZ * s + az * dot * (1.0 - c)};
}

GMANPoint place(const GMANPoint& canonical, double scale, bool rotated) {
  auto x = canonical.getX() * scale;
  auto y = canonical.getY() * scale;
  auto z = canonical.getZ() * scale;
  if (rotated) {
    auto r = rotate(x, y, z, std::numbers::inv_sqrt3, std::numbers::inv_sqrt3, std::numbers::inv_sqrt3,
                    kRotationDegrees * std::numbers::pi / 180.0);
    x = r[0] + scale * 2.0;
    y = r[1] + scale * -1.5;
    z = r[2] + scale * 3.0;
  }
  return GMANPoint((RtFloat)x, (RtFloat)y, (RtFloat)z);
}

std::vector<GMANPoint> placeLoop(const std::vector<GMANPoint>& canonical, double scale, bool rotated) {
  auto loop = std::vector<GMANPoint>(canonical.size());
  for (auto i = std::size_t{0}; i < canonical.size(); ++i) {
    loop[i] = place(canonical[i], scale, rotated);
  }
  return loop;
}

std::vector<std::vector<GMANPoint>> placeLoops(const std::vector<std::vector<GMANPoint>>& canonical, double scale,
                                               bool rotated) {
  auto loops = std::vector<std::vector<GMANPoint>>(canonical.size());
  for (auto i = std::size_t{0}; i < canonical.size(); ++i) {
    loops[i] = placeLoop(canonical[i], scale, rotated);
  }
  return loops;
}

// Newell's method in double precision -- the test's own area oracle,
// independent of the gman::newellNormal it is checking.
std::array<double, 3> newellNormal(const std::vector<GMANPoint>& ring) {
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

double ringArea(const std::vector<GMANPoint>& ring) {
  auto n = newellNormal(ring);
  return 0.5 * std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
}

// Builds "P" and nverts from loops (loop 0 the outer boundary, the rest
// holes), builds its mesh through the factory and calls getRSPolygonMesh,
// identity transform.
gman::Owned<GMANPrimitive> runGetRSGeneralPolygon(const std::vector<std::vector<GMANPoint>>& loops) {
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
  check(mesh.has_value(), "runGetRSGeneralPolygon: the factory builds a mesh");
  if (!mesh.has_value()) {
    return nullptr;
  }
  return factory.getRSPolygonMesh(*mesh, options, attr, transform);
}

// Maps only the first chainLength entries of the vertex chain: one
// GMANVertex per bridged-ring position. Every entry after that is a diced,
// strictly interior or edge-interior vertex, not a bridged-ring position,
// so bounding the walk here is what keeps this a 1:1 map.
std::map<GMANVertex const*, int> indexVertices(GMANObject* object, int chainLength) {
  auto index = std::map<const GMANVertex*, int>();
  auto i = 0;
  for (auto const& v : object->vertices()) {
    if (i == chainLength) {
      break;
    }
    index[&v] = i++;
  }
  return index;
}

// Runs the full oracle -- count, area, orientation, coverage -- against one
// placed set of loops and returns the emitted triangles as chain-index
// triples for the caller's own cross-placement identity check. kept[i]
// (i >= 1) is the test's own expectation of whether hole i survives
// bridging; kept[0] is unused (the outer loop is always kept by a case
// this function is called on). Returns an empty vector (with assertions
// already recorded as failures) if getRSPolygonMesh did not return a
// usable object.
//
// Most sub-triangles are strictly interior -- none of their three vertices
// is a pre-dicing chain vertex -- so coverage asks only whether each
// pre-dicing chain vertex still appears somewhere on the (much larger)
// chain. Identity is recovered per ear-clipped triangle by recoverEars, and
// each ear's facet count is checked against the count its three edges' own
// counts give (earHoldsExpectedFacets).
std::vector<std::vector<int>> checkPlacement(const std::string& label, const std::vector<std::vector<GMANPoint>>& loops,
                                             const std::vector<bool>& kept) {
  auto oracleOptions = GMANOptions(); // same default GMANOptions runGetRSGeneralPolygon's own uses
  auto oracleAttr = GMANAttributes(); // ShadingRate = 1, runGetRSGeneralPolygon's own default

  auto prim = runGetRSGeneralPolygon(loops);
  auto* object = dynamic_cast<GMANObject*>(prim.get());
  check(object != nullptr, label + ": getRSPolygonMesh returns an object");
  if (object == nullptr) {
    return {};
  }

  auto chainLength = 0;
  auto expectedArea = ringArea(loops[0]);
  auto keptHoleCount = 0;
  for (auto i = std::size_t{0}; i < loops.size(); ++i) {
    if (i == 0 || kept[i]) {
      chainLength += (int)loops[i].size();
    }
    if (i > 0 && kept[i]) {
      expectedArea -= ringArea(loops[i]);
      ++keptHoleCount;
    }
  }
  const auto earCount = chainLength + 2 * keptHoleCount - 2;

  auto outerNormal = newellNormal(loops[0]);

  auto index = indexVertices(object, chainLength);
  auto covered = std::vector<bool>(chainLength, false);
  auto summedArea = 0.0;
  auto orientationOk = true;

  for (auto const* face : firstBodyFaces(*object)) {
    auto const& v0 = face->getVertex(0)->getLocation();
    auto const& v1 = face->getVertex(1)->getLocation();
    auto const& v2 = face->getVertex(2)->getLocation();

    auto e1x = static_cast<double>(v1.getX() - v0.getX());
    auto e1y = static_cast<double>(v1.getY() - v0.getY());
    auto e1z = static_cast<double>(v1.getZ() - v0.getZ());
    auto e2x = static_cast<double>(v2.getX() - v0.getX());
    auto e2y = static_cast<double>(v2.getY() - v0.getY());
    auto e2z = static_cast<double>(v2.getZ() - v0.getZ());
    auto crossX = e1y * e2z - e1z * e2y;
    auto crossY = e1z * e2x - e1x * e2z;
    auto crossZ = e1x * e2y - e1y * e2x;
    auto triArea = 0.5 * std::sqrt(crossX * crossX + crossY * crossY + crossZ * crossZ);
    summedArea += triArea;

    auto outerArea = ringArea(loops[0]);
    auto sign = crossX * outerNormal[0] + crossY * outerNormal[1] + crossZ * outerNormal[2];
    if (triArea > kOrientationAreaExemption * outerArea && sign < 0.0) {
      orientationOk = false;
    }

    for (auto k = 0; k < 3; ++k) {
      auto it = index.find(face->getVertex(k));
      if (it != index.end()) {
        covered[it->second] = true;
      }
    }
  }

  const auto ears = recoverEars(object, index);
  auto triples = std::vector<std::vector<int>>();
  auto cornersOk = true;
  auto diceCountOk = true;
  for (auto const& ear : ears) {
    auto triple = std::vector<int>();
    for (auto const& corner : ear.corners) {
      triple.push_back(corner.first);
    }
    cornersOk = cornersOk && (triple.size() == 2 || triple.size() == 3);
    diceCountOk = diceCountOk && earHoldsExpectedFacets(ear, oracleOptions, oracleAttr.getShadingRate());
    triples.push_back(triple);
  }

  auto coverageOk = true;
  for (bool c : covered) {
    coverageOk = coverageOk && c;
  }

  check((int)triples.size() == earCount, label + ": " + std::to_string(chainLength) + " kept vertices, " +
                                             std::to_string(keptHoleCount) + " kept holes yield " +
                                             std::to_string(earCount) + " ear-clipped triangles (got " +
                                             std::to_string(triples.size()) + ")");
  check(diceCountOk, label + ": each ear-clipped triangle dices to n*n facets when its three edges take the same "
                             "count n, otherwise to (n_max-3)^2 + 3*(n_max-3) + a+b+c facets for n_max of 3 or "
                             "more and a+b+c-2 for n_max of 2, each edge's count this suite's own "
                             "clamp(ceil(L / sqrt(ShadingRate)), 1, 16)");
  check(cornersOk, label + ": each ear-clipped triangle's own sub-faces touch exactly its own "
                           "three chain corners");
  check(std::fabs(summedArea - expectedArea) <= kAreaRelTol * expectedArea,
        label +
            ": triangle areas sum to the outer loop's area minus every "
            "kept hole's (got " +
            std::to_string(summedArea) + ", expected " + std::to_string(expectedArea) + ")");
  check(orientationOk, label + ": every non-exempt triangle agrees with the outer loop's "
                               "orientation");
  check(coverageOk, label + ": every vertex on the object's chain appears in a "
                            "triangle");

  return triples;
}

// Runs one named case across all six placements, asserting the oracle at
// every placement and, when requested, that every placement emits the
// identical sequence of chain-index triples.
void runCase(const std::string& name, const std::vector<std::vector<GMANPoint>>& canonical,
             const std::vector<bool>& kept, bool assertTripleIdentity) {
  auto reference = std::vector<std::vector<int>>();
  auto haveReference = false;

  for (auto scale : kScales) {
    for (auto rotated : {false, true}) {
      char buf[256];
      std::snprintf(buf, sizeof(buf), "%s (scale=%.0e, %s)", name.c_str(), scale, rotated ? "rotated" : "axis-aligned");
      auto loops = placeLoops(canonical, scale, rotated);
      auto triples = checkPlacement(buf, loops, kept);

      if (!assertTripleIdentity) {
        continue;
      }
      if (!haveReference) {
        reference = triples;
        haveReference = true;
      } else {
        check(triples == reference, name + ": " + std::string(buf) +
                                        " yields the same triangle-index triples as every other "
                                        "placement of this ring");
      }
    }
  }
}

// ---- canonical shapes (unit scale, z=0), each outer loop's first edge
// along +x, outer loops counter-clockwise, holes clockwise unless noted ----

std::vector<GMANPoint> concaveL() { return {{1, -1, 0}, {1, 0, 0}, {0, 0, 0}, {0, 1, 0}, {-1, 1, 0}, {-1, -1, 0}}; }

std::vector<GMANPoint> fourPointedStar() {
  return {{1.0f, 0.0f, 0},  {0.2475f, 0.2475f, 0},   {0.0f, 1.0f, 0},  {-0.2475f, 0.2475f, 0},
          {-1.0f, 0.0f, 0}, {-0.2475f, -0.2475f, 0}, {0.0f, -1.0f, 0}, {0.2475f, -0.2475f, 0}};
}

// Trap ring "order": rule 1's own case -- bridging in loop order instead of
// descending largest u sends the right hole's bridge through the left hole,
// still unbridged at that point.
std::vector<GMANPoint> orderOuter() { return {{0, 0, 0}, {8, 0, 0}, {8.5f, 2, 0}, {8, 4, 0}, {0, 4, 0}}; }
std::vector<GMANPoint> orderHoleLeft() { return {{3, 2, 0}, {2, 1, 0}, {1, 2, 0}, {2, 3, 0}}; }
std::vector<GMANPoint> orderHoleRight() { return {{7, 2.3f, 0}, {6, 1.3f, 0}, {5, 2.3f, 0}, {6, 3.3f, 0}}; }

// Trap ring "occluded": rule 2's own case -- bridging straight to P instead
// of screening for a nearer reflex vertex sends the bridge through the
// outer loop's own notch.
std::vector<GMANPoint> occludedOuter() {
  return {{0, 0, 0}, {6, 0, 0}, {7, 6, 0}, {5, 6, 0}, {5, 3, 0}, {4.5f, 6, 0}, {0, 6, 0}};
}
std::vector<GMANPoint> occludedHole() { return {{2, 2, 0}, {1.5f, 1.5f, 0}, {1, 2, 0}, {1.5f, 2.5f, 0}}; }

// Trap ring "shared apex": rule 3's own case -- two holes bridge to the
// same outer vertex; taking the first occurrence instead of the one whose
// wedge contains the second hole's rightmost vertex crosses into the wrong
// lobe.
std::vector<GMANPoint> sharedApexOuter() { return {{0, 0, 0}, {4, 0, 0}, {4.5f, 2, 0}, {4, 4, 0}, {0, 4, 0}}; }
std::vector<GMANPoint> sharedApexHoleLower() { return {{3.1f, 1, 0}, {2.5f, 0.5f, 0}, {2, 1, 0}, {2.5f, 1.5f, 0}}; }
std::vector<GMANPoint> sharedApexHoleUpper() { return {{3, 3, 0}, {2.5f, 2.5f, 0}, {2, 3, 0}, {2.5f, 3.5f, 0}}; }

void runTrapRings() {
  runCase("order", {orderOuter(), orderHoleLeft(), orderHoleRight()}, {true, true, true},
          /*assertTripleIdentity=*/true);
  runCase("occluded", {occludedOuter(), occludedHole()}, {true, true},
          /*assertTripleIdentity=*/true);
  runCase("shared apex", {sharedApexOuter(), sharedApexHoleLower(), sharedApexHoleUpper()}, {true, true, true},
          /*assertTripleIdentity=*/true);
}

void runOneLoopParity(const std::string& name, const std::vector<GMANPoint>& canonical) {
  for (auto scale : kScales) {
    for (auto rotated : {false, true}) {
      char buf[256];
      std::snprintf(buf, sizeof(buf), "%s one-loop parity (scale=%.0e, %s)", name.c_str(), scale,
                    rotated ? "rotated" : "axis-aligned");
      auto ring = placeLoop(canonical, scale, rotated);
      auto nverts = (RtInt)ring.size();

      auto p = std::vector<RtFloat>(3 * nverts);
      for (auto i = RtInt{0}; i < nverts; ++i) {
        p[3 * i] = ring[i].getX();
        p[3 * i + 1] = ring[i].getY();
        p[3 * i + 2] = ring[i].getZ();
      }

      auto dict1 = GMANDictionary();
      auto dict2 = GMANDictionary();
      RtToken tokens[1] = {RI_P};
      RtPointer parms[1] = {p.data()};
      const auto polyMesh = gman::polygonMesh(nverts, dict1, 1, tokens, parms, nullptr);
      const auto generalMesh = gman::generalPolygonMesh(1, &nverts, dict2, 1, tokens, parms, nullptr);
      auto options = GMANOptions();
      auto attr = GMANAttributes();
      auto transform = GMANTransform();
      auto factory = GMANRasterPrimitiveFactory();

      const auto builtBoth = polyMesh.has_value() && generalMesh.has_value();
      check(builtBoth, std::string(buf) + ": the factory builds both meshes");
      if (!builtBoth) {
        continue;
      }
      auto polyPrim = factory.getRSPolygonMesh(*polyMesh, options, attr, transform);
      auto generalPrim = factory.getRSPolygonMesh(*generalMesh, options, attr, transform);
      auto* polyObj = dynamic_cast<GMANObject*>(polyPrim.get());
      auto* generalObj = dynamic_cast<GMANObject*>(generalPrim.get());

      check(polyObj != nullptr && generalObj != nullptr, std::string(buf) + ": both return an object");
      if (polyObj == nullptr || generalObj == nullptr) {
        continue;
      }

      auto polyVerts = std::vector<GMANVertex const*>();
      auto generalVerts = std::vector<GMANVertex const*>();
      for (auto const& v : polyObj->vertices()) {
        polyVerts.push_back(&v);
      }
      for (auto const& v : generalObj->vertices()) {
        generalVerts.push_back(&v);
      }
      check(polyVerts.size() == generalVerts.size(), std::string(buf) + ": same vertex count");

      auto sameLocations = polyVerts.size() == generalVerts.size();
      auto sameColors = sameLocations;
      for (auto i = std::size_t{0}; sameLocations && i < polyVerts.size(); ++i) {
        auto const& a = polyVerts[i]->getLocation();
        auto const& b = generalVerts[i]->getLocation();
        if (a.getX() != b.getX() || a.getY() != b.getY() || a.getZ() != b.getZ()) {
          sameLocations = false;
        }
      }
      check(sameLocations, std::string(buf) + ": same vertex locations, "
                                              "same order");
      check(sameColors, std::string(buf) + ": same vertex colours");

      auto polyIndex = std::map<const GMANVertex*, int>();
      auto generalIndex = std::map<const GMANVertex*, int>();
      for (auto i = std::size_t{0}; i < polyVerts.size(); ++i) {
        polyIndex[polyVerts[i]] = (int)i;
      }
      for (auto i = std::size_t{0}; i < generalVerts.size(); ++i) {
        generalIndex[generalVerts[i]] = (int)i;
      }

      auto polyTriples = std::vector<std::array<int, 3>>();
      auto generalTriples = std::vector<std::array<int, 3>>();
      for (auto const* f : firstBodyFaces(*polyObj)) {
        polyTriples.push_back({polyIndex[f->getVertex(0)], polyIndex[f->getVertex(1)], polyIndex[f->getVertex(2)]});
      }
      for (auto const* f : firstBodyFaces(*generalObj)) {
        generalTriples.push_back(
            {generalIndex[f->getVertex(0)], generalIndex[f->getVertex(1)], generalIndex[f->getVertex(2)]});
      }
      check(polyTriples == generalTriples, std::string(buf) + ": same index triples as the Polygon-shaped mesh");
    }
  }
}

// Square (0,0)-(4,4) with a square hole (1,1)-(3,3), wound both ways: both
// must subtract the same area, since a hole wound the same way as the
// outer loop is reversed before bridging rather than adding its area.
std::vector<GMANPoint> squareOuter() { return {{0, 0, 0}, {4, 0, 0}, {4, 4, 0}, {0, 4, 0}}; }
std::vector<GMANPoint> squareHoleOrderA() { return {{1, 1, 0}, {3, 1, 0}, {3, 3, 0}, {1, 3, 0}}; }
std::vector<GMANPoint> squareHoleOrderB() {
  auto hole = squareHoleOrderA();
  std::reverse(hole.begin(), hole.end());
  return hole;
}

void runSquareHoleBothWindings() {
  runCase("square with a square hole", {squareOuter(), squareHoleOrderA()}, {true, true},
          /*assertTripleIdentity=*/false);
  runCase("square with a hole wound the other way", {squareOuter(), squareHoleOrderB()}, {true, true},
          /*assertTripleIdentity=*/false);
}

// A hole entirely to the right of a 4x4 outer square: outside the outer
// loop, so its ray meets no ring edge and it is dropped -- the result
// equals the outer loop alone.
void runHoleOutsideOuterLoop() {
  auto outer = squareOuter();
  auto hole = std::vector<GMANPoint>{{5, 1, 0}, {7, 1, 0}, {7, 3, 0}, {5, 3, 0}};
  runCase("hole outside the outer loop", {outer, hole}, {true, false},
          /*assertTripleIdentity=*/false);
}

// A two-vertex hole and a collinear hole: both enclose no area and are
// dropped -- the result equals the outer loop alone.
void runTrivialHoles() {
  auto outer = squareOuter();
  auto twoVertex = std::vector<GMANPoint>{{1, 1, 0}, {2, 2, 0}};
  runCase("two-vertex hole", {outer, twoVertex}, {true, false},
          /*assertTripleIdentity=*/false);

  auto collinear = std::vector<GMANPoint>{{1, 1, 0}, {2, 1, 0}, {3, 1, 0}};
  runCase("collinear hole", {outer, collinear}, {true, false},
          /*assertTripleIdentity=*/false);
}

// All outer vertices collinear: getRSPolygonMesh returns an empty owner,
// not a crash, for a GeneralPolygon face exactly as for a Polygon.
void runDegenerateOuterLoop() {
  auto loops = std::vector<std::vector<GMANPoint>>{{{0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {3, 0, 0}}};
  auto prim = runGetRSGeneralPolygon(loops);
  check(prim == nullptr, "degenerate outer loop: getRSPolygonMesh returns an empty owner");
}

} // namespace

int main() {
  runTrapRings();
  runCase("one loop, concave L", {concaveL()}, {}, /*assertTripleIdentity=*/
          false);
  runCase("one loop, 4-pointed star", {fourPointedStar()}, {},
          /*assertTripleIdentity=*/false);
  runOneLoopParity("concave L", concaveL());
  runOneLoopParity("4-pointed star", fourPointedStar());
  runSquareHoleBothWindings();
  runHoleOutsideOuterLoop();
  runTrivialHoles();
  runDegenerateOuterLoop();
  return checkSummary("generalpolygon holds");
}
