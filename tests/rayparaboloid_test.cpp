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
 * GMANRayParaboloid::intersect finds the object-space wall
 * hit, its z-band and thetamax wedge, solves the a == 0 linear case for
 * the axial ray, honors the ray's own [tmin, tmax] interval, and fills a
 * GMANHit that round trips through GMANParaboloid::getLocation.
 */

#include <cmath>
#include <numbers>

#include "check.h"
#include "gmaninvertiblematrix.h"
#include "gmanmath.h"
#include "gmanray.h"
#include "gmanrayparaboloid.h"
#include "maketransform.h"

namespace {

constexpr RtFloat kTolerance = 1e-3f;

bool near(RtFloat a, RtFloat b, RtFloat tol = kTolerance) { return std::fabs(a - b) <= tol; }

GMANRayParaboloid unitParaboloid() { return GMANRayParaboloid(1.0, 0.0, 1.0, 360.0, GMANParameterList()); }

// ---- check 1: the axial ray, the paraboloid's own a == 0 case: no
// quadratic term is left to solve, only a linear one, and it hits the
// apex. ----
void testAxialHit() {
  auto paraboloid = unitParaboloid();
  auto ray = GMANRay(GMANPoint(0.0, 0.0, -5.0), GMANVector(0.0, 0.0, 1.0));
  auto hit = GMANHit();

  const auto hitFound = paraboloid.intersect(ray, hit);
  check(hitFound, "axial: a ray down +z hits the unit paraboloid's apex");
  check(near(hit.t, 5.0), "axial: t == 5");
  check(near(hit.point.getX(), 0.0) && near(hit.point.getY(), 0.0) && near(hit.point.getZ(), 0.0),
        "axial: point == (0, 0, 0), the apex at zmin");
  check(near(hit.normal.getX(), 0.0) && near(hit.normal.getY(), 0.0) && near(hit.normal.getZ(), -1.0),
        "axial: normal == (0, 0, -1)");
}

// ---- check 2: an off-axis hit on a partial wedge round trips ----
void testOffAxisRoundTrip() {
  auto paraboloid = GMANRayParaboloid(2.0, 0.0, 2.0, 90.0, GMANParameterList());
  const auto target = paraboloid.getLocation(0.5, 0.5);
  const auto origin = GMANPoint(5.0, 5.0, target.getZ());
  const auto direction = GMANVector(origin, target);
  auto ray = GMANRay(origin, direction);
  auto hit = GMANHit();

  const auto hitFound = paraboloid.intersect(ray, hit);
  check(hitFound, "off-axis: the ray hits the partial paraboloid");

  const auto roundTrip = paraboloid.getLocation(hit.u, hit.v);
  check(near(roundTrip.getX(), hit.point.getX()) && near(roundTrip.getY(), hit.point.getY()) &&
            near(roundTrip.getZ(), hit.point.getZ()),
        "off-axis: getLocation(hit.u, hit.v) reproduces hit.point");
  check(hit.u >= 0.0 && hit.u <= 1.0, "off-axis: 0 <= u <= 1");
  check(hit.v >= 0.0 && hit.v <= 1.0, "off-axis: 0 <= v <= 1");

  auto expectedNormal = gman::transformNormal(gman::InvertibleMatrix(), paraboloid.getNormal(hit.u, hit.v));
  expectedNormal = gman::normalized(expectedNormal).value_or(expectedNormal);
  check(near(hit.normal.getX(), expectedNormal.getX()) && near(hit.normal.getY(), expectedNormal.getY()) &&
            near(hit.normal.getZ(), expectedNormal.getZ()),
        "off-axis: hit.normal matches getNormal(hit.u, hit.v)");
}

// ---- check 3: the z-band and the wedge each clip ----
void testBoundsBite() {
  auto paraboloid = GMANRayParaboloid(2.0, 0.0, 2.0, 90.0, GMANParameterList());

  auto aboveBand = GMANRay(GMANPoint(5.0, 0.0, 3.0), GMANVector(-1.0, 0.0, 0.0));
  auto aboveHit = GMANHit();
  check(!paraboloid.intersect(aboveBand, aboveHit), "z-band: z == 3 is above zmax and misses");

  auto insideBand = GMANRay(GMANPoint(5.0, 0.0, 1.9), GMANVector(-1.0, 0.0, 0.0));
  auto insideHit = GMANHit();
  check(paraboloid.intersect(insideBand, insideHit) && near(insideHit.point.getZ(), 1.9),
        "z-band: z == 1.9 is just inside zmax and hits");

  const auto insideWedgeTarget = paraboloid.getLocation(0.5, 0.5); // theta == 45 degrees
  const auto outsideWedgeTarget =
      GMANPoint(-insideWedgeTarget.getX(), insideWedgeTarget.getY(), insideWedgeTarget.getZ());

  const auto wedgeOrigin = GMANPoint(-5.0, 5.0, insideWedgeTarget.getZ());
  auto outsideWedge = GMANRay(wedgeOrigin, GMANVector(wedgeOrigin, outsideWedgeTarget));
  auto wedgeMiss = GMANHit();
  check(!paraboloid.intersect(outsideWedge, wedgeMiss), "wedge: theta == 135 degrees is outside a 90-degree wedge");

  const auto insideOrigin = GMANPoint(5.0, 5.0, insideWedgeTarget.getZ());
  auto insideWedgeRay = GMANRay(insideOrigin, GMANVector(insideOrigin, insideWedgeTarget));
  auto wedgeHit = GMANHit();
  check(paraboloid.intersect(insideWedgeRay, wedgeHit), "wedge: theta == 45 degrees is inside a 90-degree wedge");
}

// ---- check 4: a ray from inside the paraboloid, angled across the axis,
// hits the far wall. ----
void testFarRootFromInside() {
  auto paraboloid = unitParaboloid();
  auto ray = GMANRay(GMANPoint(0.0, 0.0, 0.5), GMANVector(1.0, 0.0, 0.0));
  auto hit = GMANHit();

  const auto invSqrt2 = (RtFloat)(1.0 / std::numbers::sqrt2);
  const auto hitFound = paraboloid.intersect(ray, hit);
  check(hitFound && near(hit.t, invSqrt2), "far root: a ray from inside the paraboloid hits the far wall");
  check(near(hit.point.getX(), invSqrt2) && near(hit.point.getY(), 0.0) && near(hit.point.getZ(), 0.5),
        "far root: point == (1/sqrt(2), 0, 0.5)");
}

// ---- check 4b: a zmin above 0 leaves the lower end an open circle of radius
// rmax * sqrt(zmin / zmax): the axial ray passes through it, and a side ray
// at z == 0.6 meets the wall at the radius RenderMan defines there, with
// the tangent rates of that surface. ----
void testRaisedLowerEndIsOpen() {
  auto paraboloid = GMANRayParaboloid(1.0, 0.5, 2.0, 360.0, GMANParameterList());

  auto axial = GMANRay(GMANPoint(0.0, 0.0, -5.0), GMANVector(0.0, 0.0, 1.0));
  auto axialHit = GMANHit();
  check(!paraboloid.intersect(axial, axialHit), "raised lower end: the axial ray misses");

  auto side = GMANRay(GMANPoint(5.0, 0.0, 0.6), GMANVector(-1.0, 0.0, 0.0));
  auto hit = GMANHit();
  const auto hitFound = paraboloid.intersect(side, hit);
  check(hitFound, "raised lower end: a side ray at z == 0.6 hits");

  const auto radius = (RtFloat)std::sqrt(0.6 / 2.0);
  check(near(hit.point.getX(), radius) && near(hit.point.getY(), 0.0) && near(hit.point.getZ(), 0.6),
        "raised lower end: point == (sqrt(0.3), 0, 0.6)");
  check(near(hit.v, 0.1f / 1.5f), "raised lower end: v == (z - zmin) / (zmax - zmin)");

  const auto radialRate = (RtFloat)(1.5 * radius / (2.0 * 0.6));
  check(near(hit.dPdv.getX(), radialRate) && near(hit.dPdv.getY(), 0.0) && near(hit.dPdv.getZ(), 1.5),
        "raised lower end: dPdv == ((zmax - zmin) * r / (2 z), 0, zmax - zmin)");

  auto tip = GMANRay(GMANPoint(5.0, 0.0, 0.5), GMANVector(-1.0, 0.0, 0.0));
  auto tipHit = GMANHit();
  const auto tipFound = paraboloid.intersect(tip, tipHit);
  check(tipFound, "raised lower end: a side ray at z == zmin hits");
  check(tipHit.v == 0.0f, "raised lower end: the rim has v == 0");
  const auto rimRadius = (RtFloat)std::sqrt(0.5 / 2.0);
  const auto rimRate = (RtFloat)(1.5 * rimRadius / (2.0 * 0.5));
  check(near(tipHit.dPdv.getX(), rimRate) && near(tipHit.dPdv.getY(), 0.0) && near(tipHit.dPdv.getZ(), 1.5),
        "raised lower end: dPdv at the rim == ((zmax - zmin) * r / (2 zmin), 0, zmax - zmin)");
}

// ---- check 5a: a rotation places the paraboloid's axis along camera x.
// Aimed away from the apex: the apex's r == 0 makes its theta too
// sensitive to rot()'s own floating-point noise to predict by hand. ----
void testRotatingTransform() {
  auto matrix = GMANMatrix4();
  matrix = matrix * gman::rot<RtFloat>(GMANRadians(90.0), 0.0, 1.0, 0.0);
  auto transform = makeTransform(matrix);

  auto paraboloid = GMANRayParaboloid(1.0, 0.0, 1.0, 360.0, GMANParameterList(), transform);
  auto ray = GMANRay(GMANPoint(0.5, 0.0, 0.0), GMANVector(0.0, 0.0, -1.0));
  auto hit = GMANHit();

  const auto invSqrt2 = (RtFloat)(1.0 / std::numbers::sqrt2);
  const auto hitFound = paraboloid.intersect(ray, hit);
  check(hitFound && near(hit.t, invSqrt2), "rotation: t == 1/sqrt(2)");
  check(near(hit.point.getX(), 0.5) && near(hit.point.getY(), 0.0) && near(hit.point.getZ(), -invSqrt2),
        "rotation: point == (0.5, 0, -1/sqrt(2))");
  check(near(hit.normal.getX(), -1.0 / std::numbers::sqrt3_v<RtFloat>) && near(hit.normal.getY(), 0.0) &&
            near(hit.normal.getZ(), -std::numbers::sqrt2_v<RtFloat> / std::numbers::sqrt3_v<RtFloat>),
        "rotation: normal == (-1, 0, -sqrt(2))/sqrt(3)");
}

// ---- check 5b: a shear tells transformNormal(objectToCamera, n) apart
// from transformDirection(objectToCamera, n) ----
void testShearTransform() {
  const RtFloat sheared[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {2, 0, 1, 0}, {0, 0, 0, 1}};
  const auto matrix = GMANMatrix4(sheared); // identity, then sheared
  auto transform = makeTransform(matrix);

  auto paraboloid = GMANRayParaboloid(1.0, 0.0, 1.0, 360.0, GMANParameterList(), transform);
  auto ray = GMANRay(GMANPoint(1.0, 0.0, 0.5), GMANVector(1.0, 0.0, 0.0));
  auto hit = GMANHit();

  const auto invSqrt2 = (RtFloat)(1.0 / std::numbers::sqrt2);
  const auto hitFound = paraboloid.intersect(ray, hit);
  check(hitFound && near(hit.t, invSqrt2), "shear: t == 1/sqrt(2)");
  check(near(hit.point.getX(), 1.0 + invSqrt2) && near(hit.point.getY(), 0.0) && near(hit.point.getZ(), 0.5),
        "shear: point == (1 + 1/sqrt(2), 0, 0.5)");
  // The object normal here is (sqrt(2), 0, -1) (unnormalized); the inverse
  // transpose gives (sqrt(2), 0, -1 - 2*sqrt(2)), normalized below. The
  // naive transformDirection(objectToCamera, ...) substitute would instead
  // leave the object normal's own direction unchanged.
  check(near(hit.normal.getX(), 0.346512) && near(hit.normal.getY(), 0.0) && near(hit.normal.getZ(), -0.938045),
        "shear: normal == (sqrt(2), 0, -1 - 2*sqrt(2)), normalized");
}

// ---- check 5c: a uniform scale leaves t a camera-space distance ----
void testUniformScale() {
  auto matrix = GMANMatrix4();
  matrix = matrix * gman::scale<RtFloat>(2.0, 2.0, 2.0);
  auto transform = makeTransform(matrix);

  auto paraboloid = GMANRayParaboloid(1.0, 0.0, 1.0, 360.0, GMANParameterList(), transform);
  auto ray = GMANRay(GMANPoint(0.0, 0.0, -10.0), GMANVector(0.0, 0.0, 1.0));
  auto hit = GMANHit();

  const auto hitFound = paraboloid.intersect(ray, hit);
  check(hitFound && near(hit.t, 10.0), "uniform scale: t == 10, the camera-space distance to the doubled apex");
  check(near(hit.point.getX(), 0.0) && near(hit.point.getY(), 0.0) && near(hit.point.getZ(), 0.0),
        "uniform scale: point == (0, 0, 0)");
  check(near(hit.normal.getX(), 0.0) && near(hit.normal.getY(), 0.0) && near(hit.normal.getZ(), -1.0),
        "uniform scale: normal == (0, 0, -1)");
}

// ---- check 6: a singular transform misses ----
void testSingularTransform() {
  auto matrix = GMANMatrix4();
  matrix = matrix * gman::scale<RtFloat>(1.0, 1.0, 0.0);
  auto transform = makeTransform(matrix);

  auto paraboloid = GMANRayParaboloid(1.0, 0.0, 1.0, 360.0, GMANParameterList(), transform);
  auto ray = GMANRay(GMANPoint(-5.0, 0.0, 0.5), GMANVector(1.0, 0.0, 0.0));
  auto hit = GMANHit();

  check(!paraboloid.intersect(ray, hit), "singular transform: a paraboloid with no invertible object space misses");
}

// ---- check 7: the ray's interval rejects a hit before tmin and one past
// tmax ----
void testIntervalRejects() {
  auto paraboloid = unitParaboloid();
  const auto origin = GMANPoint(0.0, 0.0, -5.0);
  const auto direction = GMANVector(0.0, 0.0, 1.0);
  auto hit = GMANHit();

  auto shortRay = GMANRay(origin, direction, RI_EPSILON, 4.0);
  check(!paraboloid.intersect(shortRay, hit), "interval: tmax below the apex hit (5) rejects it");

  auto farRay = GMANRay(origin, direction, 6.0, RI_INFINITY);
  check(!paraboloid.intersect(farRay, hit), "interval: tmin above the apex hit (5) rejects it");
}

// ---- degenerate paraboloids miss instead of filling NaN ----
void testDegenerateParaboloidsMiss() {
  const auto origin = GMANPoint(0.0, 0.0, -5.0);
  const auto direction = GMANVector(0.0, 0.0, 1.0);
  auto hit = GMANHit();

  auto nullWedge = GMANRayParaboloid(1.0, 0.0, 1.0, 0.0, GMANParameterList());
  check(!nullWedge.intersect(GMANRay(origin, direction), hit), "degenerate: thetamax == 0 misses");

  auto nullRmax = GMANRayParaboloid(0.0, 0.0, 1.0, 360.0, GMANParameterList());
  check(!nullRmax.intersect(GMANRay(origin, direction), hit), "degenerate: rmax == 0 misses");

  auto nullZmax = GMANRayParaboloid(1.0, 0.0, 0.0, 360.0, GMANParameterList());
  check(!nullZmax.intersect(GMANRay(origin, direction), hit), "degenerate: zmax == 0 misses");

  auto nullBand = GMANRayParaboloid(1.0, 1.0, 1.0, 360.0, GMANParameterList());
  check(!nullBand.intersect(GMANRay(origin, direction), hit), "degenerate: zmin == zmax misses");
}

} // namespace

int main() {
  testAxialHit();
  testOffAxisRoundTrip();
  testBoundsBite();
  testFarRootFromInside();
  testRaisedLowerEndIsOpen();
  testRotatingTransform();
  testShearTransform();
  testUniformScale();
  testSingularTransform();
  testIntervalRejects();
  testDegenerateParaboloidsMiss();

  return checkSummary("GMANRayParaboloid::intersect hits, misses and clips correctly");
}
