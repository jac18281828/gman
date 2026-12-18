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
 * gman::PolygonColors::at answers the value its spread reads and answers
 * empty when that value does not exist: a spread of none, a constant with no
 * value, a uniform value for a face past the last, a per-point value for a
 * point past the last.
 */

#include <cmath>
#include <cstddef>
#include <optional>
#include <vector>

#include "check.h"
#include "gmancolor.h"
#include "gmanpolygon.h"

namespace {

constexpr double kTolerance = 1e-6;

constexpr double kFirst[3] = {0.125, 0.25, 0.375};
constexpr double kSecond[3] = {0.5, 0.625, 0.75};
constexpr std::size_t kValueCount = 2;

GMANColor colorOf(double const (&rgb)[3]) { return GMANColor((RtFloat)rgb[0], (RtFloat)rgb[1], (RtFloat)rgb[2]); }

bool matches(std::optional<GMANColor> const& actual, double const (&expected)[3]) {
  return actual && std::fabs((double)actual->getRed() - expected[0]) <= kTolerance &&
         std::fabs((double)actual->getGreen() - expected[1]) <= kTolerance &&
         std::fabs((double)actual->getBlue() - expected[2]) <= kTolerance;
}

gman::PolygonColors twoValues(gman::PolygonColors::Spread spread) {
  return {spread, {colorOf(kFirst), colorOf(kSecond)}};
}

} // namespace

int main() {
  using Spread = gman::PolygonColors::Spread;

  const auto none = twoValues(Spread::none);
  check(!none.at(0, 0) && !none.at(1, 1), "a spread of none answers empty");

  const auto emptyConstant = gman::PolygonColors{Spread::constant, {}};
  check(!emptyConstant.at(0, 0) && !emptyConstant.at(5, 7), "a constant with no value answers empty");

  const auto constant = twoValues(Spread::constant);
  check(matches(constant.at(0, 0), kFirst) && matches(constant.at(9, 9), kFirst),
        "a constant answers its first value at every face and point");

  const auto uniform = twoValues(Spread::uniform);
  check(matches(uniform.at(0, 7), kFirst) && matches(uniform.at(1, 0), kSecond),
        "a uniform value answers by face, whatever the point");
  check(!uniform.at(kValueCount, 0), "a uniform value answers empty for the face one past its last");
  check(!uniform.at(kValueCount + 100, 0), "a uniform value answers empty for a face far past its last");

  const auto emptyUniform = gman::PolygonColors{Spread::uniform, {}};
  check(!emptyUniform.at(0, 0), "a uniform spread with no values answers empty");

  const auto point = twoValues(Spread::point);
  check(matches(point.at(7, 0), kFirst) && matches(point.at(0, 1), kSecond),
        "a per-point value answers by point, whatever the face");
  check(!point.at(0, kValueCount), "a per-point value answers empty for the point one past its last");
  check(!point.at(0, kValueCount + 100), "a per-point value answers empty for a point far past its last");

  const auto emptyPoint = gman::PolygonColors{Spread::point, {}};
  check(!emptyPoint.at(0, 0), "a per-point spread with no values answers empty");

  return checkSummary("gman::PolygonColors::at answers its value in range and empty outside it");
}
