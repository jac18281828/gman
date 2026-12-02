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
 * gman::normalized and gman::magnitude of gman::Vector<T> and gman::Vector4<T>
 * at every scale, for RtFloat and gman::PartnerReal. A finite nonzero vector
 * normalizes to a unit vector from the smallest subnormal to the largest
 * finite value, vectors whose true length overflows included; a zero vector
 * and a vector with a non-finite component have no unit vector; magnitude is
 * within 4 ulps of the true length across the same range. GMANRay's
 * constructor normalizes through the same template.
 */

#include <cmath>
#include <cstddef>
#include <format>
#include <limits>
#include <numbers>
#include <string>
#include <vector>

#include "check.h"
#include "geometrycheck.h"
#include "gmanpoint.h"
#include "gmanray.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "gmanvector4.h"
#include "ri.h"

namespace {

using namespace geometrycheck;

constexpr int kLengthUlps = 4;

template <typename V> constexpr bool hasW = requires(V const& v) { v.getW(); };

template <typename V> constexpr std::size_t arity = hasW<V> ? 4 : 3;

template <typename V> std::string typeName() {
  if constexpr (hasW<V>) {
    return "Vector4";
  } else {
    return "Vector";
  }
}

template <typename V> std::string label(std::string const& name, std::string const& what) {
  return std::format("{} of {}", member<ScalarOf<V>>(typeName<V>(), name), what);
}

template <typename V> V build(std::vector<ScalarOf<V>> const& parts) {
  if constexpr (hasW<V>) {
    return V(parts[0], parts[1], parts[2], parts[3]);
  } else {
    return V(parts[0], parts[1], parts[2]);
  }
}

template <typename V> std::vector<ScalarOf<V>> filled(ScalarOf<V> value) {
  return std::vector<ScalarOf<V>>(arity<V>, value);
}

template <typename V> std::vector<ScalarOf<V>> onAxis(std::size_t axis, ScalarOf<V> value) {
  auto parts = filled<V>(0);
  parts[axis] = value;
  return parts;
}

template <typename V> std::vector<ScalarOf<V>> leading(std::size_t count, ScalarOf<V> value) {
  auto parts = filled<V>(0);
  for (std::size_t i = 0; i < count; ++i) {
    parts[i] = value;
  }
  return parts;
}

template <typename T> T unitComponent(std::size_t nonzero) {
  if (nonzero == 1) {
    return 1;
  }
  if (nonzero == 2) {
    return std::numbers::sqrt2_v<T> / 2;
  }
  if (nonzero == 3) {
    return std::numbers::inv_sqrt3_v<T>;
  }
  return T(1) / 2;
}

long double lengthFactor(std::size_t nonzero) {
  if (nonzero == 1) {
    return 1;
  }
  if (nonzero == 2) {
    return std::numbers::sqrt2_v<long double>;
  }
  if (nonzero == 3) {
    return std::numbers::sqrt3_v<long double>;
  }
  return 2;
}

template <typename T> std::vector<T> shortScales() {
  return {T(1e-12), T(1e-30), std::numeric_limits<T>::min(), std::numeric_limits<T>::denorm_min(),
          std::sqrt(std::numeric_limits<T>::min()) / 100};
}

template <typename T> std::vector<T> largeScales() {
  const auto largest = std::numeric_limits<T>::max();
  return {T(1e30), largest, largest / 4, largest / 8};
}

template <typename T> std::vector<T> allScales() {
  auto scales = shortScales<T>();
  for (const auto scale : largeScales<T>()) {
    scales.push_back(scale);
  }
  return scales;
}

template <typename V>
void expectNormalizesTo(std::string const& what, std::vector<ScalarOf<V>> const& parts,
                        std::vector<ScalarOf<V>> const& want, int ulps) {
  const auto unit = gman::normalized(build<V>(parts));
  check(unit.has_value(), std::format("{} : has a direction", label<V>("normalized", what)));
  if (unit) {
    expectClose(label<V>("normalized", what), *unit, want, ulps);
  }
}

template <typename V> void expectNoDirection(std::string const& what, std::vector<ScalarOf<V>> const& parts) {
  const auto unit = gman::normalized(build<V>(parts));
  check(!unit.has_value(), std::format("{} : empty", label<V>("normalized", what)));
}

template <typename T> void expectLength(std::string const& what, T got, long double reference) {
  if (reference > static_cast<long double>(std::numeric_limits<T>::max())) {
    check(std::isinf(got) && got > 0, std::format("{} : expected infinity, got {}", what, got));
    return;
  }
  const auto want = static_cast<T>(reference);
  const auto ulp = want - std::nextafter(want, T(0));
  const auto close = got != 0 && std::abs(got - want) <= kLengthUlps * ulp;
  check(close, std::format("{} : expected {} within {} ulps, got {}", what, want, kLengthUlps, got));
}

template <typename V> void testZero() {
  using T = ScalarOf<V>;
  expectNoDirection<V>("the zero vector", filled<V>(0));

  auto parts = filled<V>(0);
  parts[0] = -T(0);
  expectNoDirection<V>("a vector of zeros with a negative zero", parts);

  if constexpr (hasW<V>) {
    expectNormalizesTo<V>("(0, 0, 0, 1)", onAxis<V>(3, 1), onAxis<V>(3, 1), 0);
  }
}

template <typename V> void testNonFinite() {
  using T = ScalarOf<V>;
  constexpr T infinity = std::numeric_limits<T>::infinity();
  constexpr T notANumber = std::numeric_limits<T>::quiet_NaN();
  for (std::size_t axis = 0; axis < arity<V>; ++axis) {
    const auto where = std::format("on axis {}", axis);
    expectNoDirection<V>(std::format("an infinite component {}", where), onAxis<V>(axis, infinity));
    expectNoDirection<V>(std::format("a negative infinite component {}", where), onAxis<V>(axis, -infinity));
    auto withNaN = onAxis<V>((axis + 1) % arity<V>, 1);
    withNaN[axis] = notANumber;
    expectNoDirection<V>(std::format("a NaN component {}", where), withNaN);
  }
}

template <typename V> void testShort() {
  using T = ScalarOf<V>;
  for (const auto scale : shortScales<T>()) {
    for (std::size_t axis = 0; axis < arity<V>; ++axis) {
      expectNormalizesTo<V>(std::format("a short vector {} on axis {}", scale, axis), onAxis<V>(axis, scale),
                            onAxis<V>(axis, 1), kLengthUlps);
    }
    expectNormalizesTo<V>(std::format("a short vector {} in every component", scale), filled<V>(scale),
                          filled<V>(unitComponent<T>(arity<V>)), kLengthUlps);
  }
}

template <typename V> void testLarge() {
  using T = ScalarOf<V>;
  const auto largest = std::numeric_limits<T>::max();
  const auto scales = largeScales<T>();
  for (const auto scale : scales) {
    for (std::size_t axis = 0; axis < arity<V>; ++axis) {
      expectNormalizesTo<V>(std::format("a large vector {} on axis {}", scale, axis), onAxis<V>(axis, scale),
                            onAxis<V>(axis, 1), kLengthUlps);
    }
  }
  expectNormalizesTo<V>(std::format("a large vector {} in every component", scales[0]), filled<V>(scales[0]),
                        filled<V>(unitComponent<T>(arity<V>)), kLengthUlps);
  expectNormalizesTo<V>(std::format("a large vector {} in every component", largest / 8), filled<V>(largest / 8),
                        filled<V>(unitComponent<T>(arity<V>)), kLengthUlps);

  auto pair = leading<V>(2, largest);
  auto want = leading<V>(2, unitComponent<T>(2));
  expectNormalizesTo<V>("(max, max, 0) whose length overflows", pair, want, kLengthUlps);
  expectNormalizesTo<V>("max in every component, whose length overflows", filled<V>(largest),
                        filled<V>(unitComponent<T>(arity<V>)), kLengthUlps);
}

template <typename V> void testOrdinary() {
  using T = ScalarOf<V>;
  auto parts = filled<V>(0);
  parts[1] = 3;
  parts[2] = 4;
  auto want = filled<V>(0);
  want[1] = T(0.6);
  want[2] = T(0.8);
  expectNormalizesTo<V>("(0, 3, 4)", parts, want, 2);

  auto three = filled<V>(0);
  three[0] = 3;
  three[1] = 4;
  const auto v = build<V>(three);
  expectExact(label<V>("magnitude", "(3, 4, 0)"), gman::magnitude(v), 5);
}

template <typename V> void testMagnitude() {
  using T = ScalarOf<V>;
  const auto zero = build<V>(filled<V>(0));
  expectExact(label<V>("magnitude", "the zero vector"), gman::magnitude(zero), 0);
  for (const auto scale : allScales<T>()) {
    const auto axis = build<V>(onAxis<V>(0, scale));
    expectLength<T>(label<V>("magnitude", std::format("{} on one axis", scale)), gman::magnitude(axis),
                    static_cast<long double>(scale));
    const auto all = build<V>(filled<V>(scale));
    expectLength<T>(label<V>("magnitude", std::format("{} in every component", scale)), gman::magnitude(all),
                    static_cast<long double>(scale) * lengthFactor(arity<V>));
  }
}

template <typename V> void testMagnitudeNonFinite() {
  using T = ScalarOf<V>;
  constexpr T infinity = std::numeric_limits<T>::infinity();
  constexpr T notANumber = std::numeric_limits<T>::quiet_NaN();
  for (std::size_t axis = 0; axis < arity<V>; ++axis) {
    const auto next = (axis + 1) % arity<V>;
    const auto positive = build<V>(onAxis<V>(axis, infinity));
    expectBool(label<V>("magnitude", std::format("an infinite component on axis {}", axis)),
               std::isinf(gman::magnitude(positive)), true);
    const auto negative = build<V>(onAxis<V>(axis, -infinity));
    expectBool(label<V>("magnitude", std::format("a negative infinite component on axis {}", axis)),
               std::isinf(gman::magnitude(negative)), true);
    auto withNaN = onAxis<V>(next, 1);
    withNaN[axis] = notANumber;
    const auto nan = build<V>(withNaN);
    expectBool(label<V>("magnitude", std::format("a NaN component on axis {}", axis)), std::isnan(gman::magnitude(nan)),
               true);
    auto both = onAxis<V>(axis, infinity);
    both[next] = notANumber;
    const auto infiniteAndNaN = build<V>(both);
    expectBool(label<V>("magnitude", std::format("infinity and NaN on axes {} and {}", axis, next)),
               std::isnan(gman::magnitude(infiniteAndNaN)), true);
  }
}

template <typename V> void runAll() {
  testZero<V>();
  testNonFinite<V>();
  testShort<V>();
  testLarge<V>();
  testOrdinary<V>();
  testMagnitude<V>();
  testMagnitudeNonFinite<V>();
}

void testRayConstructor() {
  const auto origin = GMANPoint(0, 0, 0);
  const auto shortRay = GMANRay(origin, GMANVector(1e-12f, 0, 0));
  expectClose("GMANRay::GMANRay of a direction of length 1e-12", shortRay.getDirection(), {1, 0, 0}, kLengthUlps);
  const auto zeroRay = GMANRay(origin, GMANVector(0, 0, 0));
  expectExact("GMANRay::GMANRay of a zero direction", zeroRay.getDirection(), {0, 0, 0});
}

} // namespace

int main() {
  runAll<gman::Vector<RtFloat>>();
  runAll<gman::Vector4<RtFloat>>();
  runAll<gman::Vector<gman::PartnerReal>>();
  runAll<gman::Vector4<gman::PartnerReal>>();
  testRayConstructor();
  return checkSummary("normalizescale tests passed");
}
