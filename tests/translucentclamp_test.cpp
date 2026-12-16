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
 * tests/rib/translucent_clamp.rib gives the translucent shader Kd 0.8 and
 * Kt 0.5. Under gmanraytracer Kt clamps to 1 - Kd = 0.2 and the centre of the
 * square reads 0.2 * Cs * Cl * cos, and the render logs one warning naming
 * the given Kd and Kt and the values used. At Kd 0.3 and Kt 0.6, which need
 * no clamp, at Kd 0.6 and Kt 0.4, which sum to 1 as RtFloat values, and at
 * Kd 0.8 with no Kt given, the render logs no warning.
 */

#include <cstdio>
#include <cstdlib>
#include <string>

#include "centremean.h"
#include "check.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr double kClampedKt = 0.2;
constexpr double kUnitSumKt = 0.4;
constexpr double kCosTheta = 0.8;
constexpr double kLightIntensity = 1.0;
constexpr double kSurfaceColor[3] = {0.8, 0.6, 0.4};
const std::string kWarningPrefix = "translucent:";
const std::string kGivenValues = "Kd 0.8 and Kt 0.5";
const std::string kUsedValues = "using Kd 0.8 and Kt 0.2";

struct Render {
  GMANRunResult run;
  GmanImage image;
};

Render renderFixture(std::string const& gman, std::string const& ribDir, std::string const& name) {
  const auto tifPath = name + ".tif";
  std::remove(tifPath.c_str());
  auto render = Render();
  render.run = runGman(gman, {"-r", "gmanraytracer", ribDir + "/" + name + ".rib"});
  check(render.run.exitStatus == 0,
        name + ".rib renders under gmanraytracer (exit " + std::to_string(render.run.exitStatus) + ")");
  render.image = readGmanTIFF(tifPath);
  check(render.image.ok, tifPath + " reads back");
  return render;
}

std::size_t occurrences(std::string const& text, std::string const& needle) {
  auto count = std::size_t{0};
  for (auto at = text.find(needle); at != std::string::npos; at = text.find(needle, at + needle.size())) {
    ++count;
  }
  return count;
}

void checkReading(Render const& render, std::string const& name, double coefficient) {
  if (!render.image.ok) {
    return;
  }
  const auto scale = coefficient * kCosTheta * kLightIntensity * translucenttest::kEightBitSteps;
  const auto expected =
      translucenttest::ChannelMean{scale * kSurfaceColor[0], scale * kSurfaceColor[1], scale * kSurfaceColor[2]};
  const auto actual = translucenttest::centreMean(render.image);
  check(translucenttest::nearTo(actual, expected),
        name + " reads " + translucenttest::describe(actual) + ", expected " + translucenttest::describe(expected));
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const std::string gman = argv[1];
  const std::string ribDir = argv[2];

  const auto clamped = renderFixture(gman, ribDir, "translucent_clamp");
  checkReading(clamped, "Kd 0.8 with Kt 0.5", kClampedKt);
  check(occurrences(clamped.run.output, kWarningPrefix) == 1, "Kd 0.8 with Kt 0.5 logs one translucent warning");
  check(clamped.run.output.find(kGivenValues) != std::string::npos, "the warning names the given Kd 0.8 and Kt 0.5");
  check(clamped.run.output.find(kUsedValues) != std::string::npos, "the warning names the used Kd 0.8 and Kt 0.2");

  const auto inRange = renderFixture(gman, ribDir, "translucent_backlit_behind");
  check(occurrences(inRange.run.output, kWarningPrefix) == 0, "Kd 0.3 with Kt 0.6 logs no translucent warning");

  const auto unitSum = renderFixture(gman, ribDir, "translucent_clamp_unit_sum");
  checkReading(unitSum, "Kd 0.6 with Kt 0.4", kUnitSumKt);
  check(occurrences(unitSum.run.output, kWarningPrefix) == 0, "Kd 0.6 with Kt 0.4 logs no translucent warning");

  const auto defaulted = renderFixture(gman, ribDir, "translucent_clamp_default_kt");
  checkReading(defaulted, "Kd 0.8 with no Kt", kClampedKt);
  check(occurrences(defaulted.run.output, kWarningPrefix) == 0, "Kd 0.8 with no Kt logs no translucent warning");

  return checkSummary(
      "the translucent shader clamps Kt to 1 - Kd and warns once for a clamp of a coefficient the scene gave");
}
