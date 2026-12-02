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
 * R5c review proof: every quadric intersector places a hit on its own
 * implicit surface and on its own ray at any origin distance, R5c's
 * torus pattern applied to the sphere, cylinder, cone, paraboloid, the
 * hyperboloid's two branches (a spanning segment and a flat annulus) and
 * the disk. A viewpoint at distance D fires a ray from a surface point
 * back at a target just inside the shape; the first crossing must be
 * that surface point, whether D is 5, 1e4 or 1e6.
 */

#include <algorithm>
#include <cmath>
#include <format>
#include <string>

#include "check.h"
#include "gmanray.h"
#include "gmanraycone.h"
#include "gmanraycylinder.h"
#include "gmanraydisk.h"
#include "gmanrayhyperboloid.h"
#include "gmanrayparaboloid.h"
#include "gmanraysphere.h"

namespace {

struct SweepResult {
  int hits = 0;
  int total = 0;
  double worstResidual = 0.0;
  double worstOnRay = 0.0;
};

// Scores a hit against residual (the implicit surface equation) and against
// the ray itself, both in double. GMANRay normalizes direction to float
// precision only, so dirSq sits a few ULPs off 1 -- dividing the projection
// by it (rather than assuming a unit direction) keeps that deficit from
// scaling up by the origin's own magnitude and forging a residual of its
// own.
template <typename Residual>
void recordHit(SweepResult& result, GMANRay const& ray, GMANHit const& hit, Residual residual) {
  ++result.hits;

  const auto res = std::fabs(residual(hit.point));
  result.worstResidual = std::max(result.worstResidual, res);

  const auto ox = (double)ray.getOrigin().getX();
  const auto oy = (double)ray.getOrigin().getY();
  const auto oz = (double)ray.getOrigin().getZ();
  const auto dx = (double)ray.getDirection().getX();
  const auto dy = (double)ray.getDirection().getY();
  const auto dz = (double)ray.getDirection().getZ();
  const auto rayDirSq = dx * dx + dy * dy + dz * dz;
  const auto px = (double)hit.point.getX() - ox;
  const auto py = (double)hit.point.getY() - oy;
  const auto pz = (double)hit.point.getZ() - oz;
  const auto proj = (px * dx + py * dy + pz * dz) / rayDirSq;
  const auto rx = px - proj * dx;
  const auto ry = py - proj * dy;
  const auto rz = pz - proj * dz;
  result.worstOnRay = std::max(result.worstOnRay, std::sqrt(rx * rx + ry * ry + rz * rz));
}

// A 16x16 grid of (u, v) cell centres over [0.1, 0.9]^2, kept 10% off every
// edge: at D == 1e6 a float ray direction resolves only about 0.06 across a
// unit shape, and an edge target would put the surface point's own tangent
// plane out of the grazing ray's reach. For each target, a ray starts at
// the surface point plus D * n (n the unit outward normal) and aims at the
// surface point moved 1% of the shape's scale along -n, so its first
// crossing is the surface point itself or an earlier sheet.
template <typename Shape, typename Residual>
SweepResult sweepShape(Shape& shape, double scale, double D, Residual residual) {
  SweepResult result;
  constexpr int kGrid = 16;
  constexpr double kLo = 0.1, kHi = 0.9;

  for (auto i = 0; i < kGrid; ++i) {
    for (auto j = 0; j < kGrid; ++j) {
      const auto u = kLo + (kHi - kLo) * (i + 0.5) / kGrid;
      const auto v = kLo + (kHi - kLo) * (j + 0.5) / kGrid;

      const auto surface = shape.getLocation(u, v);
      auto normal = shape.getNormal(u, v);
      normal = gman::normalized(normal).value_or(normal);

      const auto target = GMANPoint(surface.getX() - (RtFloat)(0.01 * scale) * normal.getX(),
                                    surface.getY() - (RtFloat)(0.01 * scale) * normal.getY(),
                                    surface.getZ() - (RtFloat)(0.01 * scale) * normal.getZ());
      const auto origin =
          GMANPoint(surface.getX() + (RtFloat)(D * normal.getX()), surface.getY() + (RtFloat)(D * normal.getY()),
                    surface.getZ() + (RtFloat)(D * normal.getZ()));
      const auto direction = GMANVector(origin, target);
      const auto ray = GMANRay(origin, direction);
      auto hit = GMANHit();

      ++result.total;
      if (!shape.intersect(ray, hit))
        continue;
      recordHit(result, ray, hit, residual);
    }
  }
  return result;
}

// The oblique companion to sweepShape, for a plane surface (the disk, the
// flat annulus): a normal-aligned ray leaves a plane's x and y exact, since
// its own normal is the z-axis, so this sweep instead needs a ray that
// actually moves x and y, to exercise the intersector's own double t, x
// and y solve. Each ray sits at 45 degrees from the normal, in the target's own
// radial plane (the vertical plane through the axis and the target), on the
// far side of the axis, and aims at the surface point itself -- a plane has
// no inside to aim short of. As it travels from origin to target, the ray
// crosses the axis and moves outward.
template <typename Shape, typename Residual>
SweepResult sweepShapePlaneOblique(Shape& shape, double D, Residual residual) {
  SweepResult result;
  constexpr int kGrid = 16;
  constexpr double kLo = 0.1, kHi = 0.9;
  constexpr double kCos45 = 0.70710678118654752;

  for (auto i = 0; i < kGrid; ++i) {
    for (auto j = 0; j < kGrid; ++j) {
      const auto u = kLo + (kHi - kLo) * (i + 0.5) / kGrid;
      const auto v = kLo + (kHi - kLo) * (j + 0.5) / kGrid;

      const auto surface = shape.getLocation(u, v);
      auto normal = shape.getNormal(u, v);
      normal = gman::normalized(normal).value_or(normal);

      const auto sx = double{surface.getX()};
      const auto sy = double{surface.getY()};
      const auto radialLen = std::sqrt((double)sx * sx + (double)sy * sy);
      const auto radialX = (double)sx / radialLen;
      const auto radialY = (double)sy / radialLen;

      const auto origin = GMANPoint(surface.getX() + (RtFloat)(D * kCos45 * (normal.getX() - radialX)),
                                    surface.getY() + (RtFloat)(D * kCos45 * (normal.getY() - radialY)),
                                    surface.getZ() + (RtFloat)(D * kCos45 * normal.getZ()));
      const auto direction = GMANVector(origin, surface);
      const auto ray = GMANRay(origin, direction);
      auto hit = GMANHit();

      ++result.total;
      if (!shape.intersect(ray, hit))
        continue;
      recordHit(result, ray, hit, residual);
    }
  }
  return result;
}

void checkSweep(char const* surfaceName, double D, SweepResult const& r, double minFractionAt1e6 = 0.95) {
  const auto minFraction = (D >= 1e6) ? minFractionAt1e6 : 1.0;
  const auto minHits = (int)std::ceil(minFraction * r.total);
  const auto label = std::string(surfaceName) + ", D == " + std::format("{:g}", D);
  const auto hits = std::to_string(r.hits) + "/" + std::to_string(r.total) + " rays hit";

  check(r.hits >= minHits, label + ": " + hits + ", worst residual " + std::format("{:.3e}", r.worstResidual) +
                               ", worst on-ray distance " + std::format("{:.3e}", r.worstOnRay));
  check(r.worstResidual <= 1e-5, label + ": " + hits + ", worst implicit residual " +
                                     std::format("{:.3e}", r.worstResidual) + " is within 1e-5 of zero");
  check(r.worstOnRay <= 1e-5, label + ": " + hits + ", worst residual " + std::format("{:.3e}", r.worstResidual) +
                                  ", worst on-ray distance " + std::format("{:.3e}", r.worstOnRay) + " is within 1e-5");
}

void testSphere() {
  auto sphere = GMANRaySphere(1.0, -1.0, 1.0, 360.0, GMANParameterList());
  auto const residual = [](GMANPoint const& p) {
    const auto x = double{p.getX()};
    const auto y = double{p.getY()};
    const auto z = double{p.getZ()};
    return x * x + y * y + z * z - 1.0;
  };
  for (double const D : {5.0, 1e4, 1e6})
    checkSweep("sphere", D, sweepShape(sphere, 1.0, D, residual));
}

void testCylinder() {
  auto cylinder = GMANRayCylinder(1.0, -1.0, 1.0, 360.0, GMANParameterList());
  auto const residual = [](GMANPoint const& p) {
    const auto x = double{p.getX()};
    const auto y = double{p.getY()};
    return x * x + y * y - 1.0;
  };
  for (double const D : {5.0, 1e4, 1e6})
    checkSweep("cylinder", D, sweepShape(cylinder, 1.0, D, residual));
}

void testCone() {
  const auto height = 1.0;
  const auto radius = 1.0;
  auto cone = GMANRayCone(height, radius, 360.0, GMANParameterList());
  auto const residual = [=](GMANPoint const& p) {
    const auto x = double{p.getX()};
    const auto y = double{p.getY()};
    const auto z = double{p.getZ()};
    const auto r = radius * (1.0 - z / height);
    return x * x + y * y - r * r;
  };
  for (double const D : {5.0, 1e4, 1e6})
    checkSweep("cone", D, sweepShape(cone, 1.0, D, residual));
}

void testParaboloid() {
  const auto rmax = 1.0;
  const auto zmin = 0.0;
  const auto zmax = 1.0;
  auto paraboloid = GMANRayParaboloid(rmax, zmin, zmax, 360.0, GMANParameterList());
  const auto k = rmax * rmax / (zmax * (zmax - zmin));
  auto const residual = [=](GMANPoint const& p) {
    const auto x = double{p.getX()};
    const auto y = double{p.getY()};
    const auto z = double{p.getZ()};
    return x * x + y * y - k * (z - zmin);
  };
  for (double const D : {5.0, 1e4, 1e6})
    checkSweep("paraboloid", D, sweepShape(paraboloid, 1.0, D, residual));
}

void testHyperboloidSpanning() {
  RtPoint p1 = {1.0, 0.0, -1.0};
  RtPoint p2 = {0.0, 1.0, 1.0};
  auto hyperboloid = GMANRayHyperboloid(p1, p2, 360.0, GMANParameterList());

  const auto dxSeg = static_cast<double>(p2[0] - p1[0]);
  const auto dySeg = static_cast<double>(p2[1] - p1[1]);
  const auto dzSeg = static_cast<double>(p2[2] - p1[2]);
  const auto p0sq = static_cast<double>(p1[0] * p1[0] + p1[1] * p1[1]);
  const auto pDot = static_cast<double>(p1[0] * dxSeg + p1[1] * dySeg);
  const auto dSq = static_cast<double>(dxSeg * dxSeg + dySeg * dySeg);
  const auto z1 = static_cast<double>(p1[2]);
  auto const residual = [=](GMANPoint const& p) {
    const auto x = double{p.getX()};
    const auto y = double{p.getY()};
    const auto z = double{p.getZ()};
    const auto v = (z - z1) / dzSeg;
    const auto r2 = p0sq + 2.0 * pDot * v + dSq * v * v;
    return x * x + y * y - r2;
  };
  for (double const D : {5.0, 1e4, 1e6})
    checkSweep("spanning hyperboloid", D, sweepShape(hyperboloid, 1.0, D, residual));
}

// The disk sits at a non-dyadic height: at a dyadic height, an axis-
// aligned ray does exact float arithmetic, and an intersector that solves
// t, x or y in float instead of double would pass this sweep vacuously.
void testDisk() {
  const auto height = 0.3;
  const auto radius = 1.0;
  auto disk = GMANRayDisk(height, radius, 360.0, GMANParameterList());
  auto const residual = [=](GMANPoint const& p) { return (double)p.getZ() - height; };
  for (double const D : {5.0, 1e4, 1e6})
    checkSweep("disk", D, sweepShape(disk, 1.0, D, residual));
}

// A normal-aligned ray leaves the disk's own x and y exact, since its
// normal is the z-axis; the oblique sweep exercises the intersector's
// double t, x and y instead.
void testDiskOblique() {
  const auto height = 0.3;
  const auto radius = 1.0;
  auto disk = GMANRayDisk(height, radius, 360.0, GMANParameterList());
  auto const residual = [=](GMANPoint const& p) { return (double)p.getZ() - height; };
  for (double const D : {5.0, 1e4, 1e6})
    checkSweep("disk oblique", D, sweepShapePlaneOblique(disk, D, residual), 0.90);
}

// A flat annulus (point1.z == point2.z, the same non-dyadic height as the
// disk above): the wedge is a spiral sector since phi(v) varies with v,
// exercising the flat branch's own v-root solve instead of the disk's
// direct radius check.
void testFlatAnnulus() {
  RtPoint p1 = {1.0, 0.0, 0.3};
  RtPoint p2 = {0.2, 0.4, 0.3};
  auto flatAnnulus = GMANRayHyperboloid(p1, p2, 360.0, GMANParameterList());
  const auto z1 = static_cast<double>(p1[2]);
  auto const residual = [=](GMANPoint const& p) { return (double)p.getZ() - z1; };
  for (double const D : {5.0, 1e4, 1e6})
    checkSweep("flat annulus", D, sweepShape(flatAnnulus, 1.0, D, residual));
}

// The flat annulus's own case of the same normal-aligned-ray blind spot;
// see testDiskOblique's comment.
void testFlatAnnulusOblique() {
  RtPoint p1 = {1.0, 0.0, 0.3};
  RtPoint p2 = {0.2, 0.4, 0.3};
  auto flatAnnulus = GMANRayHyperboloid(p1, p2, 360.0, GMANParameterList());
  const auto z1 = static_cast<double>(p1[2]);
  auto const residual = [=](GMANPoint const& p) { return (double)p.getZ() - z1; };
  for (double const D : {5.0, 1e4, 1e6})
    checkSweep("flat annulus oblique", D, sweepShapePlaneOblique(flatAnnulus, D, residual), 0.90);
}

} // namespace

int main() {
  testSphere();
  testCylinder();
  testCone();
  testParaboloid();
  testHyperboloidSpanning();
  testDisk();
  testDiskOblique();
  testFlatAnnulus();
  testFlatAnnulusOblique();

  return checkSummary("Every quadric intersector's hit sits on its implicit surface and its own ray");
}
