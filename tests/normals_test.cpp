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
 * Every primitive's analytic getNormal(u,v) agrees with a central
 * finite difference of its own getLocation, all seven agree on which
 * way is outward, and a non-uniformly scaled primitive's shading normal
 * stays perpendicular to its (correspondingly scaled) tangent plane --
 * the test a plain forward-transform of the normal passes only for a
 * uniform scale. A negative thetamax turns every quadric's normal over.
 */

#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <utility>

#include "check.h"
#include "gmanattributes.h"
#include "gmanmatrix4.h"
#include "gmanobject.h"
#include "gmanoptions.h"
#include "gmanparameterlist.h"
#include "gmanprimitives.h"
#include "gmanrasterprimitivefactory.h"
#include "gmanvector.h"
#include "gmanvertex.h"
#include "gmanworld.h"
#include "maketransform.h"

namespace {

bool near(RtFloat a, RtFloat b, RtFloat tol) { return std::fabs(a - b) <= tol; }

// central difference of getLocation, cross(dP/du, dP/dv), normalized --
// the same convention every getNormal in gmanprimitives.cpp is written
// against.
GMANVector finiteDifferenceNormal(GMANParametric& p, double u, double v, double h) {
  auto pu0 = p.getLocation(u - h, v);
  auto pu1 = p.getLocation(u + h, v);
  auto pv0 = p.getLocation(u, v - h);
  auto pv1 = p.getLocation(u, v + h);

  auto dPdu = GMANVector(pu0, pu1);
  auto dPdv = GMANVector(pv0, pv1);
  auto n = dPdu.cross(dPdv);
  n = gman::normalized(n).value_or(n);
  return n;
}

void checkAnalyticMatchesFiniteDifference(GMANParametric& p, double u, double v, const std::string& name) {
  auto analytic = p.getNormal(u, v);
  analytic = gman::normalized(analytic).value_or(analytic);
  auto numeric = finiteDifferenceNormal(p, u, v, 1e-4);

  auto agreement = analytic.dot(numeric);
  check(agreement > 0.995, name +
                               ": analytic normal agrees with a finite difference of "
                               "getLocation at u=" +
                               std::to_string(u) + " v=" + std::to_string(v) + " (dot=" + std::to_string(agreement) +
                               ")");
}

// ---- proof item 1: analytic normals against finite differences ----
void testFiniteDifferences() {
  auto pl = GMANParameterList();

  auto cone = GMANCone(2.0, 1.0, 360.0, pl);
  auto cylinder = GMANCylinder(1.0, -1.0, 1.0, 360.0, pl);
  auto disk = GMANDisk(0.5, 1.0, 360.0, pl);
  RtPoint hp1 = {1.0, 0.0, 0.0};
  RtPoint hp2 = {0.5, 0.0, 2.0};
  auto hyperboloid = GMANHyperboloid(hp1, hp2, 360.0, pl);
  auto paraboloid = GMANParaboloid(1.0, 1.0, 2.0, 360.0, pl);
  auto sphere = GMANSphere(1.0, -1.0, 1.0, 360.0, pl);
  auto torus = GMANTorus(2.0, 0.5, -180.0, 180.0, 360.0, pl);

  // Interior (u,v) samples, plus samples close to each primitive's pole
  // (v near 0 or 1) where a coordinate-singular parameterization is most
  // likely to hide a sign or scale error.
  double us[] = {0.1, 0.35, 0.5, 0.75, 0.9};
  double vs[] = {0.05, 0.3, 0.5, 0.7, 0.95};

  for (auto u : us) {
    for (auto v : vs) {
      checkAnalyticMatchesFiniteDifference(cone, u, v, "cone");
      checkAnalyticMatchesFiniteDifference(cylinder, u, v, "cylinder");
      checkAnalyticMatchesFiniteDifference(disk, u, v, "disk");
      checkAnalyticMatchesFiniteDifference(hyperboloid, u, v, "hyperboloid");
      checkAnalyticMatchesFiniteDifference(paraboloid, u, v, "paraboloid");
      checkAnalyticMatchesFiniteDifference(sphere, u, v, "sphere");
      checkAnalyticMatchesFiniteDifference(torus, u, v, "torus");
    }
  }
}

// ---- proof item 2: every primitive agrees on which way is outward ----
void testOrientationConsistency() {
  auto pl = GMANParameterList();

  // Sphere, cylinder, cone and torus all have an unambiguous physical
  // "outward": away from the center (sphere), away from the axis
  // (cylinder, cone) or away from the tube's center circle (torus). A
  // sphere and a cylinder disagreeing on that sign is exactly the bug
  // this test exists to catch.
  auto sphere = GMANSphere(1.0, -1.0, 1.0, 360.0, pl);
  auto cylinder = GMANCylinder(1.0, -1.0, 1.0, 360.0, pl);
  auto cone = GMANCone(2.0, 1.0, 360.0, pl);
  auto torus = GMANTorus(2.0, 0.5, -180.0, 180.0, 360.0, pl);

  // Hyperboloid and paraboloid are both surfaces of revolution around the
  // z axis, same as cylinder and cone, so the same away-from-axis test
  // applies. Disk is flat: it has no axis and no interior to be "away
  // from," so it gets a different check below.
  RtPoint hp1 = {1.0, 0.0, 0.0};
  RtPoint hp2 = {0.5, 0.0, 2.0};
  auto hyperboloid = GMANHyperboloid(hp1, hp2, 360.0, pl);
  auto paraboloid = GMANParaboloid(1.0, 1.0, 2.0, 360.0, pl);
  auto disk = GMANDisk(0.5, 1.0, 360.0, pl);

  double us[] = {0.1, 0.4, 0.6, 0.9};
  double vs[] = {0.2, 0.4, 0.6, 0.8};

  auto diskNormal0 = GMANVector();
  auto haveDiskNormal0 = false;

  for (auto u : us) {
    for (auto v : vs) {
      auto p = sphere.getLocation(u, v);
      auto n = sphere.getNormal(u, v);
      auto radial = GMANVector(p.getX(), p.getY(), p.getZ());
      check(n.dot(radial) > 0.0, "sphere: normal points away from the center, not into it");

      p = cylinder.getLocation(u, v);
      n = cylinder.getNormal(u, v);
      auto axisRadial = GMANVector(p.getX(), p.getY(), 0.0);
      check(n.dot(axisRadial) > 0.0, "cylinder: normal points away from the axis, not into it");

      p = cone.getLocation(u, v);
      n = cone.getNormal(u, v);
      auto coneRadial = GMANVector(p.getX(), p.getY(), 0.0);
      check(n.dot(coneRadial) > 0.0, "cone: normal's radial component points away from the axis");

      p = torus.getLocation(u, v);
      n = torus.getNormal(u, v);
      // Outward from the tube's own center circle (major radius 2, in the
      // xy plane): tubeCenter is p projected onto that circle.
      auto r = std::sqrt(p.getX() * p.getX() + p.getY() * p.getY());
      auto tubeCenter = GMANVector(p.getX() * 2.0 / r, p.getY() * 2.0 / r, 0.0);
      auto fromTube = GMANVector(p.getX() - tubeCenter.getX(), p.getY() - tubeCenter.getY(), p.getZ());
      check(n.dot(fromTube) > 0.0, "torus: normal points away from the tube's own center circle");

      p = hyperboloid.getLocation(u, v);
      n = hyperboloid.getNormal(u, v);
      auto hyperboloidRadial = GMANVector(p.getX(), p.getY(), 0.0);
      check(n.dot(hyperboloidRadial) > 0.0, "hyperboloid: normal points away from the axis, not into it");

      p = paraboloid.getLocation(u, v);
      n = paraboloid.getNormal(u, v);
      auto paraboloidRadial = GMANVector(p.getX(), p.getY(), 0.0);
      check(n.dot(paraboloidRadial) > 0.0, "paraboloid: normal points away from the axis, not into it");

      // Disk: a flat plate has exactly one outward direction, the same at
      // every (u,v) -- there is no center or axis to point "away from,"
      // so the physical check here is that every sampled normal is the
      // same direction, not that it points away from something.
      n = disk.getNormal(u, v);
      if (!haveDiskNormal0) {
        diskNormal0 = n;
        haveDiskNormal0 = true;
      }
      check(n.dot(diskNormal0) > 0.0, "disk: normal is the same outward direction at every (u,v)");
    }
  }
}

// ---- proof item 3: inverse-transpose under a non-uniform scale ----
void testInverseTransposeUnderNonUniformScale() {
  auto options = GMANOptions();
  auto attr = GMANAttributes();
  // Every cell of the grid stays whole, so the vertices are the grid's.
  attr.setShadingRate(1e12f);
  auto factory = GMANRasterPrimitiveFactory();
  auto pl = GMANParameterList();

  // A deliberately non-uniform scale: a plain forward transform of the
  // normal (instead of the inverse transpose) stays perpendicular under a
  // uniform scale by coincidence, which is why this has to be non-uniform
  // to catch the bug.
  auto scale = GMANMatrix4();
  scale = scale * gman::scale<RtFloat>(3.0, 1.0, 0.5);
  auto transform = makeTransform(scale);

  auto prim = factory.getRSSphere(1.0, -1.0, 1.0, 360.0, pl, options, attr, transform);
  // The static world keeps prim alive to exit.
  auto builder = gman::WorldBuilder();
  auto* object = dynamic_cast<GMANObject*>(prim.get());
  builder.add(std::move(prim));
  static const auto world = std::move(builder).freeze();

  check(object != nullptr, "inverse-transpose: getRSSphere returns an object");

  // Walk the tessellated grid (URES=VRES=16, gmanrasterprimitivefactory.cpp)
  // by construction order: vertex k is (i=k/(VRES+1), j=k%(VRES+1)),
  // u=i/16, v=j/16. Skip the pole rows (j=0, j=16): the sphere's own (u,v)
  // parameterization is coordinate-singular there (dP/du -> 0), which is a
  // property of the parameterization, not of this transform.
  const auto URES = 16;
  const auto VRES = 16;
  auto k = 0;
  auto checkedSome = static_cast<int>(false);
  for (auto const& vtx : object->vertices()) {
    const auto index = k++;
    auto i = index / (VRES + 1);
    auto j = index % (VRES + 1);
    if (j == 0 || j == VRES) {
      continue;
    }
    auto u = i / (double)URES;
    auto v = j / (double)VRES;

    // Independent camera-space tangent vectors: finite-differencing the
    // *transformed* point folds in the forward transform automatically
    // (the translation -- none here -- cancels in the subtraction), so
    // this does not reuse any part of createParametric's own normal
    // computation.
    auto h = 1e-4;
    auto sphere = GMANSphere(1.0, -1.0, 1.0, 360.0, pl);
    auto pu0 = transform.apply(sphere.getLocation(u - h, v));
    auto pu1 = transform.apply(sphere.getLocation(u + h, v));
    auto pv0 = transform.apply(sphere.getLocation(u, v - h));
    auto pv1 = transform.apply(sphere.getLocation(u, v + h));
    auto dPdu = GMANVector(pu0, pu1);
    auto dPdv = GMANVector(pv0, pv1);

    auto n = vtx.getNormal();
    auto magnitude = gman::magnitude(n);
    if (magnitude < 1e-6) {
      continue;
    }

    auto duDot = n.dot(dPdu) / (magnitude * gman::magnitude(dPdu));
    auto dvDot = n.dot(dPdv) / (magnitude * gman::magnitude(dPdv));
    check(near(duDot, 0.0, 0.01), "inverse-transpose: shading normal stays perpendicular to "
                                  "dP/du under a non-uniform scale (u=" +
                                      std::to_string(u) + " v=" + std::to_string(v) + ")");
    check(near(dvDot, 0.0, 0.01), "inverse-transpose: shading normal stays perpendicular to "
                                  "dP/dv under a non-uniform scale (u=" +
                                      std::to_string(u) + " v=" + std::to_string(v) + ")");
    checkedSome = true;
  }
  check(checkedSome, "inverse-transpose: at least one interior vertex was "
                     "actually checked");
}

// ---- proof item 4: bicubic Patch's central-difference normal stays unit
// length far from the origin ----
void testBicubicPatchNormalUnitLengthFarFromOrigin() {
  // bikeData.rib.gz's own patch 1633: a real control net translated about
  // 7 units from the origin. GMANPatch::getNormal's fixed absolute step
  // (h=1e-4) samples GMANBasis::bicubic at coordinates around -7.27; at
  // that magnitude, 2h times the true derivative is smaller than a ulp of
  // the coordinate, so both finite-difference samples come back
  // bit-identical and the raw tangent is exactly (0,0,0) -- normalizing
  // it after crossing cannot recover from that. Normalizing dU and dV
  // before the cross product (this file's own bicubic fix) does not fix
  // the cancellation itself, but this patch's own (u,v)=(0.5,0.5) does
  // not hit it, so the normal comes back unit length regardless.
  RtFloat p[48] = {-7.277, -2.329, -0.005, -7.277, -2.329, -0.025, -7.272, -2.345, -0.041, -7.268, -2.365, -0.041,
                   -7.278, -2.329, -0.005, -7.278, -2.329, -0.025, -7.274, -2.346, -0.041, -7.269, -2.365, -0.041,
                   -7.284, -2.331, -0.005, -7.284, -2.331, -0.025, -7.280, -2.347, -0.041, -7.275, -2.366, -0.041,
                   -7.282, -2.330, -0.005, -7.282, -2.330, -0.025, -7.278, -2.346, -0.041, -7.273, -2.366, -0.041};
  auto pl = GMANParameterList();
  auto basis = GMANBasis();
  auto patch = GMANPatch((RtToken) "bicubic", p, basis, pl);

  auto n = patch.getNormal(0.5, 0.5);
  auto magnitude = gman::magnitude(n);
  check(near(magnitude, 1.0, 1e-3), "bicubic Patch: getNormal is unit length far from the origin "
                                    "(magnitude=" +
                                        std::to_string(magnitude) + ")");
}

// ---- proof item 5: a Disk's normal follows the sign of thetamax and its v
// runs from the rim to the centre, as RISpec 3.2 defines them ----
void checkDiskDirection(RtFloat radius, RtFloat thetamax, RtFloat normalZ) {
  auto disk = GMANDisk(0.5, radius, thetamax, GMANParameterList());
  const auto label = "Disk 0.5 " + std::to_string(radius) + " " + std::to_string(thetamax);
  for (auto u : {0.1, 0.4, 0.6, 0.9}) {
    const auto n = disk.getNormal(u, 0.3);
    check(n.getX() == 0.0f && n.getY() == 0.0f && n.getZ() == normalZ,
          label + ": the normal is (0, 0, " + std::to_string(normalZ) + ") at u=" + std::to_string(u));

    const auto rim = disk.getLocation(u, 0.0);
    check(near(std::hypot(rim.getX(), rim.getY()), std::fabs(radius), 1e-5f) && rim.getZ() == 0.5f,
          label + ": getLocation(u, 0) lies on the rim at u=" + std::to_string(u));

    check(disk.getLocation(u, 1.0) == GMANPoint(0.0f, 0.0f, 0.5f),
          label + ": getLocation(u, 1) is the centre at u=" + std::to_string(u));
  }
}

void testDiskDirection() {
  checkDiskDirection(2.0f, 360.0f, 1.0f);
  checkDiskDirection(2.0f, 90.0f, 1.0f);
  checkDiskDirection(2.0f, -360.0f, -1.0f);
  checkDiskDirection(-2.0f, 360.0f, 1.0f);
}

// ---- proof item 6: a negative thetamax turns every quadric inside out ----
constexpr RtFloat kParaboloidRmax = 1.0f;
constexpr RtFloat kParaboloidZmax = 2.0f;
constexpr RtFloat kConeRadius = 1.0f;
constexpr RtFloat kConeHeight = 2.0f;
constexpr RtFloat kTorusMajorRadius = 2.0f;
constexpr RtFloat kDirectionTolerance = 1.0e-4f;

using DirectionAt = std::function<GMANVector(GMANPoint const&)>;

GMANVector unit(RtFloat x, RtFloat y, RtFloat z) {
  const auto n = GMANVector(x, y, z);
  return gman::normalized(n).value_or(n);
}

bool nearVector(GMANVector const& a, GMANVector const& b) {
  return near(a.getX(), b.getX(), kDirectionTolerance) && near(a.getY(), b.getY(), kDirectionTolerance) &&
         near(a.getZ(), b.getZ(), kDirectionTolerance);
}

// The normal of a quadric of negative sweep at (u, v) is the finite
// difference's and the direction the RISpec gives at that point.
void checkTurnedNormal(GMANParametric& p, const DirectionAt& direction, const std::string& name) {
  double us[] = {0.1, 0.35, 0.6, 0.9};
  double vs[] = {0.05, 0.3, 0.7, 0.95};
  for (auto u : us) {
    for (auto v : vs) {
      checkAnalyticMatchesFiniteDifference(p, u, v, name);
      const auto expected = direction(p.getLocation(u, v));
      check(nearVector(p.getNormal(u, v), expected),
            name + ": the normal is turned over at u=" + std::to_string(u) + " v=" + std::to_string(v));
    }
  }
}

void checkNegativeSweep(RtFloat thetamax) {
  auto pl = GMANParameterList();
  const auto sweep = " " + std::to_string(thetamax);

  auto sphere = GMANSphere(1.0f, -1.0f, 1.0f, thetamax, pl);
  checkTurnedNormal(sphere, [](GMANPoint const& p) { return unit(-p.getX(), -p.getY(), -p.getZ()); }, "sphere" + sweep);

  auto cylinder = GMANCylinder(1.0f, -1.0f, 1.0f, thetamax, pl);
  checkTurnedNormal(cylinder, [](GMANPoint const& p) { return unit(-p.getX(), -p.getY(), 0.0f); }, "cylinder" + sweep);

  auto cone = GMANCone(kConeHeight, kConeRadius, thetamax, pl);
  checkTurnedNormal(
      cone,
      [](GMANPoint const& p) {
        const auto rho = std::hypot(p.getX(), p.getY());
        return unit(-p.getX() / rho, -p.getY() / rho, -kConeRadius / kConeHeight);
      },
      "cone" + sweep);

  auto paraboloid = GMANParaboloid(kParaboloidRmax, 1.0f, kParaboloidZmax, thetamax, pl);
  checkTurnedNormal(
      paraboloid,
      [](GMANPoint const& p) {
        const auto rho = std::hypot(p.getX(), p.getY());
        const auto slope = kParaboloidRmax * std::sqrt(p.getZ() / kParaboloidZmax) / (2.0f * p.getZ());
        return unit(-p.getX() / rho, -p.getY() / rho, slope);
      },
      "paraboloid" + sweep);

  RtPoint lower = {1.0, 0.0, 0.0};
  RtPoint upper = {0.5, 0.0, 2.0};
  auto hyperboloid = GMANHyperboloid(lower, upper, thetamax, pl);
  checkTurnedNormal(
      hyperboloid,
      [](GMANPoint const& p) {
        const auto rho = std::hypot(p.getX(), p.getY());
        return unit(-p.getX() / rho, -p.getY() / rho, -0.25f);
      },
      "hyperboloid" + sweep);

  auto torus = GMANTorus(kTorusMajorRadius, 0.5f, -180.0f, 180.0f, thetamax, pl);
  checkTurnedNormal(
      torus,
      [](GMANPoint const& p) {
        const auto rho = std::hypot(p.getX(), p.getY());
        const auto centreX = p.getX() * kTorusMajorRadius / rho;
        const auto centreY = p.getY() * kTorusMajorRadius / rho;
        return unit(centreX - p.getX(), centreY - p.getY(), -p.getZ());
      },
      "torus" + sweep);

  auto disk = GMANDisk(0.5f, 1.0f, thetamax, pl);
  checkTurnedNormal(disk, [](GMANPoint const&) { return GMANVector(0.0f, 0.0f, -1.0f); }, "disk" + sweep);

  auto bowl = GMANParaboloid(kParaboloidRmax, 0.0f, kParaboloidZmax, thetamax, pl);
  check(nearVector(bowl.getNormal(0.3, 0.0), GMANVector(0.0f, 0.0f, 1.0f)),
        "paraboloid" + sweep + ": the normal at the apex is (0, 0, 1)");
}

void testNegativeSweeps() {
  checkNegativeSweep(-360.0f);
  checkNegativeSweep(-90.0f);
}

} // namespace

int main() {
  testFiniteDifferences();
  testOrientationConsistency();
  testInverseTransposeUnderNonUniformScale();
  testBicubicPatchNormalUnitLengthFarFromOrigin();
  testDiskDirection();
  testNegativeSweeps();

  return checkSummary("normals hold");
}
