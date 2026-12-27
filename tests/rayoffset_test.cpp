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
 *
 * gman::stepped, a value moved by a step. The Real it answers lies no nearer the
 * value than the exact sum and at most one and a half ulps beyond it, whichever
 * of the value and the step is the larger: the lean is at most one ulp, and
 * rounding adds half of one.
 *
 * gman::startNearViewer, the point a ray leaves a surface from. Toward the viewer's
 * side it lies on the surface, nearer the viewer by the tangent of the viewing
 * angle in offsets, 8 at most and never past half the way to the eye; toward the
 * other side it is the point given.
 */

#include <cmath>
#include <format>
#include <limits>

#include "check.h"
#include "gmanpoint.h"
#include "gmanrayoffset.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

constexpr int kLowestExponent = -20;
constexpr int kHighestExponent = 24;
constexpr double kMinimumUlps = 8.0;
constexpr auto kMostSlideOffsets = 8.0;
constexpr auto kSlideTolerance = 0.02;
constexpr auto kMostUlpsBeyond = 1.5;
constexpr auto kSmallestStepExponent = -40;
constexpr auto kStepMantissa = 1.37;

const auto kUp = GMANVector(0, 0, 1);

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

void checkStepped(gman::Real value, gman::WideReal step) {
  const auto exact = value + step;
  const auto result = gman::stepped(value, step);
  const auto beyond = (result - exact) * std::copysign(1.0, step);
  const auto size = std::fabs(result);
  const auto ulp = std::nextafter(size, std::numeric_limits<gman::Real>::infinity()) - gman::WideReal{size};
  check(beyond >= 0 && beyond <= kMostUlpsBeyond * ulp,
        std::format("{} stepped by {} lies {} beyond the exact sum", value, step, beyond));
}

// Values and steps of both signs, from a step far below the value's ulp to one
// far above the value.
void checkEveryStep() {
  for (const auto value : {0.0f, 1.0f, -1.0f, 1.3f, -2.9999998f, 4.0f, 4.7e-6f, -3.1e-6f}) {
    for (auto exponent = kSmallestStepExponent; exponent <= 0; ++exponent) {
      const auto step = std::ldexp(kStepMantissa, exponent);
      checkStepped(value, step);
      checkStepped(value, -step);
    }
  }
}

// How far a ray up from the origin of the surface z = 0 starts
// toward an eye at distance, angle radians off the normal.
gman::WideReal slideOf(gman::Real angle, gman::Real distance) {
  const auto eye = GMANPoint(distance * std::sin(angle), 0, distance * std::cos(angle));
  const auto P = GMANPoint(0, 0, 0);
  const auto I = gman::normalized(GMANVector(eye, P)).value_or(GMANVector());
  const auto start = gman::startNearViewer({P, eye, I, kUp, 0}, P, kUp);
  check(start.getY() == 0 && start.getZ() == 0, std::format("at {} radians the start stays on the surface", angle));
  return start.getX();
}

void checkStartNearViewer() {
  const auto offset = gman::WideReal{gman::selfShadowOffset(GMANPoint(0, 0, 0), 0)};
  check(slideOf(0, 5) == 0, "a surface seen head-on starts its rays at the point");
  for (const auto angle : {gman::Real{0.5f}, gman::Real{1}, gman::Real{1.4f}}) {
    const auto offsets = slideOf(angle, 5) / offset;
    check(std::fabs(offsets / std::tan(angle) - 1) <= kSlideTolerance,
          std::format("at {} radians a ray starts {} offsets nearer the viewer", angle, offsets));
  }
  const auto grazing = slideOf(gman::Real{1.57f}, 5) / offset;
  check(std::fabs(grazing / kMostSlideOffsets - 1) <= kSlideTolerance,
        std::format("a grazing ray starts {} offsets nearer the viewer", grazing));

  const auto near = static_cast<gman::Real>(offset);
  check(slideOf(gman::Real{1.4f}, near) <= offset * (0.5 + kSlideTolerance),
        "a start stops half way to an eye nearer than the slide");

  const auto P = GMANPoint(1, 2, 3);
  const auto I = gman::normalized(GMANVector(-1, 0, -1)).value_or(GMANVector());
  const auto beyond = gman::startNearViewer({P, GMANPoint(6, 2, 8), I, kUp, 0}, P, -kUp);
  check(beyond.getX() == P.getX() && beyond.getY() == P.getY() && beyond.getZ() == P.getZ(),
        "a ray to the far side starts at the point");
}

} // namespace

int main() {
  checkEveryStep();
  checkStartNearViewer();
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

  return checkSummary("offsetDistance clears every normal magnitude and a ray starts on the viewer's side");
}
