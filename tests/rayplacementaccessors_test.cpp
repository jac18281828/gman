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
 * Every ray primitive's new placement accessors -- getObjectToCamera() on
 * the seven quadrics, getOuterLoop()/getPlaneNormal()/isDegenerate() on
 * GMANRayPolygon -- return exactly what the primitive was built with,
 * unpacking no state intersect() itself did not already hold.
 */

#include <cmath>
#include <optional>
#include <string>
#include <vector>

#include "check.h"
#include "gmaninvertiblematrix.h"
#include "gmanmath.h"
#include "gmanmatrix4.h"
#include "gmanpoint.h"
#include "gmanpolygon.h"
#include "gmanray.h"
#include "gmanraycone.h"
#include "gmanraycylinder.h"
#include "gmanraydisk.h"
#include "gmanrayhyperboloid.h"
#include "gmanrayparaboloid.h"
#include "gmanraypolygon.h"
#include "gmanrayprimitive.h"
#include "gmanraysphere.h"
#include "gmanraytorus.h"
#include "gmantransform.h"
#include "maketransform.h"

namespace {

// Translate, rotate and a non-uniform scale, composed together: a
// placement no accessor could satisfy by accident (e.g. by returning an
// identity matrix or the untransformed shutter-open transform).
GMANMatrix4 representativePlacement() {
  GMANMatrix4 m;
  m = m * gman::trans<RtFloat>(3.0, -2.0, 7.0);
  auto r = GMANMatrix4();
  r = r * gman::rot<RtFloat>(GMANRadians(25.0), 1.0, 0.0, 0.0);
  m = m * r;
  auto s = GMANMatrix4();
  s = s * gman::scale<RtFloat>(1.3, 0.7, 2.1);
  m = m * s;
  return m;
}

bool matricesEqual(GMANMatrix4 const& a, GMANMatrix4 const& b) {
  for (auto i = std::size_t{0}; i < 4; ++i) {
    for (auto j = std::size_t{0}; j < 4; ++j) {
      if (a[i][j] != b[i][j]) {
        return false;
      }
    }
  }
  return true;
}

bool placementEquals(std::optional<gman::InvertibleMatrix> const& held, GMANMatrix4 const& placement) {
  return held.has_value() && matricesEqual(held->forward(), placement);
}

void checkSingularMisses(std::string const& shape, GMANRayPrimitive const& identityBuild,
                         GMANRayPrimitive const& singularBuild, GMANRay const& ray) {
  auto identityHit = GMANHit();
  check(identityBuild.intersect(ray, identityHit), shape + ": the ray hits the identity placement");
  auto singularHit = GMANHit();
  check(!singularBuild.intersect(ray, singularHit), shape + ": the same ray misses a Scale 1 1 0 placement");
}

void testSingularPlacement() {
  auto flat = GMANMatrix4();
  flat = flat * gman::scale<RtFloat>(1.0, 1.0, 0.0);
  const auto transform = makeTransform(flat);
  const auto identity = makeTransform(GMANMatrix4());
  const auto sideways = GMANRay(GMANPoint(-10.0, 0.0, 0.25), GMANVector(1.0, 0.0, 0.0));
  const auto downAxis = GMANRay(GMANPoint(0.5, 0.0, -5.0), GMANVector(0.0, 0.0, 1.0));

  const auto sphere = GMANRaySphere(2.0, -2.0, 2.0, 360.0, GMANParameterList(), transform);
  check(!sphere.getObjectToCamera().has_value(), "sphere: a Scale 1 1 0 placement has an empty getObjectToCamera()");
  checkSingularMisses("sphere", GMANRaySphere(2.0, -2.0, 2.0, 360.0, GMANParameterList(), identity), sphere, sideways);
  const auto cone = GMANRayCone(3.0, 1.5, 360.0, GMANParameterList(), transform);
  check(!cone.getObjectToCamera().has_value(), "cone: a Scale 1 1 0 placement has an empty getObjectToCamera()");
  checkSingularMisses("cone", GMANRayCone(3.0, 1.5, 360.0, GMANParameterList(), identity), cone, sideways);
  const auto cylinder = GMANRayCylinder(1.2, -1.0, 2.5, 360.0, GMANParameterList(), transform);
  check(!cylinder.getObjectToCamera().has_value(),
        "cylinder: a Scale 1 1 0 placement has an empty getObjectToCamera()");
  checkSingularMisses("cylinder", GMANRayCylinder(1.2, -1.0, 2.5, 360.0, GMANParameterList(), identity), cylinder,
                      sideways);
  const auto disk = GMANRayDisk(1.0, 1.0, 360.0, GMANParameterList(), transform);
  check(!disk.getObjectToCamera().has_value(), "disk: a Scale 1 1 0 placement has an empty getObjectToCamera()");
  checkSingularMisses("disk", GMANRayDisk(1.0, 1.0, 360.0, GMANParameterList(), identity), disk, downAxis);
  const auto paraboloid = GMANRayParaboloid(1.0, 0.0, 0.5, 360.0, GMANParameterList(), transform);
  check(!paraboloid.getObjectToCamera().has_value(),
        "paraboloid: a Scale 1 1 0 placement has an empty getObjectToCamera()");
  checkSingularMisses("paraboloid", GMANRayParaboloid(1.0, 0.0, 0.5, 360.0, GMANParameterList(), identity), paraboloid,
                      sideways);
  RtPoint point1 = {0.5, 0.0, -1.0};
  RtPoint point2 = {1.2, 0.0, 2.0};
  const auto hyperboloid = GMANRayHyperboloid(point1, point2, 360.0, GMANParameterList(), transform);
  check(!hyperboloid.getObjectToCamera().has_value(),
        "hyperboloid: a Scale 1 1 0 placement has an empty getObjectToCamera()");
  checkSingularMisses("hyperboloid", GMANRayHyperboloid(point1, point2, 360.0, GMANParameterList(), identity),
                      hyperboloid, sideways);
  const auto torus = GMANRayTorus(2.0, 0.5, -180.0, 180.0, 360.0, GMANParameterList(), transform);
  check(!torus.getObjectToCamera().has_value(), "torus: a Scale 1 1 0 placement has an empty getObjectToCamera()");
  checkSingularMisses("torus", GMANRayTorus(2.0, 0.5, -180.0, 180.0, 360.0, GMANParameterList(), identity), torus,
                      sideways);
}

void testQuadrics() {
  const auto placement = representativePlacement();
  const auto transform = makeTransform(placement);

  const auto sphere = GMANRaySphere(2.0, -2.0, 2.0, 360.0, GMANParameterList(), transform);
  check(placementEquals(sphere.getObjectToCamera(), placement), "sphere: getObjectToCamera() is the built transform");

  const auto cone = GMANRayCone(3.0, 1.5, 360.0, GMANParameterList(), transform);
  check(placementEquals(cone.getObjectToCamera(), placement), "cone: getObjectToCamera() is the built transform");

  const auto cylinder = GMANRayCylinder(1.2, -1.0, 2.5, 360.0, GMANParameterList(), transform);
  check(placementEquals(cylinder.getObjectToCamera(), placement),
        "cylinder: getObjectToCamera() is the built transform");

  const auto disk = GMANRayDisk(1.0, 1.0, 360.0, GMANParameterList(), transform);
  check(placementEquals(disk.getObjectToCamera(), placement), "disk: getObjectToCamera() is the built transform");

  const auto paraboloid = GMANRayParaboloid(1.0, 0.0, 0.5, 360.0, GMANParameterList(), transform);
  check(placementEquals(paraboloid.getObjectToCamera(), placement),
        "paraboloid: getObjectToCamera() is the built transform");

  RtPoint point1 = {0.5, 0.0, -1.0};
  RtPoint point2 = {1.2, 0.0, 2.0};
  const auto hyperboloid = GMANRayHyperboloid(point1, point2, 360.0, GMANParameterList(), transform);
  check(placementEquals(hyperboloid.getObjectToCamera(), placement),
        "hyperboloid: getObjectToCamera() is the built transform");

  const auto torus = GMANRayTorus(2.0, 0.5, -180.0, 180.0, 360.0, GMANParameterList(), transform);
  check(placementEquals(torus.getObjectToCamera(), placement), "torus: getObjectToCamera() is the built transform");
}

void testPolygon() {
  const auto verts = std::vector<GMANPoint>{
      GMANPoint(0.0, 0.0, 0.0),
      GMANPoint(4.0, 0.0, 0.0),
      GMANPoint(4.0, 3.0, 0.0),
      GMANPoint(0.0, 3.0, 0.0),
  };
  const auto polygon = GMANRayPolygon(verts, GMANParameterList());

  auto const& loop = polygon.getOuterLoop();
  auto sameVertices = loop.size() == verts.size();
  for (auto i = std::size_t{0}; sameVertices && i < verts.size(); ++i) {
    sameVertices =
        loop[i].getX() == verts[i].getX() && loop[i].getY() == verts[i].getY() && loop[i].getZ() == verts[i].getZ();
  }
  check(sameVertices, "polygon: getOuterLoop() is the built vertex list, in order");

  check(!polygon.isDegenerate(), "polygon: a real quad is not degenerate");

  const auto expectedNormal = gman::newellNormal(verts) / gman::magnitude(gman::newellNormal(verts));
  const auto normal = polygon.getPlaneNormal();
  constexpr RtFloat kEpsilon = 1e-6f;
  check(std::fabs(normal.getX() - expectedNormal.getX()) < kEpsilon &&
            std::fabs(normal.getY() - expectedNormal.getY()) < kEpsilon &&
            std::fabs(normal.getZ() - expectedNormal.getZ()) < kEpsilon,
        "polygon: getPlaneNormal() is the built plane's unit normal");

  // Two coincident vertices: the ring still holds three entries, so
  // isDegeneratePolygon's sliver-area clause, not its "fewer than three
  // vertices" clause, rejects it.
  const auto sliver = std::vector<GMANPoint>{
      GMANPoint(0.0, 0.0, 0.0),
      GMANPoint(0.0, 0.0, 0.0),
      GMANPoint(1.0, 0.0, 0.0),
  };
  const auto degenerate = GMANRayPolygon(sliver, GMANParameterList());
  check(degenerate.isDegenerate(), "polygon: a sliver ring is degenerate");
}

} // namespace

int main() {
  testQuadrics();
  testSingularPlacement();
  testPolygon();

  return checkSummary("Ray primitive placement accessors return what each primitive was built with");
}
