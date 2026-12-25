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
 * tests/rib/translucent_area_sheet.rib puts a translucent sheet (Kd 0, Kt 0.5)
 * between a white matte receiver and a square area light of radiance 1, every
 * ray from the receiver to the emitter crossing the sheet. Under gmanraytracer
 * the receiver reads the sheet's glow integrated over the sheet, within one
 * 8-bit level of
 *
 *   255 * Kt * integral of F(x, y) * b^2 / (pi * (x^2 + y^2 + b^2)^2) dx dy
 *
 * over the sheet, b = 5.5 the sheet's distance from the receiver and F(x, y)
 * the form factor from the sheet's point (x, y) to the emitter, 110.73.
 * tests/rib/translucent_area_bare.rib has the sheet removed, so its receiver is
 * 255 * F at the receiver's distance from the emitter, 207.12, which checks F.
 *
 * tests/rib/translucent_area_umbra.rib puts an opaque square between a white
 * matte wall and a square area light, with a sheet to one side that no shadow
 * ray to the wall crosses. The sheet's glow fills the umbra and blends out
 * through the penumbra: the umbra reads above kGlow levels, on each side the
 * band of kBand columns just outside it reads no lower than the umbra within
 * kNoise levels, and the kGroup
 * columns either side of the umbra's edge differ by no more than kStep levels.
 * The edges lie at columns 64 -+ 0.5 / (5 * tan(15 degrees)) * 64 of 128.
 */

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <format>
#include <numbers>
#include <string>

#include "centremean.h"
#include "check.h"

namespace {

constexpr double kEmitterHalfWidth = 15.0;
constexpr double kEmitterBehindSheet = 2.5;
constexpr int kSheetSteps = 400;
const std::string kRenderer = "gmanraytracer";
constexpr std::uint32_t kWidth = 128;
constexpr std::uint32_t kLeftEdge = 40;
constexpr std::uint32_t kRightEdge = 88;
constexpr std::uint32_t kGroup = 4;
constexpr std::uint32_t kBand = 8;
constexpr double kGlow = 8.0;
constexpr double kNoise = 2.0;
constexpr double kStep = 3.0;

// The form factor from a point to a rectangle parallel to its plane at distance d, one corner of the rectangle on
// the point's normal and the opposite one at (x, y), signed by x * y.
double cornerFactor(double x, double y, double d) {
  const auto alongX = std::sqrt(x * x + d * d);
  const auto alongY = std::sqrt(y * y + d * d);
  return (x / alongX * std::atan(y / alongX) + y / alongY * std::atan(x / alongY)) / (2.0 * std::numbers::pi);
}

// The form factor from the point (x, y) of a plane to the square emitter at distance d from it.
double emitterFactor(double x, double y, double d) {
  const auto h = kEmitterHalfWidth;
  return cornerFactor(h - x, h - y, d) - cornerFactor(-h - x, h - y, d) - cornerFactor(h - x, -h - y, d) +
         cornerFactor(-h - x, -h - y, d);
}

// The integral of the header over the sheet by the midpoint rule, in 8-bit levels.
double sheetLevel() {
  const auto b = translucenttest::kSheetDistance;
  const auto step = 2.0 * translucenttest::kSheetHalfWidth / kSheetSteps;
  auto sum = 0.0;
  for (auto i = 0; i < kSheetSteps; ++i) {
    const auto x = (i + 0.5) * step - translucenttest::kSheetHalfWidth;
    for (auto j = 0; j < kSheetSteps; ++j) {
      const auto y = (j + 0.5) * step - translucenttest::kSheetHalfWidth;
      const auto r2 = x * x + y * y + b * b;
      sum += emitterFactor(x, y, kEmitterBehindSheet) * b * b / (std::numbers::pi * r2 * r2);
    }
  }
  return translucenttest::kEightBitSteps * translucenttest::kSheetKt * sum * step * step;
}

// The mean red level of the count columns from first, over every row.
double redMean(GmanImage const& image, std::uint32_t first, std::uint32_t count) {
  auto sum = 0.0;
  for (auto y = std::uint32_t{0}; y < image.height; ++y) {
    for (auto x = first; x < first + count; ++x) {
      sum += TIFFGetR(image.at(x, y));
    }
  }
  return sum / (static_cast<double>(count) * image.height);
}

void checkPenumbra(std::string const& gman, std::string const& ribDir) {
  const auto render = translucenttest::renderFixture(gman, kRenderer, ribDir, "translucent_area_umbra");
  if (!render.image.ok) {
    return;
  }
  auto const& image = render.image;
  check(image.width == kWidth, "translucent_area_umbra is " + std::to_string(kWidth) + " columns wide");
  if (image.width != kWidth) {
    return;
  }
  const auto umbra = redMean(image, kLeftEdge + kBand, kRightEdge - kLeftEdge - 2 * kBand);
  check(umbra > kGlow, std::format("the sheet's glow fills the umbra: {:.2f}", umbra));
  const auto leftBand = redMean(image, kLeftEdge - kBand, kBand);
  const auto rightBand = redMean(image, kRightEdge, kBand);
  check(leftBand >= umbra - kNoise && rightBand >= umbra - kNoise,
        std::format("just outside the umbra, {:.2f} and {:.2f}, reads no lower than the umbra, {:.2f}", leftBand,
                    rightBand, umbra));
  const auto leftStep = redMean(image, kLeftEdge - kGroup, kGroup) - redMean(image, kLeftEdge, kGroup);
  const auto rightStep = redMean(image, kRightEdge, kGroup) - redMean(image, kRightEdge - kGroup, kGroup);
  check(std::fabs(leftStep) <= kStep && std::fabs(rightStep) <= kStep,
        std::format("no step stands at the umbra's edges: {:.2f} and {:.2f} levels", leftStep, rightStep));
}

void checkReading(translucenttest::Render const& render, double level, std::string const& what) {
  const auto actual = translucenttest::centreMean(render.image);
  const auto expected = translucenttest::ChannelMean{level, level, level};
  check(translucenttest::nearTo(actual, expected),
        what + " is " + translucenttest::describe(actual) + ", expected " + translucenttest::describe(expected));
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);

  const auto bare = translucenttest::renderFixture(gman, kRenderer, ribDir, "translucent_area_bare");
  const auto sheet = translucenttest::renderFixture(gman, kRenderer, ribDir, "translucent_area_sheet");
  if (!bare.image.ok || !sheet.image.ok) {
    return checkSummary("");
  }
  const auto receiverDistance = translucenttest::kSheetDistance + kEmitterBehindSheet;
  checkReading(bare, translucenttest::kEightBitSteps * emitterFactor(0.0, 0.0, receiverDistance),
               "the receiver without the sheet (F)");
  checkReading(sheet, sheetLevel(), "the receiver behind the sheet (the integral of its glow)");
  checkPenumbra(gman, ribDir);

  return checkSummary("a receiver behind a translucent sheet reads the sheet's glow under an area light");
}
