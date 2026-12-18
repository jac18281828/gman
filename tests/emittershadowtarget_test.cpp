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
 * of that emitter. Each case builds an emitter by hand in camera space,
 * puts its primitives and the case's blocker in a GMANRayBVH and draws 2^8
 * stratified (u1, u2) from each receiving point. A draw is accepted when its
 * pdf is positive and its Cl is not black. Each accepted draw is walked as
 * AreaDrawOccluder walks one from a free point: from the receiving point, along
 * the unit direction to shadowTarget, over their distance, with no terminator
 * origin. The walk's v is white (1, 1, 1) or black (0, 0, 0).
 *
 * Each case begins with a check of the strategy it names. A draw by solid
 * angle has pdf 1 / S, S being the solid angle drawn over: a rectangle's
 * closed form or a sphere's cone. Every accepted draw has that one pdf within
 * 1e-5. A draw by area has pdf d^2 / (A cos) at its point, d being its
 * distance, A the area of the shape and cos the cosine between the normal and
 * wi. The area Jacobian is 1 for these placements.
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
 */

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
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

struct Vec {
  double x;
  double y;
  double z;
};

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

gman::Owned<GMANRaySphere> sphere(RtFloat zMin, gman::Appearance const& appearance) {
  auto shape = gman::make<GMANRaySphere>(static_cast<RtFloat>(kRadius), zMin, static_cast<RtFloat>(kRadius), 360.0f,
                                         GMANParameterList(), makeTransform(GMANMatrix4()));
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
  auto placement = GMANMatrix4();
  placement = placement * gman::trans<RtFloat>(0.0f, 0.0f, static_cast<RtFloat>(kFarReceiver));
  auto builder = gman::WorldBuilder();
  builder.add(disk(placement, c.scene->emitting()));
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
    const auto drawn = Vec{receiver.point.x + static_cast<double>(s.distance) * s.wi.getX(),
                           receiver.point.y + static_cast<double>(s.distance) * s.wi.getY(),
                           receiver.point.z + static_cast<double>(s.distance) * s.wi.getZ()};
    ++tally.strategyChecked;
    tally.lowestPdf = std::fmin(tally.lowestPdf, static_cast<double>(s.pdf));
    tally.highestPdf = std::fmax(tally.highestPdf, static_cast<double>(s.pdf));
    if (!strategyHolds(c, receiver, s, drawn)) {
      ++tally.strategyWrong;
    }

    auto toTarget = GMANVector(p, s.shadowTarget);
    const auto walkDistance = gman::magnitude(toTarget);
    toTarget = gman::normalized(toTarget).value_or(toTarget);
    const auto walk = gman::shadowWalk(c.scene->bvh, p, toTarget, walkDistance, false, s.shadowTarget, GMANMatrix4(),
                                       nullptr, nullptr);
    const auto isWhiteWalk = isWhite(walk.v);
    const auto isBlackWalk = isBlack(walk.v);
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

  return checkSummary("an area draw's shadow walk meets no part of its emitter");
}
