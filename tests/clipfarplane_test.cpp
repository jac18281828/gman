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
 * A quad that faces the camera, well inside the side planes, clips whole
 * through the yon plane and orders by depth when the range's far distance is
 * unbounded. Each trial clips the quad at one distance w from the camera;
 * w runs over 100 random mantissas at each power of two from 2^-6 to 2^59,
 * from the raw output of a fixed-seed std::mt19937. The window is +-1, so a
 * perspective camera of fov 90 sees +-w at distance w and an orthographic
 * one sees +-1.
 *
 * Yon, finite: perspective from RI_EPSILON to 1e30 projects every vertex to
 * clip z equal to w, a vertex on the yon plane, and the plane keeps it.
 * A yon test that scales the plane's normal rounds each product and keeps a
 * vertex only where the roundings cancel.
 *
 * Unbounded: from RI_EPSILON to RI_INFINITY no far plane exists. Both
 * projections keep every quad whole, and a quad at 1.0001 times the distance
 * has the greater depth. A projection that scales depth by the far
 * distance maps every depth to one value. The viewing system reports no far
 * plane. A far distance of std::numeric_limits<double>::infinity(), as the C
 * API can pass, takes the same path as RI_INFINITY.
 *
 * Hither, unbounded: the near plane still clips, at both unbounded far
 * distances. Near 1, a quad at 0.99 is dropped and one at 1.01 is kept; an
 * orthographic camera at the default range drops a quad at z = -5.
 *
 * An orthographic range 2 units deep has the depth row of the unbounded
 * orthographic range and keeps its far plane: a quad past it is dropped.
 */

#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "check.h"
#include "gmanface.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanoutputpolygon.h"
#include "gmanpoint.h"
#include "gmanpolygonclipper.h"
#include "gmanreal.h"
#include "gmanvector4.h"
#include "gmanvertex.h"
#include "gmanviewingsystem.h"
#include "gmanvsorthographic.h"
#include "gmanvsperspective.h"
#include "ri.h"

namespace {

enum class Projection { perspective, orthographic };

struct UnboundedFar {
  double distance;
  char const* name;
};

constexpr int firstExponent = -6;
constexpr int lastExponent = 59;
constexpr int mantissasPerExponent = 100;
constexpr std::mt19937::result_type seed = 144;
constexpr double halfSize = 0.25;
constexpr double deeperBy = 1.0001;
constexpr double finiteYon = 1e30;
constexpr double fieldOfView = 90.0;
constexpr double hither = 1.0;
constexpr double nearer = 0.99;
constexpr double farther = 1.01;
constexpr auto unboundedFars = std::array<UnboundedFar, 2>{
    UnboundedFar{RI_INFINITY, "RI_INFINITY"}, UnboundedFar{std::numeric_limits<double>::infinity(), "infinity"}};
constexpr double behindCamera = -5.0;
constexpr double shallowYon = 3.0;
constexpr double beyondShallowYon = 3.5;
constexpr double insideShallowRange = 2.0;

std::vector<double> distances() {
  auto engine = std::mt19937(seed);
  auto all = std::vector<double>();
  for (auto exponent = firstExponent; exponent <= lastExponent; ++exponent) {
    for (auto i = 0; i < mantissasPerExponent; ++i) {
      const auto mantissa = 1.0 + static_cast<double>(engine()) / (static_cast<double>(std::mt19937::max()) + 1.0);
      all.push_back(std::ldexp(mantissa, exponent));
    }
  }
  return all;
}

GMANOptions::ScreenWindowStruct squareWindow() {
  auto sw = GMANOptions::ScreenWindowStruct();
  sw.left = -1.0;
  sw.right = 1.0;
  sw.bottom = -1.0;
  sw.top = 1.0;
  return sw;
}

std::unique_ptr<GMANViewingSystem> viewing(Projection projection, double nearDistance, double farDistance) {
  const auto identity = GMANMatrix4();
  if (projection == Projection::perspective) {
    return std::make_unique<gman::VSPerspective>(100, 100, squareWindow(), identity, fieldOfView, nearDistance,
                                                 farDistance);
  }
  return std::make_unique<gman::VSOrthographic>(100, 100, squareWindow(), identity, nearDistance, farDistance);
}

struct Clipped {
  int vertices = 0;
  double depth = 0.0;
};

double halfExtent(Projection projection, double distance) {
  if (projection == Projection::perspective) {
    return halfSize * distance;
  }
  return halfSize;
}

Clipped clipQuadAt(GMANViewingSystem const& vs, Projection projection, double distance) {
  const auto half = halfExtent(projection, distance);
  const auto z = static_cast<gman::Real>(distance);
  auto corners = std::vector<GMANPoint>{GMANPoint(static_cast<gman::Real>(-half), static_cast<gman::Real>(-half), z),
                                        GMANPoint(static_cast<gman::Real>(half), static_cast<gman::Real>(-half), z),
                                        GMANPoint(static_cast<gman::Real>(half), static_cast<gman::Real>(half), z),
                                        GMANPoint(static_cast<gman::Real>(-half), static_cast<gman::Real>(half), z)};

  auto vertices = std::vector<GMANVertex>(corners.size());
  auto pointers = std::vector<GMANVertex*>();
  for (auto i = std::size_t{0}; i < corners.size(); ++i) {
    vertices[i].setLocation(corners[i]);
    pointers.push_back(&vertices[i]);
  }
  const auto face = GMANFace(pointers.data(), nullptr);

  auto clipper = GMANPolygonClipper();
  auto out = GMANOutputPolygon();
  auto clipped = Clipped();
  clipped.vertices = clipper.clip(&face, out, &vs);
  if (clipped.vertices > 0) {
    clipped.depth = static_cast<double>(out.getVertexPosn(0).getZ());
  }
  return clipped;
}

std::string projectionName(Projection projection) {
  if (projection == Projection::perspective) {
    return "perspective";
  }
  return "orthographic";
}

void testYonFinite() {
  const auto vs = viewing(Projection::perspective, RI_EPSILON, finiteYon);
  check(vs->hasFarPlane(), "yon, finite: the viewing system has a far plane");
  auto offPlane = 0;
  auto notWhole = 0;
  auto trials = 0;
  for (auto const distance : distances()) {
    const auto z = static_cast<gman::Real>(distance);
    const auto projected = GMANVector4::projTransform(GMANPoint(0, 0, z), vs->getProjMatrix());
    if (projected.getZ() != projected.getW()) {
      ++offPlane;
    }
    if (clipQuadAt(*vs, Projection::perspective, distance).vertices != 4) {
      ++notWhole;
    }
    ++trials;
  }
  check(offPlane == 0,
        std::format("yon, finite: every vertex projects to z == w ({} of {} trials do not)", offPlane, trials));
  check(notWhole == 0,
        std::format("yon, finite: every quad keeps its four vertices ({} of {} trials do not)", notWhole, trials));
}

void testUnbounded(Projection projection, UnboundedFar const& range) {
  const auto vs = viewing(projection, RI_EPSILON, range.distance);
  check(!vs->hasFarPlane(), std::format("unbounded, {}, far {}: the viewing system has no far plane",
                                        projectionName(projection), range.name));
  auto notWhole = 0;
  auto unordered = 0;
  auto trials = 0;
  for (auto const distance : distances()) {
    const auto here = clipQuadAt(*vs, projection, distance);
    const auto beyond = clipQuadAt(*vs, projection, distance * deeperBy);
    if (here.vertices != 4 || beyond.vertices != 4) {
      ++notWhole;
    } else if (!(beyond.depth > here.depth)) {
      ++unordered;
    }
    ++trials;
  }
  check(notWhole == 0, std::format("unbounded, {}, far {}: every quad keeps its four vertices ({} of {} trials do not)",
                                   projectionName(projection), range.name, notWhole, trials));
  check(unordered == 0,
        std::format("unbounded, {}, far {}: a quad at 1.0001 times the distance has the greater depth ({} of {} "
                    "trials do not)",
                    projectionName(projection), range.name, unordered, trials));
}

void testHitherUnbounded(Projection projection, UnboundedFar const& range) {
  const auto vs = viewing(projection, hither, range.distance);
  check(
      clipQuadAt(*vs, projection, nearer).vertices == 0,
      std::format("hither, unbounded, {}, far {}: a quad at 0.99 is dropped", projectionName(projection), range.name));
  check(clipQuadAt(*vs, projection, farther).vertices == 4,
        std::format("hither, unbounded, {}, far {}: a quad at 1.01 is kept", projectionName(projection), range.name));
}

void testOrthographicDefaultRangeDropsBehindCamera() {
  const auto vs = viewing(Projection::orthographic, RI_EPSILON, RI_INFINITY);
  check(clipQuadAt(*vs, Projection::orthographic, behindCamera).vertices == 0,
        "hither, unbounded, orthographic: a quad at z = -5 is dropped at the default range");
}

void testOrthographicShallowRangeKeepsFarPlane() {
  const auto vs = viewing(Projection::orthographic, hither, shallowYon);
  check(vs->hasFarPlane(), "finite orthographic range 1 to 3: the viewing system has a far plane");
  check(clipQuadAt(*vs, Projection::orthographic, insideShallowRange).vertices == 4,
        "finite orthographic range 1 to 3: a quad at 2 is kept");
  check(clipQuadAt(*vs, Projection::orthographic, beyondShallowYon).vertices == 0,
        "finite orthographic range 1 to 3: a quad at 3.5 is dropped");
}

} // namespace

int main() {
  testYonFinite();
  for (auto const& range : unboundedFars) {
    for (auto const projection : {Projection::perspective, Projection::orthographic}) {
      testUnbounded(projection, range);
      testHitherUnbounded(projection, range);
    }
  }
  testOrthographicDefaultRangeDropsBehindCamera();
  testOrthographicShallowRangeKeepsFarPlane();

  return checkSummary("clip far plane holds");
}
