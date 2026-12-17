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
 * gman::sample and gman::lightSolidAnglePdf keep their precision where an
 * emitter is tiny or its receiver nearly touches it, and draw nothing where
 * the receiver sees no solid angle. Each case draws from a fixed 8 x 8 grid of
 * (u1, u2) and reads every result as RtFloat fields, each finite.
 *
 * accuracy: at least one draw is accepted and every accepted draw reports 1
 *    over a closed-form solid angle, computed in gman::WideReal. A disk of
 *    radius 1 seen from 1e-6 and 1e-9 above its centre draws through its
 *    bounding square, whose solid angle on its axis is 4 asin(1 / (1 + h^2)); a
 *    triangle with s = 1e-6, its corners (-s, 0, -s), (0, 0, s) and (s, 0, -s),
 *    seen from 1 away has solid angle its area 2 s^2 over 1.
 * near the plane: a receiver 1e-12 and 1e-11 from the plane of a disk, of a
 *    square mesh, of a mesh of two coplanar faces sharing an edge, over the
 *    shared edge's midpoint, and of a square beside a second coplanar face,
 *    draws, each accepted draw reports 1 / (2 pi), and lightSolidAnglePdf
 *    answers it.
 * far receivers: a square mesh of half-side 0.5 with a vertex followed by a
 *    copy one float away, seen from 1000 and 5000 on its axis, and the same
 *    square cut by a face of width 1e-6, seen from 20000, report 1 over the
 *    square's solid angle 4 asin(0.25 / (0.25 + d^2)): the sliver's directions
 *    nearly coincide and the mesh still draws.
 * a tilted face: a receiver exactly on an edge of a tilted triangle, or exactly
 *    in its plane inside it, adds nothing to the mesh when the triangle sits
 *    beside the square of half-side 1: the mesh draws nothing or every
 *    accepted draw reports the pdf the square alone gives from that receiver,
 *    and lightSolidAnglePdf agrees. The triangle alone draws nothing. The
 *    receivers are the midpoints and a quarter point of its edges, three
 *    points in its plane inside it, for a triangle of either winding, and,
 *    for three directions w, the point w on the edge from the origin to 4 w
 *    of a triangle of either winding. A receiver at the triangle's vertex
 *    lies in its plane too, so the square beside it still draws: at least
 *    one draw is accepted, and every accepted draw and lightSolidAnglePdf
 *    report the pdf the square alone gives.
 * in-plane faces: tilted triangles, quads and pentagons whose corners are
 *    floats of up to 24 bits on a 2^-21 lattice, away from the origin, with one,
 *    two and three fan triangles. Each has a receiver exactly in its plane and
 *    strictly inside it: a quarter-integer combination of two corner vectors,
 *    on a 2^-23 lattice, whose corners and receiver the test checks exact in
 *    integer arithmetic. In either winding the face alone draws nothing, and
 *    beside the square of half-side 1 it adds nothing. The family holds
 *    receivers where a naive determinant of a fan triangle is nonzero, where a
 *    difference from the first corner is inexact in float, and where the float
 *    normal admits a receiver for a fan triangle past the first. A triangle of
 *    corners filling 24 bits, with a receiver a + (b - a) / 4 + (c - a) / 4, is
 *    checked the same way.
 * off the plane: for faces made as the in-plane faces are, the receivers one
 *    2^-23 lattice step from the in-plane receiver along each axis, in either
 *    winding. The test classifies each exactly, in 64-bit integer arithmetic,
 *    by the sign of the step's component of the lattice normal u x v: behind
 *    the face, in its plane or in front of it. The face alone draws nothing
 *    from a receiver behind it or in its plane, and a receiver in front of it
 *    draws for some. Where RtFloat is float, some receivers exactly behind a
 *    face read in front of its float plane, so the exact side alone rejects
 *    them. A fixed triangle and a receiver one float step behind its plane,
 *    which the float plane reads in front, is checked first, its side computed
 *    exactly in 128-bit integers.
 * slivers: a planar pentagon with a vertex on an edge, rotated at random and
 *    rounded to float, has a fan triangle of positive area whose exact cross
 *    can point against the face. A receiver one unit behind such a face draws
 *    nothing and lightSolidAnglePdf answers 0, and one a unit in front draws.
 *    A fixed pentagon whose receiver drew from behind under the exact side
 *    alone is checked first.
 * degenerate: a receiver at a triangle's vertex, on its edge, in its plane
 *    outside it and behind it, over a mesh of equal vertices and of collinear
 *    ones, in a disk's plane and behind it, and at a sphere's centre and on
 *    its surface, sees no solid angle: sample answers zero in every field and
 *    lightSolidAnglePdf answers 0 for a hit on the emitter whose normal
 *    points at the receiver.
 * a tilted disk: a disk of radius 1 and height h, placed by the rows [1 0 a
 *    0], [0 1 b 0], [0 0 s 0] and [0 0 0 1], lies in the plane z = a x + b y
 *    + s h and emits toward lower z for a positive s. For three tilts (a, b)
 *    exact in 20 significant bits and scales s of 3, 5, 7, 0.3 and -3, the
 *    receivers (t, 0, a t + s h) and (0, t, b t + s h), t = k / 16 for k = +-1
 *    ... +-12, lie exactly in that plane, where the float inverse of the
 *    placement reads either side. On a full disk, a 90 degree sector and a 180
 *    degree sector, each at height 0, and on a full disk at height 0.5 through
 *    the receivers whose z is exact in RtFloat, every such receiver draws
 *    nothing and lightSolidAnglePdf answers 0. On each full disk, a receiver
 *    one float step in front of the plane draws and one behind it draws
 *    nothing, in the mirrored scale too.
 *
 * A failing case in the in-plane, off-plane and sliver families prints its
 * seed, corners and receiver as hexadecimal floats.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <format>
#include <iterator>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "check.h"
#include "gmancolor.h"
#include "gmanemitter.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmannormal.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanraydisk.h"
#include "gmanraypolygonmesh.h"
#include "gmanraysphere.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "maketransform.h"
#include "ri.h"
#include "seededgenerator.h"
#include "taggedmesh.h"

namespace {

using gman::WideReal;
using seededgenerator::Generator;
using namespace taggedmesh;

constexpr std::size_t kGridSide = 8;
constexpr RtFloat kGridStep = 0.125f;
constexpr WideReal kTwoPi = 2 * std::numbers::pi_v<WideReal>;
constexpr WideReal kDiskTolerance = 3.0e-7;
constexpr WideReal kTriangleTolerance = 5.0e-4;
constexpr WideReal kNearPlaneTolerance = 1.0e-4;
constexpr WideReal kFarTolerance = 1.0e-5;
constexpr WideReal kEdgeTolerance = 1.0e-6;
constexpr RtFloat kTinyTriangle = 1.0e-6f;
constexpr RtFloat kSquareHalfSide = 0.5f;
constexpr RtFloat kSliverWidth = 1.0e-6f;
constexpr std::size_t kSliverFaces = 300;
constexpr std::size_t kInPlaneFaces = 15;
constexpr std::uint64_t kSliverSeed = 11;
constexpr std::uint64_t kInPlaneSeed = 12;
constexpr std::uint64_t kOffPlaneSeed = 13;
constexpr std::size_t kReportedFailures = 2;
constexpr int kVertexShift = 21;
constexpr int kReceiverShift = 23;
constexpr int kExactShift = 30;
constexpr int kFixedShift = 25;
constexpr bool kSingleRtFloat = std::is_same_v<RtFloat, float>;
constexpr std::int64_t kFloatMantissa = std::int64_t{1} << 24;
constexpr RtFloat kInfinity = std::numeric_limits<RtFloat>::infinity();
constexpr RtFloat kFullDiskDegrees = 360;
constexpr int kTiltBits = 20;
constexpr int kReceiverSteps = 12;
constexpr WideReal kReceiverStep = 0.0625;
constexpr RtFloat kDiskHitX = 0.25f;
constexpr RtFloat kDiskHitY = 0.125f;
constexpr std::array<std::array<WideReal, 2>, 3> kTilts = {{{0.3, 0.7}, {0.15, 0.55}, {0.65, 0.2}}};
constexpr std::array<RtFloat, 5> kTiltScales = {3, 5, 7, 0.3, -3};
constexpr std::array<std::pair<std::size_t, char const*>, 3> kPolygonKinds = {
    std::pair{std::size_t{3}, "triangle"}, std::pair{std::size_t{4}, "quad"}, std::pair{std::size_t{5}, "pentagon"}};
const GMANColor kRadiance(1.0f, 2.0f, 3.0f);

struct DiskSetting {
  RtFloat thetamax;
  RtFloat height;
};

constexpr std::array<DiskSetting, 4> kDiskSettings = {DiskSetting{kFullDiskDegrees, 0}, DiskSetting{90, 0},
                                                      DiskSetting{180, 0}, DiskSetting{kFullDiskDegrees, 0.5}};

bool finiteSample(gman::EmitterSample const& s) {
  return std::isfinite(s.wi.getX()) && std::isfinite(s.wi.getY()) && std::isfinite(s.wi.getZ()) &&
         std::isfinite(s.distance) && std::isfinite(s.shadowTarget.getX()) && std::isfinite(s.shadowTarget.getY()) &&
         std::isfinite(s.shadowTarget.getZ()) && std::isfinite(s.Cl.getRed()) && std::isfinite(s.Cl.getGreen()) &&
         std::isfinite(s.Cl.getBlue()) && std::isfinite(s.pdf);
}

bool zeroSample(gman::EmitterSample const& s) {
  return s.wi.getX() == 0.0f && s.wi.getY() == 0.0f && s.wi.getZ() == 0.0f && s.distance == 0.0f &&
         s.shadowTarget.getX() == 0.0f && s.shadowTarget.getY() == 0.0f && s.shadowTarget.getZ() == 0.0f &&
         s.Cl.getRed() == 0.0f && s.Cl.getGreen() == 0.0f && s.Cl.getBlue() == 0.0f && s.pdf == 0.0f && !s.isDelta;
}

std::vector<gman::EmitterSample> gridDraws(gman::Emitter const& emitter, GMANPoint const& p) {
  auto draws = std::vector<gman::EmitterSample>();
  for (auto i = std::size_t{0}; i < kGridSide; ++i) {
    for (auto j = std::size_t{0}; j < kGridSide; ++j) {
      const auto u1 = (static_cast<RtFloat>(i) + 0.5f) * kGridStep;
      const auto u2 = (static_cast<RtFloat>(j) + 0.5f) * kGridStep;
      draws.push_back(gman::sample(emitter, p, u1, u2));
    }
  }
  return draws;
}

bool allFinite(std::vector<gman::EmitterSample> const& draws) {
  for (auto const& draw : draws) {
    if (!finiteSample(draw)) {
      return false;
    }
  }
  return true;
}

WideReal relativeError(RtFloat value, WideReal reference) {
  return std::fabs(static_cast<WideReal>(value) - reference) / reference;
}

// The unit normal at hit that points at p: the emitter's own faces a receiver in
// its plane edge-on, which lightSolidAnglePdf rejects before the emitter answers.
GMANNormal normalPointingAt(GMANPoint const& p, GMANPoint const& hit) {
  auto toReceiver = gman::Vector<WideReal>(static_cast<WideReal>(p.getX()) - static_cast<WideReal>(hit.getX()),
                                           static_cast<WideReal>(p.getY()) - static_cast<WideReal>(hit.getY()),
                                           static_cast<WideReal>(p.getZ()) - static_cast<WideReal>(hit.getZ()));
  toReceiver = gman::normalized(toReceiver).value_or(toReceiver);
  return GMANNormal(static_cast<RtFloat>(toReceiver.getX()), static_cast<RtFloat>(toReceiver.getY()),
                    static_cast<RtFloat>(toReceiver.getZ()));
}

struct MeshEmitter {
  GMANLight light{GMAN_LIGHT_AREA, kRadiance, GMANPoint(), GMANVector()};
  std::unique_ptr<GMANRayPolygonMesh> mesh;

  explicit MeshEmitter(std::vector<std::vector<GMANPoint>> const& loops)
      : mesh(buildTaggedMesh(solidFaces(loops), areaLightAppearance(light))) {}

  gman::Emitter emitter() const { return {&light, mesh.get(), 1.0f}; }
};

struct DiskEmitter {
  GMANLight light{GMAN_LIGHT_AREA, kRadiance, GMANPoint(), GMANVector()};
  GMANRayDisk disk;

  DiskEmitter(RtFloat radius, RtFloat thetamax, GMANMatrix4 const& placement, RtFloat height = 0.0f)
      : disk(height, radius, thetamax, GMANParameterList(), makeTransform(placement)) {}

  gman::Emitter emitter() const { return {&light, &disk, 1.0f}; }
};

struct SphereEmitter {
  GMANLight light{GMAN_LIGHT_AREA, kRadiance, GMANPoint(), GMANVector()};
  GMANRaySphere sphere;

  SphereEmitter(RtFloat radius, RtFloat zmin, RtFloat zmax, RtFloat thetamax, GMANMatrix4 const& placement)
      : sphere(radius, zmin, zmax, thetamax, GMANParameterList(), makeTransform(placement)) {}

  gman::Emitter emitter() const { return {&light, &sphere, 1.0f}; }
};

// The triangle (-s, 0, -s) (0, 0, s) (s, 0, -s) in the plane y = 0, emitting
// toward +y.
std::vector<GMANPoint> triangleLoop(RtFloat s) {
  return {GMANPoint(-s, 0.0f, -s), GMANPoint(0.0f, 0.0f, s), GMANPoint(s, 0.0f, -s)};
}

// The solid angle of the square of half-side 1 seen on its axis from h: 4 asin(1
// / (1 + h^2)), written as 2 pi less 4 atan(h sqrt(2 + h^2)), which keeps its
// digits for a small h.
WideReal squareAxisSolidAngle(WideReal h) { return kTwoPi - 4 * std::atan(h * std::sqrt(2 + h * h)); }

struct Reading {
  std::size_t accepted = 0;
  WideReal worst = 0;
};

Reading readAgainst(std::vector<gman::EmitterSample> const& draws, WideReal pdfReference) {
  auto reading = Reading{};
  for (auto const& draw : draws) {
    if (!(draw.pdf > 0.0f)) {
      continue;
    }
    ++reading.accepted;
    reading.worst = std::max(reading.worst, relativeError(draw.pdf, pdfReference));
  }
  return reading;
}

void report(std::string const& label, Reading const& reading, WideReal pdfError) {
  std::printf("  %s: %zu accepted, worst relative error %.3e, lightSolidAnglePdf relative error %.3e\n", label.c_str(),
              reading.accepted, static_cast<double>(reading.worst), static_cast<double>(pdfError));
}

void checkSolidAngle(gman::Emitter const& emitter, GMANPoint const& p, GMANPoint const& hit, WideReal solidAngle,
                     WideReal tolerance, std::string const& label) {
  const auto reference = 1 / solidAngle;
  const auto draws = gridDraws(emitter, p);
  const auto reading = readAgainst(draws, reference);
  const auto pdf = gman::lightSolidAnglePdf(emitter, p, hit, normalPointingAt(p, hit));
  report(label, reading, relativeError(pdf, reference));
  check(allFinite(draws), label + ": every field of every draw is finite");
  check(reading.accepted > 0, label + ": at least one draw is accepted");
  check(reading.worst <= tolerance, label + ": every accepted draw reports 1 over the solid angle within tolerance");
  check(std::isfinite(pdf), label + ": lightSolidAnglePdf is finite");
  check(relativeError(pdf, reference) <= tolerance,
        label + ": lightSolidAnglePdf reports 1 over the solid angle within tolerance");
}

WideReal firstAcceptedPdf(std::vector<gman::EmitterSample> const& draws) {
  for (auto const& draw : draws) {
    if (draw.pdf > 0.0f) {
      return static_cast<WideReal>(draw.pdf);
    }
  }
  return 0;
}

struct TermReading {
  bool finite;
  bool squareDraws;
  Reading reading;
  WideReal pdfError;
};

TermReading readTriangleTerm(gman::Emitter const& mesh, gman::Emitter const& square, GMANPoint const& p,
                             GMANPoint const& hit) {
  const auto draws = gridDraws(mesh, p);
  const auto reference = firstAcceptedPdf(gridDraws(square, p));
  if (!(reference > 0)) {
    return {allFinite(draws), false, {}, 0};
  }
  const auto reading = readAgainst(draws, reference);
  const auto expected = reading.accepted == 0 ? WideReal{0} : reference;
  const auto pdf = gman::lightSolidAnglePdf(mesh, p, hit, normalPointingAt(p, hit));
  return {allFinite(draws), true, reading, std::fabs(static_cast<WideReal>(pdf) - expected) / reference};
}

bool addsNothing(TermReading const& term) {
  return term.finite && term.squareDraws && term.reading.worst <= kEdgeTolerance && term.pdfError <= kEdgeTolerance;
}

void checkTriangleTerm(gman::Emitter const& mesh, gman::Emitter const& square, GMANPoint const& p, GMANPoint const& hit,
                       std::string const& label) {
  const auto term = readTriangleTerm(mesh, square, p, hit);
  check(term.finite, label + ": every field of every draw is finite");
  check(term.squareDraws, label + ": the square alone draws");
  if (!term.squareDraws) {
    return;
  }
  report(label, term.reading, term.pdfError);
  check(term.reading.worst <= kEdgeTolerance, label + ": every accepted draw reports the pdf the square alone gives");
  check(term.pdfError <= kEdgeTolerance,
        label + ": lightSolidAnglePdf answers 0 where no draw is accepted, else the square alone's pdf");
}

void checkSquareAlone(gman::Emitter const& mesh, gman::Emitter const& square, GMANPoint const& p, GMANPoint const& hit,
                      std::string const& label) {
  const auto draws = gridDraws(mesh, p);
  const auto reference = firstAcceptedPdf(gridDraws(square, p));
  check(allFinite(draws), label + ": every field of every draw is finite");
  check(reference > 0, label + ": the square alone draws");
  if (!(reference > 0)) {
    return;
  }
  const auto reading = readAgainst(draws, reference);
  const auto pdf = gman::lightSolidAnglePdf(mesh, p, hit, normalPointingAt(p, hit));
  const auto pdfError = std::fabs(static_cast<WideReal>(pdf) - reference) / reference;
  report(label, reading, pdfError);
  check(reading.accepted > 0, label + ": at least one draw is accepted");
  check(reading.worst <= kEdgeTolerance, label + ": every accepted draw reports the pdf the square alone gives");
  check(pdfError <= kEdgeTolerance, label + ": lightSolidAnglePdf answers the square alone's pdf");
}

bool everyDrawZero(std::vector<gman::EmitterSample> const& draws) { return std::ranges::all_of(draws, zeroSample); }

void checkDegenerate(gman::Emitter const& emitter, GMANPoint const& p, GMANPoint const& hit, std::string const& label) {
  const auto draws = gridDraws(emitter, p);
  check(allFinite(draws), label + ": every field of every draw is finite");
  check(everyDrawZero(draws), label + ": every draw answers zero in every field");
  const auto pdf = gman::lightSolidAnglePdf(emitter, p, hit, normalPointingAt(p, hit));
  check(pdf == 0.0f, label + ": lightSolidAnglePdf answers 0");
}

void testAccuracy() {
  const auto disk = DiskEmitter(1.0f, 360.0f, GMANMatrix4());
  for (auto const& [h, name] : {std::pair{1.0e-6f, "1e-6"}, std::pair{1.0e-9f, "1e-9"}}) {
    checkSolidAngle(disk.emitter(), GMANPoint(0.0f, 0.0f, -h), GMANPoint(0.5f, 0.25f, 0.0f),
                    squareAxisSolidAngle(static_cast<WideReal>(h)), kDiskTolerance,
                    std::string("disk, receiver ") + name + " above its centre");
  }

  const auto triangle = MeshEmitter({triangleLoop(kTinyTriangle)});
  const auto s = static_cast<WideReal>(kTinyTriangle);
  checkSolidAngle(triangle.emitter(), GMANPoint(0.0f, 1.0f, 0.0f), GMANPoint(0.0f, 0.0f, -kTinyTriangle / 3.0f),
                  2 * s * s, kTriangleTolerance, "triangle with s of 1e-6 seen from 1 away");
}

void testNearPlane() {
  const auto disk = DiskEmitter(1.0f, 360.0f, GMANMatrix4());
  const auto square = MeshEmitter({squareLoop(1.0f, 0.0f)});
  const auto twoFaces =
      MeshEmitter({upRectangle(-1.0f, 0.0f, -0.5f, 0.5f, 0.0f), upRectangle(0.0f, 1.0f, -0.5f, 0.5f, 0.0f)});
  const auto squareBesideFace = MeshEmitter({squareLoop(1.0f, 0.0f), upRectangle(2.0f, 3.0f, -1.0f, 1.0f, 0.0f)});
  for (auto const& [h, name] : {std::pair{1.0e-12f, "1e-12"}, std::pair{1.0e-11f, "1e-11"}}) {
    checkSolidAngle(disk.emitter(), GMANPoint(0.0f, 0.0f, -h), GMANPoint(0.5f, 0.25f, 0.0f), kTwoPi,
                    kNearPlaneTolerance, std::string("disk, receiver ") + name + " off its plane");
    checkSolidAngle(square.emitter(), GMANPoint(0.0f, h, 0.0f), GMANPoint(0.5f, 0.0f, 0.25f), kTwoPi,
                    kNearPlaneTolerance, std::string("square mesh, receiver ") + name + " off its plane");
    checkSolidAngle(twoFaces.emitter(), GMANPoint(0.0f, h, 0.0f), GMANPoint(0.5f, 0.0f, 0.25f), kTwoPi,
                    kNearPlaneTolerance,
                    std::string("two coplanar faces, receiver ") + name + " over their shared edge");
    checkSolidAngle(squareBesideFace.emitter(), GMANPoint(0.0f, h, 0.0f), GMANPoint(0.5f, 0.0f, 0.25f), kTwoPi,
                    kNearPlaneTolerance,
                    std::string("square beside a coplanar face, receiver ") + name + " off its plane");
  }
}

// 4 asin(a^2 / (a^2 + d^2)), the solid angle of the square of half-side a seen
// on its axis from d.
WideReal distantSquareSolidAngle(WideReal a, WideReal d) { return 4 * std::asin(a * a / (a * a + d * d)); }

void testFarReceivers() {
  const auto a = kSquareHalfSide;
  const auto b = std::nextafter(-a, 0.0f);
  const auto nearDuplicate = MeshEmitter({{GMANPoint(-a, 0.0f, -a), GMANPoint(-a, 0.0f, a), GMANPoint(b, 0.0f, a),
                                           GMANPoint(a, 0.0f, a), GMANPoint(a, 0.0f, -a)}});
  const auto cut = a - kSliverWidth;
  const auto sliced = MeshEmitter({upRectangle(-a, cut, -a, a, 0.0f), upRectangle(cut, a, -a, a, 0.0f)});
  const auto hit = GMANPoint(0.25f, 0.0f, 0.25f);
  for (auto const& [d, name] : {std::pair{1000.0f, "1000"}, std::pair{5000.0f, "5000"}}) {
    checkSolidAngle(nearDuplicate.emitter(), GMANPoint(0.0f, d, 0.0f), hit,
                    distantSquareSolidAngle(a, static_cast<WideReal>(d)), kFarTolerance,
                    std::string("square with a near-duplicate vertex, receiver ") + name + " away");
  }
  checkSolidAngle(sliced.emitter(), GMANPoint(0.0f, 20000.0f, 0.0f), hit, distantSquareSolidAngle(a, 20000.0),
                  kFarTolerance, "square cut by a face of width 1e-6, receiver 20000 away");
}

GMANPoint centroidOf(std::vector<GMANPoint> const& triangle) {
  const auto mean = [&triangle](auto coordinate) {
    return (coordinate(triangle[0]) + coordinate(triangle[1]) + coordinate(triangle[2])) / 3.0f;
  };
  return GMANPoint(mean([](GMANPoint const& q) { return q.getX(); }), mean([](GMANPoint const& q) { return q.getY(); }),
                   mean([](GMANPoint const& q) { return q.getZ(); }));
}

void checkTiltedEdge(std::vector<GMANPoint> const& triangle, GMANPoint const& p, std::string const& name) {
  const auto square = MeshEmitter({squareLoop(1.0f, 0.0f)});
  const auto beside = MeshEmitter({squareLoop(1.0f, 0.0f), triangle});
  const auto alone = MeshEmitter({triangle});
  checkTriangleTerm(beside.emitter(), square.emitter(), p, GMANPoint(0.5f, 0.0f, 0.25f),
                    "square beside a tilted triangle, receiver " + name);
  checkDegenerate(alone.emitter(), p, centroidOf(triangle), "tilted triangle alone, receiver " + name);
}

void testTiltedFaceEdges() {
  const auto v0 = GMANPoint(0.0f, 0.0f, 0.0f);
  const auto v1 = GMANPoint(0.25f, 0.25f, 1.0f);
  const auto v2 = GMANPoint(0.0f, 0.5f, -1.0f);
  const auto triangle = std::vector<GMANPoint>{v0, v1, v2};
  checkTiltedEdge(triangle, GMANPoint(0.125f, 0.125f, 0.5f), "at the midpoint of v0v1");
  checkTiltedEdge(triangle, GMANPoint(0.125f, 0.375f, 0.0f), "at the midpoint of v1v2");
  checkTiltedEdge(triangle, GMANPoint(0.0625f, 0.0625f, 0.25f), "at the quarter point of v0v1");

  const auto third = GMANPoint(-0.3f, 0.45f, 0.2f);
  for (auto const& w : {std::array<RtFloat, 3>{0.2f, 0.3f, 0.7f}, std::array<RtFloat, 3>{0.31f, 0.17f, -0.62f},
                        std::array<RtFloat, 3>{0.13f, 0.21f, 0.55f}}) {
    const auto onEdge = GMANPoint(w[0], w[1], w[2]);
    const auto far = GMANPoint(4.0f * w[0], 4.0f * w[1], 4.0f * w[2]);
    const auto name = std::format("w of ({}, {}, {}) on the edge to 4 w", w[0], w[1], w[2]);
    checkTiltedEdge({v0, far, third}, onEdge, name);
    checkTiltedEdge({v0, third, far}, onEdge, name + ", reversed winding");
  }
}

void testTiltedFacePlane() {
  const auto v0 = GMANPoint(0.0f, 0.0f, 0.0f);
  const auto v1 = GMANPoint(0.25f, 0.25f, 1.0f);
  const auto v2 = GMANPoint(0.0f, 0.5f, -1.0f);
  const auto receivers = std::vector<std::pair<GMANPoint, std::string>>{
      {GMANPoint(0.0625f, 0.1875f, 0.0f), "inside it in its plane at (0.0625, 0.1875, 0)"},
      {GMANPoint(0.125f, 0.25f, 0.25f), "inside it in its plane at (0.125, 0.25, 0.25)"},
      {GMANPoint(0.03125f, 0.28125f, -0.375f), "inside it in its plane at (0.03125, 0.28125, -0.375)"}};
  for (auto const& [p, name] : receivers) {
    checkTiltedEdge({v0, v1, v2}, p, name);
    checkTiltedEdge({v0, v2, v1}, p, name + ", reversed winding");
  }
}

using Planar = std::array<WideReal, 2>;
using Triple = std::array<WideReal, 3>;

struct Placement {
  Triple axis;
  WideReal angle;
  Triple shift;
};

Placement randomPlacement(Generator& generator) {
  auto axis = Triple{generator.real(-1, 1), generator.real(-1, 1), generator.real(-1, 1)};
  const auto length = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
  for (auto& component : axis) {
    component /= length;
  }
  return {axis, generator.real(0, kTwoPi), {generator.real(-5, 5), generator.real(-5, 5), generator.real(-5, 5)}};
}

GMANPoint placed(Placement const& placement, Planar const& q) {
  const auto v = Triple{q[0], q[1], 0};
  auto const& k = placement.axis;
  const auto cosine = std::cos(placement.angle);
  const auto sine = std::sin(placement.angle);
  const auto along = k[0] * v[0] + k[1] * v[1] + k[2] * v[2];
  const auto across = Triple{k[1] * v[2] - k[2] * v[1], k[2] * v[0] - k[0] * v[2], k[0] * v[1] - k[1] * v[0]};
  const auto at = [&](std::size_t axis) {
    return v[axis] * cosine + across[axis] * sine + k[axis] * along * (1 - cosine) + placement.shift[axis];
  };
  return GMANPoint(static_cast<RtFloat>(at(0)), static_cast<RtFloat>(at(1)), static_cast<RtFloat>(at(2)));
}

Planar onSegment(Planar const& from, Planar const& to, WideReal t) {
  return {from[0] + t * (to[0] - from[0]), from[1] + t * (to[1] - from[1])};
}

std::array<Planar, 4> convexQuadrilateral(Generator& generator) {
  const auto radius = generator.real(0.5, 3.0);
  auto angle = generator.real(0, kTwoPi);
  auto corners = std::array<Planar, 4>{};
  for (auto& corner : corners) {
    corner = {radius * std::cos(angle), radius * std::sin(angle)};
    angle += generator.real(0.7, 1.5);
  }
  return corners;
}

struct SliverFace {
  std::vector<Planar> loop;
  std::size_t sliver;
};

SliverFace sliverPentagon(Generator& generator, std::size_t variant) {
  const auto q = convexQuadrilateral(generator);
  const auto t = generator.real(0.15, 0.85);
  const auto onFirstEdge = onSegment(q[0], q[1], t);
  const auto onLastEdge = onSegment(q[3], q[0], t);
  switch (variant) {
  case 0:
    return {{q[0], onFirstEdge, q[1], q[2], q[3]}, 1};
  case 1:
    return {{q[0], q[1], q[2], q[3], onLastEdge}, 3};
  case 2:
    return {{q[0], q[3], q[2], q[1], onFirstEdge}, 3};
  default:
    return {{q[0], onLastEdge, q[3], q[2], q[1]}, 1};
  }
}

GMANPoint meanOf(std::vector<GMANPoint> const& loop) {
  auto sum = Triple{};
  for (auto const& q : loop) {
    sum[0] += q.getX();
    sum[1] += q.getY();
    sum[2] += q.getZ();
  }
  const auto count = static_cast<WideReal>(loop.size());
  return GMANPoint(static_cast<RtFloat>(sum[0] / count), static_cast<RtFloat>(sum[1] / count),
                   static_cast<RtFloat>(sum[2] / count));
}

GMANPoint offsetAlong(GMANPoint const& p, GMANVector const& direction, RtFloat distance) {
  return GMANPoint(p.getX() + distance * direction.getX(), p.getY() + distance * direction.getY(),
                   p.getZ() + distance * direction.getZ());
}

bool silentFrom(gman::Emitter const& emitter, GMANPoint const& p, GMANPoint const& hit) {
  const auto draws = gridDraws(emitter, p);
  return allFinite(draws) && everyDrawZero(draws) &&
         gman::lightSolidAnglePdf(emitter, p, hit, normalPointingAt(p, hit)) == 0.0f;
}

bool drawsFrom(gman::Emitter const& emitter, GMANPoint const& p, GMANPoint const& hit) {
  const auto draws = gridDraws(emitter, p);
  return allFinite(draws) && readAgainst(draws, 1).accepted > 0 &&
         gman::lightSolidAnglePdf(emitter, p, hit, normalPointingAt(p, hit)) > 0.0f;
}

void printFace(std::vector<GMANPoint> const& loop, GMANPoint const& receiver) {
  for (auto const& q : loop) {
    std::printf("    corner (%a, %a, %a)\n", q.getX(), q.getY(), q.getZ());
  }
  std::printf("    receiver (%a, %a, %a)\n", receiver.getX(), receiver.getY(), receiver.getZ());
}

struct FailureLog {
  std::uint64_t seed;
  std::size_t printed = 0;

  void print(std::string const& what, std::vector<GMANPoint> const& loop, GMANPoint const& receiver) {
    if (printed++ >= kReportedFailures) {
      return;
    }
    std::printf("  FAIL %s, seed %llu\n", what.c_str(), static_cast<unsigned long long>(seed));
    printFace(loop, receiver);
  }
};

bool sliverHasArea(GMANRayPolygon const& face, std::size_t i) {
  auto const& loop = face.getOuterLoop();
  const auto area =
      0.5 * GMANVector(loop[0], loop[i]).cross(GMANVector(loop[0], loop[i + 1])).dot(face.getPlaneNormal());
  return area > 0.0;
}

void testSliverFans() {
  const auto known = MeshEmitter(
      {{GMANPoint(0.830555677f, 2.06258178f, 4.91768408f), GMANPoint(0.141971737f, 3.05112433f, 4.07024717f),
        GMANPoint(-0.104431659f, 3.40486503f, 3.76699996f), GMANPoint(1.4094938f, 4.68501139f, 4.03016329f),
        GMANPoint(2.34448123f, 3.34272814f, 5.18084764f)}});
  const auto knownHit = meanOf(known.mesh->getFace(0).getOuterLoop());
  check(silentFrom(known.emitter(), GMANPoint(-0.0935091972f, 3.10772228f, 5.14960098f), knownHit),
        "pentagon with a vertex on an edge, receiver behind it: every draw is zero and lightSolidAnglePdf answers 0");

  auto generator = Generator(kSliverSeed);
  auto failures = FailureLog{kSliverSeed};
  auto sliverAreas = std::size_t{0};
  auto behindDraws = std::size_t{0};
  auto frontSilent = std::size_t{0};
  for (auto i = std::size_t{0}; i < kSliverFaces; ++i) {
    const auto shape = sliverPentagon(generator, i % 4);
    const auto placement = randomPlacement(generator);
    auto loop = std::vector<GMANPoint>();
    for (auto const& q : shape.loop) {
      loop.push_back(placed(placement, q));
    }
    const auto emitter = MeshEmitter({loop});
    auto const& face = emitter.mesh->getFace(0);
    if (!sliverHasArea(face, shape.sliver)) {
      continue;
    }
    ++sliverAreas;
    const auto hit = meanOf(face.getOuterLoop());
    const auto behind = offsetAlong(hit, face.getPlaneNormal(), -1.0f);
    const auto front = offsetAlong(hit, face.getPlaneNormal(), 1.0f);
    if (!silentFrom(emitter.emitter(), behind, hit)) {
      ++behindDraws;
      failures.print(std::format("pentagon {} with a vertex on an edge draws toward a receiver behind it", i), loop,
                     behind);
    }
    if (!drawsFrom(emitter.emitter(), front, hit)) {
      ++frontSilent;
      failures.print(std::format("pentagon {} with a vertex on an edge is silent toward a receiver in front of it", i),
                     loop, front);
    }
  }
  std::printf("  pentagons with a vertex on an edge: %zu of %zu have a sliver of positive area; receivers behind "
              "draw in %zu, in front stay silent in %zu\n",
              sliverAreas, kSliverFaces, behindDraws, frontSilent);
  check(sliverAreas > kSliverFaces / 4,
        "pentagons with a vertex on an edge: many have a sliver fan triangle of positive area");
  check(behindDraws == 0, "pentagons with a vertex on an edge: a receiver one unit behind each draws nothing");
  check(frontSilent == 0, "pentagons with a vertex on an edge: a receiver one unit in front of each draws");
}

using Corner = std::array<std::int64_t, 2>;
using Lattice = std::array<std::int64_t, 3>;

struct InPlaneFace {
  std::vector<GMANPoint> loop;
  GMANPoint receiver;
  Lattice receiverAt;
  Lattice normal;
};

Lattice drawLattice(Generator& generator, std::int64_t reach) {
  return {generator.integer(-reach, reach), generator.integer(-reach, reach), generator.integer(-reach, reach)};
}

GMANPoint latticePoint(Lattice const& k, int shift) {
  return GMANPoint(std::ldexp(static_cast<RtFloat>(k[0]), -shift), std::ldexp(static_cast<RtFloat>(k[1]), -shift),
                   std::ldexp(static_cast<RtFloat>(k[2]), -shift));
}

Lattice combination(Lattice const& a, std::int64_t weight, std::int64_t s, Lattice const& u, std::int64_t t,
                    Lattice const& v) {
  return {weight * a[0] + s * u[0] + t * v[0], weight * a[1] + s * u[1] + t * v[1],
          weight * a[2] + s * u[2] + t * v[2]};
}

Lattice crossOf(Lattice const& u, Lattice const& v) {
  return {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
}

template <typename Integer> int signOf(Integer value) {
  if (value > 0) {
    return 1;
  }
  if (value < 0) {
    return -1;
  }
  return 0;
}

bool fitsFloat(Lattice const& k) {
  return std::ranges::all_of(k, [](std::int64_t entry) { return entry > -kFloatMantissa && entry < kFloatMantissa; });
}

bool isExactly(GMANPoint const& p, int shift, Lattice const& k) {
  const auto exact = [shift](RtFloat coordinate, std::int64_t entry) {
    const auto scaled = std::ldexp(static_cast<WideReal>(coordinate), shift);
    return scaled == static_cast<WideReal>(entry);
  };
  return exact(p.getX(), k[0]) && exact(p.getY(), k[1]) && exact(p.getZ(), k[2]);
}

std::vector<Corner> polygonOf(std::size_t sides) {
  switch (sides) {
  case 3:
    return {{0, 0}, {2, 0}, {1, 2}};
  case 4:
    return {{0, 0}, {2, 0}, {3, 2}, {-1, 2}};
  default:
    return {{0, 0}, {2, 0}, {3, 2}, {1, 3}, {-1, 2}};
  }
}

std::vector<Corner> quarterPointsInside(std::vector<Corner> const& polygon) {
  auto inside = std::vector<Corner>();
  for (auto s = std::int64_t{-8}; s <= 32; ++s) {
    for (auto t = std::int64_t{-8}; t <= 32; ++t) {
      auto strictly = true;
      for (auto i = std::size_t{0}; i < polygon.size(); ++i) {
        auto const& from = polygon[i];
        auto const& to = polygon[(i + 1) % polygon.size()];
        const auto cross = 4 * (to[0] - from[0]) * (t - 4 * from[1]) - 4 * (to[1] - from[1]) * (s - 4 * from[0]);
        strictly = strictly && cross > 0;
      }
      if (strictly) {
        inside.push_back({s, t});
      }
    }
  }
  return inside;
}

std::optional<InPlaneFace> inPlaneFace(Generator& generator, std::vector<Corner> const& polygon) {
  const auto quarter = quarterPointsInside(polygon);
  const auto at = quarter[static_cast<std::size_t>(generator.integer(0, std::ssize(quarter) - 1))];
  auto a = drawLattice(generator, std::int64_t{1} << 22);
  auto u = drawLattice(generator, std::int64_t{1} << 21);
  auto v = drawLattice(generator, std::int64_t{1} << 21);
  auto receiver = combination(a, 4, at[0], u, at[1], v);
  if (receiver[1] < 0) {
    a[1] = -a[1];
    u[1] = -u[1];
    v[1] = -v[1];
    receiver = combination(a, 4, at[0], u, at[1], v);
  }
  if (receiver[1] < (std::int64_t{1} << (kReceiverShift - 4)) || !fitsFloat(receiver)) {
    return std::nullopt;
  }
  auto corners = std::vector<Lattice>();
  for (auto const& corner : polygon) {
    corners.push_back(combination(a, 1, corner[0], u, corner[1], v));
    if (!fitsFloat(corners.back())) {
      return std::nullopt;
    }
  }
  auto face = InPlaneFace{{}, latticePoint(receiver, kReceiverShift), receiver, crossOf(u, v)};
  auto exact = isExactly(face.receiver, kReceiverShift, receiver);
  for (auto i = std::size_t{0}; i < corners.size(); ++i) {
    face.loop.push_back(latticePoint(corners[i], kVertexShift));
    exact = exact && isExactly(face.loop.back(), kVertexShift, corners[i]);
  }
  if (!exact) {
    return std::nullopt;
  }
  return face;
}

std::optional<InPlaneFace> inPlaneFaceWithin(Generator& generator, std::vector<Corner> const& polygon) {
  for (auto attempt = 0; attempt < 400; ++attempt) {
    if (auto face = inPlaneFace(generator, polygon)) {
      return face;
    }
  }
  return std::nullopt;
}

WideReal naiveDeterminant(GMANPoint const& v0, GMANPoint const& v1, GMANPoint const& v2, GMANPoint const& p) {
  const auto difference = [&v0](GMANPoint const& q) {
    return gman::Vector<WideReal>(static_cast<WideReal>(q.getX()) - v0.getX(),
                                  static_cast<WideReal>(q.getY()) - v0.getY(),
                                  static_cast<WideReal>(q.getZ()) - v0.getZ());
  };
  return difference(v1).cross(difference(v2)).dot(difference(p));
}

bool differenceIsInexactInFloat(GMANPoint const& from, GMANPoint const& to) {
  const auto inexact = [](RtFloat a, RtFloat b) {
    const auto exact = static_cast<WideReal>(a) - static_cast<WideReal>(b);
    return static_cast<WideReal>(static_cast<float>(exact)) != exact;
  };
  return inexact(to.getX(), from.getX()) || inexact(to.getY(), from.getY()) || inexact(to.getZ(), from.getZ());
}

template <typename Tally> void addCounts(Tally& total, Tally const& other) {
  for (const auto count : Tally::counts) {
    total.*count += other.*count;
  }
}

template <typename Tally, typename ReadWinding>
Tally readFace(InPlaneFace const& face, std::size_t index, ReadWinding const& readEachWinding) {
  auto reading = Tally{};
  reading.faces = 1;
  for (const auto reversed : {false, true}) {
    auto loop = face.loop;
    if (reversed) {
      std::ranges::reverse(loop);
    }
    addCounts(reading, readEachWinding(face, index, loop, reversed));
  }
  return reading;
}

template <typename Tally, typename ReadWinding>
Tally readFaces(std::size_t sides, Generator& generator, ReadWinding const& readEachWinding) {
  auto tally = Tally{};
  for (auto i = std::size_t{0}; i < kInPlaneFaces; ++i) {
    const auto face = inPlaneFaceWithin(generator, polygonOf(sides));
    if (face) {
      addCounts(tally, readFace<Tally>(*face, i, readEachWinding));
    }
  }
  return tally;
}

struct InPlaneTally {
  std::size_t faces = 0;
  std::size_t aloneDraws = 0;
  std::size_t besideAdds = 0;
  std::size_t naiveNonzero = 0;
  std::size_t floatInexact = 0;
  std::size_t floatNormalAdmits = 0;

  static constexpr auto counts =
      std::array{&InPlaneTally::faces,        &InPlaneTally::aloneDraws,   &InPlaneTally::besideAdds,
                 &InPlaneTally::naiveNonzero, &InPlaneTally::floatInexact, &InPlaneTally::floatNormalAdmits};
};

bool readsInFrontOfFloatPlane(GMANPoint const& corner, GMANVector const& normal, GMANPoint const& receiver) {
  const auto toReceiver = gman::Vector<WideReal>(static_cast<WideReal>(receiver.getX()) - corner.getX(),
                                                 static_cast<WideReal>(receiver.getY()) - corner.getY(),
                                                 static_cast<WideReal>(receiver.getZ()) - corner.getZ());
  return toReceiver.dot(gman::Vector<WideReal>(normal)) > 0;
}

InPlaneTally readWinding(std::vector<GMANPoint> const& loop, GMANPoint const& receiver, gman::Emitter const& square) {
  const auto alone = MeshEmitter({loop});
  const auto beside = MeshEmitter({squareLoop(1.0f, 0.0f), loop});
  auto const& normal = alone.mesh->getFace(0).getPlaneNormal();
  const auto aloneSilent = silentFrom(alone.emitter(), receiver, meanOf(loop));
  const auto besideAdds =
      addsNothing(readTriangleTerm(beside.emitter(), square, receiver, GMANPoint(0.5f, 0.0f, 0.25f)));
  auto reading = InPlaneTally{};
  reading.aloneDraws = aloneSilent ? 0 : 1;
  reading.besideAdds = besideAdds ? 0 : 1;
  for (auto fan = std::size_t{1}; fan + 1 < loop.size(); ++fan) {
    reading.naiveNonzero += naiveDeterminant(loop[0], loop[fan], loop[fan + 1], receiver) != 0 ? 1 : 0;
    reading.floatNormalAdmits += (fan >= 2 && readsInFrontOfFloatPlane(loop[0], normal, receiver)) ? 1 : 0;
    if (differenceIsInexactInFloat(loop[0], loop[fan]) || differenceIsInexactInFloat(loop[0], receiver)) {
      ++reading.floatInexact;
    }
  }
  return reading;
}

void testInPlaneFaces() {
  const auto square = MeshEmitter({squareLoop(1.0f, 0.0f)});
  auto generator = Generator(kInPlaneSeed);
  for (auto const& [sides, name] : kPolygonKinds) {
    auto failures = FailureLog{kInPlaneSeed};
    const auto tally = readFaces<InPlaneTally>(
        sides, generator,
        [&](InPlaneFace const& face, std::size_t index, std::vector<GMANPoint> const& loop, bool reversed) {
          const auto winding = readWinding(loop, face.receiver, square.emitter());
          if (winding.aloneDraws + winding.besideAdds > 0) {
            failures.print(std::format("{}, face {}{}", name, index, reversed ? ", reversed" : ""), loop,
                           face.receiver);
          }
          return winding;
        });
    std::printf("  tilted %s with float corners and receivers exactly in its plane: %zu faces; %zu alone draw, %zu add "
                "to the square; the naive determinant is nonzero for %zu fan triangles, a float difference is inexact "
                "for %zu, the float normal admits %zu past the first\n",
                name, tally.faces, tally.aloneDraws, tally.besideAdds, tally.naiveNonzero, tally.floatInexact,
                tally.floatNormalAdmits);
    const auto label = std::string("tilted ") + name + " with float corners, receivers exactly in its plane";
    check(tally.faces > kInPlaneFaces / 2, label + ": most draws of a face and receiver are made exactly");
    check(tally.aloneDraws == 0, label + ": the face alone draws nothing in either winding");
    check(tally.besideAdds == 0, label + ": beside the square it adds nothing in either winding");
    check(tally.naiveNonzero > 0, label + ": a naive determinant of the fan triangles is nonzero for some");
    check(tally.floatInexact > 0, label + ": some difference from the first corner is inexact in float");
    if (sides >= 4) {
      check(tally.floatNormalAdmits > 0,
            label + ": the float normal admits a receiver for some fan triangle past the first");
    }
  }
}

struct OffPlaneReceiver {
  GMANPoint at;
  int side;
};

std::vector<OffPlaneReceiver> latticeStepsFrom(InPlaneFace const& face) {
  auto steps = std::vector<OffPlaneReceiver>();
  for (auto axis = std::size_t{0}; axis < 3; ++axis) {
    for (const auto direction : {std::int64_t{-1}, std::int64_t{1}}) {
      auto stepped = face.receiverAt;
      stepped[axis] += direction;
      const auto at = latticePoint(stepped, kReceiverShift);
      if (fitsFloat(stepped) && isExactly(at, kReceiverShift, stepped)) {
        steps.push_back({at, signOf(direction * face.normal[axis])});
      }
    }
  }
  return steps;
}

struct OffPlaneTally {
  std::size_t faces = 0;
  std::size_t behind = 0;
  std::size_t behindReadInFront = 0;
  std::size_t inPlane = 0;
  std::size_t inFront = 0;
  std::size_t inFrontDraws = 0;
  std::size_t drawsNotInFront = 0;

  static constexpr auto counts = std::array{
      &OffPlaneTally::faces,   &OffPlaneTally::behind,       &OffPlaneTally::behindReadInFront, &OffPlaneTally::inPlane,
      &OffPlaneTally::inFront, &OffPlaneTally::inFrontDraws, &OffPlaneTally::drawsNotInFront};
};

OffPlaneTally readOffPlane(std::vector<GMANPoint> const& loop, std::vector<OffPlaneReceiver> const& receivers,
                           int winding, std::string const& what, FailureLog& failures) {
  const auto face = MeshEmitter({loop});
  auto const& normal = face.mesh->getFace(0).getPlaneNormal();
  const auto hit = meanOf(loop);
  auto reading = OffPlaneTally{};
  for (auto const& receiver : receivers) {
    const auto side = receiver.side * winding;
    if (side > 0) {
      ++reading.inFront;
      reading.inFrontDraws += drawsFrom(face.emitter(), receiver.at, hit) ? 1 : 0;
      continue;
    }
    if (side < 0) {
      ++reading.behind;
      reading.behindReadInFront += readsInFrontOfFloatPlane(loop[0], normal, receiver.at) ? 1 : 0;
    } else {
      ++reading.inPlane;
    }
    if (!silentFrom(face.emitter(), receiver.at, hit)) {
      ++reading.drawsNotInFront;
      failures.print(what, loop, receiver.at);
    }
  }
  return reading;
}

void testReceiversOffPlane() {
  auto generator = Generator(kOffPlaneSeed);
  for (auto const& [sides, name] : kPolygonKinds) {
    auto failures = FailureLog{kOffPlaneSeed};
    const auto tally = readFaces<OffPlaneTally>(
        sides, generator,
        [&](InPlaneFace const& face, std::size_t index, std::vector<GMANPoint> const& loop, bool reversed) {
          const auto what = std::format("{}, face {}{}, a receiver one lattice step off its plane draws", name, index,
                                        reversed ? ", reversed" : "");
          return readOffPlane(loop, latticeStepsFrom(face), reversed ? -1 : 1, what, failures);
        });
    std::printf("  tilted %s, receivers one 2^-23 step off its plane: %zu faces; %zu receivers exactly behind it, of "
                "which the float plane reads %zu in front; %zu in its plane; %zu in front, of which %zu draw; %zu "
                "behind it or in its plane draw\n",
                name, tally.faces, tally.behind, tally.behindReadInFront, tally.inPlane, tally.inFront,
                tally.inFrontDraws, tally.drawsNotInFront);
    const auto label = std::string("tilted ") + name + " with float corners, receivers one lattice step off its plane";
    check(tally.faces > kInPlaneFaces / 2, label + ": most draws of a face and receiver are made exactly");
    check(tally.behind > 0, label + ": some receivers lie exactly behind the face");
    check(tally.drawsNotInFront == 0,
          label + ": a receiver exactly behind the face or in its plane draws nothing in either winding");
    if (kSingleRtFloat) {
      check(tally.behindReadInFront > 0,
            label + ": the float plane reads some receiver exactly behind the face as in front of it");
    }
    check(tally.inFrontDraws > 0, label + ": some receiver exactly in front of the face draws");
  }
}

std::optional<Lattice> latticeOf(GMANPoint const& p, int shift) {
  const auto scaled = [shift](RtFloat coordinate) {
    return static_cast<std::int64_t>(std::ldexp(static_cast<WideReal>(coordinate), shift));
  };
  const auto k = Lattice{scaled(p.getX()), scaled(p.getY()), scaled(p.getZ())};
  if (!isExactly(p, shift, k)) {
    return std::nullopt;
  }
  return k;
}

// The determinant is evaluated modulo 2^64, so its sign is exact while |det| < 2^63.
int integerSide(std::array<Lattice, 4> const& k) {
  const auto at = [&k](std::size_t point, std::size_t axis) {
    return static_cast<std::uint64_t>(k[point][axis]) - static_cast<std::uint64_t>(k[0][axis]);
  };
  const auto cx = at(1, 1) * at(2, 2) - at(1, 2) * at(2, 1);
  const auto cy = at(1, 2) * at(2, 0) - at(1, 0) * at(2, 2);
  const auto cz = at(1, 0) * at(2, 1) - at(1, 1) * at(2, 0);
  const auto determinant = cx * at(3, 0) + cy * at(3, 1) + cz * at(3, 2);
  return signOf(static_cast<std::int64_t>(determinant));
}

std::optional<int> integerSideOf(GMANPoint const& a, GMANPoint const& b, GMANPoint const& c, GMANPoint const& p) {
  const auto ka = latticeOf(a, kFixedShift);
  const auto kb = latticeOf(b, kFixedShift);
  const auto kc = latticeOf(c, kFixedShift);
  const auto kp = latticeOf(p, kFixedShift);
  if (!ka || !kb || !kc || !kp) {
    return std::nullopt;
  }
  return integerSide({*ka, *kb, *kc, *kp});
}

void testReceiverBehindFixedFace() {
  const auto v0 = GMANPoint(0x1.d68e8p-4f, 0x1.1a64a8p+0f, -0x1.1ca58p-4f);
  const auto v1 = GMANPoint(0x1.63acfp-1f, -0x1.7e958p-4f, -0x1.edc2fp-1f);
  const auto v2 = GMANPoint(0x1.8cf6cp-1f, 0x1.7ccbfp-1f, -0x1.71cf38p+0f);
  const auto receiver = GMANPoint(0x1.166424p-1f, 0x1.30598ap-1f, -0x1.bac6ccp-1f);
  const auto face = MeshEmitter({{v0, v1, v2}});
  const auto label = std::string("triangle, receiver one float step behind its plane");
  check(integerSideOf(v0, v1, v2, receiver) == -1, label + ": the receiver lies exactly behind the face");
  if (kSingleRtFloat) {
    check(readsInFrontOfFloatPlane(v0, face.mesh->getFace(0).getPlaneNormal(), receiver),
          label + ": the float plane reads the receiver in front of the face");
  }
  check(silentFrom(face.emitter(), receiver, meanOf({v0, v1, v2})),
        label + ": every draw is zero and lightSolidAnglePdf answers 0");
}

RtFloat coordinateOf(GMANPoint const& point, std::size_t axis) {
  if (axis == 0) {
    return point.getX();
  }
  if (axis == 1) {
    return point.getY();
  }
  return point.getZ();
}

void testComparableMagnitudeFace() {
  const auto a = GMANPoint(1.7721352577209473f, -1.2384676933288574f, -0.8207221031188965f);
  const auto b = GMANPoint(2.1580147743225098f, -2.5038695335388184f, -2.6833643913269043f);
  const auto c = GMANPoint(3.656303882598877f, -0.4148726463317871f, 0.5031037330627441f);
  const auto p = GMANPoint(2.3396472930908203f, -1.34891939163208f, -0.9554262161254883f);
  const auto exactlyInPlane = [](GMANPoint const& origin, GMANPoint const& u, GMANPoint const& v, GMANPoint const& q) {
    const auto integer = [](RtFloat x) {
      return static_cast<std::int64_t>(std::ldexp(static_cast<WideReal>(x), kExactShift));
    };
    const auto at = [&](std::size_t axis) {
      return 4 * (integer(coordinateOf(q, axis)) - integer(coordinateOf(origin, axis))) ==
             (integer(coordinateOf(u, axis)) - integer(coordinateOf(origin, axis))) +
                 (integer(coordinateOf(v, axis)) - integer(coordinateOf(origin, axis)));
    };
    return at(0) && at(1) && at(2);
  };
  check(exactlyInPlane(a, b, c, p), "comparable-magnitude face: the receiver is a + (b - a) / 4 + (c - a) / 4 exactly");
  checkDegenerate(MeshEmitter({{a, c, b}}).emitter(), p, meanOf({a, b, c}),
                  "triangle of corners filling 24 bits, receiver in its plane");

  const auto mirrored = [](GMANPoint const& q) { return GMANPoint(q.getX(), -q.getY(), q.getZ()); };
  const auto above = mirrored(p);
  check(exactlyInPlane(mirrored(a), mirrored(b), mirrored(c), above),
        "mirrored comparable-magnitude face: the receiver is in its plane exactly");
  checkTiltedEdge({mirrored(a), mirrored(c), mirrored(b)}, above, "inside a triangle of corners filling 24 bits");
  checkTiltedEdge({mirrored(a), mirrored(b), mirrored(c)}, above,
                  "inside a triangle of corners filling 24 bits, reversed winding");
}

void testDegenerateReceivers() {
  const auto triangle = MeshEmitter({triangleLoop(1.0f)});
  const auto centroid = GMANPoint(0.0f, 0.0f, -1.0f / 3.0f);
  checkDegenerate(triangle.emitter(), GMANPoint(0.0f, 0.0f, 1.0f), centroid, "triangle, receiver at a vertex");
  checkDegenerate(triangle.emitter(), GMANPoint(-0.5f, 0.0f, 0.0f), centroid, "triangle, receiver on an edge");
  checkDegenerate(triangle.emitter(), GMANPoint(0.0f, 0.0f, -3.0f), centroid,
                  "triangle, receiver in its plane outside it");
  checkDegenerate(triangle.emitter(), GMANPoint(0.0f, -1.0f, 0.0f), centroid, "triangle, receiver behind it");

  const auto point = GMANPoint(0.5f, 0.0f, 0.5f);
  const auto equal = MeshEmitter({{point, point, point}});
  checkDegenerate(equal.emitter(), GMANPoint(0.5f, 1.0f, 0.5f), point, "mesh of three equal vertices");
  const auto collinear =
      MeshEmitter({{GMANPoint(-1.0f, 0.0f, 0.0f), GMANPoint(0.0f, 0.0f, 0.0f), GMANPoint(1.0f, 0.0f, 0.0f)}});
  checkDegenerate(collinear.emitter(), GMANPoint(0.0f, 1.0f, 0.0f), GMANPoint(1.0f, 0.0f, 0.0f),
                  "mesh of three collinear vertices");

  const auto vertex = GMANPoint(0.25f, 0.25f, 1.0f);
  const auto tilted =
      MeshEmitter({squareLoop(1.0f, 0.0f), {GMANPoint(0.0f, 0.0f, 0.0f), vertex, GMANPoint(0.0f, 0.5f, -1.0f)}});
  const auto square = MeshEmitter({squareLoop(1.0f, 0.0f)});
  checkSquareAlone(tilted.emitter(), square.emitter(), vertex, GMANPoint(0.5f, 0.0f, 0.25f),
                   "square beside a tilted triangle, receiver at the triangle's vertex");

  const auto disk = DiskEmitter(1.0f, 360.0f, GMANMatrix4());
  checkDegenerate(disk.emitter(), GMANPoint(0.5f, 0.0f, 0.0f), GMANPoint(-0.5f, 0.0f, 0.0f),
                  "disk, receiver in its plane");
  checkDegenerate(disk.emitter(), GMANPoint(0.0f, 0.0f, 1.0f), GMANPoint(0.5f, 0.0f, 0.0f), "disk, receiver behind it");

  const auto sphere = SphereEmitter(1.0f, -1.0f, 1.0f, 360.0f, GMANMatrix4());
  checkDegenerate(sphere.emitter(), GMANPoint(0.0f, 0.0f, 0.0f), GMANPoint(0.0f, 0.0f, -1.0f),
                  "sphere, receiver at its centre");
  checkDegenerate(sphere.emitter(), GMANPoint(0.0f, 0.0f, -1.0f), GMANPoint(0.0f, 0.0f, 1.0f),
                  "sphere, receiver on its surface");
}

struct TiltedPlacement {
  RtFloat a;
  RtFloat b;
  RtFloat scale;
};

RtFloat roundedToBits(WideReal v, int bits) {
  auto exponent = 0;
  const auto mantissa = std::frexp(v, &exponent);
  return static_cast<RtFloat>(std::ldexp(std::nearbyint(std::ldexp(mantissa, bits)), exponent - bits));
}

GMANMatrix4 matrixOf(TiltedPlacement const& placement) {
  const RtMatrix rows = {{1, 0, placement.a, 0}, {0, 1, placement.b, 0}, {0, 0, placement.scale, 0}, {0, 0, 0, 1}};
  return GMANMatrix4(rows);
}

WideReal liftOf(TiltedPlacement const& placement, RtFloat height) {
  return static_cast<WideReal>(placement.scale) * static_cast<WideReal>(height);
}

void addIfFloatExact(std::vector<GMANPoint>& receivers, RtFloat x, RtFloat y, WideReal z) {
  const auto rounded = static_cast<RtFloat>(z);
  if (static_cast<WideReal>(rounded) == z) {
    receivers.emplace_back(x, y, rounded);
  }
}

std::vector<GMANPoint> receiversInPlane(TiltedPlacement const& placement, RtFloat height) {
  const auto lift = liftOf(placement, height);
  auto receivers = std::vector<GMANPoint>();
  for (auto k = -kReceiverSteps; k <= kReceiverSteps; ++k) {
    if (k == 0) {
      continue;
    }
    const auto t = static_cast<WideReal>(k) * kReceiverStep;
    addIfFloatExact(receivers, static_cast<RtFloat>(t), 0, static_cast<WideReal>(placement.a) * t + lift);
    addIfFloatExact(receivers, 0, static_cast<RtFloat>(t), static_cast<WideReal>(placement.b) * t + lift);
  }
  return receivers;
}

GMANPoint diskHit(TiltedPlacement const& placement, RtFloat height) {
  const auto z = static_cast<WideReal>(placement.a) * kDiskHitX + static_cast<WideReal>(placement.b) * kDiskHitY +
                 liftOf(placement, height);
  return GMANPoint(kDiskHitX, kDiskHitY, static_cast<RtFloat>(z));
}

GMANPoint steppedToward(GMANPoint const& p, RtFloat direction) {
  return GMANPoint(p.getX(), p.getY(), std::nextafter(p.getZ(), direction));
}

std::size_t answeringReceivers(gman::Emitter const& emitter, std::vector<GMANPoint> const& receivers,
                               GMANPoint const& hit) {
  return static_cast<std::size_t>(
      std::ranges::count_if(receivers, [&](GMANPoint const& p) { return !silentFrom(emitter, p, hit); }));
}

std::size_t misreadSteps(gman::Emitter const& emitter, std::vector<GMANPoint> const& receivers, GMANPoint const& hit,
                         RtFloat toFront) {
  auto misread = std::size_t{0};
  for (auto const& p : receivers) {
    if (!drawsFrom(emitter, steppedToward(p, toFront), hit)) {
      ++misread;
    }
    if (!silentFrom(emitter, steppedToward(p, -toFront), hit)) {
      ++misread;
    }
  }
  return misread;
}

void checkTiltedDisk(TiltedPlacement const& placement, DiskSetting const& setting) {
  const auto disk = DiskEmitter(1.0f, setting.thetamax, matrixOf(placement), setting.height);
  const auto receivers = receiversInPlane(placement, setting.height);
  const auto hit = diskHit(placement, setting.height);
  const auto label = std::format("tilted disk a = {}, b = {}, s = {}, thetamax {}, height {}", placement.a, placement.b,
                                 placement.scale, setting.thetamax, setting.height);
  const auto answering = answeringReceivers(disk.emitter(), receivers, hit);
  std::printf("  %s: %zu of %zu in-plane receivers answer a draw or a density\n", label.c_str(), answering,
              receivers.size());
  check(!receivers.empty(), label + ": the plane holds receivers exact in RtFloat");
  check(answering == 0, label + ": every receiver in its plane draws nothing and lightSolidAnglePdf answers 0");
  if (setting.thetamax < kFullDiskDegrees) {
    return;
  }
  const auto toFront = placement.scale > 0 ? -kInfinity : kInfinity;
  const auto misread = misreadSteps(disk.emitter(), receivers, hit, toFront);
  std::printf("  %s: %zu one-step receivers answer wrongly\n", label.c_str(), misread);
  check(misread == 0, label + ": a receiver one float step in front draws, one behind draws nothing");
}

void testTiltedDiskPlane() {
  for (auto const& [tiltA, tiltB] : kTilts) {
    const auto a = roundedToBits(tiltA, kTiltBits);
    const auto b = roundedToBits(tiltB, kTiltBits);
    for (const auto scale : kTiltScales) {
      for (auto const& setting : kDiskSettings) {
        checkTiltedDisk({a, b, scale}, setting);
      }
    }
  }
}

} // namespace

int main() {
  testAccuracy();
  testNearPlane();
  testFarReceivers();
  testTiltedFaceEdges();
  testTiltedFacePlane();
  testSliverFans();
  testComparableMagnitudeFace();
  testInPlaneFaces();
  testReceiverBehindFixedFace();
  testReceiversOffPlane();
  testDegenerateReceivers();
  testTiltedDiskPlane();

  return checkSummary(
      "gman::sample and gman::lightSolidAnglePdf stay accurate near and answer zero at degenerate receivers");
}
