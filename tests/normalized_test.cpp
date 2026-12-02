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
 * gman::normalized and gman::magnitude over Vector, Normal and Vector4, for
 * RtFloat and gman::PartnerReal: each returns the argument's own type or its
 * component type, refuses a Point, gives an empty optional exactly for a vector
 * with no direction, and holds a unit vector from the smallest subnormal to the
 * largest finite value, lengths that overflow included.
 */

#include <algorithm>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <format>
#include <limits>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "geometrycheck.h"
#include "gmannormal.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "gmanvector4.h"
#include "ri.h"

namespace {

using namespace geometrycheck;

constexpr int kLengthUlps = 4;
constexpr int kDirectionUlps = 8;
constexpr int kRandomVectors = 20000;

template <typename V> constexpr bool hasW = requires(V const& v) { v.getW(); };

template <typename V> constexpr std::size_t arity = hasW<V> ? 4 : 3;

template <typename V> std::string typeName() {
  using T = ScalarOf<V>;
  if constexpr (hasW<V>) {
    return "Vector4";
  } else if constexpr (std::same_as<V, gman::Normal<T>>) {
    return "Normal";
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

template <typename V> std::vector<ScalarOf<V>> unequal(ScalarOf<V> scale) {
  auto parts = filled<V>(0);
  for (std::size_t i = 0; i < arity<V>; ++i) {
    parts[i] = scale * (static_cast<ScalarOf<V>>(i + 1) / static_cast<ScalarOf<V>>(arity<V>));
  }
  return parts;
}

template <typename T> std::vector<T> allScales() {
  const auto largest = std::numeric_limits<T>::max();
  return {std::numeric_limits<T>::denorm_min(),
          std::numeric_limits<T>::min(),
          std::sqrt(std::numeric_limits<T>::min()) / 100,
          T(1e-30),
          T(1e-12),
          T(1),
          T(1e12),
          T(1e30),
          largest / 8,
          largest / 4,
          largest / 2,
          largest};
}

template <typename T> bool sameOrBothNaN(T got, T want) { return got == want || (std::isnan(got) && std::isnan(want)); }

template <typename T> bool samePartsOrBothNaN(std::vector<T> const& got, std::vector<T> const& want) {
  for (std::size_t i = 0; i < got.size(); ++i) {
    if (!sameOrBothNaN(got[i], want[i])) {
      return false;
    }
  }
  return true;
}

template <typename V> void testTypes() {
  using T = ScalarOf<V>;
  static_assert(std::same_as<decltype(gman::normalized(std::declval<V const&>())), std::optional<V>>);
  static_assert(std::same_as<decltype(gman::magnitude(std::declval<V const&>())), T>);
  static_assert(!requires(gman::Point<T> const& p) { gman::normalized(p); });
  static_assert(!requires(gman::Point<T> const& p) { gman::magnitude(p); });
  const V constant = build<V>(filled<V>(1));
  check(gman::normalized(constant).has_value(), label<V>("normalized", "a const argument"));
  check(gman::magnitude(constant) > 0, label<V>("magnitude", "a const argument"));
}

template <typename V> void expectEmpty(std::string const& what, std::vector<ScalarOf<V>> const& parts) {
  const auto result = gman::normalized(build<V>(parts));
  check(!result.has_value(), std::format("{} : empty", label<V>("normalized", what)));
}

template <typename V> void testEmpty() {
  using T = ScalarOf<V>;
  constexpr T infinity = std::numeric_limits<T>::infinity();
  constexpr T notANumber = std::numeric_limits<T>::quiet_NaN();
  expectEmpty<V>("the zero vector", filled<V>(0));
  auto negativeZero = filled<V>(0);
  negativeZero[0] = -T(0);
  expectEmpty<V>("a vector of zeros with a negative zero", negativeZero);
  for (std::size_t axis = 0; axis < arity<V>; ++axis) {
    const auto where = std::format("on axis {}", axis);
    auto positive = filled<V>(2);
    positive[axis] = infinity;
    expectEmpty<V>(std::format("an infinite component {}", where), positive);
    expectExact(label<V>("magnitude", std::format("an infinite component {}", where)),
                gman::magnitude(build<V>(positive)), infinity);
    auto negative = filled<V>(2);
    negative[axis] = -infinity;
    expectEmpty<V>(std::format("a negative infinite component {}", where), negative);
    expectExact(label<V>("magnitude", std::format("a negative infinite component {}", where)),
                gman::magnitude(build<V>(negative)), infinity);
    auto withNaN = filled<V>(2);
    withNaN[axis] = notANumber;
    expectEmpty<V>(std::format("a NaN component {}", where), withNaN);
    expectBool(label<V>("magnitude", std::format("a NaN component {}", where)),
               std::isnan(gman::magnitude(build<V>(withNaN))), true);
  }
  expectExact(label<V>("magnitude", "the zero vector"), gman::magnitude(build<V>(filled<V>(0))), 0);
}

template <typename T> long double peakOf(std::vector<T> const& parts) {
  auto peak = static_cast<long double>(0);
  for (const auto part : parts) {
    peak = std::max(peak, std::abs(static_cast<long double>(part)));
  }
  return peak;
}

template <typename T> long double ratioLengthOf(std::vector<T> const& parts) {
  const auto peak = peakOf(parts);
  auto sum = static_cast<long double>(0);
  for (const auto part : parts) {
    const auto ratio = static_cast<long double>(part) / peak;
    sum += ratio * ratio;
  }
  return std::sqrt(sum);
}

template <typename T> long double lengthOf(std::vector<T> const& parts) { return peakOf(parts) * ratioLengthOf(parts); }

template <typename T> std::vector<T> directionOf(std::vector<T> const& parts) {
  const auto peak = peakOf(parts);
  const auto ratioLength = ratioLengthOf(parts);
  auto direction = std::vector<T>();
  for (const auto part : parts) {
    direction.push_back(static_cast<T>((static_cast<long double>(part) / peak) / ratioLength));
  }
  return direction;
}

template <typename V> void testUnitAtEveryScale() {
  using T = ScalarOf<V>;
  for (const auto scale : allScales<T>()) {
    const auto parts = unequal<V>(scale);
    const auto what = std::format("{} scaled to {}", listOf(parts), scale);
    const auto result = gman::normalized(build<V>(parts));
    if (!result.has_value()) {
      check(false, std::format("{} : not empty", label<V>("normalized", what)));
      continue;
    }
    const auto length = lengthOf(partsOf(*result));
    const auto slack = static_cast<long double>(kLengthUlps) * std::numeric_limits<T>::epsilon();
    check(std::abs(length - 1) <= slack, std::format("{} : length {} within {} ulps of 1", label<V>("normalized", what),
                                                     static_cast<double>(length), kLengthUlps));
    expectClose(std::format("{} direction", label<V>("normalized", what)), *result, directionOf(parts), kDirectionUlps);
  }
}

template <typename T> T randomComponent(std::mt19937_64& random) {
  constexpr int lowest = std::numeric_limits<T>::min_exponent - std::numeric_limits<T>::digits;
  constexpr int highest = std::numeric_limits<T>::max_exponent - 1;
  auto exponents = std::uniform_int_distribution<int>(lowest, highest);
  auto mantissas = std::uniform_real_distribution<double>(1.0, 2.0);
  auto signs = std::uniform_int_distribution<int>(0, 1);
  auto zeros = std::uniform_int_distribution<int>(0, 9);
  if (zeros(random) == 0) {
    return 0;
  }
  const auto value = static_cast<T>(std::ldexp(mantissas(random), exponents(random)));
  return signs(random) == 0 ? value : -value;
}

template <typename V> std::vector<std::vector<ScalarOf<V>>> bitIdentityInputs() {
  using T = ScalarOf<V>;
  auto inputs = std::vector<std::vector<T>>();
  for (const auto scale : allScales<T>()) {
    inputs.push_back(unequal<V>(scale));
    inputs.push_back(filled<V>(scale));
    for (std::size_t axis = 0; axis < arity<V>; ++axis) {
      inputs.push_back(onAxis<V>(axis, scale));
    }
  }
  inputs.push_back(filled<V>(0));
  inputs.push_back(onAxis<V>(0, std::numeric_limits<T>::infinity()));
  inputs.push_back(onAxis<V>(arity<V> - 1, -std::numeric_limits<T>::infinity()));
  inputs.push_back(onAxis<V>(1, std::numeric_limits<T>::quiet_NaN()));
  auto random = std::mt19937_64(20261201);
  for (int i = 0; i < kRandomVectors; ++i) {
    auto parts = filled<V>(0);
    for (auto& part : parts) {
      part = randomComponent<T>(random);
    }
    inputs.push_back(parts);
  }
  return inputs;
}

template <typename V> void testBitIdentityWithMembers() {
  auto mismatches = 0;
  auto lengthMismatches = 0;
  const auto inputs = bitIdentityInputs<V>();
  for (auto const& parts : inputs) {
    auto inPlace = build<V>(parts);
    const auto original = inPlace;
    inPlace.normalize();
    const auto viaFree = gman::normalized(original).value_or(original);
    if (!samePartsOrBothNaN(partsOf(viaFree), partsOf(inPlace))) {
      ++mismatches;
    }
    auto measured = build<V>(parts);
    if (!sameOrBothNaN(gman::magnitude(original), measured.magnitude())) {
      ++lengthMismatches;
    }
  }
  check(mismatches == 0,
        std::format("{} : {} of {} inputs differ", label<V>("normalized", "bit identity with normalize()"), mismatches,
                    inputs.size()));
  check(lengthMismatches == 0,
        std::format("{} : {} of {} inputs differ", label<V>("magnitude", "bit identity with magnitude()"),
                    lengthMismatches, inputs.size()));
}

template <typename V> void testMagnitudeAtEveryScale() {
  using T = ScalarOf<V>;
  for (const auto scale : allScales<T>()) {
    const auto parts = unequal<V>(scale);
    const auto got = gman::magnitude(build<V>(parts));
    const auto reference = lengthOf(parts);
    if (reference > static_cast<long double>(std::numeric_limits<T>::max())) {
      check(std::isinf(got) && got > 0, std::format("{} : expected infinity, got {}",
                                                    label<V>("magnitude", std::format("scaled to {}", scale)), got));
      continue;
    }
    const auto want = static_cast<T>(reference);
    const auto ulp = want - std::nextafter(want, T(0));
    check(got != 0 && std::abs(got - want) <= kLengthUlps * ulp,
          std::format("{} : expected {} within {} ulps, got {}",
                      label<V>("magnitude", std::format("scaled to {}", scale)), want, kLengthUlps, got));
  }
}

template <typename V> void runAll() {
  testTypes<V>();
  testEmpty<V>();
  testUnitAtEveryScale<V>();
  testMagnitudeAtEveryScale<V>();
  testBitIdentityWithMembers<V>();
}

} // namespace

int main() {
  runAll<gman::Vector<RtFloat>>();
  runAll<gman::Normal<RtFloat>>();
  runAll<gman::Vector4<RtFloat>>();
  runAll<gman::Vector<gman::PartnerReal>>();
  runAll<gman::Normal<gman::PartnerReal>>();
  runAll<gman::Vector4<gman::PartnerReal>>();
  return checkSummary("normalized tests passed");
}
