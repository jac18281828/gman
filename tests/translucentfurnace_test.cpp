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
 * tests/rib/translucent_furnace.rib puts a white translucent sphere (Kd 0.4,
 * Kt 0.6, Ka 0) in a dome light of intensity 0.5. Kd + Kt = 1, so every path
 * exits the sphere with the energy it carried in, and under gmanpathtracer,
 * as under gmanraytracer with the radiosity pass, the centre of the sphere
 * equals the dome light's intensity, within one 8-bit level. Under the pass
 * translucent_furnace_half.rib, the same sphere at Opacity 0.5, reads three
 * quarters of it: a quarter of the black background shows through both walls.
 *
 * The arguments after the directory name what to check: gmanpathtracer,
 * radiosity or both.
 */

#include <cstdio>
#include <string>
#include <vector>

#include "centremean.h"
#include "check.h"

namespace {

constexpr double kDomeIntensity = 0.5;
constexpr double kHalfOpacityShare = 0.75;

// The centre of name.rib under renderer against share of the dome light's intensity.
void checkFurnace(std::string const& gman, std::string const& ribDir, std::string const& renderer,
                  std::string const& name, double share, std::vector<std::string> const& extraArgs = {}) {
  const auto render = translucenttest::renderFixture(gman, renderer, ribDir, name, extraArgs);
  if (!render.image.ok) {
    return;
  }
  const auto level = share * kDomeIntensity * translucenttest::kEightBitSteps;
  const auto actual = translucenttest::centreMean(render.image);
  const auto expected = translucenttest::ChannelMean{level, level, level};
  check(translucenttest::nearTo(actual, expected), name + " under " + renderer + " is " +
                                                       translucenttest::describe(actual) + ", expected " +
                                                       translucenttest::describe(expected));
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 4) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib dir> <gmanpathtracer|radiosity>...\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);

  for (auto mode = 3; mode < argc; ++mode) {
    if (std::string(argv[mode]) == "radiosity") {
      checkFurnace(gman, ribDir, "gmanraytracer", "translucent_furnace", 1.0, {"--radiosity"});
      checkFurnace(gman, ribDir, "gmanraytracer", "translucent_furnace_half", kHalfOpacityShare, {"--radiosity"});
    } else {
      checkFurnace(gman, ribDir, argv[mode], "translucent_furnace", 1.0);
    }
  }

  return checkSummary("a translucent sphere with Kd + Kt = 1 loses no light to a dome light");
}
