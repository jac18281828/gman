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
 * degenerate: a receiver at a triangle's vertex, on its edge, in its plane
 *    outside it and behind it, over a mesh of equal vertices and of collinear
 *    ones, in a disk's plane and behind it, and at a sphere's centre and on
 *    its surface, sees no solid angle: sample answers zero in every field and
 *    lightSolidAnglePdf answers 0 for a hit on the emitter whose normal
 *    points at the receiver.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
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
#include "taggedmesh.h"

namespace {

using gman::WideReal;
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

  DiskEmitter(RtFloat radius, RtFloat thetamax, GMANMatrix4 const& placement)
      : disk(0.0f, radius, thetamax, GMANParameterList(), makeTransform(placement)) {}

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

void checkDegenerate(gman::Emitter const& emitter, GMANPoint const& p, GMANPoint const& hit, std::string const& label) {
  const auto draws = gridDraws(emitter, p);
  auto zeros = true;
  for (auto const& draw : draws) {
    zeros = zeros && zeroSample(draw);
  }
  check(allFinite(draws), label + ": every field of every draw is finite");
  check(zeros, label + ": every draw answers zero in every field");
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

} // namespace

int main() {
  testAccuracy();
  testNearPlane();
  testFarReceivers();
  testTiltedFaceEdges();
  testTiltedFacePlane();
  testDegenerateReceivers();

  return checkSummary(
      "gman::sample and gman::lightSolidAnglePdf stay accurate near and answer zero at degenerate receivers");
}
