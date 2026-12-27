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
 *    radius 1 seen from 1e-6 above its centre draws through its bounding
 *    square, whose solid angle on its axis is 4 asin(1 / (1 + h^2)); a
 *    triangle with s = 1e-6, its corners (-s, 0, -s), (0, 0, s) and (s, 0, -s),
 *    seen from 1 away has solid angle its area 2 s^2 over 1.
 * near the plane: a receiver 1e-6 from the plane of a square mesh, of a mesh
 *    of two coplanar faces sharing an edge, over the shared edge's midpoint,
 *    and of a square beside a second coplanar face, draws, each accepted draw
 *    reports 1 / (2 pi), and lightSolidAnglePdf answers it.
 * far receivers: a square mesh of half-side 0.5 with a vertex followed by a
 *    copy one float away, seen from 1000 on its axis, reports 1 over the
 *    square's solid angle 4 asin(0.25 / (0.25 + d^2)).
 * a tilted face: a receiver exactly in the plane of a tilted triangle, inside
 *    it, adds nothing to the mesh when the triangle sits beside the square of
 *    half-side 1: the mesh draws nothing or every accepted draw reports the pdf
 *    the square alone gives from that receiver, and lightSolidAnglePdf agrees.
 *    The triangle alone draws nothing. The receivers are three points, for a
 *    triangle of either winding. A receiver at a tilted triangle's vertex lies
 *    in its plane too, so the square beside it still draws: at least one draw
 *    is accepted, and every accepted draw and lightSolidAnglePdf report the pdf
 *    the square alone gives.
 * slivers: a planar pentagon with a vertex on an edge, rotated at random and
 *    rounded to float, has a fan triangle of positive area whose cross can
 *    point against the face. A receiver one unit behind such a face draws
 *    nothing and lightSolidAnglePdf answers 0, and one a unit in front draws.
 *    A fixed pentagon, whose receiver behind it a fan triangle's side alone
 *    admits, is checked first. A failing case prints its seed, corners and
 *    receiver as hexadecimal floats.
 * tilted lamps: a triangle, a quad and a pentagon with a vertex on an edge,
 *    each with a copy of itself two units in front, facing it, in the same
 *    mesh. Their corners come from a random placement rounded to float, are
 *    typed in steps of 0.1 or lie exactly on a 1/64 lattice. The mesh subtends
 *    what its two faces subtend alone, in every draw and in
 *    lightSolidAnglePdf. From one unit in front of the lamp it sees both faces.
 *    From one unit behind, from a corner and, on the lattice, from anywhere
 *    else in the lamp's plane (the vertex on an edge, its edges' midpoints and
 *    quarter points, inside it and outside it) it sees the facing copy alone.
 *    Rounding puts those other points of the remaining lamps on either side of
 *    the lamp, and the mesh reads as its faces do. A failing case prints its
 *    seed, corners and receiver.
 * degenerate: a receiver at a triangle's vertex, on its edge, in its plane
 *    outside it and behind it, over a mesh of equal vertices and of collinear
 *    ones, in a disk's plane and behind it, at the centre of a disk turned
 *    about y, at the centre of a smaller one turned about x and then y, and at
 *    a sphere's centre and on its surface, sees no solid angle: sample answers
 *    zero in every field and lightSolidAnglePdf answers 0 for a hit on the
 *    emitter whose normal points at the receiver.
 * plane sides: a tilted disk of radius 1 placed as the lamps' corners are,
 *    plain and mirrored. A receiver 0.25 and 1 in front of its centre draws,
 *    and one behind it or at it draws nothing. A receiver elsewhere in its
 *    plane, inside, on its rim and outside, draws nothing where the placement
 *    is exact; where rounding puts it on either side, it subtends nothing or at
 *    most a hemisphere. A receiver in front of a disk at height -2 draws.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <format>
#include <memory>
#include <numbers>
#include <string>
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
constexpr std::size_t kSliverFaces = 300;
constexpr std::uint64_t kSliverSeed = 11;
constexpr std::uint64_t kLampSeed = 12;
constexpr std::uint64_t kDiskSeed = 13;
constexpr std::size_t kPlacements = 8;
constexpr WideReal kHemispherePdf = (1 - kEdgeTolerance) / kTwoPi;
enum class Corners { rounded, typed, exact };
constexpr std::array<std::pair<Corners, char const*>, 3> kCornerKinds = {
    std::pair{Corners::rounded, "rounded"}, std::pair{Corners::typed, "typed"}, std::pair{Corners::exact, "exact"}};
constexpr std::size_t kReportedFailures = 2;
const GMANColor kRadiance(1.0f, 2.0f, 3.0f);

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

void checkTriangleTerm(gman::Emitter const& mesh, gman::Emitter const& square, GMANPoint const& p, GMANPoint const& hit,
                       std::string const& label) {
  const auto draws = gridDraws(mesh, p);
  const auto reference = firstAcceptedPdf(gridDraws(square, p));
  check(allFinite(draws), label + ": every field of every draw is finite");
  check(reference > 0, label + ": the square alone draws");
  if (!(reference > 0)) {
    return;
  }
  const auto reading = readAgainst(draws, reference);
  const auto expected = reading.accepted == 0 ? WideReal{0} : reference;
  const auto pdf = gman::lightSolidAnglePdf(mesh, p, hit, normalPointingAt(p, hit));
  const auto pdfError = std::fabs(static_cast<WideReal>(pdf) - expected) / reference;
  report(label, reading, pdfError);
  check(reading.worst <= kEdgeTolerance, label + ": every accepted draw reports the pdf the square alone gives");
  check(pdfError <= kEdgeTolerance,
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
  constexpr RtFloat h = 1.0e-6f;
  checkSolidAngle(disk.emitter(), GMANPoint(0.0f, 0.0f, h), GMANPoint(0.5f, 0.25f, 0.0f),
                  squareAxisSolidAngle(static_cast<WideReal>(h)), kDiskTolerance,
                  "disk, receiver 1e-6 above its centre");

  const auto triangle = MeshEmitter({triangleLoop(kTinyTriangle)});
  const auto s = static_cast<WideReal>(kTinyTriangle);
  checkSolidAngle(triangle.emitter(), GMANPoint(0.0f, 1.0f, 0.0f), GMANPoint(0.0f, 0.0f, -kTinyTriangle / 3.0f),
                  2 * s * s, kTriangleTolerance, "triangle with s of 1e-6 seen from 1 away");
}

void testNearPlane() {
  const auto square = MeshEmitter({squareLoop(1.0f, 0.0f)});
  const auto twoFaces =
      MeshEmitter({upRectangle(-1.0f, 0.0f, -0.5f, 0.5f, 0.0f), upRectangle(0.0f, 1.0f, -0.5f, 0.5f, 0.0f)});
  const auto squareBesideFace = MeshEmitter({squareLoop(1.0f, 0.0f), upRectangle(2.0f, 3.0f, -1.0f, 1.0f, 0.0f)});
  const auto p = GMANPoint(0.0f, 1.0e-6f, 0.0f);
  const auto hit = GMANPoint(0.5f, 0.0f, 0.25f);
  checkSolidAngle(square.emitter(), p, hit, kTwoPi, kNearPlaneTolerance, "square mesh, receiver 1e-6 off its plane");
  checkSolidAngle(twoFaces.emitter(), p, hit, kTwoPi, kNearPlaneTolerance,
                  "two coplanar faces, receiver 1e-6 over their shared edge");
  checkSolidAngle(squareBesideFace.emitter(), p, hit, kTwoPi, kNearPlaneTolerance,
                  "square beside a coplanar face, receiver 1e-6 off its plane");
}

// 4 asin(a^2 / (a^2 + d^2)), the solid angle of the square of half-side a seen
// on its axis from d.
WideReal distantSquareSolidAngle(WideReal a, WideReal d) { return 4 * std::asin(a * a / (a * a + d * d)); }

void testFarReceivers() {
  const auto a = kSquareHalfSide;
  const auto b = std::nextafter(-a, 0.0f);
  const auto nearDuplicate = MeshEmitter({{GMANPoint(-a, 0.0f, -a), GMANPoint(-a, 0.0f, a), GMANPoint(b, 0.0f, a),
                                           GMANPoint(a, 0.0f, a), GMANPoint(a, 0.0f, -a)}});
  constexpr RtFloat d = 1000.0f;
  checkSolidAngle(nearDuplicate.emitter(), GMANPoint(0.0f, d, 0.0f), GMANPoint(0.25f, 0.0f, 0.25f),
                  distantSquareSolidAngle(a, static_cast<WideReal>(d)), kFarTolerance,
                  "square with a near-duplicate vertex, receiver 1000 away");
}

GMANPoint centroidOf(std::vector<GMANPoint> const& triangle) {
  const auto mean = [&triangle](auto coordinate) {
    return (coordinate(triangle[0]) + coordinate(triangle[1]) + coordinate(triangle[2])) / 3.0f;
  };
  return GMANPoint(mean([](GMANPoint const& q) { return q.getX(); }), mean([](GMANPoint const& q) { return q.getY(); }),
                   mean([](GMANPoint const& q) { return q.getZ(); }));
}

void checkTiltedFace(std::vector<GMANPoint> const& triangle, GMANPoint const& p, std::string const& name) {
  const auto square = MeshEmitter({squareLoop(1.0f, 0.0f)});
  const auto beside = MeshEmitter({squareLoop(1.0f, 0.0f), triangle});
  const auto alone = MeshEmitter({triangle});
  checkTriangleTerm(beside.emitter(), square.emitter(), p, GMANPoint(0.5f, 0.0f, 0.25f),
                    "square beside a tilted triangle, receiver " + name);
  checkDegenerate(alone.emitter(), p, centroidOf(triangle), "tilted triangle alone, receiver " + name);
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
    checkTiltedFace({v0, v1, v2}, p, name);
    checkTiltedFace({v0, v2, v1}, p, name + ", reversed winding");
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

// A plane's frame: the point at (s, t) is (origin + s alongS + t alongT) / steps.
struct Frame {
  Triple origin;
  Triple alongS;
  Triple alongT;
  WideReal steps;

  GMANPoint at(WideReal s, WideReal t) const {
    const auto component = [&](std::size_t axis) {
      return static_cast<RtFloat>((origin[axis] + s * alongS[axis] + t * alongT[axis]) / steps);
    };
    return GMANPoint(component(0), component(1), component(2));
  }
};

Triple offsetOf(GMANPoint const& from, GMANPoint const& to) {
  return {static_cast<WideReal>(to.getX()) - from.getX(), static_cast<WideReal>(to.getY()) - from.getY(),
          static_cast<WideReal>(to.getZ()) - from.getZ()};
}

Frame randomFrame(Generator& generator, Corners corners) {
  if (corners == Corners::rounded) {
    const auto placement = randomPlacement(generator);
    const auto origin = placed(placement, {0, 0});
    return {offsetOf(GMANPoint(0.0f, 0.0f, 0.0f), origin), offsetOf(origin, placed(placement, {1, 0})),
            offsetOf(origin, placed(placement, {0, 1})), 1};
  }
  const auto steps = corners == Corners::typed ? WideReal{10} : WideReal{64};
  const auto draw = [&generator, reach = 2 * steps]() {
    return Triple{std::round(generator.real(-reach, reach)), std::round(generator.real(-reach, reach)),
                  std::round(generator.real(-reach, reach))};
  };
  return {draw(), draw(), draw(), steps};
}

// inPlane: in the lamp's plane exactly, so only the facing face is seen.
// nearPlane: in its plane up to rounding, so either side.
enum class Sight { inPlane, nearPlane, front, behind };

struct Receiver {
  GMANPoint at;
  Sight sight;
};

GMANPoint between(GMANPoint const& from, GMANPoint const& to, WideReal fraction) {
  const auto step = offsetOf(from, to);
  return GMANPoint(static_cast<RtFloat>(from.getX() + fraction * step[0]),
                   static_cast<RtFloat>(from.getY() + fraction * step[1]),
                   static_cast<RtFloat>(from.getZ() + fraction * step[2]));
}

std::vector<Receiver> receiversAbout(Frame const& frame, std::vector<Planar> const& shape,
                                     std::vector<GMANPoint> const& loop, GMANVector const& normal, Sight planar) {
  auto receivers = std::vector<Receiver>();
  for (auto i = std::size_t{0}; i < loop.size(); ++i) {
    auto const& next = loop[(i + 1) % loop.size()];
    // Rounding puts a vertex on an edge off the other fan triangles' planes.
    const auto onEdge = shape[i][0] == 0.5;
    receivers.push_back({loop[i], onEdge ? planar : Sight::inPlane});
    receivers.push_back({between(loop[i], next, 0.5), planar});
    receivers.push_back({between(loop[i], next, 0.25), planar});
  }
  for (auto const& q : {Planar{0.25, 0.25}, Planar{0.25, 0.5}, Planar{2, 0.5}, Planar{2, 0}, Planar{-0.5, -0.5}}) {
    receivers.push_back({frame.at(q[0], q[1]), planar});
  }
  receivers.push_back({offsetAlong(meanOf(loop), normal, 1.0f), Sight::front});
  receivers.push_back({offsetAlong(meanOf(loop), normal, -1.0f), Sight::behind});
  return receivers;
}

bool answersAs(gman::Emitter const& emitter, GMANPoint const& p, GMANPoint const& hit, WideReal pdfReference) {
  const auto draws = gridDraws(emitter, p);
  const auto reading = readAgainst(draws, pdfReference);
  const auto pdf = gman::lightSolidAnglePdf(emitter, p, hit, normalPointingAt(p, hit));
  return allFinite(draws) && reading.accepted == draws.size() && reading.worst <= kEdgeTolerance &&
         relativeError(pdf, pdfReference) <= kEdgeTolerance;
}

struct FacingPair {
  MeshEmitter lamp;
  MeshEmitter facing;
  MeshEmitter both;
  GMANPoint lampHit;
  GMANPoint facingHit;

  bool readsRight(Receiver const& receiver) const {
    auto const& p = receiver.at;
    const auto own = gman::lightSolidAnglePdf(lamp.emitter(), p, lampHit, normalPointingAt(p, lampHit));
    const auto other = gman::lightSolidAnglePdf(facing.emitter(), p, facingHit, normalPointingAt(p, facingHit));
    if (!(other > 0.0f) || (receiver.sight == Sight::front && !(own > 0.0f)) ||
        (receiver.sight == Sight::behind && own != 0.0f)) {
      return false;
    }
    auto solidAngle = 1 / static_cast<WideReal>(other);
    if (receiver.sight != Sight::inPlane && own > 0.0f) {
      solidAngle += 1 / static_cast<WideReal>(own);
    }
    return answersAs(both.emitter(), p, facingHit, 1 / solidAngle);
  }
};

void testTiltedLamps() {
  const auto shapes = std::array<std::pair<std::vector<Planar>, char const*>, 3>{
      std::pair{std::vector<Planar>{{0, 0}, {1, 0}, {0, 1}}, "triangle"},
      std::pair{std::vector<Planar>{{0, 0}, {1, 0}, {1, 1}, {0, 1}}, "quad"},
      std::pair{std::vector<Planar>{{0, 0}, {0.5, 0}, {1, 0}, {1, 1}, {0, 1}}, "pentagon"}};
  auto generator = Generator(kLampSeed);
  for (auto const& [corners, cornersName] : kCornerKinds) {
    const auto planar = corners == Corners::exact ? Sight::inPlane : Sight::nearPlane;
    for (auto const& [shape, shapeName] : shapes) {
      const auto label = std::format("tilted {} with {} corners, beside a face that faces it", shapeName, cornersName);
      auto failures = FailureLog{kLampSeed};
      for (auto i = std::size_t{0}; i < kPlacements; ++i) {
        const auto frame = randomFrame(generator, corners);
        auto loop = std::vector<GMANPoint>();
        for (auto const& q : shape) {
          loop.push_back(frame.at(q[0], q[1]));
        }
        const auto normal = MeshEmitter({loop}).mesh->getFace(0).getPlaneNormal();
        auto copy = loop;
        std::ranges::reverse(copy);
        for (auto& q : copy) {
          q = offsetAlong(q, normal, 2.0f);
        }
        const auto pair =
            FacingPair{MeshEmitter({loop}), MeshEmitter({copy}), MeshEmitter({loop, copy}), meanOf(loop), meanOf(copy)};
        for (auto const& receiver : receiversAbout(frame, shape, loop, normal, planar)) {
          if (!pair.readsRight(receiver)) {
            failures.print(label, loop, receiver.at);
          }
        }
      }
      check(failures.printed == 0, label + ": the mesh reads as its faces do from every receiver");
    }
  }
}

void checkDiskCentre(RtFloat radius, RtMatrix const& rows, std::string const& label) {
  const auto disk = DiskEmitter(radius, 360.0f, GMANMatrix4(rows));
  const auto centre = GMANPoint(rows[3][0], rows[3][1], rows[3][2]);
  const auto hit = offsetAlong(centre, GMANVector(rows[0][0], rows[0][1], rows[0][2]), 0.5f * radius);
  checkDegenerate(disk.emitter(), centre, hit, label);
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
  checkDegenerate(disk.emitter(), GMANPoint(0.0f, 0.0f, -1.0f), GMANPoint(0.5f, 0.0f, 0.0f),
                  "disk, receiver behind it");

  constexpr WideReal kTurn = 80 * std::numbers::pi_v<WideReal> / 180;
  const auto c = static_cast<RtFloat>(std::cos(kTurn));
  const auto s = static_cast<RtFloat>(std::sin(kTurn));
  const RtMatrix turned = {{c, 0, -s, 0}, {0, 1, 0, 0}, {s, 0, c, 0}, {1.2f, 0.7f, 5, 1}};
  checkDiskCentre(0.7f, turned, "disk turned 80 degrees about y, receiver at its centre");

  constexpr double kTilt = 60 * std::numbers::pi / 180;
  const auto ct = static_cast<RtFloat>(std::cos(kTilt));
  const auto st = static_cast<RtFloat>(std::sin(kTilt));
  const RtMatrix twiceTurned = {
      {ct, 0, -st, 0}, {st * st, ct, st * ct, 0}, {ct * st, -st, ct * ct, 0}, {1.2f, 0.7f, 5, 1}};
  checkDiskCentre(0.3f, twiceTurned, "disk turned 60 degrees about x and then y, receiver at its centre");

  const auto sphere = SphereEmitter(1.0f, -1.0f, 1.0f, 360.0f, GMANMatrix4());
  checkDegenerate(sphere.emitter(), GMANPoint(0.0f, 0.0f, 0.0f), GMANPoint(0.0f, 0.0f, -1.0f),
                  "sphere, receiver at its centre");
  checkDegenerate(sphere.emitter(), GMANPoint(0.0f, 0.0f, -1.0f), GMANPoint(0.0f, 0.0f, 1.0f),
                  "sphere, receiver on its surface");
}

bool atMostHemisphere(gman::Emitter const& emitter, GMANPoint const& p, GMANPoint const& hit) {
  const auto bounded = [](RtFloat pdf) { return std::isfinite(pdf) && (pdf == 0.0f || pdf >= kHemispherePdf); };
  const auto draws = gridDraws(emitter, p);
  return allFinite(draws) && std::ranges::all_of(draws, bounded, &gman::EmitterSample::pdf) &&
         bounded(gman::lightSolidAnglePdf(emitter, p, hit, normalPointingAt(p, hit)));
}

void checkPlaneSides(Frame const& frame, RtFloat mirror, bool exact, std::string const& label) {
  const auto origin = frame.at(0, 0);
  const auto x = GMANVector(origin, frame.at(1, 0));
  const auto y = GMANVector(origin, frame.at(0, 1));
  const auto z = x.cross(y) * mirror;
  const RtMatrix rows = {{x.getX(), x.getY(), x.getZ(), 0},
                         {y.getX(), y.getY(), y.getZ(), 0},
                         {z.getX(), z.getY(), z.getZ(), 0},
                         {origin.getX(), origin.getY(), origin.getZ(), 1}};
  const auto disk = DiskEmitter(1.0f, 360.0f, GMANMatrix4(rows));
  const auto front = gman::normalized(z).value_or(z);
  check(silentFrom(disk.emitter(), origin, frame.at(0.25, 0.25)), label + ": at its centre draws nothing");
  for (const auto distance : {0.25f, 1.0f}) {
    check(drawsFrom(disk.emitter(), offsetAlong(origin, front, distance), origin), label + ": in front draws");
    check(silentFrom(disk.emitter(), offsetAlong(origin, front, -distance), origin), label + ": behind draws nothing");
  }
  for (auto const& q : {Planar{0.25, 0.5}, Planar{1, 0}, Planar{2, 0.5}}) {
    const auto p = frame.at(q[0], q[1]);
    if (exact) {
      check(silentFrom(disk.emitter(), p, origin), label + ": in its plane draws nothing");
    } else {
      check(atMostHemisphere(disk.emitter(), p, origin), label + ": near its plane, at most a hemisphere");
    }
  }
}

void testPlaneSides() {
  const auto lowered = DiskEmitter(1.0f, 360.0f, GMANMatrix4(), -2.0f);
  check(drawsFrom(lowered.emitter(), GMANPoint(0.0f, 0.0f, -1.0f), GMANPoint(0.0f, 0.0f, -2.0f)),
        "disk at height -2, receiver in front of it draws");

  auto generator = Generator(kDiskSeed);
  for (auto const& [corners, cornersName] : kCornerKinds) {
    for (auto i = std::size_t{0}; i < kPlacements; ++i) {
      const auto frame = randomFrame(generator, corners);
      for (const auto mirror : {1.0f, -1.0f}) {
        checkPlaneSides(frame, mirror, corners == Corners::exact,
                        std::format("tilted disk with {} placement, seed {}, case {}, mirror {}", cornersName,
                                    kDiskSeed, i, mirror));
      }
    }
  }
}

} // namespace

int main() {
  testAccuracy();
  testNearPlane();
  testFarReceivers();
  testTiltedFacePlane();
  testSliverFans();
  testTiltedLamps();
  testDegenerateReceivers();
  testPlaneSides();

  return checkSummary(
      "gman::sample and gman::lightSolidAnglePdf stay accurate near and answer zero at degenerate receivers");
}
