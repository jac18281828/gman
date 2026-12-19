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
 * tests/rib/curved_highlight_sphere.rib lights a plastic sphere (Kd 0, Ks 1)
 * by one point light, framed on the terminator band. Reading each pixel as
 * the largest of its R, G and B in 8-bit levels, the largest difference
 * between horizontal neighbours is taken per row, and the 90th percentile
 * (nearest rank) of the row values is at most kNeighbourStep: a highlight
 * that falls off toward the terminator moves a few levels per pixel. Under
 * gmanraytracer the specular term keeps most of its strength up to the
 * terminator and drops to 0 within one pixel, so the test pins the wanted
 * behaviour with WILL_FAIL until that edge falls off smoothly (issue #120).
 * gmanpathtracer renders the same frame within the bound, and
 * tests/rib/curved_diffuse_sphere.rib, a diffuse sphere under gmanraytracer,
 * shows the frame and the terminator itself are sound.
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

constexpr double kNeighbourStep = 16.0;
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

std::vector<int> rowSteps(GmanImage const& image) {
  auto steps = std::vector<int>();
  steps.reserve(image.height);
  for (std::uint32_t y = 0; y < image.height; ++y) {
    auto largest = 0;
    for (std::uint32_t x = 1; x < image.width; ++x) {
      largest = std::max(largest, std::abs(level(image.at(x, y)) - level(image.at(x - 1, y))));
    }
    steps.push_back(largest);
  }
  std::sort(steps.begin(), steps.end());
  return steps;
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 5) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib dir> <renderer-flag> <fixture>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);
  const auto rendererFlag = std::string(argv[3]);
  const auto fixture = std::string(argv[4]);

  const auto render = translucenttest::renderFixture(gman, rendererFlag, ribDir, fixture);
  if (!render.image.ok) {
    return checkSummary("");
  }
  const auto framed = render.image.width == kFrameWidth && render.image.height == kFrameHeight;
  check(framed, std::format("{}.tif reads back at {} x {} (got {} x {})", fixture, kFrameWidth, kFrameHeight,
                            render.image.width, render.image.height));
  if (!framed) {
    return checkSummary("");
  }

  const auto steps = rowSteps(render.image);
  const auto percentile = nearestRank(steps, kPercentOfRows);
  check(percentile <= kNeighbourStep,
        std::format("{} under {}: 90th percentile over rows of the largest neighbour step is {} levels (maximum {}, "
                    "median {}), bound {}",
                    fixture, rendererFlag, percentile, steps.back(), nearestRank(steps, kMedianPercent),
                    kNeighbourStep));

  return checkSummary(std::format("{} under {} steps by at most {} levels between neighbours in 90% of rows", fixture,
                                  rendererFlag, kNeighbourStep)
                          .c_str());
}
