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
 * The comparison in tests/goldenimage.h, on images held in memory: what it
 * counts for a float and for an 8-bit golden, and which pairs of sample types
 * it refuses. Every golden is 20 by 20 with its middle 4 by 4 pixels covered,
 * so the 8 by 8 around them is free and the other 336 pixels are background.
 */

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include <tiffio.h>

#include "check.h"
#include "goldenimage.h"

namespace {

constexpr int kSide = 20;
constexpr int kSquareBegin = 8;
constexpr int kSquareEnd = 12;
constexpr std::size_t kPixels = 400;
constexpr std::size_t kBackground = 336;
constexpr int kRed = 0;
constexpr int kAlpha = 3;

constexpr float kColour = 4.0f;
constexpr float kOpaque = 1.0f;
constexpr float kHaze = 1e-30f;
constexpr float kWithinTolerance = 4.0003f;
constexpr float kPastTolerance = 4.01f;
constexpr float kShift = kPastTolerance - kColour;
constexpr float kRounding = 1e-5f;
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInfinity = std::numeric_limits<float>::infinity();

struct Counts {
  std::size_t mismatched = 0;
  std::size_t nonFinite = 0;
  std::size_t changed = 0;
};

bool inSquare(int x, int y) { return x >= kSquareBegin && x < kSquareEnd && y >= kSquareBegin && y < kSquareEnd; }

std::size_t sampleIndex(int x, int y, int channel) {
  return static_cast<std::size_t>(y * kSide + x) * GOLDEN_FLOAT_CHANNELS + static_cast<std::size_t>(channel);
}

FloatImage floatGolden() {
  auto img = FloatImage{.ok = true,
                        .width = kSide,
                        .height = kSide,
                        .samplesPerPixel = GOLDEN_FLOAT_CHANNELS,
                        .bitsPerSample = 32,
                        .sampleFormat = SAMPLEFORMAT_IEEEFP,
                        .data = std::vector<float>(kPixels * GOLDEN_FLOAT_CHANNELS)};
  for (auto y = kSquareBegin; y < kSquareEnd; ++y) {
    for (auto x = kSquareBegin; x < kSquareEnd; ++x) {
      for (auto c = kRed; c < kAlpha; ++c) {
        img.data[sampleIndex(x, y, c)] = kColour;
      }
      img.data[sampleIndex(x, y, kAlpha)] = kOpaque;
    }
  }
  return img;
}

FloatImage with(FloatImage img, int x, int y, int channel, float value) {
  img.data[sampleIndex(x, y, channel)] = value;
  return img;
}

GmanImage byteGolden() {
  auto img = GmanImage{.ok = true, .width = kSide, .height = kSide, .raster = std::vector<uint32_t>(kPixels)};
  for (auto y = 0; y < kSide; ++y) {
    for (auto x = 0; x < kSide; ++x) {
      if (inSquare(x, y)) {
        img.raster[static_cast<std::size_t>(y * kSide + x)] = 0xff040404u;
      }
    }
  }
  return img;
}

GmanImage withCorner(GmanImage img, uint32_t pixel) {
  img.raster.front() = pixel;
  return img;
}

void checkCounts(std::string const& name, GoldenComparison const& result, Counts expected) {
  check(result.total == kPixels && result.background == kBackground, name + ": 336 of 400 pixels are background (got " +
                                                                         std::to_string(result.background) + " of " +
                                                                         std::to_string(result.total) + ")");
  check(result.mismatched == expected.mismatched,
        name + ": pixels past the tolerance (got " + std::to_string(result.mismatched) + ")");
  check(result.nonFinite == expected.nonFinite,
        name + ": non-finite pixels (got " + std::to_string(result.nonFinite) + ")");
  check(result.changed == expected.changed,
        name + ": background pixels changed (got " + std::to_string(result.changed) + ")");
}

void checkFloatCounts() {
  const auto golden = floatGolden();
  const auto compare = [&golden](FloatImage const& actual) { return compareGolden(actual, golden); };

  checkCounts("float, no change", compare(golden), {});
  checkCounts("float, alpha 1e-30 in a corner", compare(with(golden, 0, 0, kAlpha, kHaze)), {.changed = 1});
  checkCounts("float, NaN in a covered pixel of the render", compare(with(golden, 9, 9, kRed, kNaN)),
              {.mismatched = 1, .nonFinite = 1});

  const auto infinite = compareGolden(golden, with(golden, 9, 9, kRed, kInfinity));
  checkCounts("float, infinity in a covered pixel of the golden", infinite, {.mismatched = 1, .nonFinite = 1});
  check(infinite.largest == 0.0f, "float, infinity: the largest difference counts finite samples alone");

  checkCounts("float, NaN in a corner of the render", compare(with(golden, 0, 0, kRed, kNaN)),
              {.mismatched = 1, .nonFinite = 1, .changed = 1});
  checkCounts("float, a covered 4 becomes 4.0003", compare(with(golden, 9, 9, kRed, kWithinTolerance)), {});

  const auto shifted = compare(with(golden, 9, 9, kRed, kPastTolerance));
  checkCounts("float, a covered 4 becomes 4.01", shifted, {.mismatched = 1});
  check(std::fabs(shifted.largest - kShift) < kRounding, "float, 4.01: the largest difference is 0.01");

  checkCounts("float, alpha 1 beside the square", compare(with(golden, 7, 9, kAlpha, kOpaque)), {.mismatched = 1});
  checkCounts("float, alpha 1 three pixels from the square", compare(with(golden, 5, 9, kAlpha, kOpaque)),
              {.mismatched = 1, .changed = 1});
}

void checkByteCounts() {
  const auto golden = byteGolden();
  const auto compare = [&golden](GmanImage const& actual) { return compareGolden(actual, golden, GOLDEN_CHANNEL_TOL); };

  checkCounts("8-bit, no change", compare(golden), {});
  checkCounts("8-bit, a corner alpha of 1", compare(withCorner(golden, 0x01000000u)), {.changed = 1});
  checkCounts("8-bit, a corner red of 1", compare(withCorner(golden, 0x00000001u)), {.changed = 1});
  checkCounts("8-bit, a corner red of 24", compare(withCorner(golden, 0x00000018u)), {.changed = 1});
  checkCounts("8-bit, a corner alpha of 25", compare(withCorner(golden, 0x19000000u)), {.mismatched = 1, .changed = 1});
}

bool names(std::optional<std::string> const& refusal, std::string const& what) {
  return refusal.has_value() && refusal->find(what) != std::string::npos;
}

void checkSampleTypes() {
  const auto refuse = [](GoldenSampleType actual, GoldenSampleType golden) {
    return sampleTypeRefusal("render.tif", actual, "golden.tif", golden);
  };
  constexpr auto words = GoldenSampleType{16, SAMPLEFORMAT_UINT};

  const auto narrow = refuse(GOLDEN_BYTE_SAMPLES, GOLDEN_FLOAT_SAMPLES);
  check(names(narrow, "render.tif is 8-bit unsigned") && names(narrow, "golden.tif is 32-bit float"),
        "8-bit against float is refused, naming both files and both types");
  const auto wide = refuse(GOLDEN_FLOAT_SAMPLES, GOLDEN_BYTE_SAMPLES);
  check(names(wide, "render.tif is 32-bit float") && names(wide, "golden.tif is 8-bit unsigned"),
        "float against 8-bit is refused, naming both files and both types");
  check(names(refuse(words, words), "16-bit unsigned"), "16-bit against 16-bit is refused, naming the type");
  check(!refuse(GOLDEN_BYTE_SAMPLES, GOLDEN_BYTE_SAMPLES), "8-bit against 8-bit is accepted");
  check(!refuse(GOLDEN_FLOAT_SAMPLES, GOLDEN_FLOAT_SAMPLES), "float against float is accepted");
}

} // namespace

int main() {
  checkFloatCounts();
  checkByteCounts();
  checkSampleTypes();

  return checkSummary("goldencompare holds");
}
