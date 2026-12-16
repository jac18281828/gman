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
 * tests/rib/translucent_sheet.rib puts a translucent sheet (Kd 0, Kt 0.5), 400
 * units square, between a distant light of intensity 0.8 and a white matte
 * receiver, with camera rays reaching the receiver and never the sheet. The
 * sheet covers the fraction F = w^2 / (w^2 + d^2) of the receiver's
 * hemisphere, w its half width and d its distance. Under gmanraytracer and
 * gmanpathtracer alike the receiver reads Os * Kt * E * F, E the light's
 * irradiance, and at Os 0.5 reads E * ((1 - Os) + Os * Kt) * F, each within
 * one 8-bit level; at Kt 0 it reads 0.
 */

#include <cstdio>
#include <string>

#include "centremean.h"
#include "check.h"

namespace {

constexpr double kLightIntensity = 0.8;
constexpr double kKt = 0.5;
constexpr double kCoverage = 0.5;
constexpr double kSheetHalfWidth = 200.0;
constexpr double kSheetDistance = 5.5;

double coveredFraction() {
  const auto halfWidthSquared = kSheetHalfWidth * kSheetHalfWidth;
  return halfWidthSquared / (halfWidthSquared + kSheetDistance * kSheetDistance);
}

void checkReading(std::string const& gman, std::string const& rendererFlag, std::string const& ribDir,
                  std::string const& name, double passedFraction, std::string const& what) {
  const auto render = translucenttest::renderFixture(gman, rendererFlag, ribDir, name);
  if (!render.image.ok) {
    return;
  }
  const auto level = passedFraction * kLightIntensity * coveredFraction() * translucenttest::kEightBitSteps;
  const auto actual = translucenttest::centreMean(render.image);
  const auto expected = translucenttest::ChannelMean{level, level, level};
  check(translucenttest::nearTo(actual, expected), rendererFlag + ": " + what + " reads " +
                                                       translucenttest::describe(actual) + ", expected " +
                                                       translucenttest::describe(expected));
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 4) {
    std::fprintf(stderr, "usage: %s <gman-binary> <renderer-flag> <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const std::string gman = argv[1];
  const std::string rendererFlag = argv[2];
  const std::string ribDir = argv[3];

  checkReading(gman, rendererFlag, ribDir, "translucent_sheet", kKt, "a receiver behind a sheet of Os 1 (Kt * E * F)");
  checkReading(gman, rendererFlag, ribDir, "translucent_sheet_os05", (1.0 - kCoverage) + kCoverage * kKt,
               "a receiver behind a sheet of Os 0.5 (E * ((1 - Os) + Os * Kt) * F)");
  checkReading(gman, rendererFlag, ribDir, "translucent_sheet_kt0", 0.0, "a receiver behind a sheet of Kt 0");

  return checkSummary(
      ("a translucent sheet passes Kt of a light to a receiver behind it under " + rendererFlag).c_str());
}
