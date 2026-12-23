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
 * A partly opaque polygon (Opacity 0.5) renders at one sample per pixel under
 * the renderer the third argument names, and every pixel at least 3 pixels
 * inside the silhouette of each scene's surfaces reads one layer: alpha 255 *
 * 0.5, 127, within 3 counts. A shared edge between two facets that are diced
 * differently, whether an ear-clip diagonal inside one Polygon or the edge two
 * Polygon requests share, would write the samples along it twice (alpha 191) or
 * not at all (alpha 0). Each scene has a 45-degree shared edge between integral
 * raster coordinates, whose exact x sits on a column's centre at every row,
 * where rounding decides which facet owns the sample.
 */

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include <tiffio.h>

#include "check.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr std::uint32_t kImageSize = 200;
constexpr std::uint32_t kBackgroundCorner = 5;
constexpr double kInset = 3.0;
constexpr int kOneLayer = 127;
constexpr int kTolerance = 3;
constexpr char const* kSummary = "a partly opaque polygon reads one layer at every sample well inside it";

struct Point {
  double x;
  double y;
};

struct Scene {
  std::string name;
  std::vector<Point> silhouette;
};

std::vector<Scene> const kScenes = {
    {"zbufferwatertight_trapezoid", {{40, 170}, {135, 170}, {100, 110}, {60, 110}}},
    {"zbufferwatertight_quad", {{85, 10}, {50, 170}, {175, 175}, {130, 90}}},
    {"zbufferwatertight_adjacent", {{40, 70}, {180, 20}, {130, 160}, {65, 160}}},
};

double cross(Point const& from, Point const& to, Point const& point) {
  return (to.x - from.x) * (point.y - from.y) - (to.y - from.y) * (point.x - from.x);
}

double orientation(std::vector<Point> const& polygon) {
  auto area = 0.0;
  for (auto i = std::size_t{0}; i < polygon.size(); ++i) {
    area += cross({0, 0}, polygon[i], polygon[(i + 1) % polygon.size()]);
  }
  return area < 0.0 ? -1.0 : 1.0;
}

// Whether the pixel centre lies inside the convex polygon by at least inset pixels.
bool wellInside(std::vector<Point> const& polygon, double sign, Point const& centre, double inset) {
  for (auto i = std::size_t{0}; i < polygon.size(); ++i) {
    auto const& from = polygon[i];
    auto const& to = polygon[(i + 1) % polygon.size()];
    const auto edgeLength = std::hypot(to.x - from.x, to.y - from.y);
    if (sign * cross(from, to, centre) / edgeLength < inset) {
      return false;
    }
  }
  return true;
}

struct Misses {
  int doubled = 0;
  int holes = 0;
  int inspected = 0;
  std::uint32_t column = 0;
  std::uint32_t row = 0;
};

Misses misses(GmanImage const& image, Scene const& scene) {
  const auto sign = orientation(scene.silhouette);
  auto found = Misses();
  for (auto row = std::uint32_t{0}; row < kImageSize; ++row) {
    for (auto column = std::uint32_t{0}; column < kImageSize; ++column) {
      if (!wellInside(scene.silhouette, sign, {column + 0.5, row + 0.5}, kInset)) {
        continue;
      }
      ++found.inspected;
      const auto alpha = static_cast<int>(TIFFGetA(image.at(column, row)));
      if (std::abs(alpha - kOneLayer) <= kTolerance) {
        continue;
      }
      if (alpha > kOneLayer) {
        ++found.doubled;
      } else {
        ++found.holes;
      }
      if (found.doubled + found.holes == 1) {
        found.column = column;
        found.row = row;
      }
    }
  }
  return found;
}

void checkScene(std::string const& gman, std::string const& ribDir, std::string const& renderer, Scene const& scene) {
  const auto label = renderer + ", " + scene.name;
  std::remove((scene.name + ".tif").c_str());
  check(runGman(gman, {"-r", renderer, ribDir + "/" + scene.name + ".rib"}).exitStatus == 0, label + ": renders");

  const auto image = readGmanTIFF(scene.name + ".tif");
  check(image.ok && image.width == kImageSize && image.height == kImageSize, label + ": TIFF read back at 200 x 200");
  if (!image.ok || image.width != kImageSize || image.height != kImageSize) {
    return;
  }

  const auto found = misses(image, scene);
  check(found.inspected > 1000, label + ": " + std::to_string(found.inspected) + " pixels lie 3 pixels inside");
  check(found.doubled == 0 && found.holes == 0,
        label + ": every pixel well inside reads one layer, but " + std::to_string(found.doubled) + " read two and " +
            std::to_string(found.holes) + " read none, the first at (" + std::to_string(found.column) + ", " +
            std::to_string(found.row) + ")");

  const auto background = image.at(kBackgroundCorner, kBackgroundCorner);
  check(TIFFGetA(background) == 0, label + ": pixel (5, 5) reads the background");
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 4) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib-dir> <renderer>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);
  const auto renderer = std::string(argv[3]);

  for (auto const& scene : kScenes) {
    checkScene(gman, ribDir, renderer, scene);
  }
  return checkSummary(kSummary);
}
