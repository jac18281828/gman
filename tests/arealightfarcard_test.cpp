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
 * tests/rib/arealight_farcard.rib lights a white matte card head-on with a
 * small disk emitter whose coordinates sit far below the card's. Under
 * gmanraytracer and under gmanpathtracer alike the mean over the centre of the
 * card is the closed form L r^2 / (d^2 + r^2) of an on-axis disk, within 2%.
 * tests/rib/arealight_farcard_blocked.rib puts an opaque disk 0.001 in front
 * of the emitter. The mean over the centre is black.
 */

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>

#include "check.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr std::uint32_t kResolution = 32;
constexpr std::uint32_t kBlockFirst = 8;
constexpr std::uint32_t kBlockLast = 23;
constexpr double kIntensity = 2000.0;
constexpr double kRadius = 0.1;
constexpr double kDistance = 5.1;
constexpr double kEightBitSteps = 255.0;
constexpr double kCardTolerance = 0.02;
constexpr double kBlockedFraction = 0.01;

struct ChannelMeans {
  double red;
  double green;
  double blue;
};

ChannelMeans centreMeans(GmanImage const& image) {
  auto red = 0.0;
  auto green = 0.0;
  auto blue = 0.0;
  auto count = 0;
  for (auto y = kBlockFirst; y <= kBlockLast; ++y) {
    for (auto x = kBlockFirst; x <= kBlockLast; ++x) {
      const auto pixel = image.at(x, y);
      red += TIFFGetR(pixel);
      green += TIFFGetG(pixel);
      blue += TIFFGetB(pixel);
      ++count;
    }
  }
  return {red / count, green / count, blue / count};
}

std::optional<ChannelMeans> readCentre(std::string const& gman, std::string const& rendererFlag,
                                       std::string const& ribDir, std::string const& stem) {
  const auto tifPath = stem + ".tif";
  std::remove(tifPath.c_str());

  const auto run = runGman(gman, {"-r", rendererFlag, ribDir + "/" + stem + ".rib"});
  check(run.exitStatus == 0,
        stem + ".rib renders under " + rendererFlag + " (exit " + std::to_string(run.exitStatus) + ")");

  const auto image = readGmanTIFF(tifPath);
  const auto sized = image.ok && image.width == kResolution && image.height == kResolution;
  check(sized, stem + ".tif is written at 32 x 32");
  if (!sized) {
    return std::nullopt;
  }
  const auto means = centreMeans(image);
  std::printf("%s %s centre 16 x 16 mean (8-bit): red %.3f green %.3f blue %.3f\n", rendererFlag.c_str(), stem.c_str(),
              means.red, means.green, means.blue);
  return means;
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 4) {
    std::fprintf(stderr, "usage: %s <gman-binary> <renderer-flag> <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto rendererFlag = std::string(argv[2]);
  const auto ribDir = std::string(argv[3]);

  constexpr double closedForm = kIntensity * kRadius * kRadius / (kDistance * kDistance + kRadius * kRadius);
  constexpr double expected = closedForm * kEightBitSteps;

  const auto card = readCentre(gman, rendererFlag, ribDir, "arealight_farcard");
  if (card) {
    check(std::fabs(card->red - expected) <= kCardTolerance * expected,
          rendererFlag + ": the card's red is within 2% of the closed form");
    check(std::fabs(card->green - expected) <= kCardTolerance * expected,
          rendererFlag + ": the card's green is within 2% of the closed form");
    check(std::fabs(card->blue - expected) <= kCardTolerance * expected,
          rendererFlag + ": the card's blue is within 2% of the closed form");
  }

  const auto blocked = readCentre(gman, rendererFlag, ribDir, "arealight_farcard_blocked");
  if (blocked) {
    check(blocked->red < kBlockedFraction * expected,
          rendererFlag + ": with a blocker before the emitter, red is below 1% of the card's");
    check(blocked->green < kBlockedFraction * expected,
          rendererFlag + ": with a blocker before the emitter, green is below 1% of the card's");
    check(blocked->blue < kBlockedFraction * expected,
          rendererFlag + ": with a blocker before the emitter, blue is below 1% of the card's");
  }

  return checkSummary(
      ("an area light far from its receiver lights the card to the closed form under " + rendererFlag).c_str());
}
