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
 * getRSPolygonMesh's triangulation classifies each vertex from an
 * orientation value compared against an absolute tolerance. That comparison
 * is scale-dependent unless the value it tests is dimensionless: a polygon
 * authored a million times smaller, or moved a million units from the
 * origin, is the same polygon and must triangulate the same way. This
 * suite builds its mesh through the factory and calls
 * GMANRasterPrimitiveFactory::getRSPolygonMesh directly (white-box,
 * mirroring polygon_test.cpp's checkTriangleCount and normals_test.cpp) and
 * runs each of nine hand-built rings at six scales (1e-6 .. 1e6) in two
 * placements -- axis-aligned at z=0, and rotated 37 degrees about the
 * normalized (1,1,1) axis and translated off the origin -- asserting every
 * placement satisfies the same geometric oracle and every placement of the
 * same ring yields the identical sequence of triangle-index triples. The
 * rotated placement's translation scales with the ring's own scale rather
 * than sitting at a fixed offset: adding a fixed offset to a 1e-6-scale
 * ring would swamp the polygon's own extent in the offset's rounding error
 * (float resolves ~1e-7 relative), collapsing distinct vertices into the
 * same representable float and turning a classification test into a
 * precision-loss test instead.
 *
 * A 200-polygon randomized stress (star-shaped, 5-40 vertices) runs the
 * same oracle without the triple-identity check, since two candidate ears
 * can tie on a random ring. A collinear-only and an identical-vertex ring
 * exercise getRSPolygonMesh's degeneracy guard; an asymmetric
 * self-intersecting bow-tie exercises ear clipping's clipAt<0 fallback.
 *
 * The oracle (see checkPlacement below) is independent of the
 * classification under test: it reads triangle vertex positions back out
 * of the returned GMANFace chain and checks triangle count, summed
 * unsigned area against the polygon's own Newell-derived area, per-
 * triangle orientation against the polygon's normal, and that every ring
 * index appears in some triangle. An inverted or missing-ear triangulation
 * fails the area or orientation check even when the triangle count still
 * happens to be right.
 *
 * Revert check (verified by actually reverting, not asserted): restoring
 * turnOrientation and getRSPolygonMesh's degeneracy guard to their absolute-
 * RI_EPSILON comparisons turns every one of the nine rings' scale=1e-6
 * placements red (the degeneracy guard fires and getRSPolygonMesh returns an
 * empty owner) and turns the scale=1e-5 placements of four rings red with
 * a wrong (over-covering) triangulation instead: concave L, reversed
 * winding; concave L starting at the reflex vertex; comb; and comb with
 * inexactly-collinear wall vertices. Separately, restoring
 * pointInTriangle's exact-zero boundary comparison turns concave L,
 * reversed winding red at (scale=1e-6, axis-aligned) and
 * (scale=1e+00, rotated) -- its reflex vertex sits exactly on a candidate
 * ear's diagonal in exact arithmetic, and the exact-zero comparison lets
 * rounding decide which side of it the vertex falls on.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <numbers>
#include <optional>
#include <random>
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

// Six scales spanning the range getRSPolygonMesh's degeneracy guard and
// turnOrientation's classification both stop being scale-invariant under
// the absolute RI_EPSILON this suite falsifies (see the fix commit).
const double kScales[] = {1e-6, 1e-5, 1e-4, 1.0, 1e4, 1e6};

// A relative area tolerance absorbing float round-off across six decades
// of scale, not the geometry under test.
const double kAreaRelTol = 1e-3;

// A triangle at or below this fraction of the polygon's own area is
// exempt from the orientation check: clipping a collinear vertex legally
// emits a zero-area triangle, and the sign of a near-zero cross product is
// arithmetic noise, not a classification error.
const double kOrientationAreaExemption = 1e-6;

const double kRotationDegrees = 37.0;

// Rodrigues' rotation formula in double precision -- an independent
// computation from the RtFloat arithmetic under test, so the placement
// itself is free of the rounding the oracle is meant to catch.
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

// Places a canonical (unit-scale, z=0) ring vertex at a given scale and,
// for the rotated plane, tilts it 37 degrees about the normalized
// (1,1,1) axis and offsets it by a vector proportional to the same scale
// -- "translated off the origin" without adding a scale-independent
// constant that would swamp a small-scale ring's own extent.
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

std::vector<GMANPoint> placeRing(const std::vector<GMANPoint>& canonical, double scale, bool rotated) {
  auto ring = std::vector<GMANPoint>(canonical.size());
  for (auto i = std::size_t{0}; i < canonical.size(); ++i) {
    ring[i] = place(canonical[i], scale, rotated);
  }
  return ring;
}

// Newell's method in double precision: the test's own area and normal
// oracle, independent of the gman::newellNormal it is checking.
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

gman::Owned<GMANPrimitive> runGetRSPolygon(const std::vector<GMANPoint>& ring) {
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
  check(mesh.has_value(), "runGetRSPolygon: the factory builds a mesh");
  if (!mesh.has_value()) {
    return nullptr;
  }
  return factory.getRSPolygonMesh(*mesh, options, attr, transform);
}

// Maps only the first nverts entries of the vertex chain: one GMANVertex
// per ring position, in ring order. Every entry after that is a diced,
// strictly interior or edge-interior vertex, not a ring position, so
// bounding the walk here is what keeps this a 1:1 ring-position map.
std::map<GMANVertex const*, int> indexVertices(GMANObject* object, int nverts) {
  auto index = std::map<const GMANVertex*, int>();
  auto i = 0;
  for (auto const& v : object->vertices()) {
    if (i == nverts) {
      break;
    }
    index[&v] = i++;
  }
  return index;
}

bool allEarsHoldExpectedFacets(std::vector<Ear> const& ears, GMANOptions const& options, RtFloat shadingRate) {
  for (auto const& ear : ears) {
    if (!earHoldsExpectedFacets(ear, options, shadingRate)) {
      return false;
    }
  }
  return true;
}

// Runs the full oracle -- count, area, orientation, coverage -- against
// one placed ring and returns the emitted triangles as ring-index triples
// for the caller's own cross-placement identity check. Returns an empty
// vector (with assertions already recorded as failures) if getRSPolygonMesh
// did not return a usable object.
//
// Most sub-triangles are strictly interior -- none of their three vertices
// is an original ring vertex -- so coverage asks only whether each
// original ring vertex's own GMANVertex still appears somewhere on the
// chain. Identity is recovered per ear-clipped triangle by recoverEars, and
// each ear's facet count is checked against the count its three edges' own
// counts give (earHoldsExpectedFacets).
std::vector<std::vector<int>> checkPlacement(const std::string& label, const std::vector<GMANPoint>& ring) {
  const auto nverts = (int)ring.size();
  auto oracleOptions = GMANOptions(); // same default GMANOptions runGetRSPolygon's own uses
  auto oracleAttr = GMANAttributes(); // ShadingRate = 1, runGetRSPolygon's own default

  auto prim = runGetRSPolygon(ring);
  auto* object = dynamic_cast<GMANObject*>(prim.get());
  check(object != nullptr, label + ": getRSPolygonMesh returns an object");
  if (object == nullptr) {
    return {};
  }

  const auto earCount = nverts - 2;

  auto polyNormal = newellNormal(ring);
  const auto polyArea =
      0.5 * std::sqrt(polyNormal[0] * polyNormal[0] + polyNormal[1] * polyNormal[1] + polyNormal[2] * polyNormal[2]);

  auto index = indexVertices(object, nverts);
  auto covered = std::vector<bool>(nverts, false);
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

    auto sign = crossX * polyNormal[0] + crossY * polyNormal[1] + crossZ * polyNormal[2];
    if (triArea > kOrientationAreaExemption * polyArea && sign < 0.0) {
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
  for (auto const& ear : ears) {
    auto triple = std::vector<int>();
    for (auto const& corner : ear.corners) {
      triple.push_back(corner.first);
    }
    cornersOk = cornersOk && (triple.size() == 2 || triple.size() == 3);
    triples.push_back(triple);
  }

  auto coverageOk = true;
  for (bool c : covered) {
    coverageOk = coverageOk && c;
  }

  check((int)triples.size() == earCount, label + ": " + std::to_string(nverts) + " vertices yield " +
                                             std::to_string(earCount) +
                                             " ear-clipped "
                                             "triangles (got " +
                                             std::to_string(triples.size()) + ")");
  check(allEarsHoldExpectedFacets(ears, oracleOptions, oracleAttr.getShadingRate()),
        label + ": each ear-clipped triangle dices to n*n facets when its three edges take the same count n, "
                "otherwise to (n_max-3)^2 + 3*(n_max-3) + a+b+c facets for n_max of 3 or more and a+b+c-2 for "
                "n_max of 2, each edge's count this suite's own clamp(ceil(L / sqrt(ShadingRate)), 1, 16)");
  check(cornersOk, label + ": each ear-clipped triangle's own sub-faces touch exactly its own "
                           "three original corners");
  check(std::fabs(summedArea - polyArea) <= kAreaRelTol * polyArea,
        label + ": triangle areas sum to the polygon's area (got " + std::to_string(summedArea) + ", expected " +
            std::to_string(polyArea) + ")");
  check(orientationOk, label + ": every non-exempt triangle agrees with the polygon's "
                               "orientation");
  check(coverageOk, label + ": every ring index appears in some triangle");

  return triples;
}

// Runs one named canonical ring across all twelve placements (six scales,
// two planes), asserting the oracle at every placement and, when
// requested, that every placement of the same ring emits the identical
// sequence of index triples -- the invariant this whole task exists to
// establish.
void runRing(const std::string& name, const std::vector<GMANPoint>& canonical, bool assertTripleIdentity) {
  auto reference = std::vector<std::vector<int>>();
  auto haveReference = false;

  for (auto scale : kScales) {
    for (auto rotated : {false, true}) {
      char buf[256];
      std::snprintf(buf, sizeof(buf), "%s (scale=%.0e, %s)", name.c_str(), scale, rotated ? "rotated" : "axis-aligned");
      auto ring = placeRing(canonical, scale, rotated);
      auto triples = checkPlacement(buf, ring);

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

// ---- canonical rings (unit scale, z=0) ----

std::vector<GMANPoint> convexPentagon() {
  return {{0, 1, 0},
          {-0.9510565f, 0.3090170f, 0},
          {-0.5877853f, -0.8090170f, 0},
          {0.5877853f, -0.8090170f, 0},
          {0.9510565f, 0.3090170f, 0}};
}

std::vector<GMANPoint> concaveL() { return {{1, -1, 0}, {1, 0, 0}, {0, 0, 0}, {0, 1, 0}, {-1, 1, 0}, {-1, -1, 0}}; }

std::vector<GMANPoint> concaveLReversed() {
  return {{-1, -1, 0}, {-1, 1, 0}, {0, 1, 0}, {0, 0, 0}, {1, 0, 0}, {1, -1, 0}};
}

// concaveL() rotated so ring index 0 is the reflex vertex (0,0,0) -- the
// case a three-vertex cross product at indices 0,1,2 reads a normal
// opposite the true face normal, which is what newellNormal exists for.
std::vector<GMANPoint> concaveLFromReflex() {
  return {{0, 0, 0}, {0, 1, 0}, {-1, 1, 0}, {-1, -1, 0}, {1, -1, 0}, {1, 0, 0}};
}

std::vector<GMANPoint> fourPointedStar() {
  return {{1.0f, 0.0f, 0},  {0.2475f, 0.2475f, 0},   {0.0f, 1.0f, 0},  {-0.2475f, 0.2475f, 0},
          {-1.0f, 0.0f, 0}, {-0.2475f, -0.2475f, 0}, {0.0f, -1.0f, 0}, {0.2475f, -0.2475f, 0}};
}

// concaveL() with a vertex inserted at t=1/3 along the (1,-1,0)-(1,0,0)
// edge -- not the midpoint, which is exactly representable in binary and
// hides the defect this suite exists to catch.
std::vector<GMANPoint> concaveLCollinear() {
  return {{1, -1, 0}, {1, -1.0f + 1.0f / 3.0f, 0}, {1, 0, 0}, {0, 0, 0}, {0, 1, 0}, {-1, 1, 0}, {-1, -1, 0}};
}

std::vector<GMANPoint> concaveLDuplicate() {
  return {{1, -1, 0}, {1, -1, 0}, {1, 0, 0}, {0, 0, 0}, {0, 1, 0}, {-1, 1, 0}, {-1, -1, 0}};
}

// A rectangle (0,0)-(10,3) with four rectangular notches cut into its top
// edge, alternating eight reflex vertices (the notch floors) with convex
// ones (the notch shoulders) -- the worst-case failure under an
// absolute tolerance. A 2.5-unit margin separates the last notch from
// the left edge so the polygon stays
// simple: a notch wall flush with the outer boundary would make it
// self-touching.
std::vector<GMANPoint> comb() {
  auto ring = std::vector<GMANPoint>();
  ring.push_back({0, 0, 0});
  ring.push_back({10, 0, 0});
  ring.push_back({10, 3, 0});
  const double notchRight[4] = {9.0, 7.0, 5.0, 3.0};
  const double notchLeft[4] = {8.5, 6.5, 4.5, 2.5};
  for (auto i = 0; i < 4; ++i) {
    ring.push_back({(RtFloat)notchRight[i], 3, 0});
    ring.push_back({(RtFloat)notchRight[i], 1.5, 0});
    ring.push_back({(RtFloat)notchLeft[i], 1.5, 0});
    ring.push_back({(RtFloat)notchLeft[i], 3, 0});
  }
  ring.push_back({0, 3, 0});
  return ring;
}

// comb() with an extra vertex at t=1/3 down each notch wall (eight in
// total) -- inexactly collinear once scaled and rotated, sitting among
// the reflex vertices rather than replacing them.
std::vector<GMANPoint> combWithWallVertices() {
  auto ring = std::vector<GMANPoint>();
  ring.push_back({0, 0, 0});
  ring.push_back({10, 0, 0});
  ring.push_back({10, 3, 0});
  const double notchRight[4] = {9.0, 7.0, 5.0, 3.0};
  const double notchLeft[4] = {8.5, 6.5, 4.5, 2.5};
  const auto top = 3.0;
  const auto bottom = 1.5;
  for (auto i = 0; i < 4; ++i) {
    auto r = notchRight[i];
    auto l = notchLeft[i];
    ring.push_back({(RtFloat)r, (RtFloat)top, 0});
    ring.push_back({(RtFloat)r, (RtFloat)(top - (top - bottom) / 3.0), 0});
    ring.push_back({(RtFloat)r, (RtFloat)bottom, 0});
    ring.push_back({(RtFloat)l, (RtFloat)bottom, 0});
    ring.push_back({(RtFloat)l, (RtFloat)(bottom + (top - bottom) / 3.0), 0});
    ring.push_back({(RtFloat)l, (RtFloat)top, 0});
  }
  ring.push_back({0, 3, 0});
  return ring;
}

void runCaseTable() {
  runRing("convex pentagon", convexPentagon(), true);
  runRing("concave L", concaveL(), true);
  runRing("concave L, reversed winding", concaveLReversed(), true);
  runRing("concave L starting at the reflex vertex", concaveLFromReflex(), true);
  runRing("4-pointed star", fourPointedStar(), true);
  runRing("concave L with a collinear vertex at t=1/3", concaveLCollinear(), true);
  runRing("concave L with a duplicate vertex", concaveLDuplicate(), true);
  runRing("comb", comb(), true);
  // Every placement of this ring independently satisfies the oracle --
  // count, area, orientation, coverage all hold -- but at scale=1e6,
  // rotated, one of its eight inexactly-collinear wall vertices ties
  // between two equally valid candidate ears, so this specific placement
  // picks a different (still correct) diagonal than the others. Verified
  // independent of pointInTriangle's boundary tolerance: the same tie
  // remains with sideOf's dimensionless comparison. Per this task's own
  // case-table note, a tie is dropped rather than the assertion weakened.
  runRing("comb with inexactly-collinear wall vertices", combWithWallVertices(), false);
}

// 200 star-shaped polygons -- a fixed centre, sorted random angles, random
// radii -- each with 5 to 40 vertices, every one through the oracle.
// Star-shaped-from-the-centre guarantees simple only when every consecutive
// angular gap stays under a half turn: a gap that wide lets the edge
// spanning it sweep the long way around the centre, which a plain sort of
// independently-drawn angles does not rule out (verified by construction:
// an unconstrained draw produced a genuinely self-intersecting heptagon).
// Stratified sampling -- angle i drawn from its own 1/n slice of the
// circle -- bounds every gap under 4*pi/n, safely below pi for every n in
// [5, 40], so the resulting ring is provably simple without rejecting or
// resampling. No triple-identity check here: a random ring can hold two
// candidate ears that tie, which is not a defect. std::mt19937's raw
// output is scaled by hand rather than through
// std::uniform_real_distribution, whose sequence is not specified to
// match across standard library implementations.
void runRandomizedStress() {
  auto rng = std::mt19937(0xA11CE5EEu);
  const auto twoPi = 2.0 * std::numbers::pi;

  for (auto poly = 0; poly < 200; ++poly) {
    const auto n = 5 + (int)(rng() % 36);
    auto angles = std::vector<double>(n);
    const auto slice = twoPi / n;
    for (auto i = 0; i < n; ++i) {
      auto u = (double)rng() / (double)std::mt19937::max();
      angles[i] = (i + u) * slice;
    }

    auto ring = std::vector<GMANPoint>(n);
    for (auto i = 0; i < n; ++i) {
      auto radius = 0.5 + (double)rng() / (double)std::mt19937::max() * 1.5;
      ring[i] = GMANPoint((RtFloat)(radius * std::cos(angles[i])), (RtFloat)(radius * std::sin(angles[i])), 0);
    }

    checkPlacement("random star-shaped polygon #" + std::to_string(poly) + " (n=" + std::to_string(n) + ")", ring);
  }
}

void runDegenerateInput() {
  // All vertices collinear: getRSPolygonMesh returns an empty owner, not a
  // crash.
  auto collinear = std::vector<GMANPoint>{{0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {3, 0, 0}};
  auto prim = runGetRSPolygon(collinear);
  check(prim == nullptr, "all-collinear input: getRSPolygonMesh returns an empty owner");

  // All vertices identical: the zero-extent case the ratio guard must not
  // divide by zero on.
  auto identical = std::vector<GMANPoint>{{5, 5, 5}, {5, 5, 5}, {5, 5, 5}, {5, 5, 5}};
  prim = runGetRSPolygon(identical);
  check(prim == nullptr, "all-identical input: getRSPolygonMesh returns an empty owner");

  // A sliver: a simple rectangle, four distinct corners, an aspect ratio
  // of 1e8:1. Its area is genuinely non-zero and its Newell normal
  // genuinely non-zero -- nothing here is exactly degenerate the way the
  // all-collinear or all-identical cases above are -- so this is the
  // guard's ratio doing the classifying, not the zero-extent short
  // circuit. area / bboxSide^2 = height / width = 1e-8, two orders below
  // kTriangulationTolerance; reverting the ratio to a bare absolute
  // constant would not be caught by any other case in this file.
  auto sliver = std::vector<GMANPoint>{{0, 0, 0}, {1, 0, 0}, {1, 1e-8f, 0}, {0, 1e-8f, 0}};
  prim = runGetRSPolygon(sliver);
  check(prim == nullptr, "sliver input: the area-to-extent ratio guard classifies it degenerate");

  // An asymmetric bow-tie: self-intersecting, excluded by the RISpec's
  // simple-polygon contract. The only claim is that the clipAt<0 fallback
  // terminates and emits n-2 triangles -- nothing about which ones. The
  // lobes are unequal so the Newell normal does not cancel to zero, which
  // would otherwise return an empty owner before the triangulator ever
  // runs.
  auto bowtie = std::vector<GMANPoint>{{0, 0, 0}, {10, 10, 0}, {10, 0, 0}, {0, 3, 0}};
  auto bowtieOptions = GMANOptions(); // same default GMANOptions runGetRSPolygon's own uses
  auto bowtieAttr = GMANAttributes(); // ShadingRate = 1, runGetRSPolygon's own default
  prim = runGetRSPolygon(bowtie);
  auto* object = dynamic_cast<GMANObject*>(prim.get());
  check(object != nullptr, "asymmetric bow-tie: getRSPolygonMesh returns an object");
  if (object != nullptr) {
    const auto ears = recoverEars(object, indexVertices(object, (int)bowtie.size()));
    check(ears.size() == bowtie.size() - 2 &&
              allEarsHoldExpectedFacets(ears, bowtieOptions, bowtieAttr.getShadingRate()),
          "asymmetric bow-tie: the clipAt<0 fallback still emits n-2 ear-clipped "
          "triangles, each diced to the facets its three edges' own counts give (got " +
              std::to_string(ears.size()) + " ears)");
  }
}

} // namespace

int main() {
  runCaseTable();
  runRandomizedStress();
  runDegenerateInput();
  return checkSummary("triangulation holds");
}
