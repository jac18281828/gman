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
 * Two faces that share an edge clip it to the same vertices: x, y, z, red and
 * alpha agree with ==. Each trial clips two quads that list the shared edge in
 * opposite directions, each starting at any of its corners, under a
 * perspective and an orthographic camera with a finite and an unbounded far
 * distance. The shared ends have green 0 and the other corners green 1, so a
 * clipped vertex lies on the shared edge exactly when its green is 0. Edges
 * are grouped by the planes their ends disagree on: one plane, for each plane,
 * or two and more.
 */

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <format>
#include <memory>
#include <numbers>
#include <random>
#include <string>
#include <tuple>
#include <vector>

#include "check.h"
#include "gmancolor.h"
#include "gmanface.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanoutputpolygon.h"
#include "gmanpoint.h"
#include "gmanpolygonclipper.h"
#include "gmanreal.h"
#include "gmantypes.h"
#include "gmanvertex.h"
#include "gmanviewingsystem.h"
#include "gmanvsorthographic.h"
#include "gmanvsperspective.h"
#include "ri.h"

namespace {

struct Camera {
  bool perspective;
  double farDistance;
  char const* name;
};

constexpr auto cameras = std::array<Camera, 4>{
    Camera{true, 20.0, "perspective, far 20"}, Camera{true, RI_INFINITY, "perspective, unbounded"},
    Camera{false, 20.0, "orthographic, far 20"}, Camera{false, RI_INFINITY, "orthographic, unbounded"}};
constexpr double fieldOfView = 70.0;
constexpr double nearDistance = 3.0;
constexpr int frameSize = 200;
constexpr double windowLeft = -1.3;
constexpr double windowRight = 1.1;
constexpr double windowBottom = -0.9;
constexpr double windowTop = 1.2;
constexpr double nearestCorner = 0.5;
constexpr double farthestCorner = 24.0;
constexpr double cornerReach = 1.8;
constexpr int trials = 20000;
constexpr std::mt19937::result_type seed = 112;
constexpr auto planeNames = std::array<char const*, 6>{"hither", "yon", "left", "right", "top", "bottom"};
constexpr std::size_t yon = 1;
constexpr std::size_t severalPlanes = planeNames.size();
constexpr int minimumOnePlane = 100;
constexpr int minimumSeveralPlanes = 1000;

// A corner by its projected x and y, its camera z, and the red and alpha it carries.
struct Corner {
  double x;
  double y;
  double z;
  double red;
  double alpha;
};

using Quad = std::array<Corner, 4>;
using Clipped = std::vector<std::tuple<gman::Real, gman::Real, gman::Real, GMANColorSample, GMANColorSample>>;

struct Group {
  int edges = 0;
  int differing = 0;
};

double draw(std::mt19937& engine, double low, double high) {
  const auto unit = static_cast<double>(engine()) / (static_cast<double>(std::mt19937::max()) + 1.0);
  return low + (high - low) * unit;
}

Corner drawCorner(std::mt19937& engine) {
  auto corner = Corner();
  corner.x = draw(engine, -cornerReach, cornerReach);
  corner.y = draw(engine, -cornerReach, cornerReach);
  corner.z = draw(engine, nearestCorner, farthestCorner);
  corner.red = draw(engine, 0.0, 1.0);
  corner.alpha = draw(engine, 0.0, 1.0);
  return corner;
}

// One bit for each plane the corner is inside, in the order of planeNames.
unsigned insidePlanes(Corner const& corner, Camera const& camera) {
  const auto inside = std::array<bool, planeNames.size()>{corner.z >= nearDistance, corner.z <= camera.farDistance,
                                                          corner.x >= windowLeft,   corner.x <= windowRight,
                                                          corner.y <= windowTop,    corner.y >= windowBottom};
  auto mask = 0U;
  for (auto plane = 0U; plane < inside.size(); ++plane) {
    if (inside[plane]) {
      mask |= 1U << plane;
    }
  }
  return mask;
}

std::unique_ptr<GMANViewingSystem> viewing(Camera const& camera) {
  auto window = GMANOptions::ScreenWindowStruct();
  window.left = static_cast<gman::Real>(windowLeft);
  window.right = static_cast<gman::Real>(windowRight);
  window.bottom = static_cast<gman::Real>(windowBottom);
  window.top = static_cast<gman::Real>(windowTop);
  const auto identity = GMANMatrix4();
  const auto hither = static_cast<gman::Real>(nearDistance);
  const auto farDistance = static_cast<gman::Real>(camera.farDistance);
  if (camera.perspective) {
    return std::make_unique<gman::VSPerspective>(frameSize, frameSize, window, identity,
                                                 static_cast<gman::Real>(fieldOfView), hither, farDistance);
  }
  return std::make_unique<gman::VSOrthographic>(frameSize, frameSize, window, identity, hither, farDistance);
}

GMANPoint location(Corner const& corner, Camera const& camera) {
  auto scale = 1.0;
  if (camera.perspective) {
    scale = corner.z * std::tan(fieldOfView * std::numbers::pi / 360.0);
  }
  return GMANPoint(static_cast<gman::Real>(corner.x * scale), static_cast<gman::Real>(corner.y * scale),
                   static_cast<gman::Real>(corner.z));
}

// The clipped vertices on the shared edge, the quad's first two corners, after the quad clips from corner start.
Clipped clipSharedEdge(Quad const& quad, std::size_t start, Camera const& camera, GMANViewingSystem const& vs) {
  auto vertices = std::array<GMANVertex, 4>();
  auto pointers = std::array<GMANVertex*, 4>();
  for (auto i = std::size_t{0}; i < quad.size(); ++i) {
    const auto at = (start + i) % quad.size();
    auto const& corner = quad[at];
    const auto green = at < 2 ? GMANColorSample{0} : GMANColorSample{1};
    vertices[i].setLocation(location(corner, camera));
    vertices[i].setColor(GMANColor(static_cast<GMANColorSample>(corner.red), green, GMANColorSample{0}));
    vertices[i].setAlpha(GMANAlpha(static_cast<GMANColorSample>(corner.alpha)));
    pointers[i] = &vertices[i];
  }
  const auto face = GMANFace(pointers.data(), nullptr);

  auto clipper = GMANPolygonClipper();
  auto out = GMANOutputPolygon();
  const auto count = clipper.clip(&face, out, &vs);
  auto shared = Clipped();
  for (auto i = 0; i < count; ++i) {
    if (out.getVertexColor(i).getGreen() == GMANColorSample{0}) {
      auto const& posn = out.getVertexPosn(i);
      shared.emplace_back(posn.getX(), posn.getY(), posn.getZ(), out.getVertexColor(i).getRed(),
                          out.getVertexAlpha(i).getRed());
    }
  }
  std::ranges::sort(shared);
  return shared;
}

void testCamera(Camera const& camera, std::mt19937& engine) {
  const auto vs = viewing(camera);
  auto groups = std::array<Group, severalPlanes + 1>();
  for (auto trial = 0; trial < trials; ++trial) {
    const auto from = drawCorner(engine);
    const auto to = drawCorner(engine);
    const auto third = drawCorner(engine);
    const auto fourth = drawCorner(engine);
    const auto fifth = drawCorner(engine);
    const auto sixth = drawCorner(engine);

    const auto crossed = insidePlanes(from, camera) ^ insidePlanes(to, camera);
    if (crossed == 0) {
      continue;
    }
    auto index = severalPlanes;
    if (std::popcount(crossed) == 1) {
      index = static_cast<std::size_t>(std::countr_zero(crossed));
    }

    const auto forward = clipSharedEdge({from, to, third, fourth}, static_cast<std::size_t>(trial % 4), camera, *vs);
    const auto backward =
        clipSharedEdge({to, from, fifth, sixth}, static_cast<std::size_t>((trial / 4) % 4), camera, *vs);

    ++groups[index].edges;
    if (forward != backward) {
      ++groups[index].differing;
    }
  }

  for (auto index = std::size_t{0}; index < groups.size(); ++index) {
    if (index == yon && !vs->hasFarPlane()) {
      continue;
    }
    auto edges = std::string("edges whose ends disagree on two or more planes");
    auto minimum = minimumSeveralPlanes;
    if (index != severalPlanes) {
      edges = std::format("edges crossing the {} plane alone", planeNames[index]);
      minimum = minimumOnePlane;
    }
    auto const& group = groups[index];
    check(group.edges >= minimum, std::format("{}: at least {} {} ({})", camera.name, minimum, edges, group.edges));
    check(group.differing == 0, std::format("{}: {} clip to the same vertices in both faces ({} of {} differ)",
                                            camera.name, edges, group.differing, group.edges));
  }
}

} // namespace

int main() {
  auto engine = std::mt19937(seed);
  for (auto const& camera : cameras) {
    testCamera(camera, engine);
  }

  return checkSummary("clip shared edge holds");
}
