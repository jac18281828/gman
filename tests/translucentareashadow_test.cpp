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
 * tests/rib/translucent_area_sheet.rib puts a translucent sheet (Kd 0, Kt 0.5)
 * between a white matte receiver and a square area light, every ray from the
 * receiver to the emitter crossing the sheet. Under gmanraytracer the
 * receiver reads Kt of what tests/rib/translucent_area_bare.rib's receiver
 * reads with the sheet removed, within one 8-bit level.
 */

#include <cstdio>
#include <string>

#include "centremean.h"
#include "check.h"

namespace {

constexpr double kKt = 0.5;
constexpr double kLitReading = 50.0;
const std::string kRenderer = "gmanraytracer";

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const std::string gman = argv[1];
  const std::string ribDir = argv[2];

  const auto bare = translucenttest::renderFixture(gman, kRenderer, ribDir, "translucent_area_bare");
  const auto sheet = translucenttest::renderFixture(gman, kRenderer, ribDir, "translucent_area_sheet");
  if (!bare.image.ok || !sheet.image.ok) {
    return checkSummary("");
  }
  const auto unshaded = translucenttest::centreMean(bare.image);
  const auto actual = translucenttest::centreMean(sheet.image);
  const auto expected = translucenttest::ChannelMean{kKt * unshaded.red, kKt * unshaded.green, kKt * unshaded.blue};
  check(unshaded.red > kLitReading, "the receiver without the sheet reads " + translucenttest::describe(unshaded));
  check(translucenttest::nearTo(actual, expected), "the receiver behind the sheet reads " +
                                                       translucenttest::describe(actual) + ", Kt of the bare " +
                                                       translucenttest::describe(expected));

  return checkSummary("a translucent sheet passes Kt of an area light to a receiver behind it under gmanraytracer");
}
