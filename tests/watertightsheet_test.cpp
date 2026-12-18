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
 * `gman -r <renderer>` renders tests/rib/watertightsheet.rib, a curved sheet
 * of 512 triangles 1000 units out and tilted 70 degrees from the view, and
 * every pixel comes out opaque: a ray that crosses an edge two triangles
 * share hits one of them. The renderer is the third argument, gmanraytracer
 * or gmanpathtracer, both of which reach GMANRayPolygon::intersect through
 * the BVH. The test prints the count of pixels with alpha below 255.
 */

#include <cstdint>
#include <cstdio>
#include <string>

#include <tiffio.h>

#include "check.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr std::uint32_t kImageSize = 64;
constexpr std::uint32_t kOpaque = 255;

std::uint32_t countBelowOpaque(GmanImage const& image) {
  auto count = std::uint32_t{0};
  for (auto y = std::uint32_t{0}; y < image.height; ++y) {
    for (auto x = std::uint32_t{0}; x < image.width; ++x) {
      if (TIFFGetA(image.at(x, y)) < kOpaque)
        ++count;
    }
  }
  return count;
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
  const auto summary = renderer + " renders the curved sheet with no gap along a shared edge";

  std::remove("watertightsheet.tif");

  const auto status = runGman(gman, {"-r", renderer, ribDir + "/watertightsheet.rib"}).exitStatus;
  check(status == 0, "watertightsheet.rib renders under -r " + renderer + " (exit " + std::to_string(status) + ")");

  const auto image = readGmanTIFF("watertightsheet.tif");
  check(image.ok, "watertightsheet.tif reads back");
  if (!image.ok)
    return checkSummary(summary.c_str());

  check(image.width == kImageSize && image.height == kImageSize,
        "watertightsheet.tif is " + std::to_string(kImageSize) + "x" + std::to_string(kImageSize) + " (got " +
            std::to_string(image.width) + "x" + std::to_string(image.height) + ")");

  const auto transparent = countBelowOpaque(image);
  std::printf("%s: %u pixels have alpha below 255\n", renderer.c_str(), transparent);
  check(transparent == 0, std::to_string(transparent) + " pixels have alpha below 255 along the sheet's shared edges");

  return checkSummary(summary.c_str());
}
