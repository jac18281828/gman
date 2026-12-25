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
 * (Kd 0.3, Kt 0.5, Ks 0.5, Ka 0) in a dome light of intensity 0.5. The closure
 * reflects and transmits at most 1.001 times the light that arrives: under
 * gmanpathtracer the centre of the sphere is at most the dome light's intensity
 * plus one 8-bit level, and reads 82.27 of 255 within one level.
 *
 * That reading solves the radiance inside the sphere. Under a dome of radiance
 * 1, L(mu) is the radiance that leaves the inner wall at the cosine mu. A chord
 * meets the wall at one angle at both ends, so the radiance arriving at the
 * cosine mu' is L(mu'). With F the Fresnel reflectance from index 1 into 1.5 and
 * f_coat(mu, w') = F(wo . h) * g the coat's f at tint 1, g the f of a unit GGX
 * lobe,
 *   L(mu) = (1 - Ks * F(mu)) * (Kd * E + Kt)
 *           + Ks * integral f_coat(mu, w') L(mu') mu' dw'
 *   E = 2 * integral L(mu) mu dmu
 *   centre = (1 - Ks * F(1)) * (Kd + Kt * E)
 *            + Ks * integral f_coat(1, w') mu' dw'
 * and the centre reads 127.5 times that. At Ks 0, L = E = Kt / (1 - Kd), so the
 * same sphere in tests/rib/translucent_sheen_furnace_ks0.rib reads
 * 127.5 * (Kd + Kt * E) = 83.79.
 */

#include <cstdio>
#include <string>

#include "centremean.h"
#include "check.h"

namespace {

constexpr double kDomeIntensity = 0.5;
constexpr double kSheenCentre = 82.27;
constexpr double kTwinCentre = 83.79;
const std::string kRenderer = "gmanpathtracer";
constexpr char const* kSummary =
    "a translucent sphere reads its closed form with a coat and without one under gmanpathtracer";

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
  const auto expected = translucenttest::ChannelMean{kSheenCentre, kSheenCentre, kSheenCentre};
  const auto twinExpected = translucenttest::ChannelMean{kTwinCentre, kTwinCentre, kTwinCentre};
  const auto limit = level + translucenttest::kOneLevel;
  check(actual.red <= limit && actual.green <= limit && actual.blue <= limit,
        "the sphere is " + translucenttest::describe(actual) + ", at most the dome light level of " +
            translucenttest::describe({level, level, level}) + " plus one level");
  check(translucenttest::nearTo(actual, expected), "the sphere is " + translucenttest::describe(actual) +
                                                       ", within one level of " + translucenttest::describe(expected));
  check(translucenttest::nearTo(reference, twinExpected), "the Ks 0 sphere is " + translucenttest::describe(reference) +
                                                              ", within one level of " +
                                                              translucenttest::describe(twinExpected));

  return checkSummary(kSummary);
}
