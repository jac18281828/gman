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
 * A translucent sheet (Kd 0, Kt 0.5) glows with the light it passes, and the
 * receiver behind it reads that glow integrated over the sheet, under
 * gmanpathtracer and gmanraytracer. Each fixture isolates one way a credit
 * taken at the single point where a shadow ray crosses the sheet would differ
 * from the integral. Each closed form is in 8-bit levels.
 *
 *   translucentglow_disc: a Disk of radius r at distance d covers half the
 *   receiver's hemisphere under a distant light of irradiance E. The receiver
 *   is Kt * E * r^2 / (r^2 + d^2) = 51.00; a single-point credit is the
 *   sheet's full Kt * E = 102.00.
 *
 *   translucentglow_bar: an opaque bar of half width w at height h lies between
 *   a lit sheet and the receiver. The receiver is Kt * E * (1 - sin(theta)),
 *   theta = atan(w / h), for a sheet and a bar of infinite extent = 29.88; a
 *   single-point credit is 0.00, every shadow ray crossing the bar first.
 *
 *   translucentglow_point: a point light of intensity I at distance a behind a
 *   sheet that lies at distance b from the receiver. With u the squared radius
 *   on the sheet, the receiver is
 *   Kt * I * a * b^2 * integral of du / ((a^2 + u)^(3/2) * (b^2 + u)^2) over
 *   u from 0 to infinity = 61.99; a single-point credit is
 *   Kt * I / (a + b)^2 = 42.46.
 *
 * Under gmanraytracer, Option "raytracer" "integer gathersamples" also sets the
 * disc's reading: at 0 the shadow ray passes the sheet's light straight on and
 * the receiver reads the single-point credit, 102.00; at 16 it reads the closed
 * form, and renders as an absent option does. A negative count logs one warning
 * and renders as 16 does.
 */

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <format>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>

#include "centremean.h"
#include "check.h"

namespace {

constexpr double kDiscRadius = 5.5;
constexpr double kDiscDistance = 5.5;
constexpr double kBarHalfWidth = 5.25;
constexpr double kBarHeight = 5.25;
constexpr double kPointIntensity = 80.0;
constexpr double kPointDistanceBehindSheet = 10.0;

static_assert(kPointDistanceBehindSheet > translucenttest::kSheetDistance);

double discLevel() {
  const auto radiusSquared = kDiscRadius * kDiscRadius;
  const auto coverage = radiusSquared / (radiusSquared + kDiscDistance * kDiscDistance);
  return translucenttest::kSheetKt * translucenttest::kSheetLightIntensity * coverage * translucenttest::kEightBitSteps;
}

double barLevel() {
  const auto halfAngle = std::atan(kBarHalfWidth / kBarHeight);
  return translucenttest::kSheetKt * translucenttest::kSheetLightIntensity * (1.0 - std::sin(halfAngle)) *
         translucenttest::kEightBitSteps;
}

// The integral over u from 0 to infinity of du / ((a^2 + u)^(3/2) * (b^2 + u)^2), for a > b, with k^2 = a^2 - b^2:
// (2 / a + a / b^2 - 3 * ln((a + k) / (a - k)) / (2 * k)) / k^4.
double pointIntegral(double a, double b) {
  const auto kSquared = a * a - b * b;
  const auto k = std::sqrt(kSquared);
  const auto logTerm = std::log((a + k) / (a - k)) / (2.0 * k);
  return (2.0 / a + a / (b * b) - 3.0 * logTerm) / (kSquared * kSquared);
}

double pointLevel() {
  const auto a = kPointDistanceBehindSheet;
  const auto b = translucenttest::kSheetDistance;
  return translucenttest::kSheetKt * kPointIntensity * a * b * b * pointIntegral(a, b) *
         translucenttest::kEightBitSteps;
}

// translucentglow_disc.rib of ribDir with its gathersamples request replaced by one of count, or removed where count
// is empty, cropped to its middle at the most samples a pixel, which settles the noise of 16 directions, written to the
// working directory as name.rib and rendered under gmanraytracer to name.tif.
translucenttest::Render renderDiscAt(std::string const& gman, std::string const& ribDir, std::string const& name,
                                     std::optional<int> count) {
  auto in = std::ifstream(ribDir + "/translucentglow_disc.rib");
  auto text = std::ostringstream();
  auto replaced = false;
  for (auto line = std::string(); std::getline(in, line);) {
    if (line.starts_with("Display ")) {
      text << "Display \"" << name << ".tif\" \"file\" \"rgb\"\n";
    } else if (line.starts_with("PixelSamples ")) {
      text << "PixelSamples 16 16\nCropWindow 0.4 0.6 0.4 0.6\n";
    } else if (line.find("\"integer gathersamples\"") != std::string::npos) {
      replaced = true;
      if (count) {
        text << "Option \"raytracer\" \"integer gathersamples\" [" << *count << "]\n";
      }
    } else {
      text << line << '\n';
    }
  }
  check(replaced, name + ": the fixture names gathersamples");
  std::ofstream(name + ".rib") << text.str();
  return translucenttest::renderFixture(gman, "gmanraytracer", ".", name);
}

std::size_t warningsNaming(std::string const& output) {
  const auto needle = std::string("\"gathersamples\" must be an integer of at least 0; using 16.");
  auto count = std::size_t{0};
  for (auto at = output.find(needle); at != std::string::npos; at = output.find(needle, at + 1)) {
    ++count;
  }
  return count;
}

void checkDiscLevel(translucenttest::Render const& render, double level, std::string const& what) {
  const auto actual = translucenttest::centreMean(render.image);
  const auto expected = translucenttest::ChannelMean{level, level, level};
  check(translucenttest::nearTo(actual, expected),
        std::format("{} is {}, expected {}", what, translucenttest::describe(actual),
                    translucenttest::describe(expected)));
}

void checkGatherCounts(std::string const& gman, std::string const& ribDir) {
  const auto off = renderDiscAt(gman, ribDir, "translucentglow_disc_off", 0);
  const auto sixteen = renderDiscAt(gman, ribDir, "translucentglow_disc_sixteen", 16);
  const auto absent = renderDiscAt(gman, ribDir, "translucentglow_disc_absent", std::nullopt);
  const auto negative = renderDiscAt(gman, ribDir, "translucentglow_disc_negative", -1);
  if (!off.image.ok || !sixteen.image.ok || !absent.image.ok || !negative.image.ok) {
    return;
  }
  const auto credit =
      translucenttest::kSheetKt * translucenttest::kSheetLightIntensity * translucenttest::kEightBitSteps;
  checkDiscLevel(off, credit, "the disc at gathersamples 0, the single-point credit");
  checkDiscLevel(sixteen, discLevel(), "the disc at gathersamples 16");
  check(absent.image.raster == sixteen.image.raster, "an absent gathersamples renders as 16 does");
  check(negative.image.raster == sixteen.image.raster, "a negative gathersamples renders as 16 does");
  check(warningsNaming(negative.run.output) == 1, "a negative gathersamples logs one warning");
  check(warningsNaming(sixteen.run.output) == 0 && warningsNaming(off.run.output) == 0,
        "0 and 16 log no gathersamples warning");
}

void checkReading(std::string const& gman, std::string const& rendererFlag, std::string const& ribDir,
                  std::string const& name, double level, std::string const& what) {
  const auto render = translucenttest::renderFixture(gman, rendererFlag, ribDir, name);
  if (!render.image.ok) {
    return;
  }
  const auto actual = translucenttest::centreMean(render.image);
  const auto expected = translucenttest::ChannelMean{level, level, level};
  check(translucenttest::nearTo(actual, expected),
        std::format("{}: {} is {}, expected {}", rendererFlag, what, translucenttest::describe(actual),
                    translucenttest::describe(expected)));
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 4) {
    std::fprintf(stderr, "usage: %s <gman-binary> <renderer-flag> <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto rendererFlag = std::string(argv[2]);
  const auto ribDir = std::string(argv[3]);

  checkReading(gman, rendererFlag, ribDir, "translucentglow_disc", discLevel(),
               "a receiver behind a disc that covers half its view (Kt * E * F)");
  checkReading(gman, rendererFlag, ribDir, "translucentglow_bar", barLevel(),
               "a receiver behind a sheet and an opaque bar (Kt * E * (1 - sin(theta)))");
  checkReading(gman, rendererFlag, ribDir, "translucentglow_point", pointLevel(),
               "a receiver behind a sheet lit by a near point light (Kt * I * a * b^2 * integral)");
  if (rendererFlag == "gmanraytracer") {
    checkGatherCounts(gman, ribDir);
  }

  return checkSummary(
      ("a translucent sheet's glow reaches a receiver behind it as its closed form under " + rendererFlag).c_str());
}
