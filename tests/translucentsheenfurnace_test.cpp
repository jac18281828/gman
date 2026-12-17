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
 * (Kd 0.3, Kt 0.5, Ks 0.5, Ka 0) in a dome light of intensity 0.5. The coat of
 * tint 0.5 reflects at most 0.5 F of the light and scales both diffuse lobes
 * by 1 - 0.5 F, so the closure reflects and transmits at most the light that
 * arrives: under gmanpathtracer the centre of the sphere is at most the dome
 * light's intensity plus one 8-bit level. Facing the viewer the coat adds
 * 0.5 F E of the dome light and removes 0.5 F of the diffuse reading, nearly
 * equal. E is the head-on albedo of a unit GGX lobe. Inside the sphere the
 * coat scales the light that the back wall transmits by 1 - 0.5 F at each
 * interior angle, F about 0.09 on average. The centre therefore lies below
 * that of tests/rib/translucent_sheen_furnace_ks0.rib's sphere, the same
 * sphere at Ks 0, by 0.66 level in closed form, within one level. A flat GGX
 * lobe of weight 0.2, the headroom below Kd + Kt, lifts the centre more than
 * one level above that sphere's.
 */

#include <cstdio>
#include <string>

#include "centremean.h"
#include "check.h"

namespace {

constexpr double kDomeIntensity = 0.5;
const std::string kRenderer = "gmanpathtracer";
constexpr char const* kSummary =
    "a translucent sphere's coat conserves energy and lies near the Ks 0 sphere under gmanpathtracer";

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
  check(translucenttest::nearTo(actual, reference), "the sphere is " + translucenttest::describe(actual) +
                                                        ", within one level of the Ks 0 sphere's " +
                                                        translucenttest::describe(reference));

  return checkSummary(kSummary);
}
