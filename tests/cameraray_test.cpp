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
 * GMANViewingSystem answers a camera-space ray (cameraRay) and a
 * world-space one (ray), and GMANRay carries its [tmin, tmax] defaults.
 *
 * Every check below shares one viewing system built over a non-identity
 * world-to-camera transform -- a translation plus a rotation off the
 * view axis. Checks 1 to 3 read cameraRay, which ignores cameraToWorld;
 * building on identity instead would let a cameraRay that mistakenly
 * returns world space pass every one of them. The rotation must be off the
 * view axis: a pure z rotation fixes (0,0,1) in place,
 * so check 1's centre ray would not catch that mistake either.
 *
 * Check 6: every check above uses fov=90, where tan(45deg)=1 makes
 * cameraRay's raw screen point and its correctly fov-scaled direction
 * numerically identical -- a dropped fov term would still pass all of
 * them. Check 6 pins fov=60, where the two disagree: cameraRay's
 * direction has to scale by tan(fov/2) (gman::prjPersp's own
 * cot(fov/2), inverted), not stand in for the screen point unscaled.
 */

#include <cmath>
#include <numbers>

#include "check.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanpoint.h"
#include "gmanray.h"
#include "gmanvector.h"
#include "gmanvsorthographic.h"
#include "gmanvsperspective.h"
#include "ri.h"

namespace {

constexpr RtInt kXRes = 200;
constexpr RtInt kYRes = 100;
constexpr RtFloat kTolerance = 1e-4f;

bool near(RtFloat a, RtFloat b, RtFloat tol = kTolerance) { return std::fabs(a - b) <= tol; }

GMANOptions::ScreenWindowStruct squareWindow() {
  auto sw = GMANOptions::ScreenWindowStruct();
  sw.left = -1.0;
  sw.right = 1.0;
  sw.bottom = -1.0;
  sw.top = 1.0;
  return sw;
}

// Translation plus a rotation off the view axis -- see the file
// comment for why identity or a z-only rotation would not do.
GMANMatrix4 nonIdentityWorldToCamera() {
  auto m = GMANMatrix4();
  const auto axis = gman::normalized(GMANVector(1.0, 0.3, 0.0)).value();
  m = m * gman::rot<RtFloat>(0.4, axis.getX(), axis.getY(), axis.getZ());
  m = m * gman::trans<RtFloat>(2.0, -1.5, 4.0);
  return m;
}

// ---- check 1: the centre pixel looks down the view axis ----
void testPerspectiveCentreLooksDownAxis() {
  auto vs = gman::VSPerspective(kXRes, kYRes, squareWindow(), nonIdentityWorldToCamera(), 90.0, 1.0, 100.0);

  auto centre = vs.cameraRay(kXRes / 2.0, kYRes / 2.0);
  check(near(centre.getDirection().getX(), 0.0) && near(centre.getDirection().getY(), 0.0) &&
            near(centre.getDirection().getZ(), 1.0),
        "perspective: the centre pixel's camera-space direction is (0,0,1)");
}

// ---- check 2: the corners match the screen window ----
void testPerspectiveCornersMatchScreenWindow() {
  auto vs = gman::VSPerspective(kXRes, kYRes, squareWindow(), nonIdentityWorldToCamera(), 90.0, 1.0, 100.0);

  RtFloat const corners[4][2] = {
      {0.0, 0.0}, {(RtFloat)kXRes, 0.0}, {0.0, (RtFloat)kYRes}, {(RtFloat)kXRes, (RtFloat)kYRes}};
  for (auto const& corner : corners) {
    auto sx = corner[0];
    auto sy = corner[1];
    vs.rasterToScreen(sx, sy);
    auto expected = GMANVector(sx, sy, 1.0);
    expected = gman::normalized(expected).value_or(expected);

    auto ray = vs.cameraRay(corner[0], corner[1]);
    check(near(ray.getDirection().getX(), expected.getX()) && near(ray.getDirection().getY(), expected.getY()) &&
              near(ray.getDirection().getZ(), expected.getZ()),
          "perspective: a raster corner's camera-space direction is the normalized screen-space "
          "point rasterToScreen maps it to");
  }
}

// ---- check 3: orthographic rays are parallel ----
void testOrthographicRaysAreParallel() {
  auto vs = gman::VSOrthographic(kXRes, kYRes, squareWindow(), nonIdentityWorldToCamera(), 1.0, 100.0);

  RtFloat const points[5][2] = {{(RtFloat)kXRes / 2.0f, (RtFloat)kYRes / 2.0f},
                                {0.0, 0.0},
                                {(RtFloat)kXRes, 0.0},
                                {0.0, (RtFloat)kYRes},
                                {(RtFloat)kXRes, (RtFloat)kYRes}};
  for (auto const& point : points) {
    auto sx = point[0];
    auto sy = point[1];
    vs.rasterToScreen(sx, sy);

    auto ray = vs.cameraRay(point[0], point[1]);
    check(near(ray.getDirection().getX(), 0.0) && near(ray.getDirection().getY(), 0.0) &&
              near(ray.getDirection().getZ(), 1.0),
          "orthographic: every camera-space direction is (0,0,1)");
    check(near(ray.getOrigin().getX(), sx) && near(ray.getOrigin().getY(), sy) && near(ray.getOrigin().getZ(), 0.0),
          "orthographic: the camera-space origin spans the screen window");
  }
}

// ---- check 4: the world-space ray is the camera-space ray transformed ----
void testWorldRayIsCameraRayTransformed() {
  auto vs = gman::VSPerspective(kXRes, kYRes, squareWindow(), nonIdentityWorldToCamera(), 90.0, 1.0, 100.0);

  const auto x = RtFloat{137.0};
  const auto y = RtFloat{63.0};
  auto cam = vs.cameraRay(x, y);
  auto world = vs.ray(x, y);

  // Independently derive the expected world-space ray from cameraRay's
  // own output: getCameraToWorld() applied to the origin as a point, and
  // to origin+direction as a point, taking the difference for a
  // translation-free direction. This is the transform ray() is
  // responsible for, not cameraRay's own arithmetic (checks 1-3).
  const auto origin = cam.getOrigin();
  const auto through = cam.pointAt(1.0);
  RtFloat srcOrigin[] = {origin.getX(), origin.getY(), origin.getZ()};
  RtFloat srcThrough[] = {through.getX(), through.getY(), through.getZ()};
  RtFloat dstOrigin[3], dstThrough[3];
  auto c2w = vs.getCameraToWorld();
  c2w.p3m(1, srcOrigin, dstOrigin);
  c2w.p3m(1, srcThrough, dstThrough);
  const auto expectedOrigin = GMANPoint(dstOrigin[0], dstOrigin[1], dstOrigin[2]);
  auto expectedDirection = GMANVector(expectedOrigin, GMANPoint(dstThrough[0], dstThrough[1], dstThrough[2]));
  expectedDirection = gman::normalized(expectedDirection).value_or(expectedDirection);

  check(near(world.getOrigin().getX(), expectedOrigin.getX()) &&
            near(world.getOrigin().getY(), expectedOrigin.getY()) &&
            near(world.getOrigin().getZ(), expectedOrigin.getZ()),
        "world ray: origin is the camera-space origin carried through getCameraToWorld() as a point");
  check(near(world.getDirection().getX(), expectedDirection.getX()) &&
            near(world.getDirection().getY(), expectedDirection.getY()) &&
            near(world.getDirection().getZ(), expectedDirection.getZ()),
        "world ray: direction is the camera-space direction carried through getCameraToWorld() "
        "as a vector -- translation-free");
}

// ---- check 5: the interval defaults ----
void testIntervalDefaults() {
  auto persp = gman::VSPerspective(kXRes, kYRes, squareWindow(), nonIdentityWorldToCamera(), 90.0, 1.0, 100.0);
  auto ortho = gman::VSOrthographic(kXRes, kYRes, squareWindow(), nonIdentityWorldToCamera(), 1.0, 100.0);

  auto perspCam = persp.cameraRay(10.0, 10.0);
  auto perspWorld = persp.ray(10.0, 10.0);
  auto orthoCam = ortho.cameraRay(10.0, 10.0);
  auto orthoWorld = ortho.ray(10.0, 10.0);

  check(perspCam.getTMin() == RI_EPSILON && perspCam.getTMax() == RI_INFINITY,
        "interval defaults: a perspective camera-space ray carries [RI_EPSILON, RI_INFINITY]");
  check(perspWorld.getTMin() == RI_EPSILON && perspWorld.getTMax() == RI_INFINITY,
        "interval defaults: a perspective world-space ray carries [RI_EPSILON, RI_INFINITY]");
  check(orthoCam.getTMin() == RI_EPSILON && orthoCam.getTMax() == RI_INFINITY,
        "interval defaults: an orthographic camera-space ray carries [RI_EPSILON, RI_INFINITY]");
  check(orthoWorld.getTMin() == RI_EPSILON && orthoWorld.getTMax() == RI_INFINITY,
        "interval defaults: an orthographic world-space ray carries [RI_EPSILON, RI_INFINITY]");
}

// ---- check 6: a non-90 fov scales the ray's direction ----
// fov=60, where tan(30deg) != 1, so a dropped fov term (the ray built
// straight from the screen point, as if fov were always 90) reads as a
// wrong direction rather than passing by coincidence -- see the file
// comment.
void testFovScalesDirection() {
  const auto fov = RtFloat{60.0};
  auto vs = gman::VSPerspective(kXRes, kYRes, squareWindow(), nonIdentityWorldToCamera(), fov, 1.0, 100.0);

  auto sx = (RtFloat)kXRes;
  auto sy = (RtFloat)kYRes / 2.0f; // an edge point, not the centre (unscaled there too)
  vs.rasterToScreen(sx, sy);

  const auto tanHalfFov = (RtFloat)std::tan(fov / 2.0 * std::numbers::pi / 180.0);
  auto expected = GMANVector(sx * tanHalfFov, sy * tanHalfFov, 1.0);
  expected = gman::normalized(expected).value_or(expected);

  auto ray = vs.cameraRay((RtFloat)kXRes, (RtFloat)kYRes / 2.0f);
  check(near(ray.getDirection().getX(), expected.getX()) && near(ray.getDirection().getY(), expected.getY()) &&
            near(ray.getDirection().getZ(), expected.getZ()),
        "perspective: a non-90 fov's camera-space direction is the screen point scaled by "
        "tan(fov/2), not the raw screen coordinate");
}

} // namespace

int main() {
  testPerspectiveCentreLooksDownAxis();
  testPerspectiveCornersMatchScreenWindow();
  testOrthographicRaysAreParallel();
  testWorldRayIsCameraRayTransformed();
  testIntervalDefaults();
  testFovScalesDirection();

  return checkSummary("the camera-space and world-space rays agree");
}
