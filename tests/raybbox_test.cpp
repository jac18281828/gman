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
 * Every ray primitive's camera-space bbox.
 *
 * Check 1 (the seven surfaces of revolution): a representative placement
 * -- translate, rotate and a non-uniform scale together, tilting the
 * shape so no sampled extent lands exactly on a coordinate axis --
 * samples getLocation across a fine (u, v) grid, transforms each sample
 * through the same matrix the primitive was built with, and asserts
 * getBBox() contains every sample (within a relative tolerance for float
 * rounding) and is not more than 2x looser than the sampled extent on any
 * axis. A wedge narrower than 360 degrees, or a z-clipped band, loosens a
 * conservative full-revolution bound without bounding how much; every
 * placement here instead uses thetamax at or near 360 and each
 * primitive's own full z range, where the bound is tight and the 2x
 * check is meaningful. Check 3 (singular transform) and check 4
 * (degenerate, non-singular parameter) follow, one per primitive.
 *
 * A primitive's box is its exact bound, unpadded, rounded outward by one
 * float step: the unrotated sphere's and a polygon's corners are pinned
 * to the step. getMagnitude() is the exact bound's largest absolute
 * coordinate: a polygon's, a sphere's, a mesh's (the largest of its
 * faces') and an unbounded primitive's (0).
 */

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

#include "check.h"
#include "gmanmath.h"
#include "gmanowned.h"
#include "gmanray.h"
#include "gmanraybbox.h"
#include "gmanraycone.h"
#include "gmanraycylinder.h"
#include "gmanraydisk.h"
#include "gmanrayhyperboloid.h"
#include "gmanrayparaboloid.h"
#include "gmanraypolygon.h"
#include "gmanraypolygonmesh.h"
#include "gmanraysphere.h"
#include "gmanraytorus.h"
#include "maketransform.h"

namespace {

constexpr RtFloat kRelTolerance = 1e-5f;

// translate, rotate (about two axes, so the tilt lands off every
// coordinate axis) and a non-uniform scale, composed together.
GMANMatrix4 representativePlacement() {
  auto m = GMANMatrix4();
  m = m * gman::trans<RtFloat>(3.0, -2.0, 7.0);
  auto rx = GMANMatrix4();
  rx = rx * gman::rot<RtFloat>(GMANRadians(25.0), 1.0, 0.0, 0.0);
  m = m * rx;
  auto ry = GMANMatrix4();
  ry = ry * gman::rot<RtFloat>(GMANRadians(35.0), 0.0, 1.0, 0.0);
  m = m * ry;
  auto s = GMANMatrix4();
  s = s * gman::scale<RtFloat>(1.3, 0.7, 2.1);
  m = m * s;
  return m;
}

// translate and a non-uniform scale, no rotation: an axis-aligned
// object-space box transforms to an exact axis-aligned camera-space box
// under this placement, with no rotation slack for an undersized
// object-space bound to hide behind. representativePlacement's own
// rotation can let a too-small box's corners still happen to cover the
// true rotated extent; this placement cannot.
GMANMatrix4 unrotatedPlacement() {
  auto m = GMANMatrix4();
  m = m * gman::trans<RtFloat>(3.0, -2.0, 7.0);
  auto s = GMANMatrix4();
  s = s * gman::scale<RtFloat>(1.3, 0.7, 2.1);
  m = m * s;
  return m;
}

// A per-axis tolerance scaled to the coordinate's own magnitude, rather than
// a fixed absolute one: sampled points go through the transform in float.
RtFloat tolerance(RtFloat coord) { return kRelTolerance * std::max((RtFloat)1.0, (RtFloat)std::fabs(coord)); }

// Samples a primitive's own object-space getLocation across an (n+1)x(n+1)
// (u, v) grid, transforms every sample through matrix, and asserts
// getBBox() contains each one (check 1's containment half) while
// accumulating the samples' own componentwise min/max for the tightness
// half below.
template <class Primitive>
void checkContainmentAndTightness(char const* name, Primitive& primitive, GMANMatrix4 const& matrix) {
  const auto box = primitive.getBBox();
  const auto boxMin = box.getMin();
  const auto boxMax = box.getMax();

  constexpr int kSteps = 40;
  GMANPoint sampledMin, sampledMax;
  auto first = true;

  for (auto iu = 0; iu <= kSteps; ++iu) {
    const auto u = (double)iu / (double)kSteps;
    for (auto iv = 0; iv <= kSteps; ++iv) {
      const auto v = (double)iv / (double)kSteps;
      const auto objPoint = primitive.getLocation(u, v);
      const auto p = gman::transformPoint(matrix, objPoint);

      check(p.getX() >= boxMin.getX() - tolerance(p.getX()) && p.getX() <= boxMax.getX() + tolerance(p.getX()) &&
                p.getY() >= boxMin.getY() - tolerance(p.getY()) && p.getY() <= boxMax.getY() + tolerance(p.getY()) &&
                p.getZ() >= boxMin.getZ() - tolerance(p.getZ()) && p.getZ() <= boxMax.getZ() + tolerance(p.getZ()),
            std::string(name) + ": getBBox() contains a sampled surface point");

      if (first) {
        sampledMin = p;
        sampledMax = p;
        first = false;
      } else {
        sampledMin = GMANPoint(std::min(sampledMin.getX(), p.getX()), std::min(sampledMin.getY(), p.getY()),
                               std::min(sampledMin.getZ(), p.getZ()));
        sampledMax = GMANPoint(std::max(sampledMax.getX(), p.getX()), std::max(sampledMax.getY(), p.getY()),
                               std::max(sampledMax.getZ(), p.getZ()));
      }
    }
  }

  const auto boxExtentX = boxMax.getX() - boxMin.getX();
  const auto boxExtentY = boxMax.getY() - boxMin.getY();
  const auto boxExtentZ = boxMax.getZ() - boxMin.getZ();
  const auto sampledExtentX = sampledMax.getX() - sampledMin.getX();
  const auto sampledExtentY = sampledMax.getY() - sampledMin.getY();
  const auto sampledExtentZ = sampledMax.getZ() - sampledMin.getZ();

  // A genuinely flat axis (the unrotated disk's own z, sampledExtent ~ 0)
  // makes the 2x ratio meaningless: any pad at all would fail it. Below
  // this floor, only the pad itself bounds boxExtent, already covered by
  // the containment check above.
  constexpr RtFloat kFlatFloor = 1e-3f;
  if (sampledExtentX > kFlatFloor) {
    check(boxExtentX <= 2.0f * sampledExtentX, std::string(name) + ": box x extent is at most 2x the sampled extent");
  }
  if (sampledExtentY > kFlatFloor) {
    check(boxExtentY <= 2.0f * sampledExtentY, std::string(name) + ": box y extent is at most 2x the sampled extent");
  }
  if (sampledExtentZ > kFlatFloor) {
    check(boxExtentZ <= 2.0f * sampledExtentZ, std::string(name) + ": box z extent is at most 2x the sampled extent");
  }
}

void checkFiniteWellOrdered(char const* name, GMANBBox const& box) {
  const auto boxMin = box.getMin();
  const auto boxMax = box.getMax();
  check(boxMin.getX() <= boxMax.getX() && boxMin.getY() <= boxMax.getY() && boxMin.getZ() <= boxMax.getZ(),
        std::string(name) + ": degenerate parameter still yields a well-ordered box");
  check(std::fabs(boxMin.getX()) < RI_INFINITY && std::fabs(boxMax.getX()) < RI_INFINITY &&
            std::fabs(boxMin.getY()) < RI_INFINITY && std::fabs(boxMax.getY()) < RI_INFINITY &&
            std::fabs(boxMin.getZ()) < RI_INFINITY && std::fabs(boxMax.getZ()) < RI_INFINITY,
        std::string(name) + ": degenerate parameter still yields a finite box");
}

void checkDefaultBox(char const* name, GMANBBox const& box) {
  const auto boxMin = box.getMin();
  const auto boxMax = box.getMax();
  check(boxMin.getX() == -RI_INFINITY && boxMin.getY() == -RI_INFINITY && boxMin.getZ() == -RI_INFINITY &&
            boxMax.getX() == RI_INFINITY && boxMax.getY() == RI_INFINITY && boxMax.getZ() == RI_INFINITY,
        std::string(name) + ": a singular transform leaves the default, RI_INFINITY-bounded box");
}

// ---- sphere ----
void testSphere() {
  const auto placement = representativePlacement();
  auto sphere = GMANRaySphere(2.0, -2.0, 2.0, 360.0, GMANParameterList(), makeTransform(placement));
  checkContainmentAndTightness("sphere", sphere, placement);

  const auto unrotated = unrotatedPlacement();
  auto sphereUnrotated = GMANRaySphere(2.0, -2.0, 2.0, 360.0, GMANParameterList(), makeTransform(unrotated));
  checkContainmentAndTightness("sphere unrotated", sphereUnrotated, unrotated);

  auto singular = GMANMatrix4();
  singular = singular * gman::scale<RtFloat>(1.0, 1.0, 0.0);
  auto singularSphere = GMANRaySphere(2.0, -2.0, 2.0, 360.0, GMANParameterList(), makeTransform(singular));
  checkDefaultBox("sphere singular", singularSphere.getBBox());

  auto zeroRadius = GMANRaySphere(0.0, -1.0, 1.0, 360.0, GMANParameterList(), makeTransform(GMANMatrix4()));
  checkFiniteWellOrdered("sphere degenerate (zero radius)", zeroRadius.getBBox());
}

// The unrotated sphere's box is the float refit of its object-space bound,
// one float step further out on every side: a step of
// the refit corner (18.8999977 in z), not of the decimal 18.9 the corner
// is near. The literals are unrotatedPlacement's hand-computed corners.
void testRevolutionStep() {
  const auto unrotated = unrotatedPlacement();
  auto sphere = GMANRaySphere(2.0, -2.0, 2.0, 360.0, GMANParameterList(), makeTransform(unrotated));
  const auto boxMin = sphere.getBBox().getMin();
  const auto boxMax = sphere.getBBox().getMax();

  // unrotatedPlacement composes trans(3, -2, 7) then multiplies by scale(1.3,
  // 0.7, 2.1), so a point's translation is itself scaled: object corner
  // (2, 2, 2) maps to (2*1.3 + 3*1.3, 2*0.7 + -2*0.7, 2*2.1 + 7*2.1), and
  // (-2, -2, -2) to (-2*1.3 + 3*1.3, -2*0.7 + -2*0.7, -2*2.1 + 7*2.1).
  constexpr RtFloat kRefitMaxX = 6.5f;
  constexpr RtFloat kRefitMaxY = 0.0f;
  constexpr RtFloat kRefitMaxZ = 18.8999977f;
  constexpr RtFloat kRefitMinX = 1.3f;
  constexpr RtFloat kRefitMinY = -2.8f;
  constexpr RtFloat kRefitMinZ = 10.499999f;
  constexpr auto kUp = std::numeric_limits<RtFloat>::infinity();
  constexpr auto kDown = -kUp;

  check(boxMax.getX() == std::nextafter(kRefitMaxX, kUp) && boxMax.getY() == std::nextafter(kRefitMaxY, kUp) &&
            boxMax.getZ() == std::nextafter(kRefitMaxZ, kUp),
        "sphere unrotated: getBBox().getMax() is the float refit corner, one float step up");
  check(boxMin.getX() == std::nextafter(kRefitMinX, kDown) && boxMin.getY() == std::nextafter(kRefitMinY, kDown) &&
            boxMin.getZ() == std::nextafter(kRefitMinZ, kDown),
        "sphere unrotated: getBBox().getMin() is the float refit corner, one float step down");
}

// ---- cone ----
void testCone() {
  const auto placement = representativePlacement();
  auto cone = GMANRayCone(3.0, 1.5, 360.0, GMANParameterList(), makeTransform(placement));
  checkContainmentAndTightness("cone", cone, placement);

  const auto unrotated = unrotatedPlacement();
  auto coneUnrotated = GMANRayCone(3.0, 1.5, 360.0, GMANParameterList(), makeTransform(unrotated));
  checkContainmentAndTightness("cone unrotated", coneUnrotated, unrotated);

  auto singular = GMANMatrix4();
  singular = singular * gman::scale<RtFloat>(1.0, 1.0, 0.0);
  auto singularCone = GMANRayCone(3.0, 1.5, 360.0, GMANParameterList(), makeTransform(singular));
  checkDefaultBox("cone singular", singularCone.getBBox());

  auto zeroRadius = GMANRayCone(3.0, 0.0, 360.0, GMANParameterList(), makeTransform(GMANMatrix4()));
  checkFiniteWellOrdered("cone degenerate (zero radius)", zeroRadius.getBBox());
}

// ---- cylinder ----
void testCylinder() {
  const auto placement = representativePlacement();
  auto cylinder = GMANRayCylinder(1.2, -1.0, 2.5, 360.0, GMANParameterList(), makeTransform(placement));
  checkContainmentAndTightness("cylinder", cylinder, placement);

  const auto unrotated = unrotatedPlacement();
  auto cylinderUnrotated = GMANRayCylinder(1.2, -1.0, 2.5, 360.0, GMANParameterList(), makeTransform(unrotated));
  checkContainmentAndTightness("cylinder unrotated", cylinderUnrotated, unrotated);

  auto singular = GMANMatrix4();
  singular = singular * gman::scale<RtFloat>(1.0, 1.0, 0.0);
  auto singularCylinder = GMANRayCylinder(1.2, -1.0, 2.5, 360.0, GMANParameterList(), makeTransform(singular));
  checkDefaultBox("cylinder singular", singularCylinder.getBBox());

  auto zeroRadius = GMANRayCylinder(0.0, -1.0, 2.5, 360.0, GMANParameterList(), makeTransform(GMANMatrix4()));
  checkFiniteWellOrdered("cylinder degenerate (zero radius)", zeroRadius.getBBox());
}

// ---- disk ----
void testDisk() {
  const auto placement = representativePlacement();
  auto disk = GMANRayDisk(1.0, 1.0, 360.0, GMANParameterList(), makeTransform(placement));
  checkContainmentAndTightness("disk", disk, placement);

  const auto unrotated = unrotatedPlacement();
  auto diskUnrotated = GMANRayDisk(1.0, 1.0, 360.0, GMANParameterList(), makeTransform(unrotated));
  checkContainmentAndTightness("disk unrotated", diskUnrotated, unrotated);

  auto singular = GMANMatrix4();
  singular = singular * gman::scale<RtFloat>(1.0, 1.0, 0.0);
  auto singularDisk = GMANRayDisk(1.0, 1.0, 360.0, GMANParameterList(), makeTransform(singular));
  checkDefaultBox("disk singular", singularDisk.getBBox());

  auto zeroRadius = GMANRayDisk(1.0, 0.0, 360.0, GMANParameterList(), makeTransform(GMANMatrix4()));
  checkFiniteWellOrdered("disk degenerate (zero radius)", zeroRadius.getBBox());
}

// ---- hyperboloid ----
void testHyperboloid() {
  const auto placement = representativePlacement();
  RtPoint point1 = {0.5, 0.0, -1.0};
  RtPoint point2 = {1.2, 0.0, 2.0};
  auto hyperboloid = GMANRayHyperboloid(point1, point2, 360.0, GMANParameterList(), makeTransform(placement));
  checkContainmentAndTightness("hyperboloid", hyperboloid, placement);

  const auto unrotated = unrotatedPlacement();
  auto hyperboloidUnrotated = GMANRayHyperboloid(point1, point2, 360.0, GMANParameterList(), makeTransform(unrotated));
  checkContainmentAndTightness("hyperboloid unrotated", hyperboloidUnrotated, unrotated);

  // |point1| > |point2|: a bound taken from point2's own radius alone
  // (ignoring point1's, the larger one) would undersize the box. Reusing
  // only point2's radius here would happen to equal the correct max in
  // the checks above (point2's radius already exceeds point1's there),
  // so a point2-only bug needs its own, reversed case to fail.
  RtPoint point1Larger = {1.8, 0.0, -1.0};
  RtPoint point2Smaller = {0.4, 0.0, 2.0};
  auto reversedRadii =
      GMANRayHyperboloid(point1Larger, point2Smaller, 360.0, GMANParameterList(), makeTransform(unrotated));
  checkContainmentAndTightness("hyperboloid |point1| > |point2|", reversedRadii, unrotated);

  auto singular = GMANMatrix4();
  singular = singular * gman::scale<RtFloat>(1.0, 1.0, 0.0);
  auto singularHyperboloid = GMANRayHyperboloid(point1, point2, 360.0, GMANParameterList(), makeTransform(singular));
  checkDefaultBox("hyperboloid singular", singularHyperboloid.getBBox());

  RtPoint originA = {0.0, 0.0, 0.0};
  RtPoint originB = {0.0, 0.0, 0.0};
  auto degenerate = GMANRayHyperboloid(originA, originB, 360.0, GMANParameterList(), makeTransform(GMANMatrix4()));
  checkFiniteWellOrdered("hyperboloid degenerate (point1 == point2)", degenerate.getBBox());
}

// ---- paraboloid: zmax is small enough that a bound of |rmax| / sqrt(zmax),
// over twice the radius at zmax, fails the tightness check ----
void testParaboloid() {
  const auto placement = representativePlacement();
  auto paraboloid = GMANRayParaboloid(1.0, 0.0, 0.2, 360.0, GMANParameterList(), makeTransform(placement));
  checkContainmentAndTightness("paraboloid", paraboloid, placement);

  const auto unrotated = unrotatedPlacement();
  auto paraboloidUnrotated = GMANRayParaboloid(1.0, 0.0, 0.2, 360.0, GMANParameterList(), makeTransform(unrotated));
  checkContainmentAndTightness("paraboloid unrotated", paraboloidUnrotated, unrotated);

  auto singular = GMANMatrix4();
  singular = singular * gman::scale<RtFloat>(1.0, 1.0, 0.0);
  auto singularParaboloid = GMANRayParaboloid(1.0, 0.0, 0.5, 360.0, GMANParameterList(), makeTransform(singular));
  checkDefaultBox("paraboloid singular", singularParaboloid.getBBox());

  auto zeroRmax = GMANRayParaboloid(0.0, 0.0, 0.5, 360.0, GMANParameterList(), makeTransform(GMANMatrix4()));
  checkFiniteWellOrdered("paraboloid degenerate (zero rmax)", zeroRmax.getBBox());
}

// ---- torus: majorradius/minorradius are the shape's own named extrema ----
void testTorus() {
  const auto placement = representativePlacement();
  auto torus = GMANRayTorus(2.0, 0.5, -180.0, 180.0, 360.0, GMANParameterList(), makeTransform(placement));
  checkContainmentAndTightness("torus", torus, placement);

  const auto unrotated = unrotatedPlacement();
  auto torusUnrotated = GMANRayTorus(2.0, 0.5, -180.0, 180.0, 360.0, GMANParameterList(), makeTransform(unrotated));
  checkContainmentAndTightness("torus unrotated", torusUnrotated, unrotated);

  auto singular = GMANMatrix4();
  singular = singular * gman::scale<RtFloat>(1.0, 1.0, 0.0);
  auto singularTorus = GMANRayTorus(2.0, 0.5, -180.0, 180.0, 360.0, GMANParameterList(), makeTransform(singular));
  checkDefaultBox("torus singular", singularTorus.getBBox());

  auto zeroMinor = GMANRayTorus(2.0, 0.0, -180.0, 180.0, 360.0, GMANParameterList(), makeTransform(GMANMatrix4()));
  checkFiniteWellOrdered("torus degenerate (zero minorradius)", zeroMinor.getBBox());
}

// ---- polygon: componentwise min/max of vertices, already camera space
// (no transform step, unlike every other ray primitive here), one float
// step outward on each side ----
std::vector<GMANPoint> scatteredQuad() {
  // No single vertex is the box's min or max corner -- each of the six
  // componentwise extrema comes from a different vertex -- so a bbox
  // computed from one wrong vertex instead of all four still fails.
  return {
      GMANPoint(0.0, 5.0, 1.0),
      GMANPoint(5.0, 0.0, 3.0),
      GMANPoint(2.0, 2.0, 0.0),
      GMANPoint(3.0, 3.0, 6.0),
  };
}

void testPolygon() {
  auto polygon = GMANRayPolygon(scatteredQuad(), GMANParameterList());
  const auto box = polygon.getBBox();
  const auto boxMin = box.getMin();
  const auto boxMax = box.getMax();

  constexpr auto kUp = std::numeric_limits<RtFloat>::infinity();
  constexpr auto kDown = -kUp;
  check(boxMin.getX() == std::nextafter(0.0f, kDown) && boxMin.getY() == std::nextafter(0.0f, kDown) &&
            boxMin.getZ() == std::nextafter(0.0f, kDown),
        "polygon: getBBox().getMin() is the vertices' own min, one float step down");
  check(boxMax.getX() == std::nextafter(5.0f, kUp) && boxMax.getY() == std::nextafter(5.0f, kUp) &&
            boxMax.getZ() == std::nextafter(6.0f, kUp),
        "polygon: getBBox().getMax() is the vertices' own max, one float step up");

  const auto exact = gman::polygonBBox(scatteredQuad());
  check(exact.getMin().getX() == 0.0f && exact.getMin().getY() == 0.0f && exact.getMin().getZ() == 0.0f &&
            exact.getMax().getX() == 5.0f && exact.getMax().getY() == 5.0f && exact.getMax().getZ() == 6.0f,
        "polygonBBox: the vertices' own min and max, unrounded");
  check(gman::polygonBBox({}).isBounded() == false, "polygonBBox: no vertices is the unbounded box");
}

// ---- getMagnitude is the exact bound's largest absolute coordinate, not the
// rounded box's ----
void testMagnitude() {
  auto polygon = GMANRayPolygon(scatteredQuad(), GMANParameterList());
  check(polygon.getMagnitude() == 6.0f, "magnitude: a polygon's is its exact bound's largest coordinate, 6");
  check(polygon.getBBox().magnitude() > polygon.getMagnitude(),
        "magnitude: the rounded box's largest coordinate sits above the exact bound's");

  const auto unrotated = unrotatedPlacement();
  auto sphere = GMANRaySphere(2.0, -2.0, 2.0, 360.0, GMANParameterList(), makeTransform(unrotated));
  constexpr RtFloat kRefitMaxZ = 18.8999977f;
  check(sphere.getMagnitude() == kRefitMaxZ, "magnitude: a sphere's is its refit corner's largest coordinate");

  auto singular = GMANMatrix4();
  singular = singular * gman::scale<RtFloat>(1.0, 1.0, 0.0);
  auto singularSphere = GMANRaySphere(2.0, -2.0, 2.0, 360.0, GMANParameterList(), makeTransform(singular));
  check(singularSphere.getMagnitude() == 0.0f, "magnitude: an unbounded primitive's is 0");
  check(singularSphere.getBBox().getMax().getX() == RI_INFINITY, "bound: an unbounded primitive's box stays unrounded");
}

std::vector<gman::Owned<GMANRayPolygon>> twoFaces(RtFloat z) {
  auto faces = std::vector<gman::Owned<GMANRayPolygon>>();
  faces.push_back(gman::make<GMANRayPolygon>(
      std::vector<GMANPoint>{GMANPoint(-1.0, -1.0, 2.0), GMANPoint(1.0, -1.0, 2.0), GMANPoint(0.0, 1.0, 2.5)},
      GMANParameterList()));
  faces.push_back(gman::make<GMANRayPolygon>(
      std::vector<GMANPoint>{GMANPoint(-1.0, -1.0, z), GMANPoint(1.0, -1.0, z), GMANPoint(0.0, 1.0, z)},
      GMANParameterList()));
  return faces;
}

void testMeshMagnitude() {
  const auto mesh = GMANRayPolygonMesh(twoFaces(-9.0));
  check(mesh.getMagnitude() == 9.0f, "mesh magnitude: the largest of its faces', 9");
  const auto exactMax = mesh.getBBox().getMax();
  check(exactMax.getZ() == std::nextafter(2.5f, std::numeric_limits<RtFloat>::infinity()),
        "mesh bound: the union of its faces' exact bounds, rounded once");

  auto withUnbounded = twoFaces(1.0);
  withUnbounded.push_back(gman::make<GMANRayPolygon>(std::vector<GMANPoint>{}, GMANParameterList()));
  const auto unboundedMesh = GMANRayPolygonMesh(std::move(withUnbounded));
  check(unboundedMesh.getMagnitude() == 0.0f, "mesh magnitude: 0 when any face is unbounded");
  check(!unboundedMesh.getBBox().isBounded(), "mesh bound: unbounded when any face is");
}

} // namespace

int main() {
  testSphere();
  testRevolutionStep();
  testCone();
  testCylinder();
  testDisk();
  testHyperboloid();
  testParaboloid();
  testTorus();
  testPolygon();
  testMagnitude();
  testMeshMagnitude();

  return checkSummary("R6: every ray primitive's camera-space bbox contains, tightly bounds and degrades correctly");
}
