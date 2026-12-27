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
 * GMANSphere's and GMANDisk's own area() and samplePoint(): a closed-form
 * area matching the analytic formula and an independent finite-difference
 * quadrature of the Jacobian; a uniform-by-area sampler proven by binned
 * histograms; a degenerate primitive documented as ineligible; and the
 * sampled normal. A negative thetamax has the area of its magnitude, draws the
 * other way about z and turns its normal over. Also a polygon mesh's emission
 * through gman::emitters and gman::samplePoint: its area, a uniform draw by
 * area, the choice of a fan triangle, the draw's normal and the meshes
 * ineligible to emit.
 */

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <numbers>
#include <optional>
#include <utility>
#include <vector>

#include "check.h"
#include "gmancolor.h"
#include "gmanemitter.h"
#include "gmanmath.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanprimitives.h"
#include "gmanraydisk.h"
#include "gmanraysphere.h"
#include "gmansampling.h"
#include "gmanshading.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "ri.h"
#include "samplingstats.h"
#include "taggedmesh.h"

namespace {

using namespace taggedmesh;

constexpr std::uint32_t kSeed = 0x51ed270bu;
constexpr std::uint32_t kMeshDraws = 1u << 16;
constexpr int kMeshBinsPerSide = 8;

// Builds a one-primitive world tagging shape as an area light and returns
// gman::emitters' own count for it -- the eligibility gman::emitters itself
// applies, not a copy of it.
template <class Shape> std::size_t emittedCount(gman::Owned<Shape> shape) {
  auto light = GMANLight(GMAN_LIGHT_AREA, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(), GMANVector());
  auto appearance = gman::Appearance();
  appearance.areaLight = &light;
  shape->setAppearance(appearance);

  auto builder = gman::WorldBuilder();
  builder.add(std::move(shape));
  const auto world = std::move(builder).freeze();
  return gman::emitters(world).size();
}

// Central-difference |dP/du x dP/dv| at (u, v), step h -- an
// implementation of the Jacobian independent of area()'s own closed form.
template <class Parametric> double jacobianAt(Parametric& shape, double u, double v, double h) {
  const auto pu1 = shape.getLocation(u + h, v);
  const auto pu0 = shape.getLocation(u - h, v);
  const auto pv1 = shape.getLocation(u, v + h);
  const auto pv0 = shape.getLocation(u, v - h);

  const auto dpdu = GMANVector((pu1.getX() - pu0.getX()) / (2.0 * h), (pu1.getY() - pu0.getY()) / (2.0 * h),
                               (pu1.getZ() - pu0.getZ()) / (2.0 * h));
  const auto dpdv = GMANVector((pv1.getX() - pv0.getX()) / (2.0 * h), (pv1.getY() - pv0.getY()) / (2.0 * h),
                               (pv1.getZ() - pv0.getZ()) / (2.0 * h));
  const auto cross = dpdu.cross(dpdv);
  return std::sqrt(cross.dot(cross));
}

// The midpoint-rule quadrature of the Jacobian over the unit square, at an
// n x n grid -- the "converges to the analytic value" proof for a partial
// shape, independent of area()'s own formula.
template <class Parametric> double quadratureArea(Parametric& shape, int n) {
  constexpr double kStep = 1.0 / 1024.0;
  auto sum = 0.0;
  for (auto j = 0; j < n; ++j) {
    const auto v = ((double)j + 0.5) / (double)n;
    for (auto i = 0; i < n; ++i) {
      const auto u = ((double)i + 0.5) / (double)n;
      sum += jacobianAt(shape, u, v, kStep);
    }
  }
  return sum / ((double)n * (double)n);
}

// Closed-form area.
void testAreaClosedForm() {
  auto fullSphere = GMANSphere(2.0f, -2.0f, 2.0f, 360.0f, GMANParameterList());
  const auto expectedFullSphere = 4.0 * std::numbers::pi * 2.0 * 2.0;
  check(std::fabs(fullSphere.area() - expectedFullSphere) < 1e-5,
        "area: a full sphere's area is within 1e-5 of 4*pi*radius^2");

  auto zone = GMANSphere(2.0f, -1.0f, 1.0f, 180.0f, GMANParameterList());
  const auto expectedZone = 2.0 * (1.0 - (-1.0)) * std::numbers::pi;
  check(std::fabs(zone.area() - expectedZone) < 1e-5, "area: a zone's area is exactly radius*(zmax-zmin)*pi");

  auto fullDisk = GMANDisk(0.0f, 3.0f, 360.0f, GMANParameterList());
  const auto expectedFullDisk = std::numbers::pi * 3.0 * 3.0;
  check(std::fabs(fullDisk.area() - expectedFullDisk) < 1e-5, "area: a full disk's area is within 1e-5 of pi*radius^2");

  auto halfDisk = GMANDisk(0.0f, 3.0f, 180.0f, GMANParameterList());
  check(std::fabs(halfDisk.area() - expectedFullDisk * 0.5) < 1e-5, "area: a half disk's area is half the full disk's");

  auto backwardZone = GMANSphere(2.0f, -1.0f, 1.0f, -180.0f, GMANParameterList());
  check(std::fabs(backwardZone.area() - expectedZone) < 1e-5,
        "area: a zone of thetamax -180 has the area of one of 180");

  auto backwardDisk = GMANDisk(0.0f, 3.0f, -180.0f, GMANParameterList());
  check(std::fabs(backwardDisk.area() - expectedFullDisk * 0.5) < 1e-5,
        "area: a disk of thetamax -180 has half the full disk's area");
}

// The thetamax clamp in area(): a value above 360 degrees reads as a full
// sweep.
void testThetaMaxAreaClamp() {
  auto sphere = GMANSphere(1.0f, -1.0f, 1.0f, 720.0f, GMANParameterList());
  const auto expectedSphere = 4.0 * std::numbers::pi;
  check(std::fabs(sphere.area() - expectedSphere) / expectedSphere < 1e-5,
        "thetamax clamp: a sphere at thetamax 720 still reads area 4*pi");

  auto disk = GMANDisk(0.0f, 1.0f, 720.0f, GMANParameterList());
  const auto expectedDisk = std::numbers::pi;
  check(std::fabs(disk.area() - expectedDisk) / expectedDisk < 1e-5,
        "thetamax clamp: a unit disk at thetamax 720 still reads area pi");

  auto backwardSphere = GMANSphere(1.0f, -1.0f, 1.0f, -720.0f, GMANParameterList());
  check(std::fabs(backwardSphere.area() - expectedSphere) / expectedSphere < 1e-5,
        "thetamax clamp: a sphere at thetamax -720 still reads area 4*pi");

  auto backwardDisk = GMANDisk(0.0f, 1.0f, -720.0f, GMANParameterList());
  check(std::fabs(backwardDisk.area() - expectedDisk) / expectedDisk < 1e-5,
        "thetamax clamp: a unit disk at thetamax -720 still reads area pi");
}

// The thetamax clamp in samplePoint(): a raw 720 still wraps the circle
// exactly twice and so still draws uniformly, hiding a missing clamp; 540
// does not -- a raw 540 puts two thirds of its draws in the first half of
// the circle, while the clamped value (360) draws four equal quadrants.
void testThetaMaxSampleClamp(RtFloat thetamax) {
  constexpr std::uint32_t kDraws = 1u << 16;
  constexpr int kBins = 4;
  const auto expectedPerBin = (double)kDraws / (double)kBins;
  const auto sigma = std::sqrt(expectedPerBin * (1.0 - 1.0 / (double)kBins));

  auto azimuthBin = [](GMANPoint const& p) {
    auto theta = std::atan2((double)p.getY(), (double)p.getX());
    if (theta < 0.0) {
      theta += 2.0 * std::numbers::pi;
    }
    auto bin = (int)(theta / (2.0 * std::numbers::pi) * kBins);
    return bin < 0 ? 0 : (bin >= kBins ? kBins - 1 : bin);
  };

  auto sphere = GMANSphere(2.0f, -2.0f, 2.0f, thetamax, GMANParameterList());
  auto sphereBins = std::vector<std::uint32_t>(kBins, 0);
  for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
    const auto uv = gman::sample2D(kSeed, 4, 0, i, kDraws, 0u);
    auto normal = GMANVector();
    const auto p = sphere.samplePoint(uv.u1, uv.u2, normal);
    ++sphereBins[azimuthBin(p)];
  }
  auto sphereBinsOk = true;
  for (auto b = 0; b < kBins; ++b) {
    if (std::fabs((double)sphereBins[b] - expectedPerBin) > 5.0 * sigma) {
      sphereBinsOk = false;
    }
  }
  const auto sweep = std::to_string((int)thetamax);
  check(sphereBinsOk,
        "thetamax clamp: a sphere at thetamax " + sweep + " draws four equal azimuth bins, each within 5 sigma of N/4");

  auto disk = GMANDisk(0.0f, 3.0f, thetamax, GMANParameterList());
  auto diskBins = std::vector<std::uint32_t>(kBins, 0);
  for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
    const auto uv = gman::sample2D(kSeed, 5, 0, i, kDraws, 0u);
    auto normal = GMANVector();
    const auto p = disk.samplePoint(uv.u1, uv.u2, normal);
    ++diskBins[azimuthBin(p)];
  }
  auto diskBinsOk = true;
  for (auto b = 0; b < kBins; ++b) {
    if (std::fabs((double)diskBins[b] - expectedPerBin) > 5.0 * sigma) {
      diskBinsOk = false;
    }
  }
  check(diskBinsOk,
        "thetamax clamp: a disk at thetamax " + sweep + " draws four equal azimuth bins, each within 5 sigma of N/4");
}

// An independent quadrature cross-check on the zone and half disk.
void testQuadratureCrossCheck() {
  constexpr int kGrid = 512;

  auto zone = GMANSphere(2.0f, -1.0f, 1.0f, 180.0f, GMANParameterList());
  const auto quadZone = quadratureArea(zone, kGrid);
  const auto relZone = std::fabs(quadZone - zone.area()) / zone.area();
  std::printf("quadrature: zone area %.6f vs closed form %.6f (%.2e relative)\n", quadZone, zone.area(), relZone);
  check(relZone < 1e-3, "quadrature: the zone's quadrature area is within 1e-3 relative of area()");

  auto halfDisk = GMANDisk(0.0f, 3.0f, 180.0f, GMANParameterList());
  const auto quadHalfDisk = quadratureArea(halfDisk, kGrid);
  const auto relHalfDisk = std::fabs(quadHalfDisk - halfDisk.area()) / halfDisk.area();
  std::printf("quadrature: half disk area %.6f vs closed form %.6f (%.2e relative)\n", quadHalfDisk, halfDisk.area(),
              relHalfDisk);
  check(relHalfDisk < 1e-3, "quadrature: the half disk's quadrature area is within 1e-3 relative of area()");
}

// The azimuth of p from the +x axis, in [0, 2 pi), measured the way thetamax
// turns.
double sweptAzimuth(GMANPoint const& p, double thetamax) {
  const auto direction = thetamax < 0.0 ? -1.0 : 1.0;
  auto theta = std::atan2(direction * (double)p.getY(), (double)p.getX());
  if (theta < 0.0) {
    theta += 2.0 * std::numbers::pi;
  }
  return theta;
}

// Uniform by area, proven by a 16-bin histogram against the binomial
// standard deviation.
void testUniformByArea(RtFloat thetamax) {
  constexpr std::uint32_t kDraws = 1u << 16;
  constexpr int kBins = 16;
  const auto thetaMaxRadians = std::fabs((double)thetamax) / 360.0 * 2.0 * std::numbers::pi;
  const auto sweep = std::to_string((int)thetamax);
  const auto expectedPerBin = (double)kDraws / (double)kBins;
  const auto sigma = std::sqrt(expectedPerBin * (1.0 - 1.0 / (double)kBins));
  auto binOf = [](double t) {
    auto bin = (int)(t * kBins);
    return bin < 0 ? 0 : (bin >= kBins ? kBins - 1 : bin);
  };
  auto evenly = [expectedPerBin, sigma](std::vector<std::uint32_t> const& bins) {
    return std::ranges::all_of(bins, [expectedPerBin, sigma](std::uint32_t count) {
      return std::fabs((double)count - expectedPerBin) <= 5.0 * sigma;
    });
  };

  auto zone = GMANSphere(2.0f, -1.0f, 1.0f, thetamax, GMANParameterList());
  auto zBins = std::vector<std::uint32_t>(kBins, 0);
  auto zoneThetaBins = std::vector<std::uint32_t>(kBins, 0);
  for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
    const auto uv = gman::sample2D(kSeed, 0, 0, i, kDraws, 0u);
    auto normal = GMANVector();
    const auto p = zone.samplePoint(uv.u1, uv.u2, normal);
    ++zBins[binOf(((double)p.getZ() - (-1.0)) / (1.0 - (-1.0)))];
    ++zoneThetaBins[binOf(sweptAzimuth(p, thetamax) / thetaMaxRadians)];
  }
  check(evenly(zBins), "uniform by area: the " + sweep + " zone's 16 z-bins are each within 5 sigma of N/16");
  check(evenly(zoneThetaBins),
        "uniform by area: the " + sweep + " zone's 16 theta-bins are each within 5 sigma of N/16");

  // The half disk's own draws feed two independent histograms: theta,
  // uniform on [0, thetaMax) regardless of radius, and r^2, uniform on
  // [0, radius^2] under an area-uniform draw (the identity
  // r = radius * sqrt(u1) itself rests on) -- theta alone leaves that
  // identity untested, since a bug confined to the radial draw changes no
  // angle.
  auto halfDisk = GMANDisk(0.0f, 3.0f, thetamax, GMANParameterList());
  const auto diskRadius = 3.0;
  auto thetaBins = std::vector<std::uint32_t>(kBins, 0);
  auto rSquaredBins = std::vector<std::uint32_t>(kBins, 0);
  for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
    const auto uv = gman::sample2D(kSeed, 1, 0, i, kDraws, 0u);
    auto normal = GMANVector();
    const auto p = halfDisk.samplePoint(uv.u1, uv.u2, normal);
    ++thetaBins[binOf(sweptAzimuth(p, thetamax) / thetaMaxRadians)];

    const auto rSquared = (double)p.getX() * (double)p.getX() + (double)p.getY() * (double)p.getY();
    ++rSquaredBins[binOf(rSquared / (diskRadius * diskRadius))];
  }
  check(evenly(thetaBins), "uniform by area: the " + sweep + " disk's 16 theta-bins are each within 5 sigma of N/16");
  check(evenly(rSquaredBins), "uniform by area: the " + sweep + " disk's 16 r^2-bins are each within 5 sigma of N/16");
}

// Degenerate primitives are ineligible for gman::emitters: a non-positive radius,
// an empty or reversed z range, a z range reaching outside the sphere's own
// surface, or a thetamax of zero or NaN, for both a sphere and a disk.
void testDegeneratePrimitives() {
  check(emittedCount(gman::make<GMANRaySphere>(0.0f, -1.0f, 1.0f, 360.0f, GMANParameterList())) == 0,
        "degenerate: sphere radius 0 is ineligible");
  check(emittedCount(gman::make<GMANRaySphere>(2.0f, 1.0f, -1.0f, 360.0f, GMANParameterList())) == 0,
        "degenerate: sphere zmax <= zmin is ineligible");
  check(emittedCount(gman::make<GMANRaySphere>(2.0f, -1.0f, 3.0f, 360.0f, GMANParameterList())) == 0,
        "degenerate: sphere abs(zmax) > radius is ineligible");
  check(emittedCount(gman::make<GMANRaySphere>(2.0f, -3.0f, 1.0f, 360.0f, GMANParameterList())) == 0,
        "degenerate: sphere abs(zmin) > radius is ineligible");
  check(emittedCount(gman::make<GMANRaySphere>(2.0f, -1.0f, 1.0f, 0.0f, GMANParameterList())) == 0,
        "degenerate: sphere thetamax 0 is ineligible");
  check(emittedCount(gman::make<GMANRaySphere>(2.0f, -1.0f, 1.0f, -10.0f, GMANParameterList())) == 1,
        "degenerate: a negative sphere thetamax is eligible");
  check(emittedCount(gman::make<GMANRaySphere>(2.0f, -2.0f, 2.0f, 360.0f, GMANParameterList())) == 1,
        "degenerate: a full sphere stays eligible, as a control");

  check(emittedCount(gman::make<GMANRayDisk>(0.0f, 0.0f, 360.0f, GMANParameterList())) == 0,
        "degenerate: disk radius 0 is ineligible");
  check(emittedCount(gman::make<GMANRayDisk>(0.0f, -1.0f, 360.0f, GMANParameterList())) == 0,
        "degenerate: a negative disk radius is ineligible");
  check(emittedCount(gman::make<GMANRayDisk>(0.0f, 3.0f, 0.0f, GMANParameterList())) == 0,
        "degenerate: disk thetamax 0 is ineligible");
  check(emittedCount(gman::make<GMANRayDisk>(0.0f, 3.0f, -10.0f, GMANParameterList())) == 1,
        "degenerate: a negative disk thetamax is eligible");
  check(emittedCount(gman::make<GMANRayDisk>(0.0f, 3.0f, 360.0f, GMANParameterList())) == 1,
        "degenerate: a full disk stays eligible, as a control");

  const auto nan = std::numeric_limits<RtFloat>::quiet_NaN();
  check(emittedCount(gman::make<GMANRaySphere>(nan, -1.0f, 1.0f, 360.0f, GMANParameterList())) == 0,
        "degenerate: a NaN sphere radius is ineligible");
  check(emittedCount(gman::make<GMANRayDisk>(0.0f, nan, 360.0f, GMANParameterList())) == 0,
        "degenerate: a NaN disk radius is ineligible");
  check(emittedCount(gman::make<GMANRaySphere>(2.0f, -1.0f, 1.0f, nan, GMANParameterList())) == 0,
        "degenerate: a NaN sphere thetamax is ineligible");
  check(emittedCount(gman::make<GMANRayDisk>(0.0f, 3.0f, nan, GMANParameterList())) == 0,
        "degenerate: a NaN disk thetamax is ineligible");
}

// The sampled normal.
void testSampledNormal() {
  constexpr std::uint32_t kDraws = 1u << 8;

  auto fullSphere = GMANSphere(2.0f, -2.0f, 2.0f, 360.0f, GMANParameterList());
  auto sphereNormalOk = true;
  for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
    const auto uv = gman::sample2D(kSeed, 2, 0, i, kDraws, 0u);
    auto normal = GMANVector();
    const auto p = fullSphere.samplePoint(uv.u1, uv.u2, normal);
    auto expected = GMANVector(p.getX(), p.getY(), p.getZ());
    expected = gman::normalized(expected).value_or(expected);
    const auto d = std::fabs((double)normal.dot(expected) - 1.0);
    if (!(d < 1e-6)) {
      sphereNormalOk = false;
    }
  }
  check(sphereNormalOk, "normal: a full sphere's sampled normal is normalize(point) within 1e-6");

  auto fullDisk = GMANDisk(0.0f, 3.0f, 360.0f, GMANParameterList());
  auto diskNormalOk = true;
  for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
    const auto uv = gman::sample2D(kSeed, 3, 0, i, kDraws, 0u);
    auto normal = GMANVector();
    fullDisk.samplePoint(uv.u1, uv.u2, normal);
    if (normal.getX() != 0.0f || normal.getY() != 0.0f || normal.getZ() != 1.0f) {
      diskNormalOk = false;
    }
  }
  check(diskNormalOk, "normal: a full disk's sampled normal is exactly (0, 0, 1) at every draw");

  auto backwardZone = GMANSphere(2.0f, -1.0f, 1.0f, -180.0f, GMANParameterList());
  auto backwardDisk = GMANDisk(0.0f, 3.0f, -180.0f, GMANParameterList());
  auto zoneNormalOk = true;
  auto backwardDiskNormalOk = true;
  for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
    const auto uv = gman::sample2D(kSeed, 11, 0, i, kDraws, 0u);
    auto normal = GMANVector();
    const auto p = backwardZone.samplePoint(uv.u1, uv.u2, normal);
    auto outward = GMANVector(p.getX(), p.getY(), p.getZ());
    outward = gman::normalized(outward).value_or(outward);
    zoneNormalOk = zoneNormalOk && std::fabs((double)normal.dot(outward) + 1.0) < 1e-6;

    backwardDisk.samplePoint(uv.u1, uv.u2, normal);
    backwardDiskNormalOk =
        backwardDiskNormalOk && normal.getX() == 0.0f && normal.getY() == 0.0f && normal.getZ() == -1.0f;
  }
  check(zoneNormalOk, "normal: a zone of thetamax -180 samples -normalize(point) within 1e-6");
  check(backwardDiskNormalOk, "normal: a disk of thetamax -180 samples exactly (0, 0, -1) at every draw");
}

std::size_t meshEmitterCount(std::vector<FaceSpec> const& specs) {
  auto w = MeshWorld(specs);
  return gman::emitters(w.world).size();
}

void testPolygonArea() {
  auto w = MeshWorld({solidFace({GMANPoint(-1.0f, 0.0f, -1.5f), GMANPoint(-1.0f, 0.0f, 1.5f),
                                 GMANPoint(1.0f, 0.0f, 1.5f), GMANPoint(1.0f, 0.0f, -1.5f)})});
  const auto emitter = soleEmitter(w, "polygon area");
  if (!emitter) {
    return;
  }

  constexpr std::uint32_t kDraws = 1u << 8;
  auto areaMatches = true;
  for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
    const auto uv = gman::sample2D(kSeed, 6, 0, i, kDraws, 0u);
    const auto ep = gman::samplePoint(*emitter, uv.u1, uv.u2);
    const auto area = 1.0 / (double)ep.pdf;
    if (!(std::fabs(area - 6.0) / 6.0 < 1e-5)) {
      areaMatches = false;
    }
  }
  check(areaMatches, "polygon area: 1 / pdf of every draw on a 2 x 3 rectangle is 6 within 1e-5 relative");
}

// Whether every draw of emitter lies on the square [-1, 1] in x and z and the
// draws fill an 8 x 8 grid over it, each bin within 5 sigma of N / 64.
bool drawsFillSquareEvenly(gman::Emitter const& emitter, int dim) {
  constexpr int kBins = kMeshBinsPerSide * kMeshBinsPerSide;
  auto bins = std::vector<std::uint32_t>(kBins, 0);
  auto onSquare = true;
  for (auto i = std::uint32_t{0}; i < kMeshDraws; ++i) {
    const auto uv = gman::sample2D(kSeed, dim, 0, i, kMeshDraws, 0u);
    const auto ep = gman::samplePoint(emitter, uv.u1, uv.u2);
    const auto x = static_cast<double>(ep.point.getX());
    const auto z = static_cast<double>(ep.point.getZ());
    if (std::fabs(x) > 1.0 + 1e-5 || std::fabs(z) > 1.0 + 1e-5) {
      onSquare = false;
    }
    const auto column = std::clamp((int)((x + 1.0) / 2.0 * kMeshBinsPerSide), 0, kMeshBinsPerSide - 1);
    const auto row = std::clamp((int)((z + 1.0) / 2.0 * kMeshBinsPerSide), 0, kMeshBinsPerSide - 1);
    ++bins[row * kMeshBinsPerSide + column];
  }
  const auto expectedPerBin = (double)kMeshDraws / (double)kBins;
  const auto sigma = std::sqrt(expectedPerBin * (1.0 - 1.0 / (double)kBins));
  auto evenly = true;
  for (std::uint32_t count : bins) {
    if (std::fabs((double)count - expectedPerBin) > 5.0 * sigma) {
      evenly = false;
    }
  }
  return onSquare && evenly;
}

void testPolygonUniformDraw() {
  auto w = MeshWorld({solidFace(squareLoop(1.0f, 0.5f))});
  const auto emitter = soleEmitter(w, "polygon uniform draw");
  if (!emitter) {
    return;
  }
  check(drawsFillSquareEvenly(*emitter, 7),
        "polygon uniform draw: 2^16 draws on a square fill its 8 x 8 bins, each within 5 sigma of N/64");
}

bool insideTriangle(double px, double pz, GMANPoint const& a, GMANPoint const& b, GMANPoint const& c) {
  auto const side = [&](GMANPoint const& from, GMANPoint const& to) {
    return ((double)to.getX() - from.getX()) * (pz - from.getZ()) -
           ((double)to.getZ() - from.getZ()) * (px - from.getX());
  };
  const auto ab = side(a, b);
  const auto bc = side(b, c);
  const auto ca = side(c, a);
  return (ab > 0.0 && bc > 0.0 && ca > 0.0) || (ab < 0.0 && bc < 0.0 && ca < 0.0);
}

void testPolygonTriangleChoice() {
  const auto a = GMANPoint(0.0f, 0.5f, 0.0f);
  const auto b = GMANPoint(1.0f, 0.5f, 0.0f);
  const auto c = GMANPoint(1.0f, 0.5f, 1.0f);
  const auto d = GMANPoint(-1.0f, 0.5f, 2.0f);
  auto w = MeshWorld({solidFace({a, b, c, d})});
  const auto emitter = soleEmitter(w, "polygon triangle choice");
  if (!emitter) {
    return;
  }

  auto inFirst = std::uint32_t{0};
  for (auto i = std::uint32_t{0}; i < kMeshDraws; ++i) {
    const auto uv = gman::sample2D(kSeed, 8, 0, i, kMeshDraws, 0u);
    const auto ep = gman::samplePoint(*emitter, uv.u1, uv.u2);
    if (insideTriangle(ep.point.getX(), ep.point.getZ(), a, b, c)) {
      ++inFirst;
    }
  }
  const auto share = (double)inFirst / (double)kMeshDraws;
  const auto sigma = std::sqrt(0.25 * 0.75 / (double)kMeshDraws);
  std::printf("polygon triangle choice: the first fan triangle holds %.6f of the draws, expected 0.25\n", share);
  checkNear(share, 0.25, sigma, 0.0,
            "polygon triangle choice: the first of two fan triangles of areas 1 : 3 takes 1/4 of the draws");
}

void testPolygonNormal() {
  const auto origin = GMANPoint(0.5f, -0.25f, 2.0f);
  const auto u = GMANVector(1.0f, 0.5f, -0.25f);
  const auto v = GMANVector(-0.25f, 1.0f, 0.5f);
  auto const corner = [&](RtFloat s, RtFloat t) {
    return GMANPoint(origin.getX() + s * u.getX() + t * v.getX(), origin.getY() + s * u.getY() + t * v.getY(),
                     origin.getZ() + s * u.getZ() + t * v.getZ());
  };
  const auto tilted =
      std::vector<GMANPoint>{corner(-1.0f, -1.5f), corner(-1.0f, 1.5f), corner(1.0f, 1.5f), corner(1.0f, -1.5f)};
  auto expected = GMANVector(tilted[0], tilted[1]).cross(GMANVector(tilted[0], tilted[2]));
  expected = gman::normalized(expected).value_or(expected);
  auto extent = 0.0;
  for (GMANPoint const& vertex : tilted) {
    auto offset = GMANVector(tilted[0], vertex);
    extent = std::max(extent, (double)gman::magnitude(offset));
  }

  auto tiltedWorld = MeshWorld({solidFace(tilted)});
  const auto tiltedEmitter = soleEmitter(tiltedWorld, "polygon normal");
  if (!tiltedEmitter) {
    return;
  }
  auto normalMatches = true;
  auto onPlane = true;
  constexpr std::uint32_t kDraws = 1u << 8;
  for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
    const auto uv = gman::sample2D(kSeed, 9, 0, i, kDraws, 0u);
    const auto ep = gman::samplePoint(*tiltedEmitter, uv.u1, uv.u2);
    const auto drawn = GMANVector(ep.normal.getX(), ep.normal.getY(), ep.normal.getZ());
    if (!((drawn - expected).dot(drawn - expected) < 1e-12)) {
      normalMatches = false;
    }
    const auto height = static_cast<double>(expected.dot(GMANVector(tilted[0], ep.point)));
    if (!(std::fabs(height) <= 1e-5 * extent)) {
      onPlane = false;
    }
  }
  check(normalMatches, "polygon normal: every draw on a tilted quad carries the face's plane normal within 1e-6");
  check(onPlane, "polygon normal: every draw lies on the face's plane within 1e-5 of its extent");

  const auto up = squareLoop(1.0f, 1.5f);
  auto upWorld = MeshWorld({solidFace(up)});
  const auto upEmitter = soleEmitter(upWorld, "polygon normal, up winding");
  const auto down = std::vector<GMANPoint>(up.rbegin(), up.rend());
  auto downWorld = MeshWorld({solidFace(down)});
  const auto downEmitter = soleEmitter(downWorld, "polygon normal, down winding");
  if (!upEmitter || !downEmitter) {
    return;
  }
  const auto upNormal = gman::samplePoint(*upEmitter, 0.3f, 0.6f).normal;
  const auto downNormal = gman::samplePoint(*downEmitter, 0.3f, 0.6f).normal;
  check(std::fabs(upNormal.getX()) < 1e-6 && std::fabs(upNormal.getY() - 1.0) < 1e-6 &&
            std::fabs(upNormal.getZ()) < 1e-6,
        "polygon normal: a square wound (-a, y, -b) (-a, y, b) (a, y, b) (a, y, -b) reports (0, 1, 0)");
  check(std::fabs(downNormal.getX()) < 1e-6 && std::fabs(downNormal.getY() + 1.0) < 1e-6 &&
            std::fabs(downNormal.getZ()) < 1e-6,
        "polygon normal: the reverse winding reports (0, -1, 0)");
}

void testPolygonEligibility() {
  const auto nan = std::numeric_limits<RtFloat>::quiet_NaN();
  const auto infinity = std::numeric_limits<RtFloat>::infinity();

  const auto holed = FaceSpec{squareLoop(2.0f, 0.0f), {squareLoop(0.5f, 0.0f)}, {}};
  check(meshEmitterCount({holed}) == 0, "polygon eligibility: a face with a hole is ineligible");

  const auto concave = solidFace({GMANPoint(4.0f, 0.0f, 0.0f), GMANPoint(1.0f, 0.0f, 1.0f), GMANPoint(0.0f, 0.0f, 4.0f),
                                  GMANPoint(0.0f, 0.0f, 0.0f)});
  check(meshEmitterCount({concave}) == 0,
        "polygon eligibility: a concave face whose fan leaves the face is ineligible");

  const auto sound = solidFace(squareLoop(1.0f, 0.0f));
  auto withNan = squareLoop(1.0f, 1.0f);
  withNan[3] = GMANPoint(1.0f, nan, -1.0f);
  check(meshEmitterCount({sound, solidFace(withNan)}) == 0,
        "polygon eligibility: a second face holding a NaN vertex makes the mesh ineligible");
  auto withInfinity = squareLoop(1.0f, 1.0f);
  withInfinity[3] = GMANPoint(1.0f, infinity, -1.0f);
  check(meshEmitterCount({sound, solidFace(withInfinity)}) == 0,
        "polygon eligibility: a second face holding an infinite vertex makes the mesh ineligible");

  check(meshEmitterCount({sound, solidFace(squareLoop(1.0f, 1.0f))}) == 1,
        "polygon eligibility: a two-face mesh of sound faces is one emitter");

  auto repeated = squareLoop(1.0f, 0.0f);
  const auto second = repeated[1];
  repeated.insert(repeated.begin() + 2, second);
  auto repeatedWorld = MeshWorld({solidFace(repeated)});
  const auto repeatedEmitter = soleEmitter(repeatedWorld, "polygon eligibility, repeated vertex");
  if (!repeatedEmitter) {
    return;
  }
  check(drawsFillSquareEvenly(*repeatedEmitter, 10),
        "polygon eligibility: a square with one vertex repeated draws evenly over its 8 x 8 bins");
}

} // namespace

int main() {
  testAreaClosedForm();
  testThetaMaxAreaClamp();
  testQuadratureCrossCheck();
  testUniformByArea(180.0f);
  testUniformByArea(-180.0f);
  testThetaMaxSampleClamp(540.0f);
  testThetaMaxSampleClamp(-540.0f);
  testDegeneratePrimitives();
  testSampledNormal();
  testPolygonArea();
  testPolygonUniformDraw();
  testPolygonTriangleChoice();
  testPolygonNormal();
  testPolygonEligibility();

  return checkSummary("GMANSphere and GMANDisk sample uniformly by area, matching their own closed-form area, and a "
                      "polygon mesh emits uniformly by area along its faces' normals");
}
