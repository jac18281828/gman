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
 * GMANOptions::getRasterInfo sizes the raster. A Format with no FrameAspectRatio
 * set gives its own xres by yres, portrait or landscape, whatever its pixel
 * aspect ratio. An explicit FrameAspectRatio gives the largest frame of that
 * ratio that fits inside the Format, its shortened side rounded to the nearest
 * pixel, and a CropWindow selects a fraction of that frame. A nonpositive
 * Format value takes its own default and leaves the others. RIB cannot set a
 * FrameAspectRatio that differs from the Format's, so this test reads the
 * options through the interface.
 */

#include <string>

#include "check.h"
#include "gmandefaults.h"
#include "gmanrendermanimpl.h"
#include "ri.h"

namespace {

class OptionReadingRenderMan : public GMANRenderManImpl {
public:
  GMANOptions& options() { return getOptions(); }
};

struct Size {
  int xres;
  int yres;
};

Size formatRaster(int xres, int yres, RtFloat pixelAspect) {
  OptionReadingRenderMan impl;
  impl.RiFormat(xres, yres, pixelAspect);
  const auto raster = impl.options().getRasterInfo();
  return {raster.xres, raster.yres};
}

Size ratioRaster(int xres, int yres, RtFloat pixelAspect, RtFloat ratio) {
  OptionReadingRenderMan impl;
  impl.RiFormat(xres, yres, pixelAspect);
  impl.RiFrameAspectRatio(ratio);
  const auto raster = impl.options().getRasterInfo();
  return {raster.xres, raster.yres};
}

void checkSize(Size const& actual, Size const& expected, std::string const& what) {
  check(actual.xres == expected.xres && actual.yres == expected.yres,
        what + " is " + std::to_string(expected.xres) + " x " + std::to_string(expected.yres) + " (got " +
            std::to_string(actual.xres) + " x " + std::to_string(actual.yres) + ")");
}

void testFormatIsTheRaster() {
  checkSize(formatRaster(400, 500, 1.0f), {400, 500}, "Format 400 500 1");
  checkSize(formatRaster(500, 400, 1.0f), {500, 400}, "Format 500 400 1");
  checkSize(formatRaster(400, 400, 1.0f), {400, 400}, "Format 400 400 1");
  checkSize(formatRaster(1080, 1920, 1.0f), {1080, 1920}, "Format 1080 1920 1");
  checkSize(formatRaster(1920, 1080, 1.0f), {1920, 1080}, "Format 1920 1080 1");
}

void testNonpositiveFormatValueTakesItsOwnDefault() {
  checkSize(formatRaster(160, -5, 1.0f), {160, GMANDisplayYRES}, "Format 160 -5 1");
  checkSize(formatRaster(160, 0, 1.0f), {160, GMANDisplayYRES}, "Format 160 0 1");
  checkSize(formatRaster(-5, 200, 1.0f), {GMANDisplayXRES, 200}, "Format -5 200 1");
  checkSize(formatRaster(0, 200, 1.0f), {GMANDisplayXRES, 200}, "Format 0 200 1");
  checkSize(formatRaster(-1, -1, -1.0f), {GMANDisplayXRES, GMANDisplayYRES}, "Format -1 -1 -1");
  checkSize(ratioRaster(160, -5, 1.0f, 0.5f), {50, 100}, "Format 160 -5 1 with FrameAspectRatio 0.5");
  checkSize(ratioRaster(640, 480, 0.0f, 2.0f), {640, 320}, "Format 640 480 0 with FrameAspectRatio 2");
}

void testFormatIsNotRoundedThroughFloat() {
  checkSize(formatRaster(13, 11, 1.0f), {13, 11}, "Format 13 11 1");
  checkSize(formatRaster(1, 7, 1.0f), {1, 7}, "Format 1 7 1");
  checkSize(formatRaster(16777217, 1, 1.0f), {16777217, 1}, "Format 16777217 1 1");
}

void testPixelAspectDoesNotResizeTheFormat() {
  checkSize(formatRaster(400, 500, 2.0f), {400, 500}, "Format 400 500 2");
}

void testExplicitRatioRoundsTheComputedSide() {
  checkSize(ratioRaster(13, 11, 1.0f, 13.0f / 11.0f), {13, 11}, "Format 13 11 1 with FrameAspectRatio 13/11");
  checkSize(ratioRaster(11, 13, 1.0f, 11.0f / 13.0f), {11, 13}, "Format 11 13 1 with FrameAspectRatio 11/13");
  checkSize(ratioRaster(640, 480, 1.0f, 1.5f), {640, 427}, "Format 640 480 1 with FrameAspectRatio 1.5");
}

void testExplicitRatioKeepsTheFixedSide() {
  checkSize(ratioRaster(400, 500, 1.0f, 0.8f), {400, 500}, "Format 400 500 1 with FrameAspectRatio 0.8");
  checkSize(ratioRaster(500, 400, 1.0f, 1.25f), {500, 400}, "Format 500 400 1 with FrameAspectRatio 1.25");
}

void testExplicitPortraitRatioKeepsThePixelAspect() {
  checkSize(ratioRaster(400, 500, 0.5f, 0.4f), {400, 500}, "Format 400 500 0.5 with FrameAspectRatio 0.4");
}

void testExplicitRatioFitsInsideTheFormat() {
  checkSize(ratioRaster(640, 480, 1.0f, 2.0f), {640, 320}, "Format 640 480 1 with FrameAspectRatio 2");
  checkSize(ratioRaster(640, 480, 1.0f, 1.0f), {480, 480}, "Format 640 480 1 with FrameAspectRatio 1");
  checkSize(ratioRaster(640, 480, 1.0f, 0.5f), {240, 480}, "Format 640 480 1 with FrameAspectRatio 0.5");
  checkSize(ratioRaster(480, 640, 1.0f, 0.5f), {320, 640}, "Format 480 640 1 with FrameAspectRatio 0.5");
  checkSize(ratioRaster(480, 640, 1.0f, 2.0f), {480, 240}, "Format 480 640 1 with FrameAspectRatio 2");
  checkSize(ratioRaster(640, 480, 0.5f, 1.0f), {640, 320}, "Format 640 480 0.5 with FrameAspectRatio 1");
  checkSize(ratioRaster(640, 480, 0.5f, 0.5f), {480, 480}, "Format 640 480 0.5 with FrameAspectRatio 0.5");
}

void testCropWindowIsAFractionOfTheFrame() {
  OptionReadingRenderMan impl;
  impl.RiFormat(640, 480, 1.0f);
  impl.RiFrameAspectRatio(2.0f);
  const auto whole = impl.options().getRasterInfo();
  check(whole.rxmin == 0 && whole.rxmax == 639 && whole.rymin == 0 && whole.rymax == 319,
        "the default CropWindow covers the 640 x 320 frame");

  impl.RiCropWindow(0.5f, 1.0f, 0.5f, 1.0f);
  const auto quarter = impl.options().getRasterInfo();
  check(quarter.rxmin == 320 && quarter.rxmax == 639 && quarter.rymin == 160 && quarter.rymax == 319,
        "CropWindow 0.5 1 0.5 1 is the lower right quarter of the 640 x 320 frame");
}

void testCropColumnsFollowANarrowedFrame() {
  OptionReadingRenderMan impl;
  impl.RiFormat(640, 480, 1.0f);
  impl.RiFrameAspectRatio(0.5f);
  const auto whole = impl.options().getRasterInfo();
  check(whole.rxmin == 0 && whole.rxmax == 239 && whole.rymin == 0 && whole.rymax == 479,
        "the default CropWindow covers the 240 x 480 frame");

  impl.RiCropWindow(0.5f, 1.0f, 0.0f, 1.0f);
  const auto rightHalf = impl.options().getRasterInfo();
  check(rightHalf.rxmin == 120 && rightHalf.rxmax == 239,
        "CropWindow 0.5 1 0 1 is the right half of the 240 x 480 frame");
}

} // namespace

int main() {
  testFormatIsTheRaster();
  testNonpositiveFormatValueTakesItsOwnDefault();
  testFormatIsNotRoundedThroughFloat();
  testPixelAspectDoesNotResizeTheFormat();
  testExplicitRatioRoundsTheComputedSide();
  testExplicitRatioKeepsTheFixedSide();
  testExplicitPortraitRatioKeepsThePixelAspect();
  testExplicitRatioFitsInsideTheFormat();
  testCropWindowIsAFractionOfTheFrame();
  testCropColumnsFollowANarrowedFrame();
  return checkSummary("rasterinfo: all checks passed");
}
