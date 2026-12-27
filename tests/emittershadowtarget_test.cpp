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
 * gman::sample sets the shadowTarget of an area draw off the surface of its
 * emitter, so a gman::shadowWalk from the receiving point to it meets no part
 * of that emitter. An emitter is built by hand in camera space for each case.
 * Its primitives and the case's blocker go in a GMANRayBVH, and 2^8 stratified
 * (u1, u2) are drawn from each receiving point. A draw is accepted when its pdf
 * is positive and its Cl is not black. Each accepted draw is walked as
 * AreaDrawOccluder walks one from a free point: from the receiving point, along
 * the unit direction to shadowTarget, over their distance, with no terminator
 * origin. The walk's v is white (1, 1, 1) or black (0, 0, 0).
 *
 * The first check of each case is its draw strategy. A draw by solid angle has
 * pdf 1 / S, S being the solid angle drawn over: a rectangle's closed form or a
 * sphere's cone. Every accepted draw has that one pdf within 1e-5. A draw by
 * area has pdf d^2 / (A cos) at its point, d being its distance, A the area of
 * the shape and cos the cosine between the normal and wi. The area Jacobian is
 * 1 for these placements.
 *
 * 1: a disk by area, on its axis at 5 and 50 from a disk centred on the
 *    origin: every v is white.
 * 2: a disk by area centred at z 50, from a receiving point at z 0.5: every v
 *    is white.
 * 3: a disk by solid angle, radius 1, from a receiving point at z 0.5: every v
 *    is white.
 * 4: a full sphere by cone, from receiving points at z 5 and 50: every v is
 *    white.
 * 5: a hemisphere zone by area, from receiving points at z 5 and 50: every v
 *    is white.
 * 6: a square polygon mesh by solid angle, from receiving points at z 5 and
 *    50: every v is white.
 * 7: a mesh of two parallel squares: a draw on the far square whose segment to
 *    the receiving point crosses the near square has a black v and every other
 *    draw has a white v.
 * 8: case 1's disk behind an opaque square 1e-3 in front of it: every v is
 *    black.
 * 9: a sweep of a disk, a full sphere, a hemisphere zone and a square polygon
 *    mesh, each of radius or half-side about 0.1, with 2^7 draws from each
 *    receiving point. The receiving points lie 2^k + 0.03 and 2^k - 0.03 from
 *    the emitter for k from -1 through 13, and 1e4 from it, along four
 *    directions: one on the axis and three with x and y non-zero. Three groups
 *    place the emitter and the receiving point: the emitter near the origin,
 *    the emitter thousands of units from it and the receiving point near it.
 *    Every v is white, exactly. Every drawn point lies within the emitter's
 *    extent of its centre, within 1000 of the origin for the emitter near it
 *    and beyond 1000 for the emitter far from it. The length of each accepted
 *    draw's walk is recorded. In each group at least 512 lengths fall within
 *    0.1 below and 512 within 0.1 above every 2^k from 0.5 through 8192. The
 *    group with the emitter near the origin has at least 512 draws whose
 *    receiving point has a largest coordinate more than twice the drawn
 *    point's, and the group with the receiving point near the origin has at
 *    least 512 of the reverse.
 */

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <format>
#include <functional>
#include <limits>
#include <memory>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmancolor.h"
#include "gmanemitter.h"
#include "gmanlightsourcemgr.h"
#include "gmanmath.h"
#include "gmanmatrix4.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanraybvh.h"
#include "gmanraydisk.h"
#include "gmanrayoccluder.h"
#include "gmanraypolygonmesh.h"
#include "gmanraysphere.h"
#include "gmansampling.h"
#include "gmanshading.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "maketransform.h"
#include "ri.h"
#include "taggedmesh.h"

namespace {

using namespace taggedmesh;

struct Vec {
  double x;
  double y;
  double z;
};

enum class SweepShape { disk, sphere, hemisphere, square };

enum class SweepGroup { emitterNearOrigin, emitterFar, receiverNearOrigin };

constexpr std::uint32_t kSeed = 0x6e17a3c1u;
constexpr std::uint32_t kDraws = 1u << 8;
constexpr double kRadius = 0.1;
constexpr double kNearReceiver = 5.0;
constexpr double kFarReceiver = 50.0;
constexpr double kAreaDensityTolerance = 1.0e-2;
constexpr double kSolidAnglePdfTolerance = 1.0e-5;
constexpr double kSphereGrazing = 0.2;
constexpr double kNearSquareHalf = 0.05;
constexpr double kFarSquareHalf = 0.2;
constexpr double kSquareGap = 0.1;
constexpr double kEdgeExclusion = 1.0e-4;
constexpr double kBlockerGap = 1.0e-3;
constexpr double kBlockerHalf = 0.2;
constexpr std::uint32_t kSweepDim = 9u;
constexpr std::uint32_t kSweepDraws = 1u << 7;
constexpr int kLowestBinade = -1;
constexpr int kHighestBinade = 13;
constexpr std::size_t kBinades = static_cast<std::size_t>(kHighestBinade - kLowestBinade + 1);
constexpr double kBinadeStep = 0.03;
constexpr double kStraddleBand = kRadius;
constexpr double kFarthestReceiver = 1.0e4;
constexpr double kSweepSquareHalf = 0.07;
constexpr double kPlacementTolerance = 0.02;
constexpr double kDominance = 2.0;
constexpr double kFarExtent = 1000.0;
constexpr std::uint32_t kStraddleFloor = 512;
constexpr std::uint32_t kDominanceFloor = 512;
constexpr Vec kEmitterNearOrigin = {0.25, -0.5, 0.125};
constexpr Vec kEmitterFarFromOrigin = {3000.0, -2000.0, 4000.0};
constexpr Vec kReceiverNearOrigin = {0.125, 0.0625, -0.25};
constexpr std::array kSweepShapes = {SweepShape::disk, SweepShape::sphere, SweepShape::hemisphere, SweepShape::square};
constexpr std::array kSweepGroups = {SweepGroup::emitterNearOrigin, SweepGroup::emitterFar,
                                     SweepGroup::receiverNearOrigin};
constexpr std::array<Vec, 4> kDirections = {Vec{0.0, 0.0, 1.0}, Vec{0.6, 0.0, 0.8}, Vec{0.36, -0.48, 0.8},
                                            Vec{-0.6, 0.64, 0.48}};

enum class Strategy { solidAngle, area };

enum class Expected { white, black, either };

struct Scene {
  GMANLight light{GMAN_LIGHT_AREA, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(), GMANVector()};
  GMANWorld world;
  GMANRayBVH bvh;
  gman::Emitter emitter{};

  gman::Appearance opaque() const {
    auto appearance = gman::Appearance();
    appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
    return appearance;
  }

  gman::Appearance emitting() const {
    auto appearance = opaque();
    appearance.areaLight = &light;
    return appearance;
  }

  void freeze(gman::WorldBuilder&& builder) {
    world = std::move(builder).freeze();
    bvh.build(world);
    const auto list = gman::emitters(world);
    check(list.size() == 1, "the scene has one area emitter");
    if (list.size() != 1) {
      return;
    }
    emitter = list[0];
  }
};

struct Receiver {
  Vec point;
  double solidAngle;
};

struct Case {
  std::string label;
  std::unique_ptr<Scene> scene;
  std::vector<Receiver> receivers;
  Strategy strategy = Strategy::area;
  double area = 0.0;
  std::function<Vec(Vec const&)> normalAt;
  std::function<Expected(Vec const& receiver, Vec const& drawn)> expectation;
  bool bothClasses = false;
};

GMANPoint toPoint(Vec const& a) {
  return GMANPoint(static_cast<RtFloat>(a.x), static_cast<RtFloat>(a.y), static_cast<RtFloat>(a.z));
}

double dot(Vec const& a, Vec const& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

double rectangleSolidAngle(double width, double height, double distance) {
  return 4.0 * std::atan(width * height /
                         (2.0 * distance * std::sqrt(4.0 * distance * distance + width * width + height * height)));
}

double coneSolidAngle(double radius, double distance) {
  const auto ratio = radius / distance;
  const auto oneMinusCos = ratio * ratio / (1.0 + std::sqrt((1.0 - ratio) * (1.0 + ratio)));
  return 2.0 * std::numbers::pi * oneMinusCos;
}

bool isBlack(GMANColor const& c) { return c.getRed() == 0.0f && c.getGreen() == 0.0f && c.getBlue() == 0.0f; }

bool isWhite(GMANColor const& c) { return c.getRed() == 1.0f && c.getGreen() == 1.0f && c.getBlue() == 1.0f; }

std::vector<GMANPoint> square(double half, double z) {
  return {toPoint({-half, -half, z}), toPoint({half, -half, z}), toPoint({half, half, z}), toPoint({-half, half, z})};
}

GMANMatrix4 facingPositiveZ(double z) {
  auto placement = GMANMatrix4();
  placement = placement * gman::trans<RtFloat>(0.0f, 0.0f, static_cast<RtFloat>(z));
  return placement;
}

GMANMatrix4 facingNegativeZ(double z) {
  auto placement = GMANMatrix4();
  placement = placement * gman::rot<RtFloat>(GMANRadians(180.0f), 0.0f, 1.0f, 0.0f);
  placement = placement * gman::trans<RtFloat>(0.0f, 0.0f, static_cast<RtFloat>(z));
  return placement;
}

gman::Owned<GMANRayDisk> disk(GMANMatrix4 const& placement, gman::Appearance const& appearance) {
  auto shape = gman::make<GMANRayDisk>(0.0f, static_cast<RtFloat>(kRadius), 360.0f, GMANParameterList(),
                                       makeTransform(placement));
  shape->setAppearance(appearance);
  return shape;
}

gman::Owned<GMANRaySphere> sphere(RtFloat zMin, gman::Appearance const& appearance,
                                  GMANMatrix4 const& placement = GMANMatrix4()) {
  auto shape = gman::make<GMANRaySphere>(static_cast<RtFloat>(kRadius), zMin, static_cast<RtFloat>(kRadius), 360.0f,
                                         GMANParameterList(), makeTransform(placement));
  shape->setAppearance(appearance);
  return shape;
}

void addBlocker(gman::WorldBuilder& builder, Scene const& scene) {
  auto blocker = buildTaggedMesh(solidFaces({square(kBlockerHalf, kBlockerGap)}), scene.opaque());
  builder.add(std::move(blocker));
}

Case axisDiskCase(std::string label, bool withBlocker) {
  auto c = Case();
  c.label = std::move(label);
  c.scene = std::make_unique<Scene>();
  auto builder = gman::WorldBuilder();
  builder.add(disk(facingPositiveZ(0.0), c.scene->emitting()));
  if (withBlocker) {
    addBlocker(builder, *c.scene);
    c.expectation = [](Vec const&, Vec const&) { return Expected::black; };
  }
  c.scene->freeze(std::move(builder));
  c.receivers = {{{0.0, 0.0, kNearReceiver}, 0.0}, {{0.0, 0.0, kFarReceiver}, 0.0}};
  c.strategy = Strategy::area;
  c.area = std::numbers::pi * kRadius * kRadius;
  c.normalAt = [](Vec const&) { return Vec{0.0, 0.0, 1.0}; };
  return c;
}

Case dominatingDiskCase() {
  auto c = Case();
  c.label = "disk by area at z 50";
  c.scene = std::make_unique<Scene>();
  auto builder = gman::WorldBuilder();
  builder.add(disk(facingNegativeZ(kFarReceiver), c.scene->emitting()));
  c.scene->freeze(std::move(builder));
  c.receivers = {{{0.0, 0.0, 0.5}, 0.0}};
  c.strategy = Strategy::area;
  c.area = std::numbers::pi * kRadius * kRadius;
  c.normalAt = [](Vec const&) { return Vec{0.0, 0.0, -1.0}; };
  return c;
}

Case wideDiskCase() {
  constexpr double radius = 1.0;
  constexpr double distance = 0.5;
  auto c = Case();
  c.label = "disk by solid angle, radius 1";
  c.scene = std::make_unique<Scene>();
  auto shape = gman::make<GMANRayDisk>(0.0f, static_cast<RtFloat>(radius), 360.0f, GMANParameterList(),
                                       makeTransform(facingPositiveZ(0.0)));
  shape->setAppearance(c.scene->emitting());
  auto builder = gman::WorldBuilder();
  builder.add(std::move(shape));
  c.scene->freeze(std::move(builder));
  c.receivers = {{{0.0, 0.0, distance}, rectangleSolidAngle(2.0 * radius, 2.0 * radius, distance)}};
  c.strategy = Strategy::solidAngle;
  return c;
}

Case sphereCase() {
  auto c = Case();
  c.label = "full sphere by cone";
  c.scene = std::make_unique<Scene>();
  auto builder = gman::WorldBuilder();
  builder.add(sphere(static_cast<RtFloat>(-kRadius), c.scene->emitting()));
  c.scene->freeze(std::move(builder));
  for (auto const z : {kNearReceiver, kFarReceiver}) {
    c.receivers.push_back({{0.0, 0.0, z}, coneSolidAngle(kRadius, z)});
  }
  c.strategy = Strategy::solidAngle;
  return c;
}

Case hemisphereCase() {
  auto c = Case();
  c.label = "hemisphere zone by area";
  c.scene = std::make_unique<Scene>();
  auto builder = gman::WorldBuilder();
  builder.add(sphere(0.0f, c.scene->emitting()));
  c.scene->freeze(std::move(builder));
  c.receivers = {{{0.0, 0.0, kNearReceiver}, 0.0}, {{0.0, 0.0, kFarReceiver}, 0.0}};
  c.strategy = Strategy::area;
  c.area = 2.0 * std::numbers::pi * kRadius * kRadius;
  c.normalAt = [](Vec const& drawn) { return Vec{drawn.x / kRadius, drawn.y / kRadius, drawn.z / kRadius}; };
  return c;
}

Case squareMeshCase() {
  constexpr double side = 0.2;
  auto c = Case();
  c.label = "square mesh by solid angle";
  c.scene = std::make_unique<Scene>();
  auto builder = gman::WorldBuilder();
  builder.add(buildTaggedMesh(solidFaces({square(side / 2.0, 0.0)}), c.scene->emitting()));
  c.scene->freeze(std::move(builder));
  for (auto const z : {kNearReceiver, kFarReceiver}) {
    c.receivers.push_back({{0.0, 0.0, z}, rectangleSolidAngle(side, side, z)});
  }
  c.strategy = Strategy::solidAngle;
  return c;
}

Expected nonConvexExpectation(Vec const& receiver, Vec const& drawn) {
  if (drawn.z > -kSquareGap / 2.0) {
    return Expected::white;
  }
  const auto along = (0.0 - receiver.z) / (drawn.z - receiver.z);
  const auto x = receiver.x + along * (drawn.x - receiver.x);
  const auto y = receiver.y + along * (drawn.y - receiver.y);
  const auto reach = std::fmax(std::fabs(x), std::fabs(y));
  if (std::fabs(reach - kNearSquareHalf) < kEdgeExclusion) {
    return Expected::either;
  }
  return reach < kNearSquareHalf ? Expected::black : Expected::white;
}

Case nonConvexMeshCase() {
  auto c = Case();
  c.label = "two-square mesh by solid angle";
  c.scene = std::make_unique<Scene>();
  auto builder = gman::WorldBuilder();
  builder.add(buildTaggedMesh(solidFaces({square(kNearSquareHalf, 0.0), square(kFarSquareHalf, -kSquareGap)}),
                              c.scene->emitting()));
  c.scene->freeze(std::move(builder));
  const auto solidAngle = rectangleSolidAngle(2.0 * kNearSquareHalf, 2.0 * kNearSquareHalf, kNearReceiver) +
                          rectangleSolidAngle(2.0 * kFarSquareHalf, 2.0 * kFarSquareHalf, kNearReceiver + kSquareGap);
  c.receivers = {{{0.0, 0.0, kNearReceiver}, solidAngle}};
  c.strategy = Strategy::solidAngle;
  c.expectation = nonConvexExpectation;
  c.bothClasses = true;
  return c;
}

struct Tally {
  std::uint32_t accepted = 0;
  std::uint32_t white = 0;
  std::uint32_t black = 0;
  std::uint32_t expectedWhite = 0;
  std::uint32_t expectedBlack = 0;
  std::uint32_t excluded = 0;
  std::uint32_t wrong = 0;
  std::uint32_t strategyWrong = 0;
  std::uint32_t strategyChecked = 0;
  double lowestPdf = std::numeric_limits<double>::infinity();
  double highestPdf = 0.0;
};

struct WalkOutcome {
  bool white;
  bool black;
  double length;
};

WalkOutcome walkOutcome(Scene const& scene, GMANPoint const& p, GMANPoint const& target) {
  auto toTarget = GMANVector(p, target);
  const auto walkDistance = gman::magnitude(toTarget);
  toTarget = gman::normalized(toTarget).value_or(toTarget);
  const auto walk = gman::shadowWalk(scene.bvh, p, toTarget, walkDistance, false, target, GMANMatrix4(), nullptr);
  return {isWhite(walk.v), isBlack(walk.v), static_cast<double>(walkDistance)};
}

Vec drawnPoint(Vec const& receivingPoint, gman::EmitterSample const& s) {
  const auto distance = static_cast<double>(s.distance);
  return {receivingPoint.x + distance * s.wi.getX(), receivingPoint.y + distance * s.wi.getY(),
          receivingPoint.z + distance * s.wi.getZ()};
}

bool strategyHolds(Case const& c, Receiver const& receiver, gman::EmitterSample const& s, Vec const& drawn) {
  if (c.strategy == Strategy::solidAngle) {
    return std::fabs(static_cast<double>(s.pdf) * receiver.solidAngle - 1.0) <= kSolidAnglePdfTolerance;
  }
  const auto normal = c.normalAt(drawn);
  const auto wi = Vec{s.wi.getX(), s.wi.getY(), s.wi.getZ()};
  const auto cosine = std::fabs(dot(normal, wi));
  if (cosine < kSphereGrazing) {
    return true;
  }
  const auto distance = static_cast<double>(s.distance);
  const auto density = distance * distance / (c.area * cosine);
  return std::fabs(static_cast<double>(s.pdf) - density) <= kAreaDensityTolerance * density;
}

Tally drawFrom(Case const& c, Receiver const& receiver, std::uint32_t dim) {
  auto tally = Tally();
  const auto p = toPoint(receiver.point);
  for (std::uint32_t i = 0; i < kDraws; ++i) {
    const auto uv = gman::sample2D(kSeed, dim, 0, i, kDraws, 0u);
    const auto s = gman::sample(c.scene->emitter, p, uv.u1, uv.u2);
    if (!(s.pdf > 0.0f) || isBlack(s.Cl)) {
      continue;
    }
    ++tally.accepted;
    const auto drawn = drawnPoint(receiver.point, s);
    ++tally.strategyChecked;
    tally.lowestPdf = std::fmin(tally.lowestPdf, static_cast<double>(s.pdf));
    tally.highestPdf = std::fmax(tally.highestPdf, static_cast<double>(s.pdf));
    if (!strategyHolds(c, receiver, s, drawn)) {
      ++tally.strategyWrong;
    }

    const auto walk = walkOutcome(*c.scene, p, s.shadowTarget);
    const auto isWhiteWalk = walk.white;
    const auto isBlackWalk = walk.black;
    tally.white += isWhiteWalk ? 1u : 0u;
    tally.black += isBlackWalk ? 1u : 0u;

    const auto expected = c.expectation ? c.expectation(receiver.point, drawn) : Expected::white;
    if (expected == Expected::either) {
      ++tally.excluded;
      continue;
    }
    tally.expectedWhite += expected == Expected::white ? 1u : 0u;
    tally.expectedBlack += expected == Expected::black ? 1u : 0u;
    const auto matches = (expected == Expected::white) ? isWhiteWalk : isBlackWalk;
    if (!matches) {
      ++tally.wrong;
    }
  }
  return tally;
}

void runCase(Case const& c, std::uint32_t dim) {
  if (c.scene->emitter.shape == nullptr) {
    return;
  }
  for (auto const& receiver : c.receivers) {
    const auto label = c.label + ", receiver at z " + std::to_string(receiver.point.z).substr(0, 4);
    const auto tally = drawFrom(c, receiver, dim);
    std::printf("%s: accepted %u white %u black %u excluded %u\n", label.c_str(), tally.accepted, tally.white,
                tally.black, tally.excluded);
    check(tally.accepted > 0, label + ": a draw is accepted");
    check(tally.strategyWrong == 0, label + ": every draw's pdf matches its strategy");
    if (c.strategy == Strategy::solidAngle) {
      const auto spread = (tally.highestPdf - tally.lowestPdf) / tally.lowestPdf;
      check(spread <= kSolidAnglePdfTolerance, label + ": every accepted draw has one pdf within 1e-5");
    }
    check(tally.wrong == 0, label + ": every walk's v is its expected colour");
    if (c.bothClasses) {
      check(tally.expectedBlack > 0, label + ": a draw on the far square crosses the near square");
      check(tally.expectedWhite > 0,
            label + ": a draw has a segment to the receiving point that misses the near square");
    }
  }
}

char const* shapeName(SweepShape shape) {
  switch (shape) {
  case SweepShape::disk:
    return "disk";
  case SweepShape::sphere:
    return "sphere";
  case SweepShape::hemisphere:
    return "hemisphere";
  case SweepShape::square:
    return "square mesh";
  }
  return "";
}

char const* groupName(SweepGroup group) {
  switch (group) {
  case SweepGroup::emitterNearOrigin:
    return "emitter near the origin";
  case SweepGroup::emitterFar:
    return "emitter far from the origin";
  case SweepGroup::receiverNearOrigin:
    return "receiver near the origin";
  }
  return "";
}

Vec plus(Vec const& a, Vec const& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }

Vec minus(Vec const& a, Vec const& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }

Vec scaled(Vec const& a, double k) { return {a.x * k, a.y * k, a.z * k}; }

double largest(Vec const& a) { return std::fmax(std::fabs(a.x), std::fmax(std::fabs(a.y), std::fabs(a.z))); }

Vec emitterCenter(SweepGroup group, Vec const& offset) {
  switch (group) {
  case SweepGroup::emitterNearOrigin:
    return kEmitterNearOrigin;
  case SweepGroup::emitterFar:
    return kEmitterFarFromOrigin;
  case SweepGroup::receiverNearOrigin:
    return minus(kReceiverNearOrigin, offset);
  }
  return kEmitterNearOrigin;
}

std::vector<GMANPoint> squareAround(double half, Vec const& center) {
  return {toPoint({center.x - half, center.y - half, center.z}), toPoint({center.x + half, center.y - half, center.z}),
          toPoint({center.x + half, center.y + half, center.z}), toPoint({center.x - half, center.y + half, center.z})};
}

std::unique_ptr<Scene> sweepScene(SweepShape shape, Vec const& center) {
  auto scene = std::make_unique<Scene>();
  auto builder = gman::WorldBuilder();
  const auto translation = gman::trans<RtFloat>(static_cast<RtFloat>(center.x), static_cast<RtFloat>(center.y),
                                                static_cast<RtFloat>(center.z));
  switch (shape) {
  case SweepShape::disk:
    builder.add(disk(facingPositiveZ(0.0) * translation, scene->emitting()));
    break;
  case SweepShape::sphere:
    builder.add(sphere(static_cast<RtFloat>(-kRadius), scene->emitting(), translation));
    break;
  case SweepShape::hemisphere:
    builder.add(sphere(0.0f, scene->emitting(), translation));
    break;
  case SweepShape::square:
    builder.add(buildTaggedMesh(solidFaces({squareAround(kSweepSquareHalf, center)}), scene->emitting()));
    break;
  }
  scene->freeze(std::move(builder));
  return scene;
}

std::vector<double> sweepDistances() {
  auto distances = std::vector<double>();
  for (auto k = kLowestBinade; k <= kHighestBinade; ++k) {
    const auto binade = std::ldexp(1.0, k);
    distances.push_back(binade - kBinadeStep);
    distances.push_back(binade + kBinadeStep);
  }
  distances.push_back(kFarthestReceiver);
  return distances;
}

struct SweepTally {
  std::array<std::uint32_t, kBinades> below{};
  std::array<std::uint32_t, kBinades> above{};
  std::uint32_t accepted = 0;
  std::uint32_t misplaced = 0;
  std::uint32_t receiverDominates = 0;
  std::uint32_t drawDominates = 0;
  std::uint32_t farDraws = 0;
  std::uint32_t wrong = 0;
};

void recordLength(SweepTally& tally, double length) {
  for (auto i = std::size_t{0}; i < kBinades; ++i) {
    const auto binade = std::ldexp(1.0, kLowestBinade + static_cast<int>(i));
    tally.below[i] += (length < binade && length >= binade - kStraddleBand) ? 1u : 0u;
    tally.above[i] += (length > binade && length <= binade + kStraddleBand) ? 1u : 0u;
  }
}

void sweepReceiver(SweepShape shape, SweepGroup group, double distance, Vec const& direction, std::uint32_t dim,
                   SweepTally& tally) {
  const auto offset = scaled(direction, distance);
  const auto center = emitterCenter(group, offset);
  const auto point = plus(center, offset);
  const auto scene = sweepScene(shape, center);
  if (scene->emitter.shape == nullptr) {
    return;
  }
  const auto p = toPoint(point);
  auto accepted = 0u;
  auto wrong = 0u;
  for (auto i = std::uint32_t{0}; i < kSweepDraws; ++i) {
    const auto uv = gman::sample2D(kSeed, dim, 0, i, kSweepDraws, 0u);
    const auto s = gman::sample(scene->emitter, p, uv.u1, uv.u2);
    if (!(s.pdf > 0.0f) || isBlack(s.Cl)) {
      continue;
    }
    ++accepted;
    const auto walk = walkOutcome(*scene, p, s.shadowTarget);
    wrong += walk.white ? 0u : 1u;
    recordLength(tally, walk.length);
    const auto drawn = drawnPoint(point, s);
    const auto offCentre = minus(drawn, center);
    const auto reach = std::sqrt(dot(offCentre, offCentre));
    tally.misplaced += reach > kRadius + kPlacementTolerance ? 1u : 0u;
    tally.receiverDominates += largest(point) > kDominance * largest(drawn) ? 1u : 0u;
    tally.drawDominates += largest(drawn) > kDominance * largest(point) ? 1u : 0u;
    tally.farDraws += largest(drawn) > kFarExtent ? 1u : 0u;
  }
  tally.accepted += accepted;
  tally.wrong += wrong;
  if (wrong > 0) {
    std::printf("FAIL: %s, %s, distance %g, direction (%g, %g, %g): %u of %u walks are not white\n", groupName(group),
                shapeName(shape), distance, direction.x, direction.y, direction.z, wrong, accepted);
  }
}

void checkSweepGroup(SweepGroup group, SweepTally const& tally) {
  const auto label = std::string(groupName(group));
  std::printf("%s: accepted %u wrong %u misplaced %u receiver-dominated %u draw-dominated %u\n", label.c_str(),
              tally.accepted, tally.wrong, tally.misplaced, tally.receiverDominates, tally.drawDominates);
  check(tally.accepted > 0, label + ": a draw is accepted");
  check(tally.wrong == 0, label + ": every walk's v is white");
  check(tally.misplaced == 0, label + ": every drawn point lies within the emitter's extent of its centre");
  for (auto i = std::size_t{0}; i < kBinades; ++i) {
    const auto k = kLowestBinade + static_cast<int>(i);
    std::printf("%s: 2^%d: %u below, %u above\n", label.c_str(), k, tally.below[i], tally.above[i]);
    check(tally.below[i] >= kStraddleFloor && tally.above[i] >= kStraddleFloor,
          std::format("{}: at least {} walks fall within {} below 2^{} and {} within {} above it", label,
                      kStraddleFloor, kStraddleBand, k, kStraddleFloor, kStraddleBand));
  }
  if (group == SweepGroup::emitterNearOrigin) {
    check(tally.farDraws == 0, label + ": every drawn point lies within 1000 of the origin");
    check(tally.receiverDominates >= kDominanceFloor,
          std::format("{}: at least {} draws have a receiving point whose largest coordinate exceeds {} times "
                      "the drawn point's",
                      label, kDominanceFloor, kDominance));
  }
  if (group == SweepGroup::emitterFar) {
    check(tally.farDraws == tally.accepted, label + ": every drawn point lies beyond 1000 from the origin");
  }
  if (group == SweepGroup::receiverNearOrigin) {
    check(tally.drawDominates >= kDominanceFloor,
          std::format("{}: at least {} draws have a drawn point whose largest coordinate exceeds {} times "
                      "the receiving point's",
                      label, kDominanceFloor, kDominance));
  }
}

void runSweep() {
  auto tallies = std::array<SweepTally, kSweepGroups.size()>();
  const auto distances = sweepDistances();
  auto dim = kSweepDim;
  for (auto i = std::size_t{0}; i < kSweepGroups.size(); ++i) {
    for (auto const shape : kSweepShapes) {
      for (auto const& direction : kDirections) {
        for (auto const distance : distances) {
          sweepReceiver(shape, kSweepGroups[i], distance, direction, dim++, tallies[i]);
        }
      }
    }
  }
  for (auto i = std::size_t{0}; i < kSweepGroups.size(); ++i) {
    checkSweepGroup(kSweepGroups[i], tallies[i]);
  }
}

} // namespace

int main() {
  runCase(axisDiskCase("disk by area on its axis", false), 1u);
  runCase(dominatingDiskCase(), 2u);
  runCase(wideDiskCase(), 3u);
  runCase(sphereCase(), 4u);
  runCase(hemisphereCase(), 5u);
  runCase(squareMeshCase(), 6u);
  runCase(nonConvexMeshCase(), 7u);
  runCase(axisDiskCase("disk by area behind a blocker", true), 8u);
  runSweep();

  return checkSummary("an area draw's shadow walk meets no part of its emitter");
}
