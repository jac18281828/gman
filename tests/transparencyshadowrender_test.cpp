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
 * R-transparency proof, check 4: `gman -r gmanraytracer` renders four
 * scenes sharing one receiver and one light -- no blocker
 * (transparencyshadow_none.rib), one Opacity 0.4 blocker
 * (transparencyshadow_one.rib), two Opacity 0.4 blockers stacked along the
 * light direction (transparencyshadow_two.rib), and one fully opaque
 * blocker (transparencyshadow_opaque.rib). At the shadowed pixel the four
 * values must fall strictly none > one > two > opaque, each gap wider
 * than GOLDEN_CHANNEL_TOL: the stacked pair is what separates
 * accumulating over every blocker from reading only the nearest one, which
 * would read one and two alike.
 *
 * Ordering alone cannot distinguish a transmission of 0.6 from 0.36 or
 * 0.216, so this also pins the value. Each blocker is a closed sphere: the
 * shadow ray crosses its near and far shell alike, so one Opacity 0.4
 * sphere attenuates by (1 - 0.4)^2 = 0.36 and two stacked spheres by
 * (1 - 0.4)^4 = 0.1296, both relative to the none/opaque span.
 *
 * Each scene renders under a CropWindow over the shadowed pixel, grown by the
 * pixel filter's reach.
 */

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

#include <tiffio.h>

#include "check.h"
#include "cropwindow.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr std::uint32_t kShadowPixelX = 197;
constexpr std::uint32_t kShadowPixelY = 101;
constexpr std::uint32_t kFilterReach = 1;
constexpr PixelBlock kShadowPixel = {kShadowPixelX, kShadowPixelY, 1, 1};
constexpr PixelBlock kCrop = grownBlock(kShadowPixel, kFilterReach);

// Each blocker is a closed sphere; the shadow ray crosses two of its
// surfaces (near and far shell) per sphere it passes through, so one
// Opacity 0.4 blocker's transmission is (1 - 0.4)^2 and two stacked
// blockers' is (1 - 0.4)^4, both relative to the none/opaque span.
constexpr double kOneBlockerRatio = 0.36;
constexpr double kTwoBlockerRatio = 0.1296;
constexpr double kRatioTolerance = 0.02;

int runGman(const std::string& gman, const std::string& rib) {
  return ::runGman(gman, {"-r", "gmanraytracer", rib}).exitStatus;
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <rib-dir>\n", argv[0]);
    return 2;
  }
  std::string const gman = argv[1];
  std::string const ribDir = argv[2];

  std::remove("transparencyshadow_none.tif");
  std::remove("transparencyshadow_one.tif");
  std::remove("transparencyshadow_two.tif");
  std::remove("transparencyshadow_opaque.tif");

  char const* const scenes[] = {"transparencyshadow_none", "transparencyshadow_one", "transparencyshadow_two",
                                "transparencyshadow_opaque"};
  for (char const* scene : scenes) {
    const auto croppedRib = std::string(scene) + "_crop.rib";
    check(writeCroppedRib(ribDir + "/" + std::string(scene) + ".rib", croppedRib, kCrop),
          std::string(scene) + ".rib writes with a CropWindow");
    check(runGman(gman, croppedRib) == 0, std::string(scene) + ".rib renders under -r gmanraytracer");
  }

  const auto none = readCroppedTIFF("transparencyshadow_none.tif", kCrop);
  const auto one = readCroppedTIFF("transparencyshadow_one.tif", kCrop);
  const auto two = readCroppedTIFF("transparencyshadow_two.tif", kCrop);
  const auto opaque = readCroppedTIFF("transparencyshadow_opaque.tif", kCrop);
  check(none.ok() && one.ok() && two.ok() && opaque.ok(), "all four renders read back as the cropped pixel");
  if (!none.ok() || !one.ok() || !two.ok() || !opaque.ok()) {
    return checkSummary("R-transparency's shadow attenuation");
  }

  uint32_t const nonePixel = none.at(kShadowPixelX, kShadowPixelY);
  uint32_t const onePixel = one.at(kShadowPixelX, kShadowPixelY);
  uint32_t const twoPixel = two.at(kShadowPixelX, kShadowPixelY);
  uint32_t const opaquePixel = opaque.at(kShadowPixelX, kShadowPixelY);

  std::printf("shadow pixel (%u,%u): none %d, one %d, two %d, opaque %d\n", kShadowPixelX, kShadowPixelY,
              TIFFGetR(nonePixel), TIFFGetR(onePixel), TIFFGetR(twoPixel), TIFFGetR(opaquePixel));

  check((int)TIFFGetR(nonePixel) - (int)TIFFGetR(onePixel) > GOLDEN_CHANNEL_TOL,
        "check 4: no blocker reads brighter than one blocker by more than GOLDEN_CHANNEL_TOL");
  check((int)TIFFGetR(onePixel) - (int)TIFFGetR(twoPixel) > GOLDEN_CHANNEL_TOL,
        "check 4: one blocker reads brighter than two stacked blockers by more than GOLDEN_CHANNEL_TOL -- "
        "accumulating over every blocker, not just the nearest");
  check((int)TIFFGetR(twoPixel) - (int)TIFFGetR(opaquePixel) > GOLDEN_CHANNEL_TOL,
        "check 4: two stacked blockers read brighter than one opaque blocker by more than GOLDEN_CHANNEL_TOL");

  double const span = (double)TIFFGetR(nonePixel) - (double)TIFFGetR(opaquePixel);
  double const oneRatio = ((double)TIFFGetR(onePixel) - (double)TIFFGetR(opaquePixel)) / span;
  double const twoRatio = ((double)TIFFGetR(twoPixel) - (double)TIFFGetR(opaquePixel)) / span;
  std::printf("check 4 ratios: one/none %.4f (want %.4f), two/none %.4f (want %.4f)\n", oneRatio, kOneBlockerRatio,
              twoRatio, kTwoBlockerRatio);

  check(std::fabs(oneRatio - kOneBlockerRatio) <= kRatioTolerance,
        "check 4: one blocker's transmission is (1 - Os)^2 within 0.02, not just darker than no blocker");
  check(std::fabs(twoRatio - kTwoBlockerRatio) <= kRatioTolerance,
        "check 4: two stacked blockers' transmission is (1 - Os)^4 within 0.02, not just darker than one blocker");

  return checkSummary("R-transparency's shadow attenuation: light through a stack of transparent blockers");
}
