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
 * tests/rib/translucent_backlit_behind.rib and translucent_backlit_front.rib
 * light a translucent square (Kd 0.3, Kt 0.6, Cs 0.8 0.6 0.4) by one distant
 * light of intensity 1 at cos theta 0.8, from behind the square and from in
 * front of it. Under gmanraytracer and gmanpathtracer alike the centre of the
 * square reads Kt * Cs * Cl * cos lit from behind and Kd * Cs * Cl * cos lit
 * from in front, each within one 8-bit level.
 */

#include <cstdio>
#include <cstdlib>
#include <string>

#include "centremean.h"
#include "check.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr double kKd = 0.3;
constexpr double kKt = 0.6;
constexpr double kCosTheta = 0.8;
constexpr double kLightIntensity = 1.0;
constexpr double kSurfaceColor[3] = {0.8, 0.6, 0.4};

translucenttest::ChannelMean expectedMean(double coefficient) {
  const auto scale = coefficient * kCosTheta * kLightIntensity * translucenttest::kEightBitSteps;
  return {scale * kSurfaceColor[0], scale * kSurfaceColor[1], scale * kSurfaceColor[2]};
}

void checkLitSide(std::string const& gman, std::string const& rendererFlag, std::string const& ribDir,
                  std::string const& name, double coefficient, std::string const& what) {
  const auto tifPath = name + ".tif";
  std::remove(tifPath.c_str());

  const auto run = runGman(gman, {"-r", rendererFlag, ribDir + "/" + name + ".rib"});
  check(run.exitStatus == 0,
        name + ".rib renders under " + rendererFlag + " (exit " + std::to_string(run.exitStatus) + ")");

  const auto image = readGmanTIFF(tifPath);
  check(image.ok, tifPath + " reads back");
  if (!image.ok) {
    return;
  }
  const auto actual = translucenttest::centreMean(image);
  const auto expected = expectedMean(coefficient);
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

  checkLitSide(gman, rendererFlag, ribDir, "translucent_backlit_behind", kKt,
               "a square lit from behind (Kt * Cs * Cl * cos)");
  checkLitSide(gman, rendererFlag, ribDir, "translucent_backlit_front", kKd,
               "a square lit from in front (Kd * Cs * Cl * cos)");

  return checkSummary(
      ("a translucent square reads Kt * Cs * Cl * cos from behind and Kd * Cs * Cl * cos from in front under " +
       rendererFlag)
          .c_str());
}
