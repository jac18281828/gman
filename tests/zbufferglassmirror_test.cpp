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
 * The z-buffer's glass and mirror, from tests/rib/zbuffer_glassmirror.rib:
 * glass shows the wall behind it under a highlight toward the light, and the
 * mirror is lit where the light cannot reach its highlight. Without the wall,
 * the alpha at a ball's centre is the ball's own coverage.
 */

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>

#include "check.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr auto kRed = 0;
constexpr auto kGreen = 1;
constexpr auto kAlpha = 3;

struct Pixel {
  uint32_t x;
  uint32_t y;
};

constexpr auto kWall = Pixel{4, 4};
constexpr auto kGlassClear = Pixel{35, 24};
constexpr auto kGlassHighlight = Pixel{32, 22};
constexpr auto kMirrorDark = Pixel{68, 26};
constexpr auto kMirrorCentre = Pixel{60, 24};

// The glass ball's centre in pixel coordinates, and the reach of the square
// about it that lies inside the ball.
constexpr double kGlassCentreX = 35.46;
constexpr double kGlassCentreY = 24.0;
constexpr auto kInside = 6;

constexpr auto kClearTolerance = 8;
constexpr auto kHighlightRise = 80;
constexpr auto kMirrorFloor = 20;

// Two faces, each reflecting 0.04 head-on at index 1.5.
constexpr double kGlassCoverage = 1.0 - 0.96 * 0.96;
constexpr double kCoverageTolerance = 0.01;

int level(GmanImage const& image, Pixel const& pixel, int channel) {
  return static_cast<int>((image.at(pixel.x, pixel.y) >> (8 * channel)) & 0xffu);
}

GmanImage render(std::string const& gman, std::string const& rib, std::string const& image) {
  std::remove(image.c_str());
  check(runGman(gman, {rib}).exitStatus == 0, image + ": renders");
  auto const rendered = readGmanTIFF(image);
  check(rendered.ok && rendered.width == 96 && rendered.height == 48, image + ": reads back at 96 by 48");
  return rendered;
}

// The pixel of the greatest red level in the square about the glass ball's
// centre.
Pixel brightestInGlass(GmanImage const& image) {
  auto const centre = Pixel{static_cast<uint32_t>(kGlassCentreX), static_cast<uint32_t>(kGlassCentreY)};
  auto brightest = centre;
  for (auto y = centre.y - kInside; y <= centre.y + kInside; ++y) {
    for (auto x = centre.x - kInside; x <= centre.x + kInside; ++x) {
      if (level(image, {x, y}, kRed) > level(image, brightest, kRed)) {
        brightest = {x, y};
      }
    }
  }
  return brightest;
}

void checkWithWall(GmanImage const& image) {
  for (auto channel = kRed; channel < kAlpha; ++channel) {
    check(std::abs(level(image, kGlassClear, channel) - level(image, kWall, channel)) <= kClearTolerance,
          "glass shows the wall in channel " + std::to_string(channel) + ": " +
              std::to_string(level(image, kGlassClear, channel)) + " against " +
              std::to_string(level(image, kWall, channel)));
  }
  check(level(image, kGlassHighlight, kRed) >= level(image, kWall, kRed) + kHighlightRise,
        "glass has a highlight: red " + std::to_string(level(image, kGlassHighlight, kRed)));
  auto const brightest = brightestInGlass(image);
  check(brightest.x + 0.5 < kGlassCentreX && brightest.y + 0.5 < kGlassCentreY,
        "the glass highlight lies up and to the left of the centre: (" + std::to_string(brightest.x) + ", " +
            std::to_string(brightest.y) + ")");
  check(level(image, kMirrorDark, kGreen) >= kMirrorFloor,
        "the mirror's dark side is lit: green " + std::to_string(level(image, kMirrorDark, kGreen)));
}

void checkWithoutWall(GmanImage const& image) {
  auto const glass = level(image, kGlassClear, kAlpha) / 255.0;
  check(std::abs(glass - kGlassCoverage) <= kCoverageTolerance,
        "alpha at the glass's centre is its two faces' coverage: " + std::to_string(glass));
  check(level(image, kMirrorCentre, kAlpha) == 255,
        "alpha at the mirror's centre is 1: " + std::to_string(level(image, kMirrorCentre, kAlpha)));
}

// The scene at source without its wall, writing to image.
void writeWithoutWall(std::string const& source, std::string const& path, std::string const& image) {
  auto in = std::ifstream(source);
  auto out = std::ofstream(path);
  auto line = std::string();
  while (std::getline(in, line)) {
    if (line.starts_with("Polygon")) {
      continue;
    }
    if (line.starts_with("Display")) {
      line = "Display \"" + image + "\" \"file\" \"rgba\"";
    }
    out << line << '\n';
  }
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <rib-dir>\n", argv[0]);
    return 2;
  }
  auto const gman = std::string(argv[1]);
  auto const scene = std::string(argv[2]) + "/zbuffer_glassmirror.rib";

  auto const withWall = render(gman, scene, "zbuffer_glassmirror.tif");
  if (withWall.ok) {
    checkWithWall(withWall);
  }

  writeWithoutWall(scene, "nowall.rib", "nowall.tif");
  auto const withoutWall = render(gman, "nowall.rib", "nowall.tif");
  if (withoutWall.ok) {
    checkWithoutWall(withoutWall);
  }

  return checkSummary("the z-buffer shows glass and mirror");
}
