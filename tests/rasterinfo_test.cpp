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
 * aspect ratio. An explicit FrameAspectRatio keeps the landscape frame's yres
 * and the portrait frame's xres and rounds the computed side to the nearest
 * pixel. RIB cannot set a FrameAspectRatio that differs from the Format's, so
 * this test reads the options through the interface.
 */

#include <string>

#include "check.h"
#include "gmanrendermanimpl.h"
#include "ri.h"

namespace {

class OptionReadingRenderMan : public GMANRenderManImpl {
public:
  GMANOptions& options() { return getOptions(); }
};

struct Size {
  RtInt xres;
  RtInt yres;
};

Size formatRaster(RtInt xres, RtInt yres, RtFloat pixelAspect) {
  OptionReadingRenderMan impl;
  impl.RiFormat(xres, yres, pixelAspect);
  const auto raster = impl.options().getRasterInfo();
  return {raster.xres, raster.yres};
}

Size ratioRaster(RtInt xres, RtInt yres, RtFloat pixelAspect, RtFloat ratio) {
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
}

void testExplicitRatioKeepsTheFixedSide() {
  checkSize(ratioRaster(400, 500, 1.0f, 0.8f), {400, 500}, "Format 400 500 1 with FrameAspectRatio 0.8");
  checkSize(ratioRaster(500, 400, 1.0f, 1.25f), {500, 400}, "Format 500 400 1 with FrameAspectRatio 1.25");
}

void testExplicitPortraitRatioKeepsThePixelAspect() {
  checkSize(ratioRaster(400, 500, 0.5f, 0.4f), {400, 500}, "Format 400 500 0.5 with FrameAspectRatio 0.4");
}

} // namespace

int main() {
  testFormatIsTheRaster();
  testFormatIsNotRoundedThroughFloat();
  testPixelAspectDoesNotResizeTheFormat();
  testExplicitRatioRoundsTheComputedSide();
  testExplicitRatioKeepsTheFixedSide();
  testExplicitPortraitRatioKeepsThePixelAspect();
  return checkSummary("rasterinfo: all checks passed");
}
