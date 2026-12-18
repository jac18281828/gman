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
 * gman::offsetDistance, the distance a ray origin is displaced from a point
 * whose largest absolute coordinate is the magnitude. It is zero at zero and
 * linear in the magnitude. At every normal magnitude from 2^-20 to 2^24, at
 * the bottom and at the top of each binade, the displaced coordinate lies at
 * least 8 ulps of the magnitude beyond it, on either side of zero: 8 ulps at
 * the bottom of a binade, about 16 at the top. The function is a constant
 * expression.
 */

#include <cmath>
#include <format>
#include <limits>

#include "check.h"
#include "gmanrayoffset.h"
#include "gmanreal.h"
#include "ri.h"

namespace {

constexpr int kLowestExponent = -20;
constexpr int kHighestExponent = 24;
constexpr double kMinimumUlps = 8.0;

static_assert(gman::offsetDistance(1) == gman::kSelfShadowOffsetScale);
static_assert(gman::offsetDistance(4) == 4 * gman::kSelfShadowOffsetScale);

gman::WideReal ulpAbove(RtFloat magnitude) {
  const auto next = std::nextafter(magnitude, std::numeric_limits<RtFloat>::infinity());
  return static_cast<gman::WideReal>(next) - static_cast<gman::WideReal>(magnitude);
}

gman::WideReal ulpsBeyond(RtFloat magnitude) {
  const RtFloat above = magnitude + gman::offsetDistance(magnitude);
  const RtFloat below = -magnitude - gman::offsetDistance(magnitude);
  const auto aboveGap = static_cast<gman::WideReal>(above) - static_cast<gman::WideReal>(magnitude);
  const auto belowGap = static_cast<gman::WideReal>(-magnitude) - static_cast<gman::WideReal>(below);
  return std::fmin(aboveGap, belowGap) / ulpAbove(magnitude);
}

void checkClearance(RtFloat magnitude, int exponent, char const* end) {
  const auto ulps = ulpsBeyond(magnitude);
  check(ulps >= kMinimumUlps,
        std::format("2^{} {}: offsetDistance({}) displaces {} ulps beyond the magnitude, at least {}", exponent, end,
                    static_cast<double>(magnitude), static_cast<double>(ulps), kMinimumUlps));
}

} // namespace

int main() {
  check(gman::offsetDistance(0) == 0, "offsetDistance(0) is 0");

  for (auto exponent = kLowestExponent; exponent <= kHighestExponent; ++exponent) {
    const auto bottom = std::ldexp(static_cast<RtFloat>(1), exponent);
    const auto top = std::nextafter(2 * bottom, static_cast<RtFloat>(0));
    checkClearance(bottom, exponent, "bottom");
    checkClearance(top, exponent, "top");
  }

  for (auto exponent = kLowestExponent; exponent <= kHighestExponent; ++exponent) {
    const auto magnitude = std::ldexp(static_cast<RtFloat>(1), exponent);
    check(gman::offsetDistance(2 * magnitude) == 2 * gman::offsetDistance(magnitude),
          std::format("offsetDistance(2^{}) doubles to offsetDistance(2^{})", exponent, exponent + 1));
  }

  return checkSummary("offsetDistance is zero at zero, linear and at least 8 ulps from every normal magnitude");
}
