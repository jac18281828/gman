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
 * A white plastic sphere in a dome light of intensity 0.5 under gmanpathtracer.
 * Plastic's coat of tint Ks reflects Ks * F of the light, F being the Fresnel
 * reflectance ((eta - 1) / (eta + 1))^2 of an interface from index 1 into eta
 * facing the viewer, and scales the Lambert lobe of weight Kd beneath it by
 * 1 - Ks * F. The centre 5 x 5 mean of the render is, within one 8-bit level,
 *   plasticcoat_white (Kd 1, Ks 1): from (1 - F) of the dome light to the dome
 *     light, since the coat returns no more light than arrives;
 *   plasticcoat_default (Kd 0.5, Ks 0.5): from (1 - Ks * F) * Kd of the dome
 *     light to Ks * F + (1 - Ks * F) * Kd of it;
 *   plasticcoat_flat (the default sphere at Option "pathtracer" "integer
 *     fresnel" [0]): more than ten levels above that upper bound, since the
 *     flat GGX lobe of weight 0.5 replaces the coat;
 *   plasticcoat_option_two (the same option at 2): one warning that names the
 *     option and the value, and the image of plasticcoat_default byte for
 *     byte.
 */

#include <cstddef>
#include <cstdio>
#include <string>

#include "centremean.h"
#include "check.h"

namespace {

constexpr double kDomeIntensity = 0.5;
constexpr double kBaseWeight = 0.5;
constexpr double kCoatEta = 1.5;
constexpr double kFacingFresnel = ((kCoatEta - 1.0) / (kCoatEta + 1.0)) * ((kCoatEta - 1.0) / (kCoatEta + 1.0));
constexpr double kFlatMargin = 10.0;
const std::string kRenderer = "gmanpathtracer";
const std::string kOptionWarning =
    "gmanpathtracer: Option \"pathtracer\" \"fresnel\" must be the integer 0 or 1, not [2]; rendering with Fresnel "
    "coats.";
constexpr char const* kSummary =
    "a plastic sphere's coat weights its highlight by Fresnel and scales the lobe beneath it";

bool within(translucenttest::ChannelMean const& mean, double low, double high) {
  const auto tolerance = translucenttest::kOneLevel;
  return mean.red >= low - tolerance && mean.red <= high + tolerance && mean.green >= low - tolerance &&
         mean.green <= high + tolerance && mean.blue >= low - tolerance && mean.blue <= high + tolerance;
}

bool above(translucenttest::ChannelMean const& mean, double limit) {
  return mean.red > limit && mean.green > limit && mean.blue > limit;
}

std::size_t occurrences(std::string const& text, std::string const& needle) {
  auto count = std::size_t{0};
  for (auto at = text.find(needle); at != std::string::npos; at = text.find(needle, at + needle.size())) {
    ++count;
  }
  return count;
}

bool sameImage(GmanImage const& a, GmanImage const& b) {
  return a.ok && b.ok && a.width == b.width && a.height == b.height && a.raster == b.raster;
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);

  const auto white = translucenttest::renderFixture(gman, kRenderer, ribDir, "plasticcoat_white");
  const auto standard = translucenttest::renderFixture(gman, kRenderer, ribDir, "plasticcoat_default");
  const auto flat = translucenttest::renderFixture(gman, kRenderer, ribDir, "plasticcoat_flat");
  const auto invalid = translucenttest::renderFixture(gman, kRenderer, ribDir, "plasticcoat_option_two");
  if (!white.image.ok || !standard.image.ok || !flat.image.ok || !invalid.image.ok) {
    return checkSummary(kSummary);
  }

  const auto dome = kDomeIntensity * translucenttest::kEightBitSteps;
  const auto whiteMean = translucenttest::centreMean(white.image);
  check(within(whiteMean, (1.0 - kFacingFresnel) * dome, dome), "R1: the white sphere is " +
                                                                    translucenttest::describe(whiteMean) +
                                                                    ", from (1 - F) of the dome light to the "
                                                                    "dome light, " +
                                                                    std::to_string(dome));

  const auto coat = kBaseWeight * kFacingFresnel;
  const auto lower = dome * (1.0 - coat) * kBaseWeight;
  const auto upper = dome * (coat + (1.0 - coat) * kBaseWeight);
  const auto standardMean = translucenttest::centreMean(standard.image);
  check(within(standardMean, lower, upper), "R2: the default sphere is " + translucenttest::describe(standardMean) +
                                                ", from " + std::to_string(lower) + " to " + std::to_string(upper));

  const auto flatMean = translucenttest::centreMean(flat.image);
  check(above(flatMean, upper + kFlatMargin), "R3: the flat sphere is " + translucenttest::describe(flatMean) +
                                                  ", more than ten levels above " + std::to_string(upper));
  check(occurrences(flat.run.output, "\"fresnel\"") == 0, "R3: the option at 0 logs no warning");

  check(sameImage(invalid.image, standard.image), "R4: the sphere at option 2 equals the default sphere byte for byte");
  check(occurrences(invalid.run.output, kOptionWarning) == 1,
        "R4: the output of the option at 2 contains one warning that names the option and the value");
  check(occurrences(standard.run.output, "\"fresnel\"") == 0, "R2: an absent option logs no warning");

  return checkSummary(kSummary);
}
