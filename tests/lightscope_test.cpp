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
 * A surface takes direct light only from the lights its own light list
 * leaves on, under gmanpathtracer as under gmanraytracer. The three
 * tests/rib/lightscope_*.rib scenes put one spotlight over a matte floor:
 * with the light on for the floor both renderers read the same lit floor
 * over the frame's bottom third; with the light switched off for the floor
 * by Illuminate, or scoped away from it by an AttributeEnd, every pixel of
 * both renderers reads 0.
 */

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "check.h"
#include "goldenimage.h"
#include "rungman.h"
#include "samplingstats.h"

namespace {

constexpr std::uint32_t kResolution = 96;
constexpr std::uint32_t kBottomThirdFirstRow = kResolution * 2 / 3;
constexpr int kLowestLitCount = 32;
constexpr int kHighestLitCount = 254;
constexpr double kCountFloor = 1.0;

struct Renderer {
  char const* flag;
  char const* name;
};

constexpr Renderer kRayTracer = {"gmanraytracer", "ray tracer"};
constexpr Renderer kPathTracer = {"gmanpathtracer", "path tracer"};

int channelCount(std::uint32_t pixel, int channel) {
  if (channel == 0) {
    return static_cast<int>(TIFFGetR(pixel));
  }
  if (channel == 1) {
    return static_cast<int>(TIFFGetG(pixel));
  }
  return static_cast<int>(TIFFGetB(pixel));
}

char const* channelName(int channel) {
  char const* const names[3] = {"red", "green", "blue"};
  return names[channel];
}

bool renderScene(std::string const& gman, std::string const& ribDir, std::string const& scene, Renderer const& renderer,
                 GmanImage& image) {
  const auto tifPath = scene + ".tif";
  std::remove(tifPath.c_str());
  const auto run = runGman(gman, {"-r", renderer.flag, ribDir + "/" + scene + ".rib"});
  check(run.exitStatus == 0,
        scene + ".rib renders under " + renderer.flag + " (exit " + std::to_string(run.exitStatus) + ")");
  image = readGmanTIFF(tifPath);
  const auto written = image.ok && image.width == kResolution && image.height == kResolution;
  check(written, scene + ".tif is written at 96 x 96 under " + renderer.flag);
  return written;
}

void checkEveryPixelBlack(GmanImage const& image, std::string const& scene, Renderer const& renderer) {
  auto nonBlack = std::size_t{0};
  auto brightest = 0;
  for (auto y = std::uint32_t{0}; y < kResolution; ++y) {
    for (auto x = std::uint32_t{0}; x < kResolution; ++x) {
      for (auto c = 0; c < 3; ++c) {
        const auto count = channelCount(image.at(x, y), c);
        brightest = std::max(brightest, count);
        if (count != 0) {
          ++nonBlack;
        }
      }
    }
  }
  std::printf("%s under the %s: %zu non-zero channel values over the frame, brightest %d counts, expected 0\n",
              scene.c_str(), renderer.name, nonBlack, brightest);
  check(nonBlack == 0, scene + ": every pixel of the frame reads 0 in every channel under the " + renderer.name);
}

void checkLitFloorAgrees(GmanImage const& ray, GmanImage const& path) {
  const auto scene = std::string("lightscope_on");
  auto litFloor = true;
  std::vector<double> difference[3];
  for (auto y = kBottomThirdFirstRow; y < kResolution; ++y) {
    for (auto x = std::uint32_t{0}; x < kResolution; ++x) {
      for (auto c = 0; c < 3; ++c) {
        const auto rayCount = channelCount(ray.at(x, y), c);
        litFloor = litFloor && rayCount >= kLowestLitCount && rayCount <= kHighestLitCount;
        difference[c].push_back(static_cast<double>(channelCount(path.at(x, y), c) - rayCount));
      }
    }
  }
  check(litFloor, scene + ": every bottom-third pixel reads from 32 to 254 counts in every channel under the ray "
                          "tracer");
  for (auto c = 0; c < 3; ++c) {
    const auto stat = meanStderr(difference[c]);
    std::printf("%s %s: path tracer less ray tracer, mean %.4f counts, stderr %.4f, expected 0 (floor %.0f) over %zu "
                "pixels\n",
                scene.c_str(), channelName(c), stat.mean, stat.stderrOfMean, kCountFloor, difference[c].size());
    checkNear(stat.mean, 0.0, stat.stderrOfMean, kCountFloor,
              scene + ": the " + channelName(c) +
                  " channel's path tracer less ray tracer mean is within the larger of 5 standard errors and one "
                  "8-bit count of 0");
  }
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);

  auto rayOn = GmanImage();
  auto pathOn = GmanImage();
  if (renderScene(gman, ribDir, "lightscope_on", kRayTracer, rayOn) &&
      renderScene(gman, ribDir, "lightscope_on", kPathTracer, pathOn)) {
    checkLitFloorAgrees(rayOn, pathOn);
  }

  for (auto const* scene : {"lightscope_illuminate", "lightscope_block"}) {
    for (auto const* renderer : {&kRayTracer, &kPathTracer}) {
      auto image = GmanImage();
      if (renderScene(gman, ribDir, scene, *renderer, image)) {
        checkEveryPixelBlack(image, scene, *renderer);
      }
    }
  }

  return checkSummary("the path tracer lights a surface only with the lights its own light list leaves on, as the "
                      "ray tracer does");
}
