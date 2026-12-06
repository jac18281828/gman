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
 * A portrait frame renders at its Format's size with its fov across the
 * frame's width. The fixture tests/rib/portraitframe.rib centres a sphere in an
 * 80 x 100 frame; under the z-buffer, the ray tracer and the path tracer the
 * image is 80 x 100, the sphere's covered extent is round and centred, and the
 * sphere is as wide as in the same scene at 80 x 80.
 */

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>

#include <tiffio.h>

#include "check.h"
#include "cropwindow.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr std::uint32_t kPortraitWidth = 80;
constexpr std::uint32_t kPortraitHeight = 100;
constexpr std::uint32_t kSquareHeight = 80;
constexpr int kRoundnessTolerance = 2;
constexpr int kCentreTolerance = 2;
constexpr int kWidthTolerance = 1;
constexpr char const* kPortraitFormat = "Format 80 100 1";
constexpr char const* kSquareFormat = "Format 80 80 1";
constexpr char const* kPortraitImage = "portraitframe.tif";
constexpr char const* kSquareImage = "portraitsquare.tif";
constexpr char const* kSquareRib = "portraitsquare.rib";

struct Extent {
  int width = 0;
  int height = 0;
  int centreX = 0;
  int centreY = 0;
};

Extent coveredExtent(GmanImage const& image) {
  auto left = static_cast<int>(image.width);
  auto right = -1;
  auto top = static_cast<int>(image.height);
  auto bottom = -1;
  for (auto y = std::uint32_t{0}; y < image.height; ++y) {
    for (auto x = std::uint32_t{0}; x < image.width; ++x) {
      if (TIFFGetA(image.at(x, y)) == 0) {
        continue;
      }
      left = std::min(left, static_cast<int>(x));
      right = std::max(right, static_cast<int>(x));
      top = std::min(top, static_cast<int>(y));
      bottom = std::max(bottom, static_cast<int>(y));
    }
  }
  if (right < 0) {
    return {};
  }
  return {right - left + 1, bottom - top + 1, left + right + 1, top + bottom + 1};
}

std::string replaced(std::string text, std::string const& from, std::string const& to) {
  const auto at = text.find(from);
  if (at == std::string::npos) {
    return {};
  }
  return text.replace(at, from.size(), to);
}

bool writeSquareRib(std::string const& portraitRib) {
  auto text = replaced(readTextFile(portraitRib), kPortraitFormat, kSquareFormat);
  text = replaced(text, kPortraitImage, kSquareImage);
  if (text.empty()) {
    return false;
  }
  auto out = std::ofstream(kSquareRib, std::ios::binary | std::ios::trunc);
  out << text;
  return out.good();
}

bool render(std::string const& gman, std::string const& renderer, std::string const& rib, std::string const& image,
            std::uint32_t width, std::uint32_t height, GmanImage& result) {
  std::remove(image.c_str());
  const auto run = runGman(gman, {"-r", renderer, rib});
  check(run.exitStatus == 0, renderer + " renders " + rib + " (exit " + std::to_string(run.exitStatus) + ")");
  result = readGmanTIFF(image);
  const auto sized = result.ok && result.width == width && result.height == height;
  check(sized, renderer + ": " + image + " is " + std::to_string(width) + " x " + std::to_string(height) + " (got " +
                   std::to_string(result.width) + " x " + std::to_string(result.height) + ")");
  return sized;
}

void checkRenderer(std::string const& gman, std::string const& renderer, std::string const& portraitRib) {
  auto portrait = GmanImage();
  auto square = GmanImage();
  if (!render(gman, renderer, portraitRib, kPortraitImage, kPortraitWidth, kPortraitHeight, portrait) ||
      !render(gman, renderer, kSquareRib, kSquareImage, kPortraitWidth, kSquareHeight, square)) {
    return;
  }
  const auto tall = coveredExtent(portrait);
  const auto flat = coveredExtent(square);
  std::printf("%s: portrait sphere %d x %d centred at (%d, %d) in half pixels, square sphere %d x %d\n",
              renderer.c_str(), tall.width, tall.height, tall.centreX, tall.centreY, flat.width, flat.height);
  check(std::abs(tall.width - tall.height) <= kRoundnessTolerance, renderer + ": the portrait sphere is round");
  check(std::abs(tall.centreX - static_cast<int>(kPortraitWidth)) <= 2 * kCentreTolerance &&
            std::abs(tall.centreY - static_cast<int>(kPortraitHeight)) <= 2 * kCentreTolerance,
        renderer + ": the portrait sphere is centred");
  check(std::abs(tall.width - flat.width) <= kWidthTolerance,
        renderer + ": the portrait sphere is as wide as the square frame's");
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto portraitRib = std::string(argv[2]) + "/portraitframe.rib";
  check(writeSquareRib(portraitRib), "the square variant of the fixture writes");
  for (auto const* renderer : {"gmanzbuffer", "gmanraytracer", "gmanpathtracer"}) {
    checkRenderer(gman, renderer, portraitRib);
  }
  return checkSummary("a portrait frame renders round, centred and as wide as its square frame");
}
