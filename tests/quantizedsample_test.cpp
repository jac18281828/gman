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
 * gman::quantizedSample of a NaN rounded value is the request's min. The
 * rounded value is NaN when one is 0 and v is infinite, and when the dither
 * amplitude is NaN or is infinite with a draw of 0. Every request here has
 * a min above 0, so a cast that turns NaN into 0 fails the test.
 */

#include <limits>

#include "check.h"
#include "gmancolor.h"
#include "gmanoutputnarrow.h"
#include "gmanquantize.h"

namespace {

constexpr RtInt kMin = 5;

constexpr RtInt kMax = 250;

constexpr RtFloat kNoAmplitude{0.0};

constexpr RtFloat kNoDraw{0.0};

constexpr RtFloat kDraw{0.25};

constexpr RtFloat kInfiniteAmplitude = std::numeric_limits<RtFloat>::infinity();

constexpr RtFloat kNaNAmplitude = std::numeric_limits<RtFloat>::quiet_NaN();

constexpr GMANColor::ColorSampleType kValue{0.5};

constexpr GMANColor::ColorSampleType kInfinity = std::numeric_limits<GMANColor::ColorSampleType>::infinity();

void checkInfiniteValueWithoutScale() {
  constexpr auto request = GMANQuantize{0, kMin, kMax, kNoAmplitude};
  check(gman::quantizedSample(kInfinity, request, kNoDraw) == kMin, "one 0 with v at +infinity is min");
  check(gman::quantizedSample(-kInfinity, request, kNoDraw) == kMin, "one 0 with v at -infinity is min");
}

void checkInfiniteDitherAmplitudeWithZeroDraw() {
  constexpr auto request = GMANQuantize{255, kMin, kMax, kInfiniteAmplitude};
  check(gman::quantizedSample(kValue, request, kNoDraw) == kMin, "dither amplitude +infinity with a draw of 0 is min");
}

void checkNaNDitherAmplitude() {
  constexpr auto request = GMANQuantize{255, kMin, kMax, kNaNAmplitude};
  check(gman::quantizedSample(kValue, request, kDraw) == kMin, "dither amplitude NaN with a nonzero draw is min");
}

} // namespace

int main() {
  checkInfiniteValueWithoutScale();
  checkInfiniteDitherAmplitudeWithZeroDraw();
  checkNaNDitherAmplitude();

  return checkSummary("quantizedsample holds");
}
