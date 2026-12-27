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
 * No light leaks through the edge where two walls meet. A ray aimed at a point
 * of the edge hits one of the two faces; from that hit a light behind the
 * other face is black and a light in front of both is white, through
 * GMANRayOccluder and through gman::shadowWalk alike. A light behind the face
 * hit, which a see-through surface lets in, is white: the other face ends at the
 * edge and hides nothing there. The ray itself passes on through the face it hit
 * without meeting it again.
 *
 *   corners: a wall under a ceiling and a floor below a wall, square, and a
 *   wall under a roof that slopes down to it at 60 degrees;
 *   builds: two polygons, one mesh of two faces, and that mesh with vertex
 *   normals, whose shadow rays may leave from GMANHit::shadowOrigin;
 *   scales 0.01, 1 and 1000, the corner at the camera's origin and 20 room
 *   widths away, along the axes and turned off all of them.
 *
 * Each cell aims at least 4 eyes at 61 points of the edge, so no single
 * rounding decides it; a square corner along the axes adds 2 eyes almost level
 * with a face. Without the slide of gman::shadowStart every cell fails.
 * The test prints the wrong answers per corner.
 */

#include <array>
#include <cstddef>
#include <cstdio>
#include <format>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmancolor.h"
#include "gmanlightsourcemgr.h"
#include "gmanmath.h"
#include "gmanmatrix4.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanray.h"
#include "gmanraybvh.h"
#include "gmanrayoccluder.h"
#include "gmanraypolygon.h"
#include "gmanraypolygonmesh.h"
#include "gmanrayprimitive.h"
#include "gmanreal.h"
#include "gmanshading.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "ri.h"
#include "shadingtesthelpers.h"

namespace {

constexpr auto kEdgeLength = gman::Real{10};
constexpr auto kPointsPerEdge = 61;
constexpr auto kLeastHits = 200;

// Lights that face the side hit: steep, middling and close to the plane of the
// side, where a smooth face starts its shadow rays from the shadowOrigin.
constexpr auto kLightHeights = std::array{gman::Real{2}, gman::Real{0.7f}, gman::Real{0.02f}};

// The profile of a corner in the xy plane, its edge along z through the origin:
// the unit directions in which the two faces leave the edge, their normals
// into the room, the room's four eyes and further eyes almost in the plane of
// one face, for a corner placed along the axes.
struct Corner {
  char const* name;
  std::array<GMANVector, 2> reach;
  std::array<GMANVector, 2> inward;
  std::array<GMANPoint, 4> eyes;
  std::vector<GMANPoint> levelEyes;
};

std::vector<Corner> corners() {
  const auto x = GMANVector(1, 0, 0);
  const auto y = GMANVector(0, 1, 0);
  const auto eyesBelow =
      std::array{GMANPoint(3, -3, -4), GMANPoint(2, -1.3f, 5), GMANPoint(1.1f, -2.7f, 13), GMANPoint(4.7f, -2.9f, 1)};
  const auto eyesAbove =
      std::array{GMANPoint(3, 3, -4), GMANPoint(2, 1.3f, 5), GMANPoint(1.1f, 2.7f, 13), GMANPoint(4.7f, 2.9f, 1)};
  const auto eyesInWedge =
      std::array{GMANPoint(1.7f, -3, 2), GMANPoint(2, -3.1f, 5), GMANPoint(1.1f, -2.2f, 8), GMANPoint(2.3f, -3.9f, 3)};
  const auto slope = GMANVector(0.8660254f, -0.5f, 0);
  const auto slopeInward = GMANVector(-0.5f, -0.8660254f, 0);
  return {{"wall and ceiling", {-y, x}, {x, -y}, eyesBelow, {GMANPoint(5, -0.1f, 5), GMANPoint(3.3f, -0.1f, 2)}},
          {"floor and wall", {x, y}, {y, x}, eyesAbove, {GMANPoint(0.1f, 5, 5), GMANPoint(0.1f, 3.3f, 2)}},
          {"wall and sloping roof", {-y, slope}, {x, slopeInward}, eyesInWedge, {}}};
}

enum class Build { polygons, mesh, smoothMesh };

constexpr auto kBuilds = std::array{Build::polygons, Build::mesh, Build::smoothMesh};

char const* nameOf(Build build) {
  switch (build) {
  case Build::polygons:
    return "polygons";
  case Build::mesh:
    return "mesh";
  case Build::smoothMesh:
    return "smooth mesh";
  }
  return "";
}

// Places a corner in camera space: turned or not, moved by distance, scaled.
struct Placement {
  gman::Real scale;
  gman::Real distance;
  bool turned;

  GMANVector direction(GMANVector const& v) const {
    if (!turned) {
      return v;
    }
    const auto turn =
        gman::rot<RtFloat>(GMANRadians(37.0f), 1, 0, 0) * gman::rot<RtFloat>(GMANRadians(-23.0f), 0, 1, 0);
    return gman::transformDirection(turn, v);
  }

  GMANPoint point(GMANPoint const& p) const {
    const auto v = direction(GMANVector(p.getX(), p.getY(), p.getZ()));
    return GMANPoint(scale * (v.getX() - 3 - distance), scale * (v.getY() + 3 + distance),
                     scale * (v.getZ() + distance));
  }
};

std::unique_ptr<GMANRayPolygon> buildFace(Corner const& corner, std::size_t side, Placement const& placement,
                                          Build build) {
  const auto far = corner.reach[side] * gman::Real{6};
  const auto ring =
      std::vector<GMANPoint>{placement.point(GMANPoint(0, 0, 0)), placement.point(GMANPoint(0, 0, kEdgeLength)),
                             placement.point(GMANPoint(far.getX(), far.getY(), kEdgeLength)),
                             placement.point(GMANPoint(far.getX(), far.getY(), 0))};
  if (build != Build::smoothMesh) {
    return gman::make<GMANRayPolygon>(ring, GMANParameterList());
  }
  const auto normals = std::vector<GMANVector>(ring.size(), placement.direction(corner.inward[side]));
  const auto texCoords = std::vector<std::pair<gman::Real, gman::Real>>(ring.size());
  return gman::make<GMANRayPolygon>(ring, std::vector<std::vector<GMANPoint>>(), texCoords, normals,
                                    std::vector<GMANColor>(), std::vector<GMANColor>());
}

// The corner's two faces, opaque, and which of them each ray hits.
class Room {
public:
  Room(Corner const& corner, Placement const& placement, Build build) {
    auto faces = std::vector<std::unique_ptr<GMANRayPolygon>>();
    auto opaque = gman::Appearance();
    opaque.Os = gman::kWhite;
    for (auto side = std::size_t{0}; side < 2; ++side) {
      faces.push_back(buildFace(corner, side, placement, build));
      faces.back()->setAppearance(opaque);
      sides[side] = faces.back().get();
    }
    auto builder = gman::WorldBuilder();
    if (build == Build::polygons) {
      for (auto& face : faces) {
        builder.add(std::move(face));
      }
    } else {
      builder.add(gman::make<GMANRayPolygonMesh>(std::move(faces)));
    }
    world = std::move(builder).freeze();
    bvh.build(world);
  }

  GMANRayBVH const& tree() const { return bvh; }
  std::size_t sideOf(GMANRayPrimitive const* primitive) const { return primitive == sides[0] ? 0 : 1; }

private:
  std::array<GMANRayPrimitive const*, 2> sides = {};
  GMANWorld world;
  GMANRayBVH bvh;
};

struct Tally {
  int hits = 0;
  int lit = 0;
  int dark = 0;
  int caught = 0;
  int shut = 0;
};

// Whether both shadow walks from point toward wi give expected.
bool bothWalksGive(GMANRayBVH const& bvh, gman::SurfacePoint const& point, GMANVector const& wi,
                   GMANColor const& expected) {
  const auto light = GMANLight(GMAN_LIGHT_DISTANT, gman::kWhite, GMANPoint(), -wi);
  const auto start = gman::shadowStart(point, wi);
  const auto occluder = GMANRayOccluder(bvh);
  const auto delta = occluder.transmission(light, start.origin, wi, point.Ng, RI_INFINITY, point.surfaceMagnitude);
  const auto origin = gman::offsetOrigin(start.origin, point.Ng, wi, point.surfaceMagnitude);
  const auto walk = gman::shadowWalk(bvh, origin, wi, RI_INFINITY, true, GMANPoint(), GMANMatrix4(), nullptr);
  return shadingtest::sameColor(delta, expected) && shadingtest::sameColor(walk.v, expected);
}

void tallyRay(Corner const& corner, Placement const& placement, Room const& room, GMANRay const& ray, Tally& tally) {
  auto hit = GMANHit();
  auto const* primitive = static_cast<GMANRayPrimitive const*>(nullptr);
  if (!room.tree().nearestHit(ray, hit, primitive)) {
    return;
  }
  ++tally.hits;
  const auto side = room.sideOf(primitive);
  const auto point = gman::hitSurfacePoint(ray, hit);
  const auto beyond = gman::offsetOrigin(hit.point, hit.normal, ray.getDirection(), primitive->getMagnitude());
  auto again = GMANHit();
  if (primitive->intersect(GMANRay(beyond, ray.getDirection()), again)) {
    ++tally.caught;
  }
  for (const auto height : kLightHeights) {
    const auto lift = corner.inward[side] * height;
    const auto along = GMANVector(0, 0, 0.3f);
    const auto unit = [&](GMANVector const& v) {
      return gman::normalized(placement.direction(v)).value_or(GMANVector());
    };
    if (!bothWalksGive(room.tree(), point, unit(lift - corner.reach[side] + along), gman::kBlack)) {
      ++tally.lit;
    }
    if (!bothWalksGive(room.tree(), point, unit(lift + corner.reach[side] * 2 + along), gman::kWhite)) {
      ++tally.dark;
    }
    if (!bothWalksGive(room.tree(), point, unit(corner.reach[side] * 2 - lift + along), gman::kWhite)) {
      ++tally.shut;
    }
  }
}

Tally tallyCell(Corner const& corner, Placement const& placement, Build build) {
  const auto room = Room(corner, placement, build);
  const auto from = placement.point(GMANPoint(0, 0, 0));
  const auto to = placement.point(GMANPoint(0, 0, kEdgeLength));
  auto eyes = std::vector<GMANPoint>(corner.eyes.begin(), corner.eyes.end());
  if (!placement.turned) {
    eyes.insert(eyes.end(), corner.levelEyes.begin(), corner.levelEyes.end());
  }
  auto tally = Tally();
  for (auto const& eye : eyes) {
    const auto origin = placement.point(eye);
    for (auto i = 1; i <= kPointsPerEdge; ++i) {
      const auto share = static_cast<gman::Real>(i) / (kPointsPerEdge + 1);
      const auto target = from + GMANVector(from, to) * share;
      tallyRay(corner, placement, room, GMANRay(origin, GMANVector(origin, target)), tally);
    }
  }
  return tally;
}

void checkCorner(Corner const& corner) {
  auto total = Tally();
  for (const auto build : kBuilds) {
    for (const auto scale : {gman::Real{0.01f}, gman::Real{1}, gman::Real{1000}}) {
      for (const auto distance : {gman::Real{0}, gman::Real{120}}) {
        for (const auto turned : {false, true}) {
          const auto tally = tallyCell(corner, {scale, distance, turned}, build);
          const auto cell = std::format("{}, {}, scale {}, distance {}{}", corner.name, nameOf(build), scale, distance,
                                        turned ? ", turned" : "");
          check(tally.hits >= kLeastHits, std::format("{}: {} rays hit the edge", cell, tally.hits));
          check(tally.lit == 0, std::format("{}: the other face hides every light behind it, {} lit", cell, tally.lit));
          check(tally.dark == 0, std::format("{}: no face hides a light in front of both, {} dark", cell, tally.dark));
          check(tally.caught == 0,
                std::format("{}: a ray that passes through a face clears it, {} caught", cell, tally.caught));
          check(tally.shut == 0,
                std::format("{}: a light behind the face hit shines through it, {} dark", cell, tally.shut));
          total.hits += tally.hits;
          total.lit += tally.lit;
          total.dark += tally.dark;
        }
      }
    }
  }
  std::printf("%s: %d hits, %d leaks, %d false shadows\n", corner.name, total.hits, total.lit, total.dark);
}

} // namespace

int main() {
  for (auto const& corner : corners()) {
    checkCorner(corner);
  }
  return checkSummary("no light leaks through the edge where two walls meet");
}
