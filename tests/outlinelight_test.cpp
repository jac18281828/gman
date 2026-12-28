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
 * The outline of a smooth mesh, where the vertex normals lean away from the
 * viewer while the facet faces it, is lit as the surface beside it is
 * (tests/rib/outlinelight.rib).
 */

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

#include <tiffio.h>

#include "check.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr std::uint32_t kWidth = 48;
constexpr std::uint32_t kHeight = 16;
constexpr double kLitFloor = 0.5;
constexpr double kAgreement = 0.1;

struct Columns {
  std::uint32_t first;
  std::uint32_t last;
};

constexpr Columns kBesideOutline{16, 26};
constexpr Columns kOutline{31, 40};

double meanOf(GmanImage const& image, Columns const& columns) {
  auto sum = 0.0;
  auto count = std::size_t{0};
  for (auto row = std::uint32_t{0}; row < kHeight; ++row) {
    for (auto column = columns.first; column <= columns.last; ++column) {
      sum += TIFFGetR(image.at(column, row)) / 255.0;
      ++count;
    }
  }
  return sum / static_cast<double>(count);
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

  std::remove("outlinelight.tif");
  const auto status = runGman(gman, {"-r", renderer, ribDir + "/outlinelight.rib"}).exitStatus;
  check(status == 0, "outlinelight: renders");

  const auto image = readGmanTIFF("outlinelight.tif");
  const auto usable = image.ok && image.width == kWidth && image.height == kHeight;
  check(usable, "outlinelight: TIFF read back at its format");
  if (usable) {
    const auto beside = meanOf(image, kBesideOutline);
    const auto outline = meanOf(image, kOutline);
    check(beside > kLitFloor, "beside the outline the facet is lit, mean " + std::to_string(beside));
    check(std::fabs(outline - beside) <= kAgreement * beside, "the outline is lit as the surface beside it, mean " +
                                                                  std::to_string(outline) + " against " +
                                                                  std::to_string(beside));
  }

  return checkSummary("the outline of a smooth mesh is lit as the surface beside it");
}
