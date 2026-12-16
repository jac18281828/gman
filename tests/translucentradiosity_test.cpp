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
 * tests/rib/translucent_indirect.rib puts a translucent wall (Kd 1, Kt 0) in a
 * room lit by one spotlight aimed at the floor, so the wall receives indirect
 * light alone. Under gmanraytracer with the radiosity pass the centre of the
 * wall reads what a matte wall of Kd 1 reads in its place, within one 8-bit
 * level, and what it reads is lit. tests/rib/translucent_sheet_lit_panel.rib,
 * which puts a translucent sheet between a distant light and a receiver and
 * gives the pass direct power to solve, reads the same under the pass as
 * without it: the pass transmits indirect light only, so the light the sheet
 * passes from the lamp counts once.
 */

#include <cstdio>
#include <cstdlib>
#include <string>

#include "centremean.h"
#include "check.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr double kLitReading = 50.0;
constexpr double kKt = 0.5;
constexpr double kLightIntensity = 0.8;
constexpr double kSheetHalfWidth = 200.0;
constexpr double kSheetDistance = 5.5;
const std::string kRenderer = "gmanraytracer";

void checkIndirectReflection(std::string const& gman, std::string const& ribDir) {
  const auto translucent = translucenttest::renderFixture(gman, kRenderer, ribDir, "translucent_indirect");
  const auto matte = translucenttest::renderFixture(gman, kRenderer, ribDir, "translucent_indirect_matte");
  if (!translucent.image.ok || !matte.image.ok) {
    return;
  }
  const auto actual = translucenttest::centreMean(translucent.image);
  const auto expected = translucenttest::centreMean(matte.image);
  check(expected.red > kLitReading,
        "the matte wall reads " + translucenttest::describe(expected) + ", lit by indirect light alone");
  check(translucenttest::nearTo(actual, expected), "the translucent wall reads " + translucenttest::describe(actual) +
                                                       ", the matte wall's " + translucenttest::describe(expected));
}

double coveredFraction() {
  const auto halfWidthSquared = kSheetHalfWidth * kSheetHalfWidth;
  return halfWidthSquared / (halfWidthSquared + kSheetDistance * kSheetDistance);
}

void checkSingleCount(std::string const& gman, std::string const& ribDir) {
  const auto radiosity =
      translucenttest::renderFixture(gman, kRenderer, ribDir, "translucent_sheet_lit_panel", {"--radiosity"});
  if (!radiosity.image.ok) {
    return;
  }
  const auto level = kKt * kLightIntensity * coveredFraction() * translucenttest::kEightBitSteps;
  const auto actual = translucenttest::centreMean(radiosity.image);
  const auto expected = translucenttest::ChannelMean{level, level, level};
  check(translucenttest::nearTo(actual, expected), "under the radiosity pass the receiver behind a sheet reads " +
                                                       translucenttest::describe(actual) + ", expected " +
                                                       translucenttest::describe(expected));
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const std::string gman = argv[1];
  const std::string ribDir = argv[2];

  checkIndirectReflection(gman, ribDir);
  checkSingleCount(gman, ribDir);

  return checkSummary("a translucent surface reflects radiosity's indirect light as a matte surface does, and the pass "
                      "adds none of the light a sheet passes from a lamp");
}
