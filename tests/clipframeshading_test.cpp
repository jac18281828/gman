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
 * A wall that crosses the frame edge renders the colour its unclipped
 * pixels have: a vertex the clipper adds at the crossing takes the colour
 * interpolated along the edge. One scene renders twice at 200 pixels per
 * unit. tests/rib/clipframe_narrow.rib is 640x400 with the default window
 * [-1.6,1.6]x[-1,1]; tests/rib/clipframe_wide.rib is 960x600 with
 * ScreenWindow -2.4 2.4 -1.5 1.5. The wide window extends the narrow one by
 * 0.8 units left and 0.5 units up, which at 200 pixels per unit is 160
 * columns and 100 rows, so narrow pixel (x, y) is wide pixel (x + 160,
 * y + 100).
 *
 * The wall clips one column beyond each frame: at narrow column -1 and at
 * wide column -1, which is narrow column -161. Over narrow columns 0-119 and
 * rows 100-299 the wide frame's pixels do not depend on a clip vertex's
 * colour, so it is the reference. A clip vertex coloured by its end vertex
 * instead of by t lays wedges of wrong colour along the narrow frame's edge
 * and the frames part. Other rows carry differences from other frame-edge
 * clipping and stay outside the region.
 *
 * The tolerance sits between the largest difference at the fix (7, the
 * Gouraud residual of a clipped triangle against an unclipped one) and the
 * largest unfixed (28, with about 9,300 of the region's 24,000 pixels
 * beyond 8).
 *
 * Each frame renders under a CropWindow over the compared region grown by
 * the pixel filter's reach. The narrow crop also holds a background pixel
 * above the wall's top edge, which the test reads as the background.
 *
 * Revert check: weight GMANClipEdge::intersect's colour blend by
 * outside.getAlpha() and the frames-agree assertion goes red.
 */

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <string>

#include <tiffio.h>

#include "check.h"
#include "cropwindow.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr int offsetX = 160;
constexpr int offsetY = 100;
constexpr int regionX0 = 0;
constexpr int regionX1 = 119;
constexpr int regionY0 = 100;
constexpr int regionY1 = 299;
constexpr std::uint32_t filterReach = 1;
constexpr int backgroundX = 120;
constexpr int backgroundY = 70;
constexpr PixelBlock narrowRegionCrop = {regionX0, regionY0 - filterReach, regionX1 - regionX0 + 1 + filterReach,
                                         regionY1 - regionY0 + 1 + 2 * filterReach};
constexpr PixelBlock narrowCrop =
    enclosingBlock(narrowRegionCrop, grownBlock({backgroundX, backgroundY, 1, 1}, filterReach));
constexpr PixelBlock wideCrop =
    grownBlock({regionX0 + offsetX, regionY0 + offsetY, regionX1 - regionX0 + 1, regionY1 - regionY0 + 1}, filterReach);
constexpr int backgroundMargin = 8;
constexpr int agreeTolerance = 16;

int channelDifference(std::uint32_t a, std::uint32_t b) {
  return std::max({std::abs(int(TIFFGetR(a)) - int(TIFFGetR(b))), std::abs(int(TIFFGetG(a)) - int(TIFFGetG(b))),
                   std::abs(int(TIFFGetB(a)) - int(TIFFGetB(b)))});
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 4) {
    std::fprintf(stderr, "usage: %s <gman-binary> <clipframe_narrow.rib> <clipframe_wide.rib>\n", argv[0]);
    return 2;
  }
  const std::string gman = argv[1];

  check(writeCroppedRib(argv[2], "clipframe_narrow_crop.rib", narrowCrop), "clipframe_narrow.rib writes cropped");
  check(writeCroppedRib(argv[3], "clipframe_wide_crop.rib", wideCrop), "clipframe_wide.rib writes cropped");
  check(runGman(gman, {"clipframe_narrow_crop.rib"}).exitStatus == 0, "clipframe_narrow.rib renders");
  check(runGman(gman, {"clipframe_wide_crop.rib"}).exitStatus == 0, "clipframe_wide.rib renders");

  const auto narrow = readCroppedTIFF("clipframe_narrow.tif", narrowCrop);
  const auto wide = readCroppedTIFF("clipframe_wide.tif", wideCrop);
  const auto narrowReads = narrow.ok();
  const auto wideReads = wide.ok();
  check(narrowReads, "the narrow crop reads back");
  check(wideReads, "the wide crop reads back");
  if (!narrowReads || !wideReads) {
    return checkSummary("clipframeshading holds");
  }

  const auto background = narrow.at(backgroundX, backgroundY);
  int minFromBackground = 255;
  int largest = 0;
  for (int y = regionY0; y <= regionY1; ++y) {
    for (int x = regionX0; x <= regionX1; ++x) {
      const std::uint32_t n = narrow.at(x, y);
      minFromBackground = std::min(minFromBackground, channelDifference(n, background));
      largest = std::max(largest, channelDifference(n, wide.at(x + offsetX, y + offsetY)));
    }
  }

  check(minFromBackground > backgroundMargin,
        std::format("every compared narrow pixel differs from the background by more than 8 (least {})",
                    minFromBackground));
  check(largest <= agreeTolerance,
        std::format("narrow columns 0-119, rows 100-299 agree with the wide frame within 16 levels (largest {})",
                    largest));

  return checkSummary("clipframeshading holds");
}
