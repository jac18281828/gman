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
 * A room's edge renders black when the only light is behind its ceiling. The
 * scene is the third argument and the renderer the fourth:
 *
 *   walledge_sheet under gmanraytracer: the rays that gather a translucent
 *   sheet's glow stay under the ceiling;
 *   walledge_lamp under gmanpathtracer: so do the shadow rays and the bounces,
 *   from the first hit and from the second.
 *
 * The test prints the count of lit pixels and of covered ones.
 */

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <format>
#include <string>

#include <tiffio.h>

#include "check.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr std::uint32_t kLeastCovered = 900;

struct Counts {
  std::uint32_t lit = 0;
  std::uint32_t covered = 0;
};

Counts countPixels(GmanImage const& image) {
  auto counts = Counts();
  for (auto y = std::uint32_t{0}; y < image.height; ++y) {
    for (auto x = std::uint32_t{0}; x < image.width; ++x) {
      const auto pixel = image.at(x, y);
      if (std::max({TIFFGetR(pixel), TIFFGetG(pixel), TIFFGetB(pixel)}) > 0) {
        ++counts.lit;
      }
      if (TIFFGetA(pixel) > 0) {
        ++counts.covered;
      }
    }
  }
  return counts;
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 5) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib-dir> <scene> <renderer>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);
  const auto scene = std::string(argv[3]);
  const auto renderer = std::string(argv[4]);
  const auto summary = std::format("{} renders {} with no light through the edge", renderer, scene);
  const auto picture = scene + ".tif";

  std::remove(picture.c_str());
  const auto status = runGman(gman, {"-r", renderer, std::format("{}/{}.rib", ribDir, scene)}).exitStatus;
  check(status == 0, std::format("{}.rib renders under -r {} (exit {})", scene, renderer, status));

  const auto image = readGmanTIFF(picture);
  check(image.ok, picture + " reads back");
  if (!image.ok) {
    return checkSummary(summary.c_str());
  }

  const auto counts = countPixels(image);
  std::printf("%s: %u pixels lit, %u covered\n", scene.c_str(), counts.lit, counts.covered);
  check(counts.covered >= kLeastCovered, std::format("the walls cover {} pixels", counts.covered));
  check(counts.lit == 0, std::format("the ceiling hides the light from every pixel, {} lit", counts.lit));

  return checkSummary(summary.c_str());
}
