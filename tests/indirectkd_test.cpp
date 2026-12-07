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
 * `gman --radiosity` reflects the indirect pass's bounce with Kd, never Ka.
 * tests/rib/indirectkd.rib is a sunlit white floor and two walls at Kd 0, the
 * left at Ka 1 and the right at Ka 6.25, with no ambient light: every pixel
 * well inside each wall reads 0 in every channel. tests/rib/indirectkdka.rib is
 * the same scene with both walls at Kd 0.5; rendered with the walls' Ka at 1
 * and 6.25, then with both at 0, every pixel well inside each wall reads the
 * same within the 8-bit quantization budget of 3 counts, so Ka does not scale
 * the bounce. Each wall also reads brighter under radiosity than the Ka 0 scene
 * rendered without it, so the walls do reflect a bounce and equal images are
 * not two equal misses.
 */

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <tiffio.h>

#include "check.h"
#include "cropwindow.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr PixelBlock kLeftWall = {55, 39, 42, 42};
constexpr PixelBlock kRightWall = {103, 39, 42, 42};
constexpr int kTolerance = 3;
constexpr int kMinimumBounce = 10;
constexpr char const* kSummary = "radiosity reflects the bounce with Kd, never Ka";

constexpr char const* kLeftKa = "\"Ka\" [1] \"Kd\" [0.5]";
constexpr char const* kRightKa = "\"Ka\" [6.25] \"Kd\" [0.5]";
constexpr char const* kNoKa = "\"Ka\" [0] \"Kd\" [0.5]";
constexpr char const* kDisplayName = "indirectkdka.tif";
constexpr char const* kZeroKaDisplayName = "indirectkdka_zero.tif";
constexpr char const* kDirectDisplayName = "indirectkdka_direct.tif";

std::string readFile(std::string const& path) {
  auto in = std::ifstream(path);
  auto text = std::ostringstream();
  text << in.rdbuf();
  return text.str();
}

bool writeFile(std::string const& path, std::string const& text) {
  auto out = std::ofstream(path);
  out << text;
  return static_cast<bool>(out);
}

int replaceAll(std::string& text, std::string const& from, std::string const& to) {
  auto count = 0;
  for (auto at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
    text.replace(at, from.size(), to);
    ++count;
  }
  return count;
}

GmanImage render(std::string const& gman, std::vector<std::string> const& options, std::string const& rib,
                 std::string const& tif, std::string const& label) {
  std::remove(tif.c_str());
  auto arguments = options;
  arguments.push_back(rib);
  check(runGman(gman, arguments).exitStatus == 0, label + ": renders");
  const auto image = readGmanTIFF(tif);
  check(image.ok, label + ": TIFF reads back");
  return image;
}

int channel(std::uint32_t pixel, int index) {
  switch (index) {
  case 0:
    return static_cast<int>(TIFFGetR(pixel));
  case 1:
    return static_cast<int>(TIFFGetG(pixel));
  default:
    return static_cast<int>(TIFFGetB(pixel));
  }
}

template <typename Visit> void forEachChannel(PixelBlock const& block, Visit visit) {
  for (auto row = block.y; row < block.y + block.height; ++row) {
    for (auto column = block.x; column < block.x + block.width; ++column) {
      for (auto index = 0; index < 3; ++index) {
        visit(column, row, index);
      }
    }
  }
}

int brightest(GmanImage const& image, PixelBlock const& block) {
  auto brightestChannel = 0;
  forEachChannel(block, [&](std::uint32_t column, std::uint32_t row, int index) {
    brightestChannel = std::max(brightestChannel, channel(image.at(column, row), index));
  });
  return brightestChannel;
}

int smallestGain(GmanImage const& lit, GmanImage const& base, PixelBlock const& block) {
  auto smallest = 255;
  forEachChannel(block, [&](std::uint32_t column, std::uint32_t row, int index) {
    smallest = std::min(smallest, channel(lit.at(column, row), index) - channel(base.at(column, row), index));
  });
  return smallest;
}

int largestDifference(GmanImage const& a, GmanImage const& b, PixelBlock const& block) {
  auto largest = 0;
  forEachChannel(block, [&](std::uint32_t column, std::uint32_t row, int index) {
    largest = std::max(largest, std::abs(channel(a.at(column, row), index) - channel(b.at(column, row), index)));
  });
  return largest;
}

void checkKdZeroWallsStayBlack(std::string const& gman, std::string const& ribDir) {
  const auto image = render(gman, {"--radiosity"}, ribDir + "/indirectkd.rib", "indirectkd.tif", "Kd 0 walls");
  if (!image.ok) {
    return;
  }
  check(brightest(image, kLeftWall) == 0,
        std::format("Kd 0 walls: the Ka 1 wall's brightest channel inside reads {}, expected 0",
                    brightest(image, kLeftWall)));
  check(brightest(image, kRightWall) == 0,
        std::format("Kd 0 walls: the Ka 6.25 wall's brightest channel inside reads {}, expected 0",
                    brightest(image, kRightWall)));
}

void checkKaDoesNotScaleTheBounce(std::string const& gman, std::string const& ribDir) {
  const auto withKa =
      render(gman, {"--radiosity"}, ribDir + "/indirectkdka.rib", kDisplayName, "Kd 0.5 walls, Ka 1 and 6.25");

  auto text = readFile(ribDir + "/indirectkdka.rib");
  check(replaceAll(text, kLeftKa, kNoKa) == 1 && replaceAll(text, kRightKa, kNoKa) == 1 &&
            replaceAll(text, kDisplayName, kZeroKaDisplayName) == 1,
        "Kd 0.5 walls: the fixture's two Ka values and its Display name are each present once");
  check(writeFile("indirectkdka_zero.rib", text), "Kd 0.5 walls: the Ka 0 variant is written");
  const auto withoutKa =
      render(gman, {"--radiosity"}, "indirectkdka_zero.rib", kZeroKaDisplayName, "Kd 0.5 walls, Ka 0");
  replaceAll(text, kZeroKaDisplayName, kDirectDisplayName);
  check(writeFile("indirectkdka_direct.rib", text), "Kd 0.5 walls: the direct-light variant is written");
  const auto direct = render(gman, {"-r", "gmanraytracer"}, "indirectkdka_direct.rib", kDirectDisplayName,
                             "Kd 0.5 walls, Ka 0, no radiosity");
  if (!withKa.ok || !withoutKa.ok || !direct.ok) {
    return;
  }

  const auto leftGain = smallestGain(withoutKa, direct, kLeftWall);
  const auto rightGain = smallestGain(withoutKa, direct, kRightWall);
  check(leftGain >= kMinimumBounce && rightGain >= kMinimumBounce,
        std::format("Kd 0.5 walls: radiosity lights the walls {} and {} counts above direct light alone, minimum {}",
                    leftGain, rightGain, kMinimumBounce));
  const auto left = largestDifference(withKa, withoutKa, kLeftWall);
  const auto right = largestDifference(withKa, withoutKa, kRightWall);
  check(left <= kTolerance,
        std::format("Kd 0.5 walls: the Ka 1 wall differs from its Ka 0 render by {}, budget {}", left, kTolerance));
  check(right <= kTolerance,
        std::format("Kd 0.5 walls: the Ka 6.25 wall differs from its Ka 0 render by {}, budget {}", right, kTolerance));
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib-dir>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);

  checkKdZeroWallsStayBlack(gman, ribDir);
  checkKaDoesNotScaleTheBounce(gman, ribDir);
  return checkSummary(kSummary);
}
