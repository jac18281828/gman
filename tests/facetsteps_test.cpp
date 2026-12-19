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
 * tests/rib/curved_highlight_sphere.rib and curved_highlight_mesh.rib light
 * the same plastic sphere (Kd 0, Ks 1) by one point light, the second as a
 * 13-ring UV sphere with per-vertex normals, framed on the terminator band.
 * Reading each pixel as the largest of its R, G and B in 8-bit levels, the
 * largest per-pixel difference between the two renders is taken per row, and
 * the 90th percentile (nearest rank) of the row values is at most
 * kMeshDeparture: a smooth-normal mesh shades like the sphere it samples.
 * Under gmanraytracer the highlight's cut follows each triangle's own
 * N.L = 0 contour, so the mesh's edge steps from triangle to triangle against
 * the sphere's, and the test pins the wanted behaviour with WILL_FAIL until
 * the highlight falls off smoothly (issue #120). gmanpathtracer renders the
 * pair within the bound, and the diffuse pair under gmanraytracer shows the
 * frame, the mesh and the terminator are sound.
 */

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <string>
#include <vector>

#include "centremean.h"
#include "check.h"

namespace {

constexpr double kMeshDeparture = 16.0;
constexpr std::uint32_t kFrameWidth = 96;
constexpr std::uint32_t kFrameHeight = 288;
constexpr std::size_t kPercentOfRows = 90;
constexpr std::size_t kMedianPercent = 50;
constexpr std::size_t kPercentDivisor = 100;

int level(std::uint32_t pixel) {
  return std::max(
      {static_cast<int>(TIFFGetR(pixel)), static_cast<int>(TIFFGetG(pixel)), static_cast<int>(TIFFGetB(pixel))});
}

int nearestRank(std::vector<int> const& sorted, std::size_t percent) {
  const auto rank = (percent * sorted.size() + kPercentDivisor - 1) / kPercentDivisor;
  return sorted[rank - 1];
}

std::vector<int> rowDepartures(GmanImage const& sphere, GmanImage const& mesh) {
  auto departures = std::vector<int>();
  departures.reserve(sphere.height);
  for (std::uint32_t y = 0; y < sphere.height; ++y) {
    auto largest = 0;
    for (std::uint32_t x = 0; x < sphere.width; ++x) {
      largest = std::max(largest, std::abs(level(sphere.at(x, y)) - level(mesh.at(x, y))));
    }
    departures.push_back(largest);
  }
  std::sort(departures.begin(), departures.end());
  return departures;
}

bool framed(GmanImage const& image, std::string const& fixture) {
  const auto ok = image.width == kFrameWidth && image.height == kFrameHeight;
  check(ok, std::format("{}.tif reads back at {} x {} (got {} x {})", fixture, kFrameWidth, kFrameHeight, image.width,
                        image.height));
  return ok;
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 6) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib dir> <renderer-flag> <sphere fixture> <mesh fixture>\n",
                 argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);
  const auto rendererFlag = std::string(argv[3]);
  const auto sphereFixture = std::string(argv[4]);
  const auto meshFixture = std::string(argv[5]);

  const auto sphere = translucenttest::renderFixture(gman, rendererFlag, ribDir, sphereFixture);
  const auto mesh = translucenttest::renderFixture(gman, rendererFlag, ribDir, meshFixture);
  if (!sphere.image.ok || !mesh.image.ok) {
    return checkSummary("");
  }
  const auto sphereFramed = framed(sphere.image, sphereFixture);
  const auto meshFramed = framed(mesh.image, meshFixture);
  if (!sphereFramed || !meshFramed) {
    return checkSummary("");
  }

  const auto departures = rowDepartures(sphere.image, mesh.image);
  const auto percentile = nearestRank(departures, kPercentOfRows);
  check(percentile <= kMeshDeparture,
        std::format("{} against {} under {}: 90th percentile over rows of the largest per-pixel difference is {} "
                    "levels (maximum {}, median {}), bound {}",
                    meshFixture, sphereFixture, rendererFlag, percentile, departures.back(),
                    nearestRank(departures, kMedianPercent), kMeshDeparture));

  return checkSummary(std::format("{} departs from {} by at most {} levels in 90% of rows under {}", meshFixture,
                                  sphereFixture, kMeshDeparture, rendererFlag)
                          .c_str());
}
