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
 * Under `gman -r gmanpathtracer` a disk lamp of radius 8,242, placed 3,000
 * above a floor and seen through a rotated camera, lights the floor alike
 * see-through (tests/rib/lamp_see_through.rib) and opaque
 * (tests/rib/lamp_opaque.rib).
 */

#include <cmath>
#include <cstdio>
#include <string>

#include <tiffio.h>

#include "centremean.h"
#include "check.h"
#include "goldenimage.h"

namespace {

using translucenttest::ChannelMean;

constexpr auto kAgreement = 0.02;

ChannelMean imageMean(GmanImage const& image) {
  auto sum = ChannelMean();
  for (const auto pixel : image.raster) {
    sum.red += TIFFGetR(pixel);
    sum.green += TIFFGetG(pixel);
    sum.blue += TIFFGetB(pixel);
  }
  const auto count = image.raster.size();
  return {sum.red / count, sum.green / count, sum.blue / count};
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <rib-dir>\n", argv[0]);
    return 2;
  }
  const auto seeThrough = translucenttest::renderFixture(argv[1], "gmanpathtracer", argv[2], "lamp_see_through");
  const auto opaque = translucenttest::renderFixture(argv[1], "gmanpathtracer", argv[2], "lamp_opaque");
  if (!seeThrough.image.ok || !opaque.image.ok) {
    return checkSummary("lampopacity");
  }

  const auto through = imageMean(seeThrough.image);
  const auto solid = imageMean(opaque.image);
  const auto agrees = [](auto actual, auto expected) { return std::fabs(actual - expected) <= kAgreement * expected; };
  check(solid.red > translucenttest::kOneLevel, "the opaque lamp lights the floor");
  check(agrees(through.red, solid.red) && agrees(through.green, solid.green) && agrees(through.blue, solid.blue),
        "the see-through lamp's mean " + translucenttest::describe(through) + " agrees with the opaque lamp's " +
            translucenttest::describe(solid));

  return checkSummary("a large see-through lamp lights a floor as the same lamp made opaque does");
}
