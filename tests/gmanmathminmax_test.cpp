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
 * GMANMin and GMANMax are defined for two or more operands of one type. For
 * float and double a NaN operand is ignored, as C's fmin and fmax do: the
 * result is the number wherever the NaN sits, and NaN only when every operand
 * is NaN. GMANClamp of a NaN value is the lower bound, and a NaN bound is
 * ignored. The contract is the same in constant expressions and at run time.
 * Every other type matches std::min, std::max and std::clamp, including 64-bit
 * integers beyond a double's 53-bit mantissa. Operands of mixed types do not
 * compile.
 *
 * The arithmetic helpers GMANRadians, GMANDegrees, GMANSign, GMANMin,
 * GMANMax, GMANClamp and GMANMix are constexpr. The static_asserts below
 * pin that: removing constexpr from one fails the build.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <format>
#include <limits>
#include <string>
#include <tuple>
#include <vector>

#include "check.h"
#include "gmanmath.h"

namespace {

template <class T> constexpr bool dropsNaN() {
  constexpr T nan = std::numeric_limits<T>::quiet_NaN();
  constexpr T low = static_cast<T>(1.5);
  constexpr T high = static_cast<T>(2.5);
  return GMANMax(nan, high) == high && GMANMax(high, nan) == high && GMANMin(nan, high) == high &&
         GMANMin(high, nan) == high && GMANClamp(nan, low, high) == low && GMANClamp(high, nan, low) == low &&
         GMANClamp(low, low, nan) == low && GMANClamp(nan, nan, high) == high;
}

template <class T> constexpr bool ordersNumbers() {
  constexpr T low = static_cast<T>(1.5);
  constexpr T high = static_cast<T>(2.5);
  return GMANMax(low, high) == high && GMANMax(high, low) == high && GMANMin(low, high) == low &&
         GMANMin(high, low) == low && GMANMax(high, high) == high && GMANMin(high, high) == high &&
         GMANClamp(static_cast<T>(0), low, high) == low && GMANClamp(static_cast<T>(3), low, high) == high &&
         GMANClamp(static_cast<T>(2), low, high) == static_cast<T>(2);
}

constexpr auto leastOf = [](auto... operands) { return GMANMin(operands...); };
constexpr auto greatestOf = [](auto... operands) { return GMANMax(operands...); };

template <class T> constexpr bool isNaN(T value) { return value != value; }

template <class T, std::size_t N> constexpr std::array<T, N> ascendingFrom(T first, T step) {
  auto numbers = std::array<T, N>();
  for (auto i = std::size_t{0}; i < N; ++i) {
    numbers[i] = static_cast<T>(first + static_cast<T>(i) * step);
  }
  return numbers;
}

template <class T, std::size_t N> constexpr bool dropsNaNAt(std::array<T, N> const& numbers, unsigned mask) {
  constexpr T nan = std::numeric_limits<T>::quiet_NaN();
  auto operands = numbers;
  auto numberCount = std::size_t{0};
  auto lowest = nan;
  auto highest = nan;
  for (auto i = std::size_t{0}; i < N; ++i) {
    if (((mask >> i) & 1u) != 0) {
      operands[i] = nan;
      continue;
    }
    if (numberCount == 0 || numbers[i] < lowest) {
      lowest = numbers[i];
    }
    if (numberCount == 0 || numbers[i] > highest) {
      highest = numbers[i];
    }
    ++numberCount;
  }
  const auto least = std::apply(leastOf, operands);
  const auto greatest = std::apply(greatestOf, operands);
  if (numberCount == 0) {
    return isNaN(least) && isNaN(greatest);
  }
  return least == lowest && greatest == highest;
}

template <class T, std::size_t N> constexpr bool dropsNaNInEveryPosition() {
  auto numbers = ascendingFrom<T, N>(static_cast<T>(1.5), static_cast<T>(1));
  auto agrees = true;
  do {
    for (auto mask = 1u; mask < (1u << N); ++mask) {
      agrees = agrees && dropsNaNAt(numbers, mask);
    }
  } while (std::next_permutation(numbers.begin(), numbers.end()));
  return agrees;
}

template <class T, std::size_t N> constexpr bool ordersEveryPermutation(std::array<T, N> numbers) {
  const auto lowest = numbers.front();
  const auto highest = numbers.back();
  auto orders = true;
  do {
    orders = orders && std::apply(leastOf, numbers) == lowest && std::apply(greatestOf, numbers) == highest;
  } while (std::next_permutation(numbers.begin(), numbers.end()));
  return orders;
}

template <class T> constexpr bool repeatsReturnThatValue() {
  constexpr T low = static_cast<T>(1);
  constexpr T high = static_cast<T>(2);
  return GMANMin(high, high, high) == high && GMANMax(high, high, high) == high && GMANMin(low, low, low, low) == low &&
         GMANMax(low, low, low, low) == low && GMANMin(low, high, high) == low && GMANMax(low, low, high) == high &&
         GMANMin(high, low, high, low) == low && GMANMax(high, low, high, low) == high;
}

template <class... Operands>
concept acceptedByGMANMin = requires(Operands... operands) { GMANMin(operands...); };

template <class... Operands>
concept acceptedByGMANMax = requires(Operands... operands) { GMANMax(operands...); };

static_assert(acceptedByGMANMin<float, float, float> && acceptedByGMANMin<float, float, float, float>);
static_assert(acceptedByGMANMax<float, float, float> && acceptedByGMANMax<float, float, float, float>);
static_assert(!acceptedByGMANMin<float, float, double> && !acceptedByGMANMin<int, int, long>);
static_assert(!acceptedByGMANMax<float, float, double> && !acceptedByGMANMax<int, int, long>);
static_assert(!acceptedByGMANMin<float, float, float, double> && !acceptedByGMANMin<int, int, int, long>);
static_assert(!acceptedByGMANMax<float, float, float, double> && !acceptedByGMANMax<int, int, int, long>);

static_assert(dropsNaNInEveryPosition<float, 3>());
static_assert(dropsNaNInEveryPosition<float, 4>());
static_assert(dropsNaNInEveryPosition<double, 3>());
static_assert(dropsNaNInEveryPosition<double, 4>());
static_assert(ordersEveryPermutation(ascendingFrom<float, 3>(1.5f, 1.0f)));
static_assert(ordersEveryPermutation(ascendingFrom<float, 4>(1.5f, 1.0f)));
static_assert(ordersEveryPermutation(ascendingFrom<double, 3>(1.5, 1.0)));
static_assert(ordersEveryPermutation(ascendingFrom<double, 4>(1.5, 1.0)));
static_assert(ordersEveryPermutation(ascendingFrom<int, 3>(-7, 4)));
static_assert(ordersEveryPermutation(ascendingFrom<int, 4>(-7, 4)));
static_assert(repeatsReturnThatValue<float>() && repeatsReturnThatValue<double>() && repeatsReturnThatValue<int>());

static_assert(dropsNaN<float>());
static_assert(dropsNaN<double>());
static_assert(ordersNumbers<float>());
static_assert(ordersNumbers<double>());

template <class T> void checkFloating(std::string const& type) {
  const auto nan = std::numeric_limits<T>::quiet_NaN();
  const auto low = static_cast<T>(1.5);
  const auto high = static_cast<T>(2.5);

  check(GMANMax(nan, high) == high, type + ": GMANMax(NaN, t) == t");
  check(GMANMax(high, nan) == high, type + ": GMANMax(t, NaN) == t");
  check(GMANMin(nan, high) == high, type + ": GMANMin(NaN, t) == t");
  check(GMANMin(high, nan) == high, type + ": GMANMin(t, NaN) == t");
  check(std::isnan(GMANMax(nan, nan)), type + ": GMANMax(NaN, NaN) is NaN");
  check(std::isnan(GMANMin(nan, nan)), type + ": GMANMin(NaN, NaN) is NaN");

  check(GMANClamp(nan, low, high) == low, type + ": GMANClamp(NaN, lo, hi) == lo");
  check(GMANClamp(high, nan, low) == low, type + ": GMANClamp(t, NaN, hi) == hi");
  check(GMANClamp(low, low, nan) == low, type + ": GMANClamp(t, lo, NaN) == lo, the NaN bound drops");
  check(GMANClamp(static_cast<T>(0), static_cast<T>(0), static_cast<T>(1)) == static_cast<T>(0) &&
            GMANClamp(nan, static_cast<T>(0), static_cast<T>(1)) == static_cast<T>(0),
        type + ": a NaN channel clamped to [0, 1] is 0");

  check(GMANMax(low, high) == high && GMANMax(high, low) == high,
        type + ": GMANMax returns the larger operand either way round");
  check(GMANMin(low, high) == low && GMANMin(high, low) == low,
        type + ": GMANMin returns the smaller operand either way round");
  check(GMANMax(high, high) == high && GMANMin(high, high) == high, type + ": equal operands return that value");
  check(GMANClamp(static_cast<T>(0), low, high) == low && GMANClamp(static_cast<T>(3), low, high) == high &&
            GMANClamp(static_cast<T>(2), low, high) == static_cast<T>(2),
        type + ": GMANClamp bounds an ordinary value");
  check(dropsNaN<T>() && ordersNumbers<T>(), type + ": the run-time path agrees with the constant-expression path");
}

template <class T> void checkNaNPositions(std::string const& type) {
  check(dropsNaNInEveryPosition<T, 3>(), type + ": three operands: a NaN in any set of positions drops");
  check(dropsNaNInEveryPosition<T, 4>(), type + ": four operands: a NaN in any set of positions drops");
}

template <class T> void checkOperandOrder(std::string const& type, T first, T step) {
  check(ordersEveryPermutation(ascendingFrom<T, 3>(first, step)),
        type + ": three operands return the least and the greatest in any order");
  check(ordersEveryPermutation(ascendingFrom<T, 4>(first, step)),
        type + ": four operands return the least and the greatest in any order");
  check(repeatsReturnThatValue<T>(), type + ": repeated operands return that value");
}

template <class T> void checkStandard(std::string const& type, std::vector<T> const& values) {
  auto minMax = true;
  for (auto const a : values) {
    for (auto const b : values) {
      minMax = minMax && GMANMin(a, b) == std::min(a, b) && GMANMax(a, b) == std::max(a, b);
    }
  }
  check(minMax, type + ": GMANMin and GMANMax equal std::min and std::max");

  auto clamp = true;
  for (auto const lo : values) {
    for (auto const hi : values) {
      if (hi < lo) {
        continue;
      }
      for (auto const v : values) {
        clamp = clamp && GMANClamp(v, lo, hi) == std::clamp(v, lo, hi);
      }
    }
  }
  check(clamp, type + ": GMANClamp equals std::clamp");
}

void checkWideIntegers() {
  constexpr auto base = std::int64_t{1} << 53;
  check(GMANMax(base + 2, base + 3) == base + 3, "int64_t: GMANMax(2^53 + 2, 2^53 + 3) is exact");
  check(GMANMax(base + 3, base + 2) == base + 3, "int64_t: GMANMax(2^53 + 3, 2^53 + 2) is exact");
  check(GMANMin(base + 1, base + 2) == base + 1, "int64_t: GMANMin(2^53 + 1, 2^53 + 2) is exact");
  check(GMANMin(base + 2, base + 1) == base + 1, "int64_t: GMANMin(2^53 + 2, 2^53 + 1) is exact");
  check(GMANClamp(base + 3, base + 1, base + 2) == base + 2, "int64_t: GMANClamp is exact beyond 2^53");
}

template <class T> void expectEqual(std::string const& call, T actual, T expected) {
  check(actual == expected, std::format("{}: expected {}, got {}", call, expected, actual));
}

template <class T> void expectNaN(std::string const& call, T actual) {
  check(std::isnan(actual), std::format("{}: expected NaN, got {}", call, actual));
}

template <class T> void checkInfinities(std::string const& type) {
  const auto inf = std::numeric_limits<T>::infinity();
  const auto nan = std::numeric_limits<T>::quiet_NaN();
  const auto zero = T{0};
  const auto one = T{1};

  expectEqual(type + ": GMANMax(-inf, 1)", GMANMax(-inf, one), one);
  expectEqual(type + ": GMANMax(1, -inf)", GMANMax(one, -inf), one);
  expectEqual(type + ": GMANMax(inf, 1)", GMANMax(inf, one), inf);
  expectEqual(type + ": GMANMax(1, inf)", GMANMax(one, inf), inf);
  expectEqual(type + ": GMANMax(-inf, -inf)", GMANMax(-inf, -inf), -inf);
  expectEqual(type + ": GMANMin(inf, 1)", GMANMin(inf, one), one);
  expectEqual(type + ": GMANMin(1, inf)", GMANMin(one, inf), one);
  expectEqual(type + ": GMANMin(-inf, 1)", GMANMin(-inf, one), -inf);
  expectEqual(type + ": GMANMin(1, -inf)", GMANMin(one, -inf), -inf);
  expectEqual(type + ": GMANMin(inf, inf)", GMANMin(inf, inf), inf);

  expectEqual(type + ": GMANMax(NaN, -inf)", GMANMax(nan, -inf), -inf);
  expectEqual(type + ": GMANMax(-inf, NaN)", GMANMax(-inf, nan), -inf);
  expectEqual(type + ": GMANMin(NaN, inf)", GMANMin(nan, inf), inf);
  expectEqual(type + ": GMANMin(inf, NaN)", GMANMin(inf, nan), inf);

  expectEqual(type + ": GMANClamp(inf, 0, 1)", GMANClamp(inf, zero, one), one);
  expectEqual(type + ": GMANClamp(-inf, 0, 1)", GMANClamp(-inf, zero, one), zero);
  expectEqual(type + ": GMANClamp(inf, -inf, inf)", GMANClamp(inf, -inf, inf), inf);
  expectEqual(type + ": GMANClamp(-inf, -inf, inf)", GMANClamp(-inf, -inf, inf), -inf);
  expectEqual(type + ": GMANClamp(5, -inf, 1)", GMANClamp(static_cast<T>(5), -inf, one), one);
  expectEqual(type + ": GMANClamp(-5, 0, inf)", GMANClamp(static_cast<T>(-5), zero, inf), zero);
  expectEqual(type + ": GMANClamp(0.5, -inf, inf)", GMANClamp(static_cast<T>(0.5), -inf, inf), static_cast<T>(0.5));
  expectEqual(type + ": GMANClamp(NaN, -inf, inf)", GMANClamp(nan, -inf, inf), -inf);
}

template <class T> void checkNaNBounds(std::string const& type) {
  const auto inf = std::numeric_limits<T>::infinity();
  const auto nan = std::numeric_limits<T>::quiet_NaN();
  const auto zero = T{0};
  const auto one = T{1};
  const auto half = static_cast<T>(0.5);

  expectEqual(type + ": GMANClamp(0.5, NaN, NaN)", GMANClamp(half, nan, nan), half);
  expectEqual(type + ": GMANClamp(inf, NaN, NaN)", GMANClamp(inf, nan, nan), inf);
  expectEqual(type + ": GMANClamp(-inf, NaN, NaN)", GMANClamp(-inf, nan, nan), -inf);
  expectNaN(type + ": GMANClamp(NaN, NaN, NaN)", GMANClamp(nan, nan, nan));
  expectEqual(type + ": GMANClamp(NaN, 0, NaN)", GMANClamp(nan, zero, nan), zero);
  expectEqual(type + ": GMANClamp(NaN, NaN, 1)", GMANClamp(nan, nan, one), one);
  expectEqual(type + ": GMANClamp(0.5, NaN, 1)", GMANClamp(half, nan, one), half);
  expectEqual(type + ": GMANClamp(2, NaN, 1)", GMANClamp(static_cast<T>(2), nan, one), one);
  expectEqual(type + ": GMANClamp(0.5, 0, NaN)", GMANClamp(half, zero, nan), half);
  expectEqual(type + ": GMANClamp(-1, 0, NaN)", GMANClamp(static_cast<T>(-1), zero, nan), zero);
}

template <class T> void observeSignedZeros(std::string const& type) {
  const auto negative = -T{0};
  const auto positive = T{0};
  std::printf("unspecified: %s GMANMin(-0, 0) -> %s\n", type.c_str(),
              std::format("{}", GMANMin(negative, positive)).c_str());
  std::printf("unspecified: %s GMANMin(0, -0) -> %s\n", type.c_str(),
              std::format("{}", GMANMin(positive, negative)).c_str());
  std::printf("unspecified: %s GMANMax(-0, 0) -> %s\n", type.c_str(),
              std::format("{}", GMANMax(negative, positive)).c_str());
  std::printf("unspecified: %s GMANMax(0, -0) -> %s\n", type.c_str(),
              std::format("{}", GMANMax(positive, negative)).c_str());
}

} // namespace

static_assert(GMANRadians(0.0f) == 0.0f);
static_assert(GMANDegrees(0.0f) == 0.0f);
static_assert(GMANSign(-2.0f) == -1.0f);
static_assert(GMANMin(1.0f, 2.0f) == 1.0f);
static_assert(GMANMax(1.0f, 2.0f) == 2.0f);
static_assert(GMANClamp(3.0f, 0.0f, 1.0f) == 1.0f);
static_assert(GMANMix(2.0f, 4.0f, 0.5f) == 3.0f);
static_assert(GMANMin(1, 2) == 1);
static_assert(GMANMax(1, 2) == 2);
static_assert(GMANClamp(3, 0, 1) == 1);

int main() {
  checkFloating<float>("float");
  checkFloating<double>("double");
  checkStandard<int>("int", {-7, -1, 0, 1, 7});
  checkStandard<unsigned>("unsigned", {0u, 1u, 7u, 4000000000u});
  checkStandard<std::int64_t>("int64_t", {-(std::int64_t{1} << 53) - 1, -3, 0, 3, (std::int64_t{1} << 53) + 1,
                                          (std::int64_t{1} << 53) + 2, (std::int64_t{1} << 53) + 3});
  checkWideIntegers();
  checkNaNPositions<float>("float");
  checkNaNPositions<double>("double");
  checkOperandOrder<float>("float", 1.5f, 1.0f);
  checkOperandOrder<double>("double", 1.5, 1.0);
  checkOperandOrder<int>("int", -7, 4);
  checkOperandOrder<unsigned>("unsigned", 0u, 1300000000u);
  checkOperandOrder<std::int64_t>("int64_t", (std::int64_t{1} << 53) + 1, 1);
  checkInfinities<float>("float");
  checkInfinities<double>("double");
  checkNaNBounds<float>("float");
  checkNaNBounds<double>("double");
  observeSignedZeros<float>("float");
  observeSignedZeros<double>("double");
  return checkSummary("GMANMin, GMANMax and GMANClamp drop a NaN operand and follow the standard library elsewhere");
}
