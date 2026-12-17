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
 * tests/rib/translucent_sheen_furnace.rib puts a white translucent sphere
 * (Kd 0.3, Kt 0.5, Ks 0.5, Ka 0) in a dome light of intensity 0.5. Kd + Kt
 * is 0.8, so 0.2 of headroom bounds the GGX lobe's weight and the closure
 * reflects and transmits at most the light that arrives: under
 * gmanpathtracer the centre of the sphere is at most the dome light's
 * intensity plus one 8-bit level. The lobe adds light, so the centre exceeds
 * that of tests/rib/translucent_sheen_furnace_ks0.rib's sphere, the same
 * sphere at Ks 0, by more than one level.
 */

#include <cstdio>
#include <string>

#include "centremean.h"
#include "check.h"

namespace {

constexpr double kDomeIntensity = 0.5;
const std::string kRenderer = "gmanpathtracer";
constexpr char const* kSummary = "a translucent sphere's GGX lobe adds light and conserves energy under gmanpathtracer";

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);

  const auto sheen = translucenttest::renderFixture(gman, kRenderer, ribDir, "translucent_sheen_furnace");
  const auto twin = translucenttest::renderFixture(gman, kRenderer, ribDir, "translucent_sheen_furnace_ks0");
  if (!sheen.image.ok || !twin.image.ok) {
    return checkSummary(kSummary);
  }
  const auto level = kDomeIntensity * translucenttest::kEightBitSteps;
  const auto actual = translucenttest::centreMean(sheen.image);
  const auto reference = translucenttest::centreMean(twin.image);
  const auto limit = level + translucenttest::kOneLevel;
  check(actual.red <= limit && actual.green <= limit && actual.blue <= limit,
        "the sphere is " + translucenttest::describe(actual) + ", at most the dome light level of " +
            translucenttest::describe({level, level, level}) + " plus one level");
  const auto margin = translucenttest::kOneLevel;
  check(actual.red > reference.red + margin && actual.green > reference.green + margin &&
            actual.blue > reference.blue + margin,
        "the sphere is " + translucenttest::describe(actual) + ", above the Ks 0 sphere's " +
            translucenttest::describe(reference) + " by more than one level");

  return checkSummary(kSummary);
}
