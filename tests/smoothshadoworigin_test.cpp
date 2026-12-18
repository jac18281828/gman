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
 * gman::smoothShadowOrigin starts a shadow ray from the hit's smooth-surface
 * origin where the light lies at or behind the polygon's plane, from the hit
 * where the cosine c between the geometric normal and the light is 0.1 or
 * more and from P + (1 - c / 0.1) * (smoothOrigin - P) between. The two ends
 * are bit-identical. The cosine is taken between unit vectors, so neither
 * normal nor direction needs unit length. A zero-length or non-finite normal
 * or direction returns the smooth-surface origin.
 *
 * Each frame, one with an axis-aligned geometric normal and one with an
 * oblique normal, builds the direction toward the light from its cosine.
 */

#include <cmath>
#include <limits>
#include <string>

#include "check.h"
#include "gmanpoint.h"
#include "gmanshadingnormal.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

constexpr double kTolerance = 1.0e-5;
constexpr double kThird = 1.0 / 3.0;
constexpr double kBelowPlane = -0.5;
constexpr double kHalfFade = 0.05;
constexpr double kQuarterFade = 0.025;
constexpr double kAbovePlane = 0.5;
constexpr double kAlongNormal = 1.0;
constexpr double kHalfWeight = 0.5;
constexpr double kThreeQuarterWeight = 0.75;
constexpr RtFloat kNormalScale = 7.0f;
constexpr RtFloat kDirectionScale = 0.25f;
constexpr char const* kSummary =
    "a shadow ray starts from the smooth-surface origin at or behind the plane, from the hit above it and blends "
    "between";

const auto kHit = GMANPoint(0.3f, -0.4f, 0.7f);
const auto kSmoothOrigin = GMANPoint(0.5f, -0.1f, 0.95f);

struct Frame {
  char const* name;
  GMANVector normal;
  GMANVector tangent;
};

GMANVector towardAt(Frame const& frame, double cosine) {
  const auto sine = std::sqrt(1.0 - cosine * cosine);
  return GMANVector(static_cast<RtFloat>(cosine * frame.normal.getX() + sine * frame.tangent.getX()),
                    static_cast<RtFloat>(cosine * frame.normal.getY() + sine * frame.tangent.getY()),
                    static_cast<RtFloat>(cosine * frame.normal.getZ() + sine * frame.tangent.getZ()));
}

double blended(double from, double to, double weight) { return from + weight * (to - from); }

bool nearPoint(GMANPoint const& a, GMANPoint const& b) {
  return std::fabs(a.getX() - b.getX()) <= kTolerance && std::fabs(a.getY() - b.getY()) <= kTolerance &&
         std::fabs(a.getZ() - b.getZ()) <= kTolerance;
}

bool nearBlend(GMANPoint const& got, double weight) {
  const auto expected = GMANPoint(static_cast<RtFloat>(blended(kHit.getX(), kSmoothOrigin.getX(), weight)),
                                  static_cast<RtFloat>(blended(kHit.getY(), kSmoothOrigin.getY(), weight)),
                                  static_cast<RtFloat>(blended(kHit.getZ(), kSmoothOrigin.getZ(), weight)));
  return nearPoint(got, expected);
}

void checkFrame(Frame const& frame) {
  const auto prefix = std::string(frame.name) + ": ";
  const auto normal = frame.normal;

  check(gman::smoothShadowOrigin(kHit, kSmoothOrigin, normal, towardAt(frame, kBelowPlane)) == kSmoothOrigin,
        prefix + "a light below the plane (c = -0.5) starts at the smooth-surface origin, bit-identical");

  const auto half = gman::smoothShadowOrigin(kHit, kSmoothOrigin, normal, towardAt(frame, kHalfFade));
  check(nearBlend(half, kHalfWeight), prefix + "c = 0.05 starts at the midpoint of the hit and the smooth origin");

  const auto quarter = gman::smoothShadowOrigin(kHit, kSmoothOrigin, normal, towardAt(frame, kQuarterFade));
  check(nearBlend(quarter, kThreeQuarterWeight), prefix + "c = 0.025 starts three quarters of the way to the origin");

  check(gman::smoothShadowOrigin(kHit, kSmoothOrigin, normal, towardAt(frame, kAbovePlane)) == kHit,
        prefix + "c = 0.5 starts at the hit, bit-identical");
  check(gman::smoothShadowOrigin(kHit, kSmoothOrigin, normal, towardAt(frame, kAlongNormal)) == kHit,
        prefix + "c = 1 starts at the hit, bit-identical");

  const auto scaled = gman::smoothShadowOrigin(kHit, kSmoothOrigin, normal * kNormalScale,
                                               towardAt(frame, kHalfFade) * kDirectionScale);
  check(nearPoint(scaled, half),
        prefix + "a normal scaled by 7 and a direction scaled by 0.25 give the unscaled start");
}

void checkPerpendicular(Frame const& frame) {
  const auto toward = frame.tangent;
  check(frame.normal.dot(toward) == 0.0f, "the perpendicular pair has a zero dot product in float");
  check(gman::smoothShadowOrigin(kHit, kSmoothOrigin, frame.normal, toward) == kSmoothOrigin,
        std::string(frame.name) + ": c = 0 exactly starts at the smooth-surface origin, bit-identical");
}

void checkDegenerate(Frame const& frame) {
  const auto toward = towardAt(frame, kAbovePlane);
  const auto zero = GMANVector(0.0f, 0.0f, 0.0f);
  check(gman::smoothShadowOrigin(kHit, kSmoothOrigin, zero, toward) == kSmoothOrigin,
        "a zero-length normal starts at the smooth-surface origin, bit-identical");
  check(gman::smoothShadowOrigin(kHit, kSmoothOrigin, frame.normal, zero) == kSmoothOrigin,
        "a zero-length direction starts at the smooth-surface origin, bit-identical");

  constexpr RtFloat kInfinity = std::numeric_limits<RtFloat>::infinity();
  constexpr RtFloat kNaN = std::numeric_limits<RtFloat>::quiet_NaN();
  const auto infiniteNormal = GMANVector(kInfinity, 0.0f, 1.0f);
  const auto nanNormal = GMANVector(0.0f, kNaN, 1.0f);
  const auto infiniteDirection = GMANVector(kInfinity, 0.0f, 1.0f);
  const auto nanDirection = GMANVector(kNaN, 0.0f, 1.0f);
  check(gman::smoothShadowOrigin(kHit, kSmoothOrigin, infiniteNormal, toward) == kSmoothOrigin,
        "a normal with an infinite component starts at the smooth-surface origin, bit-identical");
  check(gman::smoothShadowOrigin(kHit, kSmoothOrigin, nanNormal, toward) == kSmoothOrigin,
        "a normal with a NaN component starts at the smooth-surface origin, bit-identical");
  check(gman::smoothShadowOrigin(kHit, kSmoothOrigin, frame.normal, infiniteDirection) == kSmoothOrigin,
        "a direction with an infinite component starts at the smooth-surface origin, bit-identical");
  check(gman::smoothShadowOrigin(kHit, kSmoothOrigin, frame.normal, nanDirection) == kSmoothOrigin,
        "a direction with a NaN component starts at the smooth-surface origin, bit-identical");
}

} // namespace

int main() {
  const auto axis = Frame{"axis-aligned normal", GMANVector(0.0f, 0.0f, 1.0f), GMANVector(1.0f, 0.0f, 0.0f)};
  const auto oblique = Frame{
      "oblique normal",
      GMANVector(static_cast<RtFloat>(kThird), static_cast<RtFloat>(2.0 * kThird), static_cast<RtFloat>(2.0 * kThird)),
      GMANVector(static_cast<RtFloat>(2.0 * kThird), static_cast<RtFloat>(kThird),
                 static_cast<RtFloat>(-2.0 * kThird))};
  checkFrame(axis);
  checkFrame(oblique);
  checkPerpendicular(axis);
  checkDegenerate(axis);
  return checkSummary(kSummary);
}
