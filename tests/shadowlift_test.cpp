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
 * A smooth-shaded sphere under a cap of the same tessellation a hair above it
 * is shadowed by the cap's rim, and a shadow ray toward a light well above a
 * facet starts at the hit, not at the smooth-surface point lifted off it. The
 * test renders the capped sphere and the uncovered sphere under one renderer
 * and reads the red channel over 255 in two bands of the 160 x 160 top-left
 * raster, columns 60 to 99:
 *
 *   rim, rows 52 and 53: in the cap's shadow, so at most a tenth of the same
 *   band of the uncovered sphere;
 *   lit, rows 56 to 63: lit with or without the cap, so within 5% of the same
 *   band of the uncovered sphere.
 *
 * The test prints each band's mean and ratio.
 */

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

#include <tiffio.h>

#include "check.h"
#include "cropwindow.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr double kRimFraction = 0.1;
constexpr double kLitTolerance = 0.05;
constexpr std::uint32_t kFilterReach = 2;
constexpr char const* kSummary = "the cap's rim shadows the sphere and its lit band is as lit as the uncovered sphere";

constexpr PixelBlock kRimBand{60, 52, 40, 2};
constexpr PixelBlock kLitBand{60, 56, 40, 8};
constexpr PixelBlock kCrop = grownBlock(enclosingBlock(kRimBand, kLitBand), kFilterReach);

double measuredMean(CroppedImage const& image, PixelBlock const& band) {
  auto sum = 0.0;
  auto count = std::size_t{0};
  for (auto row = band.y; row < band.y + band.height; ++row) {
    for (auto column = band.x; column < band.x + band.width; ++column) {
      sum += TIFFGetR(image.at(column, row)) / 255.0;
      ++count;
    }
  }
  return sum / static_cast<double>(count);
}

CroppedImage render(std::string const& gman, std::string const& renderer, std::string const& ribDir,
                    std::string const& name) {
  std::remove((name + ".tif").c_str());
  const auto croppedRibPath = name + "_crop.rib";
  check(writeCroppedRib(ribDir + "/" + name + ".rib", croppedRibPath, kCrop), name + ": writes with a CropWindow");
  const auto status = runGman(gman, {"-r", renderer, croppedRibPath}).exitStatus;
  check(status == 0, name + ": renders");
  auto image = readCroppedTIFF(name + ".tif", kCrop);
  check(image.ok(), name + ": TIFF read back as the cropped bands");
  return image;
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 4) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib-dir> <renderer>\n", argv[0]);
    return 2;
  }
  std::string const gman = argv[1];
  std::string const ribDir = argv[2];
  std::string const renderer = argv[3];

  const auto capped = render(gman, renderer, ribDir, "shadowlift");
  const auto open = render(gman, renderer, ribDir, "shadowlift_open");
  if (!capped.ok() || !open.ok()) {
    return checkSummary(kSummary);
  }

  const auto openRim = measuredMean(open, kRimBand);
  const auto cappedRim = measuredMean(capped, kRimBand);
  const auto openLit = measuredMean(open, kLitBand);
  const auto cappedLit = measuredMean(capped, kLitBand);
  std::printf("%s rim band: cap %.4f, open %.4f, ratio %.4f\n", renderer.c_str(), cappedRim, openRim,
              cappedRim / openRim);
  std::printf("%s lit band: cap %.4f, open %.4f, ratio %.4f\n", renderer.c_str(), cappedLit, openLit,
              cappedLit / openLit);

  check(openRim > 0.0, "the open sphere's rim band is lit, mean " + std::to_string(openRim));
  if (openRim > 0.0) {
    check(cappedRim <= kRimFraction * openRim, "the cap's rim band stays shadowed, mean " + std::to_string(cappedRim) +
                                                   " against at most " + std::to_string(kRimFraction * openRim));
  }
  check(openLit > 0.0, "the open sphere's lit band is lit, mean " + std::to_string(openLit));
  if (openLit > 0.0) {
    check(std::fabs(cappedLit / openLit - 1.0) <= kLitTolerance,
          "the capped sphere's lit band matches the open sphere's, ratio " + std::to_string(cappedLit / openLit) +
              " against 1 within " + std::to_string(kLitTolerance));
  }

  return checkSummary(kSummary);
}
