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
 * Kt 0.6, Ka 0) in a domelight of intensity 0.5. Kd + Kt = 1, so every path
 * leaves the sphere with the energy it carried in, and under gmanpathtracer
 * the centre of the sphere reads the dome's intensity, within one 8-bit
 * level.
 */

#include <cstdio>
#include <string>

#include "centremean.h"
#include "check.h"

namespace {

constexpr double kDomeIntensity = 0.5;
const std::string kRenderer = "gmanpathtracer";

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const std::string gman = argv[1];
  const std::string ribDir = argv[2];

  const auto render = translucenttest::renderFixture(gman, kRenderer, ribDir, "translucent_furnace");
  if (!render.image.ok) {
    return checkSummary("");
  }
  const auto level = kDomeIntensity * translucenttest::kEightBitSteps;
  const auto actual = translucenttest::centreMean(render.image);
  const auto expected = translucenttest::ChannelMean{level, level, level};
  check(translucenttest::nearTo(actual, expected), "the sphere reads " + translucenttest::describe(actual) +
                                                       ", the dome's " + translucenttest::describe(expected));

  return checkSummary("a translucent sphere with Kd + Kt = 1 reads the dome under gmanpathtracer");
}
