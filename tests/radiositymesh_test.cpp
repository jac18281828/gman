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
 * GMANRadiosityMesh: area (analytic and by convergence), and locate()'s
 * own round trip -- parameterization agreement, corner-weight
 * reconstruction, weight validity, seams and absent primitives.
 */

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmaninvertiblematrix.h"
#include "gmanmath.h"
#include "gmanmatrix4.h"
#include "gmanowned.h"
#include "gmanpoint.h"
#include "gmanprimitive.h"
#include "gmanradiositymesh.h"
#include "gmanray.h"
#include "gmanraycone.h"
#include "gmanraycylinder.h"
#include "gmanraydisk.h"
#include "gmanrayhyperboloid.h"
#include "gmanrayparaboloid.h"
#include "gmanraypolygon.h"
#include "gmanraysphere.h"
#include "gmanraytorus.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "maketransform.h"

namespace {

class BarePrimitive : public GMANPrimitive {
public:
  gman::Owned<GMANPrimitive> clone() const override { return gman::make<BarePrimitive>(*this); }
};

// A tolerance stated as a named constant, per AGENTS.md's Tests section.

// An analytic area holds within 1%.
constexpr RtFloat kAreaRelTolerance = 0.01f;

// Halving the max edge length must cut the absolute area error by at
// least this factor; second order predicts 4x, so 3x leaves slack for a
// facet mesh's own approximation.
constexpr RtFloat kMinConvergenceRatio = 3.0f;

// A clipped polygon's own elements sum to its area within this
// relative tolerance -- exact geometry, so only float rounding to spend.
constexpr RtFloat kPolygonAreaRelTolerance = 1e-5f;

// hit.u/hit.v must match the (u, v) a ray was cast at.
constexpr RtFloat kParamAgreementTolerance = 1e-4f;

// The four corner weights sum to 1.
constexpr RtFloat kWeightSumTolerance = 1e-6f;

// checkEdgeLengths' own slack over the literal maxEdgeLength bound, split
// into its two sources rather than one unexplained pair of numbers: a
// relative factor for the float rounding the resolution search's own
// float-typed comparisons carry, and an absolute floor for an edge whose
// true length rounds to (near) zero, where a relative factor alone would
// demand exactness. Neither loosens the contract itself.
constexpr RtFloat kEdgeLengthRelativeSlack = 1.0001f;
constexpr RtFloat kEdgeLengthAbsoluteSlack = 1e-6f;

// locate() must reproduce a hit point within this fraction of the
// polygon's own extent -- an edge or vertex hit lands exactly on a cell
// boundary, so its round trip is exact up to float rounding, the same
// margin testPolygonLookup already uses for its own interior hits.
constexpr RtFloat kPolygonRoundTripTolerance = 1e-3f;

// Every node of a paraboloid's mesh satisfies x^2 + y^2 = (rmax^2 / zmax) * z
// to this fraction of rmax^2, the surface's own squared scale.
constexpr RtFloat kParaboloidNodeTolerance = 1e-4f;

RtFloat pointDistance(GMANPoint const& a, GMANPoint const& b) {
  const auto v = GMANVector(a, b);
  return (RtFloat)std::sqrt(v.dot(v));
}

// Translate, rotate about an oblique axis (no coordinate axis special) and
// a uniform scale: realistic camera-space placement that still leaves
// every quadric's own exact shape (sphere stays a sphere, etc.), so the
// analytic parameterization and facet-sag reasoning below still applies.
GMANMatrix4 uniformPlacement(RtFloat scale) {
  auto m = GMANMatrix4();
  m = m * gman::trans<RtFloat>(2.0, -1.0, 8.0);
  auto r = GMANMatrix4();
  const auto axis = gman::normalized(GMANVector(0.3, 1.0, 0.2)).value();
  r = r * gman::rot<RtFloat>(GMANRadians(23.0), axis.getX(), axis.getY(), axis.getZ());
  m = m * r;
  auto s = GMANMatrix4();
  s = s * gman::scale<RtFloat>(scale, scale, scale);
  m = m * s;
  return m;
}

RtFloat sumElementAreas(GMANRadiosityMesh const& mesh) {
  auto total = RtFloat{0};
  for (auto i = std::size_t{0}; i < mesh.getElementCount(); ++i) {
    total += mesh.getElement(i).area;
  }
  return total;
}

// Every element edge (perimeter, corners[k]-corners[k+1]) is at or under
// maxEdgeLength. A coincident corner pair (a pole) has ~0 length and so
// trivially holds regardless.
void checkEdgeLengths(GMANRadiosityMesh const& mesh, RtFloat maxEdgeLength, std::string const& what) {
  const auto limit = maxEdgeLength * kEdgeLengthRelativeSlack + kEdgeLengthAbsoluteSlack;
  auto ok = true;
  auto worst = RtFloat{0};
  for (auto e = std::size_t{0}; e < mesh.getElementCount(); ++e) {
    auto const& element = mesh.getElement(e);
    for (auto k = 0; k < 4; ++k) {
      auto const& a = mesh.getNode(element.corners[k]).position;
      auto const& b = mesh.getNode(element.corners[(k + 1) % 4]).position;
      const auto d = pointDistance(a, b);
      if (d > limit) {
        ok = false;
        worst = std::max(worst, d);
      }
    }
  }
  if (!ok) {
    std::printf("edge length violation: %s worst=%.6f limit=%.6f\n", what.c_str(), worst, limit);
  }
  check(ok, what + ": every element edge is at or under the maximum edge length");
}

// ---------------------------------------------------------------------
// Area
// ---------------------------------------------------------------------

void testSphereArea() {
  const auto radius = 2.0f;
  const auto maxEdgeLength = radius * 0.08f;

  {
    auto builder = gman::WorldBuilder();
    builder.add(gman::make<GMANRaySphere>(radius, -radius, radius, 360.0, GMANParameterList()));
    auto mesh = GMANRadiosityMesh();
    const auto world = std::move(builder).freeze();
    mesh.build(world, maxEdgeLength);

    const auto analytic = (RtFloat)(4.0 * std::numbers::pi * radius * radius);
    const auto diced = sumElementAreas(mesh);
    const auto relError = std::fabs(diced - analytic) / analytic;
    std::printf("area: sphere (full) maxEdge=%.4f elements=%zu analytic=%.6f diced=%.6f relError=%.6g\n", maxEdgeLength,
                mesh.getElementCount(), analytic, diced, relError);
    check(relError < kAreaRelTolerance, "sphere (full): diced area within 1% of 4*pi*r^2");
    checkEdgeLengths(mesh, maxEdgeLength, "sphere (full)");
  }

  {
    // zmin, zmax and thetamax all restricting.
    constexpr RtFloat zmin = -1.0f;
    constexpr RtFloat zmax = 1.5f;
    constexpr RtFloat thetamax = 270.0f;
    auto builder = gman::WorldBuilder();
    builder.add(gman::make<GMANRaySphere>(radius, zmin, zmax, thetamax, GMANParameterList()));
    auto mesh = GMANRadiosityMesh();
    const auto world = std::move(builder).freeze();
    mesh.build(world, maxEdgeLength);

    // A sphere's own lateral zone area is 2*pi*r*(zmax - zmin) regardless
    // of where the band sits (Archimedes' hat-box theorem), times the
    // wedge fraction.
    const auto analytic = (RtFloat)(2.0 * std::numbers::pi * radius * (zmax - zmin) * (thetamax / 360.0));
    const auto diced = sumElementAreas(mesh);
    const auto relError = std::fabs(diced - analytic) / analytic;
    std::printf("area: sphere (partial) maxEdge=%.4f elements=%zu analytic=%.6f diced=%.6f relError=%.6g\n",
                maxEdgeLength, mesh.getElementCount(), analytic, diced, relError);
    check(relError < kAreaRelTolerance, "sphere (partial): diced area within 1% of its zone formula");
    checkEdgeLengths(mesh, maxEdgeLength, "sphere (partial)");
  }

  {
    // Transforms: Translate then uniform Scale 3 sums to 9x the unit
    // sphere's own area.
    auto m = GMANMatrix4();
    m = m * gman::trans<RtFloat>(5.0, -2.0, 11.0);
    auto s = GMANMatrix4();
    s = s * gman::scale<RtFloat>(3.0, 3.0, 3.0);
    m = m * s;

    auto builder = gman::WorldBuilder();
    builder.add(gman::make<GMANRaySphere>(1.0, -1.0, 1.0, 360.0, GMANParameterList(), makeTransform(m)));
    auto mesh = GMANRadiosityMesh();
    const auto world = std::move(builder).freeze();
    mesh.build(world, 0.08f);

    const auto unitArea = (RtFloat)(4.0 * std::numbers::pi);
    const auto diced = sumElementAreas(mesh);
    const auto relError = std::fabs(diced - 9.0f * unitArea) / (9.0f * unitArea);
    std::printf("area: sphere (Translate+Scale3) elements=%zu expected=%.6f diced=%.6f relError=%.6g\n",
                mesh.getElementCount(), 9.0f * unitArea, diced, relError);
    check(relError < kAreaRelTolerance, "sphere under Translate+Scale 3 sums to 9x its unit area");
  }

  {
    // A sphere under Scale 1 1 0 is skipped and counted, and build still
    // dices the other primitives beside it; combined with the
    // absent-primitives lookup check's own
    // "absent primitives" skipped-count requirement, using a second kind
    // of undiceable primitive (a bare GMANPrimitive) alongside it.
    auto singular = GMANMatrix4();
    singular = singular * gman::scale<RtFloat>(1.0, 1.0, 0.0);

    auto builder = gman::WorldBuilder();
    builder.add(gman::make<GMANRaySphere>(radius, -radius, radius, 360.0, GMANParameterList()));
    builder.add(gman::make<GMANRaySphere>(1.0, -1.0, 1.0, 360.0, GMANParameterList(), makeTransform(singular)));
    builder.add(gman::make<BarePrimitive>());

    auto mesh = GMANRadiosityMesh();
    const auto world = std::move(builder).freeze();
    mesh.build(world, maxEdgeLength);

    check(mesh.getSkippedCount() == 2,
          "singular sphere + bare GMANPrimitive: skipped count is exactly the 2 undiceable primitives");
    const auto analytic = (RtFloat)(4.0 * std::numbers::pi * radius * radius);
    const auto diced = sumElementAreas(mesh);
    check(std::fabs(diced - analytic) / analytic < kAreaRelTolerance,
          "build still dices the good sphere beside the two undiceable primitives");

    // Absent primitives: a hit against a primitive outside this world
    // returns "none".
    auto elsewhere = GMANRaySphere(1.0, -1.0, 1.0, 360.0, GMANParameterList());
    auto strayHit = GMANHit();
    strayHit.primitive = &elsewhere;
    strayHit.u = 0.4f;
    strayHit.v = 0.4f;
    auto location = GMANRadiosityLocation();
    check(!mesh.locate(strayHit, location), "a hit on a primitive the mesh does not hold returns none");
  }
}

void testCylinderArea() {
  constexpr RtFloat radius = 1.5f;
  constexpr RtFloat zmin = -2.0f;
  constexpr RtFloat zmax = 3.0f;
  const auto maxEdgeLength = radius * 0.08f;

  auto builder = gman::WorldBuilder();
  builder.add(gman::make<GMANRayCylinder>(radius, zmin, zmax, 360.0, GMANParameterList()));
  auto mesh = GMANRadiosityMesh();
  const auto world = std::move(builder).freeze();
  mesh.build(world, maxEdgeLength);

  const auto analytic = (RtFloat)(2.0 * std::numbers::pi * radius * (zmax - zmin));
  const auto diced = sumElementAreas(mesh);
  const auto relError = std::fabs(diced - analytic) / analytic;
  std::printf("area: cylinder maxEdge=%.4f elements=%zu analytic=%.6f diced=%.6f relError=%.6g\n", maxEdgeLength,
              mesh.getElementCount(), analytic, diced, relError);
  check(relError < kAreaRelTolerance, "cylinder: diced area within 1% of 2*pi*r*h");
  checkEdgeLengths(mesh, maxEdgeLength, "cylinder");
}

void testConeArea() {
  constexpr RtFloat height = 3.0f;
  constexpr RtFloat radius = 1.5f;
  const auto maxEdgeLength = radius * 0.08f;

  auto builder = gman::WorldBuilder();
  builder.add(gman::make<GMANRayCone>(height, radius, 360.0, GMANParameterList()));
  auto mesh = GMANRadiosityMesh();
  const auto world = std::move(builder).freeze();
  mesh.build(world, maxEdgeLength);

  const auto slant = (RtFloat)std::sqrt((double)(radius * radius + height * height));
  const auto analytic = std::numbers::pi_v<RtFloat> * radius * slant;
  const auto diced = sumElementAreas(mesh);
  const auto relError = std::fabs(diced - analytic) / analytic;
  std::printf("area: cone maxEdge=%.4f elements=%zu analytic=%.6f diced=%.6f relError=%.6g\n", maxEdgeLength,
              mesh.getElementCount(), analytic, diced, relError);
  check(relError < kAreaRelTolerance, "cone: diced area within 1% of pi*r*slant");
  checkEdgeLengths(mesh, maxEdgeLength, "cone");
}

void testDiskArea() {
  const auto radius = 2.0f;
  const auto maxEdgeLength = radius * 0.08f;

  auto builder = gman::WorldBuilder();
  builder.add(gman::make<GMANRayDisk>(1.0, radius, 360.0, GMANParameterList()));
  auto mesh = GMANRadiosityMesh();
  const auto world = std::move(builder).freeze();
  mesh.build(world, maxEdgeLength);

  const auto analytic = std::numbers::pi_v<RtFloat> * radius * radius;
  const auto diced = sumElementAreas(mesh);
  const auto relError = std::fabs(diced - analytic) / analytic;
  std::printf("area: disk maxEdge=%.4f elements=%zu analytic=%.6f diced=%.6f relError=%.6g\n", maxEdgeLength,
              mesh.getElementCount(), analytic, diced, relError);
  check(relError < kAreaRelTolerance, "disk: diced area within 1% of pi*r^2");
  checkEdgeLengths(mesh, maxEdgeLength, "disk");
}

void testTorusArea() {
  constexpr RtFloat majorradius = 3.0f;
  constexpr RtFloat minorradius = 1.0f;
  // The major circumference (2*pi*3 ~= 18.8) divided by a finer edge
  // length would approach kMaxDivisions; 0.15 keeps nu comfortably under
  // the cap while still well inside the 1% tolerance.
  const auto maxEdgeLength = minorradius * 0.15f;

  auto builder = gman::WorldBuilder();
  builder.add(gman::make<GMANRayTorus>(majorradius, minorradius, -180.0, 180.0, 360.0, GMANParameterList()));
  auto mesh = GMANRadiosityMesh();
  const auto world = std::move(builder).freeze();
  mesh.build(world, maxEdgeLength);

  const auto analytic = (RtFloat)(4.0 * std::numbers::pi * std::numbers::pi * majorradius * minorradius);
  const auto diced = sumElementAreas(mesh);
  const auto relError = std::fabs(diced - analytic) / analytic;
  std::printf("area: torus maxEdge=%.4f elements=%zu analytic=%.6f diced=%.6f relError=%.6g\n", maxEdgeLength,
              mesh.getElementCount(), analytic, diced, relError);
  check(relError < kAreaRelTolerance, "torus: diced area within 1% of 4*pi^2*R*r");
  checkEdgeLengths(mesh, maxEdgeLength, "torus");
}

// Convergence, shared by every quadric (the two closed-form-free
// ones -- paraboloid, hyperboloid -- checked this way only): a reference
// area from a resolution at kMaxDivisions, then the absolute error at
// maxEdgeLength must fall by at least kMinConvergenceRatio when it halves.
template <class Factory>
void checkConvergence(char const* name, Factory makePrimitive, RtFloat maxEdgeLength, RtFloat referenceMaxEdgeLength) {
  auto referenceBuilder = gman::WorldBuilder();
  referenceBuilder.add(makePrimitive());
  auto referenceMesh = GMANRadiosityMesh();
  const auto referenceWorld = std::move(referenceBuilder).freeze();
  referenceMesh.build(referenceWorld, referenceMaxEdgeLength);
  const auto reference = sumElementAreas(referenceMesh);

  auto coarseBuilder = gman::WorldBuilder();
  coarseBuilder.add(makePrimitive());
  auto coarseMesh = GMANRadiosityMesh();
  const auto coarseWorld = std::move(coarseBuilder).freeze();
  coarseMesh.build(coarseWorld, maxEdgeLength);
  const auto coarseArea = sumElementAreas(coarseMesh);
  const auto coarseError = std::fabs(coarseArea - reference);

  auto fineBuilder = gman::WorldBuilder();
  fineBuilder.add(makePrimitive());
  auto fineMesh = GMANRadiosityMesh();
  const auto fineWorld = std::move(fineBuilder).freeze();
  fineMesh.build(fineWorld, maxEdgeLength * 0.5f);
  const auto fineArea = sumElementAreas(fineMesh);
  const auto fineError = std::fabs(fineArea - reference);

  const auto ratio = fineError > 0 ? coarseError / fineError : (RtFloat)1e9;
  std::printf("convergence: %s reference=%.6f (elements=%zu) coarseErr=%.6g (elements=%zu) fineErr=%.6g (elements=%zu) "
              "ratio=%.3f\n",
              name, reference, referenceMesh.getElementCount(), coarseError, coarseMesh.getElementCount(), fineError,
              fineMesh.getElementCount(), ratio);
  check(ratio >= kMinConvergenceRatio,
        std::string(name) + ": halving the max edge length cuts the absolute area error by at least 3x");
}

void testConvergence() {
  checkConvergence(
      "sphere", []() { return gman::make<GMANRaySphere>(2.0, -2.0, 2.0, 360.0, GMANParameterList()); }, 2.0f * 0.25f,
      2.0f / 300.0f);
  checkConvergence(
      "cylinder", []() { return gman::make<GMANRayCylinder>(1.5, -2.0, 3.0, 360.0, GMANParameterList()); },
      1.5f * 0.25f, 1.5f / 300.0f);
  checkConvergence(
      "cone", []() { return gman::make<GMANRayCone>(3.0, 1.5, 360.0, GMANParameterList()); }, 1.5f * 0.25f,
      1.5f / 300.0f);
  checkConvergence(
      "disk", []() { return gman::make<GMANRayDisk>(1.0, 2.0, 360.0, GMANParameterList()); }, 2.0f * 0.25f,
      2.0f / 300.0f);
  checkConvergence(
      "torus", []() { return gman::make<GMANRayTorus>(3.0, 1.0, -180.0, 180.0, 360.0, GMANParameterList()); },
      1.0f * 0.25f, 1.0f / 300.0f);
  checkConvergence(
      "paraboloid", []() { return gman::make<GMANRayParaboloid>(2.0, 0.0, 3.0, 360.0, GMANParameterList()); },
      2.0f * 0.25f, 2.0f / 300.0f);
  RtPoint point1 = {1.0, 0.0, -1.0};
  RtPoint point2 = {2.0, 0.0, 2.0};
  checkConvergence(
      "hyperboloid",
      [point1, point2]() mutable { return gman::make<GMANRayHyperboloid>(point1, point2, 360.0, GMANParameterList()); },
      2.0f * 0.25f, 2.0f / 300.0f);
}

// A convex pentagon under a non-uniform scale and a rotation: its
// elements sum to its own area within 1e-5 relative, at a resolution
// coarse enough that most cells straddle an edge and get clipped.
void testPolygonArea() {
  auto local = std::vector<GMANPoint>();
  auto referenceArea = 0.0;
  {
    auto localXY = std::vector<std::pair<double, double>>();
    for (auto k = 0; k < 5; ++k) {
      const auto angleDeg = 90.0 + 72.0 * (double)k;
      const auto angle = angleDeg * std::numbers::pi / 180.0;
      localXY.push_back({2.0 * std::cos(angle), 2.0 * std::sin(angle)});
      local.push_back(GMANPoint((RtFloat)localXY.back().first, (RtFloat)localXY.back().second, 0.0));
    }
    for (auto i = std::size_t{0}; i < localXY.size(); ++i) {
      auto const& a = localXY[i];
      auto const& b = localXY[(i + 1) % localXY.size()];
      referenceArea += a.first * b.second - b.first * a.second;
    }
    referenceArea = std::fabs(referenceArea) * 0.5;
  }

  // Scale first (against the pentagon's own local axes, so its area
  // scales by exactly sx*sy), then rotate and translate: GMANMatrix4's
  // own p * (A * B) applies A to a point before B, so the first call
  // here is the first one a local point meets.
  constexpr RtFloat sx = 1.6f;
  constexpr RtFloat sy = 0.7f;
  constexpr RtFloat sz = 1.3f;
  auto m = GMANMatrix4();
  m = m * gman::scale<RtFloat>(sx, sy, sz);
  auto r = GMANMatrix4();
  const auto axis = gman::normalized(GMANVector(0.4, 1.0, 0.2)).value();
  r = r * gman::rot<RtFloat>(GMANRadians(35.0), axis.getX(), axis.getY(), axis.getZ());
  m = m * r;
  auto t = GMANMatrix4();
  t = t * gman::trans<RtFloat>(2.0, -3.0, 10.0);
  m = m * t;

  auto vertices = std::vector<GMANPoint>();
  for (auto const& p : local) {
    vertices.push_back(gman::transformPoint(m, p));
  }

  auto builder = gman::WorldBuilder();
  builder.add(gman::make<GMANRayPolygon>(vertices, GMANParameterList()));
  auto mesh = GMANRadiosityMesh();
  const auto maxEdgeLength = 0.6f;
  const auto world = std::move(builder).freeze();
  mesh.build(world, maxEdgeLength);

  const auto expected = (RtFloat)(referenceArea * (double)sx * (double)sy);
  const auto diced = sumElementAreas(mesh);
  const auto relError = std::fabs(diced - expected) / expected;
  std::printf("area: polygon maxEdge=%.4f elements=%zu expected=%.6f diced=%.6f relError=%.6g\n", maxEdgeLength,
              mesh.getElementCount(), expected, diced, relError);
  check(relError < kPolygonAreaRelTolerance, "polygon: diced area within 1e-5 relative of its own scaled area");
  checkEdgeLengths(mesh, maxEdgeLength, "polygon");
}

// ---------------------------------------------------------------------
// Lookup
// ---------------------------------------------------------------------

// Casts a camera-space ray at getLocation(u, v) through objectToCamera,
// along the outward normal reversed, and returns the resulting hit
// (primitive->intersect having already been asserted to succeed).
template <class RayPrimitive>
GMANHit castAt(RayPrimitive& primitive, gman::InvertibleMatrix const& objectToCamera, RtFloat scale, double u,
               double v) {
  // A small fraction of the shape's own scale: far enough outside the
  // surface for a clean approach from outside, close enough that
  // curvature does not measurably shift the intersection's own (u, v)
  // from (u, v) itself.
  const auto offset = (RtFloat)1e-4 * scale;

  const auto objPoint = primitive.getLocation(u, v);
  auto objNormal = primitive.getNormal(u, v);
  const auto camPoint = gman::transformPoint(objectToCamera, objPoint);
  auto camNormal = gman::transformNormal(objectToCamera, objNormal);
  camNormal = gman::normalized(camNormal).value_or(camNormal);

  const auto origin =
      GMANPoint(camPoint.getX() + camNormal.getX() * offset, camPoint.getY() + camNormal.getY() * offset,
                camPoint.getZ() + camNormal.getZ() * offset);
  const auto direction = GMANVector(-camNormal.getX(), -camNormal.getY(), -camNormal.getZ());
  const auto ray = GMANRay(origin, direction);

  auto hit = GMANHit();
  const auto hitOk = primitive.intersect(ray, hit);
  check(hitOk, "a ray cast at the surface along its own reversed normal hits");
  return hit;
}

// Parameterization agreement, round trip, weight validity and seams/edges
// for one already-built, already-diced quadric. primitive is owned by the
// caller's own world (already added there before mesh was built).
template <class RayPrimitive>
void checkQuadricLookup(char const* name, RayPrimitive& primitive, GMANRadiosityMesh const& mesh, RtFloat scale,
                        RtFloat sagBound) {
  auto const& placement = primitive.getObjectToCamera();
  if (!placement) {
    check(false, std::string(name) + ": the placement inverts");
    return;
  }
  auto const& objectToCamera = *placement;

  auto maxUError = RtFloat{0};
  auto maxVError = RtFloat{0};
  auto allElementsFound = true;
  auto allSumOk = true;
  auto allWeightsOk = true;
  auto maxPositionError = RtFloat{0};

  struct Sample {
    double u, v;
    bool checkAgreement;
  };
  // The seam/edge samples sit a hair inside [0, 1] rather than exactly at
  // it: intersect()'s own wedge/band check rejects a hit whose
  // reconstructed theta or z lands a rounding error past its own
  // boundary, a pre-existing sensitivity of casting a ray at the exact
  // domain edge, not something this mesh introduces. 1e-6 is still deep
  // inside the grid's own first/last cell at any resolution this file
  // uses.
  constexpr double kEdgeEpsilon = 1e-6;
  Sample const samples[] = {
      {0.35, 0.62, true},         {0.2, 0.8, true},
      {0.65, 0.3, true},                                            // interior, away from seams/poles
      {kEdgeEpsilon, 0.5, false}, {1.0 - kEdgeEpsilon, 0.5, false}, // u seam/edge
      {0.5, kEdgeEpsilon, false}, {0.5, 1.0 - kEdgeEpsilon, false}, // v seam/edge
  };

  for (auto const& sample : samples) {
    const auto hit = castAt(primitive, objectToCamera, scale, sample.u, sample.v);

    if (sample.checkAgreement) {
      maxUError = std::max(maxUError, (RtFloat)std::fabs(hit.u - (RtFloat)sample.u));
      maxVError = std::max(maxVError, (RtFloat)std::fabs(hit.v - (RtFloat)sample.v));
    }

    auto location = GMANRadiosityLocation();
    const auto located = mesh.locate(hit, location);
    check(located, std::string(name) + ": locate() finds an element for a hit on its own primitive");
    if (!located) {
      allElementsFound = false;
      continue;
    }

    const auto weightSum = location.weights[0] + location.weights[1] + location.weights[2] + location.weights[3];
    if (std::fabs(weightSum - 1.0f) >= kWeightSumTolerance) {
      allSumOk = false;
    }
    for (auto w : location.weights) {
      if (w < -1e-6f || w > 1.0f + 1e-6f) {
        allWeightsOk = false;
      }
    }

    auto blended = GMANPoint(0, 0, 0);
    for (auto k = 0; k < 4; ++k) {
      auto const& corner = mesh.getNode(location.corners[k]).position;
      blended = blended + corner * location.weights[k];
    }
    maxPositionError = std::max(maxPositionError, pointDistance(blended, hit.point));
  }

  std::printf("agreement: %s maxDu=%.6g maxDv=%.6g\n", name, maxUError, maxVError);
  check(maxUError < kParamAgreementTolerance && maxVError < kParamAgreementTolerance,
        std::string(name) + ": parameterization agreement within 1e-4");
  check(allElementsFound, std::string(name) + ": every sampled hit (interior, seams, edges) locates an element");
  check(allSumOk, std::string(name) + ": corner weights sum to 1 within tolerance");
  check(allWeightsOk, std::string(name) + ": corner weights each lie in [0, 1]");
  std::printf("round trip: %s maxPositionError=%.6g sagBound=%.6g\n", name, maxPositionError, sagBound);
  check(maxPositionError < sagBound, std::string(name) + ": round trip reproduces the hit point within facet sag");
}

// The sphere's own facet-sag bound, derived rather than guessed: an
// element edge of length e subtends angle e/R on a great circle of radius
// R, whose chord sags below the arc by R*(1 - cos((e/R)/2)) ~= e^2/(8R)
// for small e/R. A bilinear cell's own worst-case sag, along its
// diagonal, is at most the sum of both directions' own 1D sags, ~= e^2/
// (4R); doubling that again leaves comfortable room for the small-angle
// approximation itself.
RtFloat sphereSagBound(RtFloat maxEdgeLength, RtFloat radius) {
  return maxEdgeLength * maxEdgeLength / (2.0f * radius);
}

void testSphereLookup() {
  const auto radius = 2.0f;
  const auto maxEdgeLength = radius * 0.06f;
  auto builder = gman::WorldBuilder();
  auto sphereOwner = gman::make<GMANRaySphere>(radius, -radius * 0.8f, radius * 0.8f, 300.0, GMANParameterList(),
                                               makeTransform(uniformPlacement(1.0f)));
  auto* const sphere = sphereOwner.get();
  builder.add(std::move(sphereOwner));
  auto mesh = GMANRadiosityMesh();
  const auto world = std::move(builder).freeze();
  mesh.build(world, maxEdgeLength);
  checkQuadricLookup("sphere", *sphere, mesh, radius, sphereSagBound(maxEdgeLength, radius));
}

void testCylinderLookup() {
  const auto radius = 1.5f;
  const auto maxEdgeLength = radius * 0.06f;
  auto builder = gman::WorldBuilder();
  auto cylinderOwner =
      gman::make<GMANRayCylinder>(radius, -1.5, 2.0, 300.0, GMANParameterList(), makeTransform(uniformPlacement(1.0f)));
  auto* const cylinder = cylinderOwner.get();
  builder.add(std::move(cylinderOwner));
  auto mesh = GMANRadiosityMesh();
  const auto world = std::move(builder).freeze();
  mesh.build(world, maxEdgeLength);
  checkQuadricLookup("cylinder", *cylinder, mesh, radius, sphereSagBound(maxEdgeLength, radius));
}

void testConeLookup() {
  const auto radius = 1.5f;
  const auto maxEdgeLength = radius * 0.06f;
  auto builder = gman::WorldBuilder();
  auto coneOwner =
      gman::make<GMANRayCone>(3.0, radius, 300.0, GMANParameterList(), makeTransform(uniformPlacement(1.0f)));
  auto* const cone = coneOwner.get();
  builder.add(std::move(coneOwner));
  auto mesh = GMANRadiosityMesh();
  const auto world = std::move(builder).freeze();
  mesh.build(world, maxEdgeLength);
  checkQuadricLookup("cone", *cone, mesh, radius, sphereSagBound(maxEdgeLength, radius));
}

void testDiskLookup() {
  const auto radius = 2.0f;
  const auto maxEdgeLength = radius * 0.06f;
  auto builder = gman::WorldBuilder();
  auto diskOwner =
      gman::make<GMANRayDisk>(1.0, radius, 300.0, GMANParameterList(), makeTransform(uniformPlacement(1.0f)));
  auto* const disk = diskOwner.get();
  builder.add(std::move(diskOwner));
  auto mesh = GMANRadiosityMesh();
  const auto world = std::move(builder).freeze();
  mesh.build(world, maxEdgeLength);
  // A disk's own surface is flat, but its (theta, radius) grid is still
  // curved within that plane: a constant-radius edge is an arc, so a
  // bilinear cell still sags off it by the same chord-vs-arc formula as
  // the sphere, using the disk's own outer radius.
  checkQuadricLookup("disk", *disk, mesh, radius, sphereSagBound(maxEdgeLength, radius));
}

void testTorusLookup() {
  constexpr RtFloat majorradius = 3.0f;
  constexpr RtFloat minorradius = 1.0f;
  const auto maxEdgeLength = minorradius * 0.06f;
  auto builder = gman::WorldBuilder();
  auto torusOwner = gman::make<GMANRayTorus>(majorradius, minorradius, -150.0, 150.0, 300.0, GMANParameterList(),
                                             makeTransform(uniformPlacement(1.0f)));
  auto* const torus = torusOwner.get();
  builder.add(std::move(torusOwner));
  auto mesh = GMANRadiosityMesh();
  const auto world = std::move(builder).freeze();
  mesh.build(world, maxEdgeLength);
  checkQuadricLookup("torus", *torus, mesh, minorradius, sphereSagBound(maxEdgeLength, minorradius));
}

void testParaboloidLookup() {
  const auto rmax = 2.0f;
  const auto maxEdgeLength = rmax * 0.06f;
  auto builder = gman::WorldBuilder();
  auto paraboloidOwner =
      gman::make<GMANRayParaboloid>(rmax, 0.3, 3.0, 300.0, GMANParameterList(), makeTransform(uniformPlacement(1.0f)));
  auto* const paraboloid = paraboloidOwner.get();
  builder.add(std::move(paraboloidOwner));
  auto mesh = GMANRadiosityMesh();
  const auto world = std::move(builder).freeze();
  mesh.build(world, maxEdgeLength);
  checkQuadricLookup("paraboloid", *paraboloid, mesh, rmax, sphereSagBound(maxEdgeLength, rmax));
}

void testParaboloidNodesLieOnTheSurface() {
  constexpr RtFloat rmax = 1.0f;
  constexpr RtFloat zmax = 2.0f;
  auto builder = gman::WorldBuilder();
  builder.add(gman::make<GMANRayParaboloid>(rmax, 0.5, zmax, 360.0, GMANParameterList()));
  auto mesh = GMANRadiosityMesh();
  const auto world = std::move(builder).freeze();
  mesh.build(world, rmax * 0.1f);

  auto worstResidual = 0.0f;
  for (auto i = std::size_t{0}; i < mesh.getNodeCount(); ++i) {
    auto const& position = mesh.getNode(i).position;
    const auto residual = std::fabs(position.getX() * position.getX() + position.getY() * position.getY() -
                                    rmax * rmax / zmax * position.getZ());
    worstResidual = std::max(worstResidual, residual);
  }
  std::printf("paraboloid nodes: count=%zu worstResidual=%.6g\n", mesh.getNodeCount(), worstResidual);
  check(mesh.getNodeCount() > 0, "paraboloid: the mesh has nodes");
  check(worstResidual <= kParaboloidNodeTolerance * rmax * rmax,
        "paraboloid: every node satisfies x^2 + y^2 = (rmax^2 / zmax) * z");
}

void testHyperboloidLookup() {
  RtPoint point1 = {1.0, 0.0, -1.0};
  RtPoint point2 = {2.0, 0.0, 2.0};
  const auto scale = 2.0f;
  const auto maxEdgeLength = scale * 0.06f;
  auto builder = gman::WorldBuilder();
  auto hyperboloidOwner =
      gman::make<GMANRayHyperboloid>(point1, point2, 300.0, GMANParameterList(), makeTransform(uniformPlacement(1.0f)));
  auto* const hyperboloid = hyperboloidOwner.get();
  builder.add(std::move(hyperboloidOwner));
  auto mesh = GMANRadiosityMesh();
  const auto world = std::move(builder).freeze();
  mesh.build(world, maxEdgeLength);
  checkQuadricLookup("hyperboloid", *hyperboloid, mesh, scale, sphereSagBound(maxEdgeLength, scale));
}

// The polygon included: locate()'s round trip is exact (up to float
// rounding), since the corner positions and the hit point are all affine
// functions of the same in-plane (s, t).
void testPolygonLookup() {
  const auto localVertices = std::vector<GMANPoint>{
      GMANPoint(0.0, 0.0, 0.0),
      GMANPoint(4.0, 0.0, 0.0),
      GMANPoint(5.0, 3.0, 0.0),
      GMANPoint(1.0, 4.0, 0.0),
  };
  const auto placement = uniformPlacement(1.3f);
  auto vertices = std::vector<GMANPoint>();
  for (auto const& p : localVertices) {
    vertices.push_back(gman::transformPoint(placement, p));
  }

  auto builder = gman::WorldBuilder();
  auto polygonOwner = gman::make<GMANRayPolygon>(vertices, GMANParameterList());
  auto* const polygon = polygonOwner.get();
  builder.add(std::move(polygonOwner));
  auto mesh = GMANRadiosityMesh();
  const auto world = std::move(builder).freeze();
  mesh.build(world, 0.5f);

  // A grid of interior points in the polygon's own vertex space,
  // barycentric-blended from its first three vertices (fan origin),
  // reprojected through the same placement -- an independent way to reach
  // points inside the quad without relying on the mesh's own basis.
  auto maxPositionError = RtFloat{0};
  auto allElementsFound = true;
  auto allSumOk = true;
  double const bary[][3] = {{0.5, 0.3, 0.2}, {0.25, 0.5, 0.25}, {0.4, 0.1, 0.5}};
  for (auto const& w : bary) {
    const auto local =
        GMANPoint(vertices[0].getX() * 0 + (RtFloat)(w[0]) * localVertices[0].getX() +
                      (RtFloat)(w[1]) * localVertices[1].getX() + (RtFloat)(w[2]) * localVertices[2].getX(),
                  (RtFloat)(w[0]) * localVertices[0].getY() + (RtFloat)(w[1]) * localVertices[1].getY() +
                      (RtFloat)(w[2]) * localVertices[2].getY(),
                  0.0);
    const auto hitPoint = gman::transformPoint(placement, local);

    auto hit = GMANHit();
    hit.primitive = polygon;
    hit.point = hitPoint;

    auto location = GMANRadiosityLocation();
    const auto located = mesh.locate(hit, location);
    if (!located) {
      allElementsFound = false;
      continue;
    }
    const auto weightSum = location.weights[0] + location.weights[1] + location.weights[2] + location.weights[3];
    if (std::fabs(weightSum - 1.0f) >= kWeightSumTolerance) {
      allSumOk = false;
    }
    auto blended = GMANPoint(0, 0, 0);
    for (auto k = 0; k < 4; ++k) {
      auto const& corner = mesh.getNode(location.corners[k]).position;
      blended = blended + corner * location.weights[k];
    }
    maxPositionError = std::max(maxPositionError, pointDistance(blended, hitPoint));
  }

  check(allElementsFound, "polygon: every interior hit locates an element");
  check(allSumOk, "polygon: corner weights sum to 1 within tolerance");
  std::printf("round trip: polygon maxPositionError=%.6g\n", maxPositionError);
  check(maxPositionError < 1e-3f, "polygon: round trip reproduces the hit point exactly (flat, up to rounding)");
}

// Every vertex, then every edge midpoint, of the same quad: locate() must
// resolve each to an element, including where the owning
// cell is one clipping left partial -- a coarse maxEdgeLength here puts
// most boundary cells in that state.
void testPolygonEdgesAndVertices() {
  const auto localVertices = std::vector<GMANPoint>{
      GMANPoint(0.0, 0.0, 0.0),
      GMANPoint(4.0, 0.0, 0.0),
      GMANPoint(5.0, 3.0, 0.0),
      GMANPoint(1.0, 4.0, 0.0),
  };
  const auto placement = uniformPlacement(1.3f);
  auto vertices = std::vector<GMANPoint>();
  for (auto const& p : localVertices) {
    vertices.push_back(gman::transformPoint(placement, p));
  }

  auto builder = gman::WorldBuilder();
  auto polygonOwner = gman::make<GMANRayPolygon>(vertices, GMANParameterList());
  auto* const polygon = polygonOwner.get();
  builder.add(std::move(polygonOwner));
  auto mesh = GMANRadiosityMesh();
  const auto maxEdgeLength = 0.6f;
  const auto world = std::move(builder).freeze();
  mesh.build(world, maxEdgeLength);

  auto samples = std::vector<GMANPoint>(vertices);
  for (auto i = std::size_t{0}; i < vertices.size(); ++i) {
    auto const& a = vertices[i];
    auto const& b = vertices[(i + 1) % vertices.size()];
    samples.push_back((a + b) * (RtFloat)0.5);
  }

  auto allFound = true;
  auto allSumOk = true;
  auto maxPositionError = RtFloat{0};
  for (auto const& point : samples) {
    auto hit = GMANHit();
    hit.primitive = polygon;
    hit.point = point;

    auto location = GMANRadiosityLocation();
    const auto located = mesh.locate(hit, location);
    if (!located) {
      allFound = false;
      continue;
    }

    const auto weightSum = location.weights[0] + location.weights[1] + location.weights[2] + location.weights[3];
    if (std::fabs(weightSum - 1.0f) >= kWeightSumTolerance) {
      allSumOk = false;
    }
    auto blended = GMANPoint(0, 0, 0);
    for (auto k = 0; k < 4; ++k) {
      auto const& corner = mesh.getNode(location.corners[k]).position;
      blended = blended + corner * location.weights[k];
    }
    maxPositionError = std::max(maxPositionError, pointDistance(blended, point));
  }

  check(allFound, "polygon: every vertex and edge-midpoint hit locates an element");
  check(allSumOk, "polygon: edge/vertex corner weights sum to 1 within tolerance");
  std::printf("round trip: polygon edges/vertices maxPositionError=%.6g\n", maxPositionError);
  check(maxPositionError < kPolygonRoundTripTolerance,
        "polygon: edge/vertex round trip reproduces the hit point within tolerance");
}

// A full sphere's own pole (v = 0 and v = 1) and seam (u = 0 wrapping to
// u = 1) return an element.
void testSpherePoleSeam() {
  const auto radius = 1.5f;
  auto builder = gman::WorldBuilder();
  auto sphereOwner = gman::make<GMANRaySphere>(radius, -radius, radius, 360.0, GMANParameterList());
  auto* const sphere = sphereOwner.get();
  builder.add(std::move(sphereOwner));
  auto mesh = GMANRadiosityMesh();
  const auto world = std::move(builder).freeze();
  mesh.build(world, radius * 0.1f);

  const auto identity = gman::InvertibleMatrix();
  // A hair inside [0, 1]: see checkQuadricLookup's own comment on
  // intersect()'s exact-boundary sensitivity, sharper still at a pole
  // (atan2 of a point with x == y == 0 is not well-defined).
  constexpr double kEdgeEpsilon = 1e-6;
  double const uv[][2] = {
      {0.5, kEdgeEpsilon}, {0.5, 1.0 - kEdgeEpsilon}, {kEdgeEpsilon, 0.5}, {1.0 - kEdgeEpsilon, 0.5}};
  auto allFound = true;
  for (auto const& sample : uv) {
    const auto hit = castAt(*sphere, identity, radius, sample[0], sample[1]);
    auto location = GMANRadiosityLocation();
    if (!mesh.locate(hit, location)) {
      allFound = false;
    }
  }
  check(allFound, "sphere: pole (v=0, v=1) and seam (u=0, u=1) hits each locate an element");
}

// A lookup addition: a normal check that a non-uniform scale can
// tell apart from a plain-matrix (rather than inverse-transpose) normal
// transform. Scale(2, 1, 1) turns the sphere into an ellipsoid whose two
// transforms diverge everywhere except its own principal axes.
void testNonUniformScaleNormal() {
  const auto radius = 1.0f;
  auto m = GMANMatrix4();
  m = m * gman::trans<RtFloat>(1.0, 2.0, 9.0);
  auto r = GMANMatrix4();
  const auto axis = gman::normalized(GMANVector(0.2, 1.0, 0.4)).value();
  r = r * gman::rot<RtFloat>(GMANRadians(17.0), axis.getX(), axis.getY(), axis.getZ());
  m = m * r;
  auto s = GMANMatrix4();
  s = s * gman::scale<RtFloat>(5.0, 1.0, 1.0);
  m = m * s;

  auto builder = gman::WorldBuilder();
  auto sphereOwner = gman::make<GMANRaySphere>(radius, -radius, radius, 360.0, GMANParameterList(), makeTransform(m));
  auto* const sphere = sphereOwner.get();
  builder.add(std::move(sphereOwner));
  auto mesh = GMANRadiosityMesh();
  const auto world = std::move(builder).freeze();
  mesh.build(world, radius * 0.05f);

  auto const& placement = sphere->getObjectToCamera();
  check(placement.has_value(), "non-uniform scale: the placement inverts");
  if (!placement) {
    return;
  }
  auto const& objectToCamera = *placement;

  const auto u = 0.2; // away from every principal axis
  const auto v = 0.35;
  const auto hit = castAt(*sphere, objectToCamera, radius, u, v);

  auto location = GMANRadiosityLocation();
  const auto located = mesh.locate(hit, location);
  check(located, "non-uniform scale: locate() finds an element");
  if (!located) {
    return;
  }

  auto blendedNormal = GMANVector(0, 0, 0);
  for (auto k = 0; k < 4; ++k) {
    auto const& n = mesh.getNode(location.corners[k]).normal;
    blendedNormal = blendedNormal + GMANVector(n.getX() * location.weights[k], n.getY() * location.weights[k],
                                               n.getZ() * location.weights[k]);
  }
  const auto blendedLength = (RtFloat)std::sqrt(blendedNormal.dot(blendedNormal));
  if (blendedLength > 0) {
    blendedNormal = blendedNormal / blendedLength;
  }

  auto objNormal = sphere->getNormal(u, v);
  auto expectedNormal = gman::transformNormal(objectToCamera, objNormal);
  expectedNormal = gman::normalized(expectedNormal).value_or(expectedNormal);

  const auto dot = blendedNormal.dot(expectedNormal);
  std::printf("non-uniform scale normal: dot(blended, expected)=%.6g\n", dot);
  check(dot > 0.9999f, "non-uniform scale: node normals match the inverse-transpose transform, not the plain matrix");
}

} // namespace

int main() {
  testSphereArea();
  testCylinderArea();
  testConeArea();
  testDiskArea();
  testTorusArea();
  testConvergence();
  testPolygonArea();

  testSphereLookup();
  testCylinderLookup();
  testConeLookup();
  testDiskLookup();
  testTorusLookup();
  testParaboloidLookup();
  testParaboloidNodesLieOnTheSurface();
  testHyperboloidLookup();
  testPolygonLookup();
  testPolygonEdgesAndVertices();
  testSpherePoleSeam();
  testNonUniformScaleNormal();

  return checkSummary("GMANRadiosityMesh dices every supported primitive within tolerance and converges at h^2");
}
