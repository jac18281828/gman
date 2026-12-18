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
 * A shared edge is one exact computation, so a ray that crosses a mesh at
 * that edge hits exactly one of the two faces that share it, at any distance
 * from its origin, unless it passes exactly through the edge, where it hits
 * both.
 *
 *   sheets: six triangulated sheets, 45 units out with an edge of 0.04 and
 *   1e4 units out with an edge of 1, each at three slopes. 40 rays from each
 *   of two origins toward a point along each shared edge, their directions
 *   perturbed by a relative 3e-7, each hit exactly one face; a ray toward an
 *   interior vertex hits at least one face;
 *   an exact edge: a ray on two triangles' shared diagonal hits both, at the
 *   same t, and a ray on a lone edge hits the triangle that owns it;
 *   a hole's rim: a ray on the rim of a hole hits the holed face, and a ray
 *   through the hole's centre misses it.
 *
 * The test prints, per sheet, the near-edge rays with no hit, one hit and
 * several.
 */

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <map>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanparameterlist.h"
#include "gmanray.h"
#include "gmanraypolygon.h"

namespace {

constexpr unsigned kSeed = 20261218;
constexpr double kDrawRange = static_cast<double>(std::mt19937::max()) + 1.0;
constexpr double kPerturbation = 3.0e-7;
constexpr int kRaysPerEdgeAndOrigin = 40;
constexpr std::size_t kQuadsPerSide = 4;
constexpr std::size_t kPointsPerSide = kQuadsPerSide + 1;
constexpr std::size_t kSharedEdgesPerSheet = 40;
constexpr double kSquareDistance = 5.0;

struct SheetShape {
  double distance;
  double edge;
  double slope;
};

constexpr SheetShape kSheets[] = {
    {45.0, 0.04, 0.3}, {45.0, 0.04, 2.5}, {45.0, 0.04, 6.0}, {1.0e4, 1.0, 0.3}, {1.0e4, 1.0, 2.5}, {1.0e4, 1.0, 6.0},
};

class Draws {
public:
  explicit Draws(unsigned seed) : engine(seed) {}

  double unit() { return static_cast<double>(engine()) / kDrawRange; }

  double signedUnit() { return 2.0 * unit() - 1.0; }

private:
  std::mt19937 engine;
};

struct Edge {
  std::size_t from;
  std::size_t to;
};

struct Sheet {
  std::vector<GMANPoint> points;
  std::vector<GMANRayPolygon> faces;
  std::vector<Edge> sharedEdges;
  std::vector<std::size_t> interiorPoints;
};

std::array<GMANPoint, 2> origins() { return {GMANPoint(0.0, 0.0, 0.0), GMANPoint(0.3, -0.7, 0.11)}; }

GMANRayPolygon makeFace(std::vector<GMANPoint> loop) {
  auto texCoords = std::vector<std::pair<RtFloat, RtFloat>>(loop.size(), {RtFloat{0}, RtFloat{0}});
  return GMANRayPolygon(std::move(loop), {}, std::move(texCoords));
}

Sheet buildSheet(SheetShape const& shape) {
  auto sheet = Sheet();
  for (auto i = std::size_t{0}; i < kPointsPerSide; ++i) {
    for (auto j = std::size_t{0}; j < kPointsPerSide; ++j) {
      const auto x0 = (static_cast<double>(i) - 2.0) * shape.edge;
      const auto y0 = (static_cast<double>(j) - 2.0) * shape.edge;
      const auto z = shape.distance + shape.slope * x0 + 0.2 * y0 + 0.4 * (x0 * x0 + y0 * y0) / shape.distance;
      sheet.points.push_back(GMANPoint(static_cast<RtFloat>(x0 + 0.37 * shape.edge),
                                       static_cast<RtFloat>(y0 - 0.21 * shape.edge), static_cast<RtFloat>(z)));
      if (i > 0 && i + 1 < kPointsPerSide && j > 0 && j + 1 < kPointsPerSide)
        sheet.interiorPoints.push_back(i * kPointsPerSide + j);
    }
  }

  auto edgeFaces = std::map<std::pair<std::size_t, std::size_t>, int>();
  const auto addFace = [&](std::size_t p, std::size_t q, std::size_t r) {
    sheet.faces.push_back(makeFace({sheet.points[p], sheet.points[q], sheet.points[r]}));
    for (auto const& edge : {std::pair{p, q}, std::pair{q, r}, std::pair{r, p}})
      ++edgeFaces[{std::min(edge.first, edge.second), std::max(edge.first, edge.second)}];
  };
  for (auto i = std::size_t{0}; i < kQuadsPerSide; ++i) {
    for (auto j = std::size_t{0}; j < kQuadsPerSide; ++j) {
      const auto a = i * kPointsPerSide + j;
      const auto b = (i + 1) * kPointsPerSide + j;
      const auto c = b + 1;
      const auto d = a + 1;
      addFace(a, b, c);
      addFace(a, c, d);
    }
  }
  for (auto const& [edge, faces] : edgeFaces) {
    if (faces == 2)
      sheet.sharedEdges.push_back(Edge{edge.first, edge.second});
  }
  return sheet;
}

GMANRay rayToward(GMANPoint const& origin, std::array<double, 3> const& target, double xScale, double yScale) {
  const auto dx = (target[0] - origin.getX()) * xScale;
  const auto dy = (target[1] - origin.getY()) * yScale;
  const auto dz = target[2] - origin.getZ();
  return GMANRay(origin, GMANVector(static_cast<RtFloat>(dx), static_cast<RtFloat>(dy), static_cast<RtFloat>(dz)));
}

std::size_t hitCount(Sheet const& sheet, GMANRay const& ray) {
  auto count = std::size_t{0};
  for (auto const& face : sheet.faces) {
    auto hit = GMANHit();
    if (face.intersect(ray, hit))
      ++count;
  }
  return count;
}

struct Tally {
  std::size_t none = 0;
  std::size_t one = 0;
  std::size_t several = 0;
};

Tally nearEdgeRays(Sheet const& sheet, Draws& draws) {
  auto tally = Tally();
  for (auto const& origin : origins()) {
    for (auto const& edge : sheet.sharedEdges) {
      auto const& from = sheet.points[edge.from];
      auto const& to = sheet.points[edge.to];
      for (auto ray = 0; ray < kRaysPerEdgeAndOrigin; ++ray) {
        const auto along = draws.unit();
        const auto xScale = 1.0 + kPerturbation * draws.signedUnit();
        const auto yScale = 1.0 + kPerturbation * draws.signedUnit();
        const auto target = std::array<double, 3>{from.getX() + along * (static_cast<double>(to.getX()) - from.getX()),
                                                  from.getY() + along * (static_cast<double>(to.getY()) - from.getY()),
                                                  from.getZ() + along * (static_cast<double>(to.getZ()) - from.getZ())};
        const auto count = hitCount(sheet, rayToward(origin, target, xScale, yScale));
        if (count == 0)
          ++tally.none;
        else if (count == 1)
          ++tally.one;
        else
          ++tally.several;
      }
    }
  }
  return tally;
}

std::size_t vertexRaysWithoutHit(Sheet const& sheet) {
  auto misses = std::size_t{0};
  for (auto const& origin : origins()) {
    for (auto const index : sheet.interiorPoints) {
      auto const& vertex = sheet.points[index];
      const auto target = std::array<double, 3>{vertex.getX(), vertex.getY(), vertex.getZ()};
      if (hitCount(sheet, rayToward(origin, target, 1.0, 1.0)) == 0)
        ++misses;
    }
  }
  return misses;
}

std::string describe(SheetShape const& shape) {
  return "sheet at " + std::to_string(shape.distance) + " units, edge " + std::to_string(shape.edge) + ", slope " +
         std::to_string(shape.slope);
}

void testSheets() {
  auto draws = Draws(kSeed);
  for (auto const& shape : kSheets) {
    const auto sheet = buildSheet(shape);
    check(sheet.sharedEdges.size() == kSharedEdgesPerSheet,
          describe(shape) + ": has " + std::to_string(kSharedEdgesPerSheet) + " shared edges");

    const auto tally = nearEdgeRays(sheet, draws);
    const auto total = tally.none + tally.one + tally.several;
    std::printf("%s: near-edge rays, none %zu, one %zu, several %zu, of %zu\n", describe(shape).c_str(), tally.none,
                tally.one, tally.several, total);
    check(tally.one == total, describe(shape) + ": every near-edge ray hits exactly one face (none " +
                                  std::to_string(tally.none) + ", several " + std::to_string(tally.several) + ")");

    const auto misses = vertexRaysWithoutHit(sheet);
    check(misses == 0, describe(shape) + ": every ray toward an interior vertex hits (" + std::to_string(misses) +
                           " without a hit)");
  }
}

bool hitsAt(GMANRayPolygon const& face, GMANRay const& ray, double t) {
  auto hit = GMANHit();
  return face.intersect(ray, hit) && static_cast<double>(hit.t) == t;
}

void testExactEdge() {
  const auto lowerRight = makeFace({GMANPoint(-1.0, -1.0, 5.0), GMANPoint(1.0, -1.0, 5.0), GMANPoint(1.0, 1.0, 5.0)});
  const auto upperLeft = makeFace({GMANPoint(-1.0, -1.0, 5.0), GMANPoint(1.0, 1.0, 5.0), GMANPoint(-1.0, 1.0, 5.0)});
  const auto alongZ = GMANVector(0.0, 0.0, 1.0);

  const auto onDiagonal = GMANRay(GMANPoint(0.25, 0.25, 0.0), alongZ);
  check(hitsAt(lowerRight, onDiagonal, kSquareDistance),
        "a ray on the shared diagonal hits the lower triangle at t == 5");
  check(hitsAt(upperLeft, onDiagonal, kSquareDistance),
        "a ray on the shared diagonal hits the upper triangle at t == 5");

  const auto throughApex = GMANRay(GMANPoint(1.0, 1.0, 0.0), alongZ);
  check(hitsAt(lowerRight, throughApex, kSquareDistance), "a ray through the lower triangle's apex vertex hits it");

  const auto onLoneEdge = GMANRay(GMANPoint(1.0, 0.0, 0.0), alongZ);
  check(hitsAt(lowerRight, onLoneEdge, kSquareDistance), "a ray on the x == 1 edge hits the triangle that owns it");
  auto hit = GMANHit();
  check(!upperLeft.intersect(onLoneEdge, hit), "a ray on the x == 1 edge misses the triangle that lacks it");
}

void testHoleRim() {
  const auto outer = std::vector<GMANPoint>{GMANPoint(-1.0, -1.0, 0.0), GMANPoint(1.0, -1.0, 0.0),
                                            GMANPoint(1.0, 1.0, 0.0), GMANPoint(-1.0, 1.0, 0.0)};
  const auto hole = std::vector<GMANPoint>{GMANPoint(-0.5, -0.5, 0.0), GMANPoint(0.5, -0.5, 0.0),
                                           GMANPoint(0.5, 0.5, 0.0), GMANPoint(-0.5, 0.5, 0.0)};
  const auto holed = GMANRayPolygon(outer, {hole}, GMANParameterList());
  const auto alongZ = GMANVector(0.0, 0.0, 1.0);

  struct Rim {
    GMANPoint origin;
    char const* what;
  };
  const Rim rims[] = {
      {GMANPoint(0.5, 0.0, -5.0), "the hole's x == 0.5 rim"},
      {GMANPoint(-0.5, 0.0, -5.0), "the hole's x == -0.5 rim"},
      {GMANPoint(0.0, 0.5, -5.0), "the hole's y == 0.5 rim"},
      {GMANPoint(0.0, -0.5, -5.0), "the hole's y == -0.5 rim"},
  };
  for (auto const& rim : rims)
    check(hitsAt(holed, GMANRay(rim.origin, alongZ), kSquareDistance),
          std::string("a ray on ") + rim.what + " hits at t == 5");

  auto hit = GMANHit();
  check(!holed.intersect(GMANRay(GMANPoint(0.0, 0.0, -5.0), alongZ), hit), "a ray through the hole's centre misses");
}

} // namespace

int main() {
  testSheets();
  testExactEdge();
  testHoleRim();

  return checkSummary("GMANRayPolygon::intersect tests a shared edge by one exact computation");
}
