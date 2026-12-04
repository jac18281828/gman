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
 * gman::planeSide answers the exact sign of ((b - a) x (c - a)) . (p - a). The
 * oracle scales each coordinate to an integer and takes the determinant in
 * two's complement arithmetic, as wide as the exponent spread of the inputs
 * needs, sharing no code with the predicate. It stops the run for a spread
 * beyond its 2304 bits, and is checked against 64-bit integer determinants and
 * against axis-aligned determinants of the widest spread first.
 *
 * Each family of cases compares planeSide with the oracle, and with the naive
 * determinant in WideReal. The tilted planes, grids, scaled planes, wide spans
 * and random points are lattices of floats and doubles exactly in a plane or
 * one step off it, grids around a plane where the naive determinant misreads
 * the sign, planes with an axis scaled by a power of two, planes through
 * points whose differences are not exact, and random mantissas at a wide range
 * of exponents. The others pin the classes of input a caller can reach:
 *    float rows: integer rows of determinant -2 to 2 with entries to 2^21 on a
 *       2^-20 lattice, and a case of comparable magnitude, where the naive
 *       determinant errs and the exact path decides a nonzero sign;
 *    near infinity: floats from 2^64 up, one axis or each with its own
 *       exponent, every corner of the cube of side 2 FLT_MAX and of one step
 *       below it, and points at FLT_MAX, whose differences overflow float;
 *    near zero: subnormal floats, magnitudes below 2^-100, and points at the
 *       smallest normal and its neighbours;
 *    exponent spread: exponents 2^130 to 2^253 apart across one case's
 *       coordinates, and offsets of a few steps from points of 22 bits;
 *    signed zeros: each zero coordinate as +0 or -0, the family asserted to
 *       hold a -0;
 *    singular cases: coincident points, collinear a, b and c with p anywhere,
 *       p at each vertex, and p on each edge and its extension, all exactly 0;
 *    the filter threshold: steps of p along a plane that put the filter's
 *       estimate within a factor of two of its bound, on either side, counted
 *       by the path that decides them, and a case whose estimate has the wrong
 *       sign at twice the unit roundoff times the permanent;
 *    non-finite coordinates: each of the twelve, alone and in pairs, as NaN,
 *       +infinity and -infinity, which answer 0;
 *    full range: random floats over every exponent and near-coplanar points
 *       made by rounding a plane point to float, at one magnitude and among the
 *       subnormals;
 *    the exact window of doubles, every coordinate zero or a multiple of
 *       2^-358 and below 2^339: lattices at its top, at its bottom and with a
 *       different scale per axis, coplanar, one step off the plane, of small
 *       determinant and at the largest entries, and single coordinates at the
 *       window's edges, which agree with the oracle.
 * Beyond the window, single coordinates past either edge, and near-coplanar
 * doubles of magnitude 2^-350 to 2^-330, answer 0 in every ordering of a, b, c
 * and p, as does a plane through doubles whose products underflow and one
 * whose filter overflows.
 *
 * Properties of the exact sign hold with no oracle. Each case answers its
 * ordering's parity times the sign in each of the 24 orderings of a, b, c and
 * p, the opposite sign when every coordinate or one axis is negated, the same
 * sign when every coordinate or one axis is scaled by a power of two, and the
 * same sign when it is translated by a vector that keeps every coordinate
 * exact, while every value stays in the window. A family of near-coplanar
 * doubles across the window is checked by these properties alone. Every family
 * holds negative coordinates.
 *
 * The families are seeded, so a run is deterministic. A mismatch prints its
 * family, seed, case index and inputs as hexadecimal floats. An optional first
 * argument is a case count: each family runs that count divided by 20000 times
 * its cases, which is how a soak is run.
 */

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanplaneside.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "seededgenerator.h"

namespace {

using gman::WideReal;
using seededgenerator::Generator;
using Point = gman::Vector<WideReal>;
using Coordinates = std::array<WideReal, 3>;
using Lattice = std::array<std::int64_t, 3>;

constexpr int kDigits = std::numeric_limits<WideReal>::digits;
constexpr int kFloatDigits = std::numeric_limits<float>::digits;
constexpr std::size_t kMaxLimbs = 72;
constexpr unsigned kLimbBits = 32;
constexpr WideReal kLatticeBase = 0.5;
constexpr WideReal kFineUnit = std::numeric_limits<WideReal>::epsilon() / 2;
constexpr WideReal kFloatUnit = std::numeric_limits<float>::epsilon();
constexpr WideReal kGridSpacing = 1.0 / 64;
constexpr std::int64_t kFineReach = std::int64_t{1} << 26;
constexpr std::int64_t kFloatReach = std::int64_t{1} << 12;
constexpr std::size_t kReportedMismatches = 4;
constexpr WideReal kWindowLimit = 0x1p339;
constexpr WideReal kWindowUnit = 0x1p-358;
constexpr std::int64_t kFullMantissa = (std::int64_t{1} << kDigits) - 1;
constexpr int kTopExponent = 286;
constexpr int kBottomExponent = -358;
constexpr int kFloatHighExponent = 104;
constexpr int kFloatLowExponent = -149;
constexpr std::size_t kDefaultCases = 20000;
constexpr WideReal kFilterBound = (7.0 + 56.0 * kFineUnit) * kFineUnit;
constexpr std::array<int, 3> kShifts = {-37, 3, 41};

using Integer = std::array<std::uint32_t, kMaxLimbs>;
using IntegerPoint = std::array<Integer, 3>;

struct Scale {
  int bias;
  std::size_t limbs;
};

Integer negate(Integer value, std::size_t limbs) {
  auto carry = std::uint64_t{1};
  for (auto i = std::size_t{0}; i < limbs; ++i) {
    const auto total = std::uint64_t{static_cast<std::uint32_t>(~value[i])} + carry;
    value[i] = static_cast<std::uint32_t>(total);
    carry = total >> kLimbBits;
  }
  return value;
}

Integer add(Integer const& a, Integer const& b, std::size_t limbs) {
  auto result = Integer{};
  auto carry = std::uint64_t{0};
  for (auto i = std::size_t{0}; i < limbs; ++i) {
    const auto total = std::uint64_t{a[i]} + b[i] + carry;
    result[i] = static_cast<std::uint32_t>(total);
    carry = total >> kLimbBits;
  }
  return result;
}

Integer subtract(Integer const& a, Integer const& b, std::size_t limbs) { return add(a, negate(b, limbs), limbs); }

Integer multiply(Integer const& a, Integer const& b, std::size_t limbs) {
  auto result = Integer{};
  for (auto i = std::size_t{0}; i < limbs; ++i) {
    auto carry = std::uint64_t{0};
    for (auto j = std::size_t{0}; i + j < limbs; ++j) {
      const auto total = std::uint64_t{a[i]} * b[j] + result[i + j] + carry;
      result[i + j] = static_cast<std::uint32_t>(total);
      carry = total >> kLimbBits;
    }
  }
  return result;
}

int signOf(Integer const& value, std::size_t limbs) {
  if ((value[limbs - 1] >> (kLimbBits - 1)) != 0) {
    return -1;
  }
  const auto used = value.begin() + static_cast<std::ptrdiff_t>(limbs);
  if (std::any_of(value.begin(), used, [](std::uint32_t limb) { return limb != 0; })) {
    return 1;
  }
  return 0;
}

Integer scaledInteger(WideReal x, Scale const& scale) {
  if (x == 0) {
    return Integer{};
  }
  auto exponent = 0;
  const auto fraction = std::frexp(std::fabs(x), &exponent);
  const auto mantissa = static_cast<std::uint64_t>(std::ldexp(fraction, kDigits));
  const auto shift = exponent - kDigits + scale.bias;
  auto magnitude = Integer{};
  for (auto bit = 0; bit < kDigits; ++bit) {
    if (((mantissa >> bit) & 1U) != 0) {
      const auto position = static_cast<std::size_t>(shift + bit);
      magnitude[position / kLimbBits] |= std::uint32_t{1} << (position % kLimbBits);
    }
  }
  if (x < 0) {
    return negate(magnitude, scale.limbs);
  }
  return magnitude;
}

Coordinates coordinatesOf(Point const& p) { return {p.getX(), p.getY(), p.getZ()}; }

Scale scaleOf(std::array<Point, 4> const& points) {
  auto lowest = std::numeric_limits<int>::max();
  auto highest = std::numeric_limits<int>::min();
  for (auto const& point : points) {
    for (const auto x : coordinatesOf(point)) {
      if (x != 0) {
        auto exponent = 0;
        std::frexp(x, &exponent);
        lowest = std::min(lowest, exponent);
        highest = std::max(highest, exponent);
      }
    }
  }
  if (highest < lowest) {
    return {0, 1};
  }
  const auto bits = 3 * (highest - lowest + kDigits + 2) + 2;
  return {kDigits - lowest, static_cast<std::size_t>((bits + kLimbBits - 1) / kLimbBits)};
}

bool oracleFits(std::array<Point, 4> const& points) { return scaleOf(points).limbs <= kMaxLimbs; }

IntegerPoint scaledPoint(Point const& p, Scale const& scale) {
  return {scaledInteger(p.getX(), scale), scaledInteger(p.getY(), scale), scaledInteger(p.getZ(), scale)};
}

IntegerPoint offsetBetween(IntegerPoint const& to, IntegerPoint const& from, std::size_t limbs) {
  return {subtract(to[0], from[0], limbs), subtract(to[1], from[1], limbs), subtract(to[2], from[2], limbs)};
}

Integer crossComponent(Integer const& p, Integer const& q, Integer const& r, Integer const& s, std::size_t limbs) {
  return subtract(multiply(p, q, limbs), multiply(r, s, limbs), limbs);
}

int oracleSide(Point const& a, Point const& b, Point const& c, Point const& p) {
  const auto scale = scaleOf({a, b, c, p});
  const auto limbs = scale.limbs;
  if (limbs > kMaxLimbs) {
    std::printf("FAIL: oracle: the exponent spread of an input needs %zu limbs and the oracle holds %zu\n", limbs,
                kMaxLimbs);
    std::abort();
  }
  const auto origin = scaledPoint(a, scale);
  const auto u = offsetBetween(scaledPoint(b, scale), origin, limbs);
  const auto v = offsetBetween(scaledPoint(c, scale), origin, limbs);
  const auto w = offsetBetween(scaledPoint(p, scale), origin, limbs);
  const auto cx = crossComponent(u[1], v[2], u[2], v[1], limbs);
  const auto cy = crossComponent(u[2], v[0], u[0], v[2], limbs);
  const auto cz = crossComponent(u[0], v[1], u[1], v[0], limbs);
  return signOf(add(add(multiply(cx, w[0], limbs), multiply(cy, w[1], limbs), limbs), multiply(cz, w[2], limbs), limbs),
                limbs);
}

int naiveSide(Point const& a, Point const& b, Point const& c, Point const& p) {
  const auto ux = b.getX() - a.getX();
  const auto uy = b.getY() - a.getY();
  const auto uz = b.getZ() - a.getZ();
  const auto vx = c.getX() - a.getX();
  const auto vy = c.getY() - a.getY();
  const auto vz = c.getZ() - a.getZ();
  const auto cx = uy * vz - uz * vy;
  const auto cy = uz * vx - ux * vz;
  const auto cz = ux * vy - uy * vx;
  const auto determinant = cx * (p.getX() - a.getX()) + cy * (p.getY() - a.getY()) + cz * (p.getZ() - a.getZ());
  if (determinant > 0) {
    return 1;
  }
  if (determinant < 0) {
    return -1;
  }
  return 0;
}

struct Budget {
  std::size_t multiplier;

  std::size_t of(std::size_t base) const { return base * multiplier; }
};

struct Quad {
  Point a;
  Point b;
  Point c;
  Point p;
};

struct FilterReading {
  WideReal determinant;
  WideReal permanent;

  bool decides() const { return std::fabs(determinant) > kFilterBound * permanent; }

  WideReal ratio() const {
    if (permanent == 0) {
      return 0;
    }
    return std::fabs(determinant) / (kFilterBound * permanent);
  }
};

FilterReading filterReading(Quad const& q) {
  const auto ux = q.b.getX() - q.a.getX();
  const auto uy = q.b.getY() - q.a.getY();
  const auto uz = q.b.getZ() - q.a.getZ();
  const auto vx = q.c.getX() - q.a.getX();
  const auto vy = q.c.getY() - q.a.getY();
  const auto vz = q.c.getZ() - q.a.getZ();
  const auto wx = q.p.getX() - q.a.getX();
  const auto wy = q.p.getY() - q.a.getY();
  const auto wz = q.p.getZ() - q.a.getZ();
  const auto vxwy = vx * wy;
  const auto wxvy = wx * vy;
  const auto wxuy = wx * uy;
  const auto uxwy = ux * wy;
  const auto uxvy = ux * vy;
  const auto vxuy = vx * uy;
  return {uz * (vxwy - wxvy) + vz * (wxuy - uxwy) + wz * (uxvy - vxuy),
          (std::fabs(vxwy) + std::fabs(wxvy)) * std::fabs(uz) + (std::fabs(wxuy) + std::fabs(uxwy)) * std::fabs(vz) +
              (std::fabs(uxvy) + std::fabs(vxuy)) * std::fabs(wz)};
}

struct Tally {
  std::string name;
  std::uint64_t seed;
  std::size_t cases = 0;
  std::size_t zeroCases = 0;
  std::size_t wrong = 0;
  std::size_t inconsistent = 0;
  std::size_t naiveWrong = 0;
  std::size_t naiveWrongAtZero = 0;
  std::size_t scaleDisagrees = 0;
  std::size_t builtWrong = 0;
  std::size_t filterDecided = 0;
  std::size_t exactDecided = 0;
  std::size_t exactNonzero = 0;
  std::size_t belowBound = 0;
  std::size_t aboveBound = 0;
  std::size_t scalingsChecked = 0;
  std::size_t translationsChecked = 0;
  std::size_t negativeCoordinates = 0;
  std::size_t negativeZeros = 0;
  std::size_t reported = 0;
};

void printPoint(char const* label, Point const& p) {
  std::printf("    %s = (%a, %a, %a)\n", label, p.getX(), p.getY(), p.getZ());
}

void reportMismatch(Tally& tally, Quad const& q, std::string const& what, int expected, int actual) {
  if (tally.reported++ >= kReportedMismatches) {
    return;
  }
  std::printf("  MISMATCH %s, seed %llu, case %zu, %s: expected %d, planeSide %d\n", tally.name.c_str(),
              static_cast<unsigned long long>(tally.seed), tally.cases, what.c_str(), expected, actual);
  printPoint("a", q.a);
  printPoint("b", q.b);
  printPoint("c", q.c);
  printPoint("p", q.p);
}

int parityOf(std::array<std::size_t, 4> const& order) {
  auto inversions = 0;
  for (auto i = std::size_t{0}; i < order.size(); ++i) {
    for (auto j = i + 1; j < order.size(); ++j) {
      inversions += order[i] > order[j] ? 1 : 0;
    }
  }
  return inversions % 2 == 0 ? 1 : -1;
}

void checkOrderings(Tally& tally, Quad const& q, int sign) {
  const auto points = std::array<Point, 4>{q.a, q.b, q.c, q.p};
  auto order = std::array<std::size_t, 4>{0, 1, 2, 3};
  do {
    const auto expected = parityOf(order) * sign;
    const auto answer = gman::planeSide(points[order[0]], points[order[1]], points[order[2]], points[order[3]]);
    if (answer != expected) {
      ++tally.inconsistent;
      reportMismatch(tally, q,
                     "ordering " + std::to_string(order[0]) + std::to_string(order[1]) + std::to_string(order[2]) +
                         std::to_string(order[3]),
                     expected, answer);
    }
  } while (std::next_permutation(order.begin(), order.end()));
}

Point reflected(Point const& p, std::array<bool, 3> const& flip) {
  const auto at = [&](std::size_t axis) {
    if (flip[axis]) {
      return -coordinatesOf(p)[axis];
    }
    return coordinatesOf(p)[axis];
  };
  return Point(at(0), at(1), at(2));
}

void checkReflections(Tally& tally, Quad const& q, int sign) {
  for (auto const& flip : {std::array<bool, 3>{true, true, true}, std::array<bool, 3>{true, false, false},
                           std::array<bool, 3>{false, true, false}, std::array<bool, 3>{false, false, true}}) {
    const auto answer =
        gman::planeSide(reflected(q.a, flip), reflected(q.b, flip), reflected(q.c, flip), reflected(q.p, flip));
    if (answer != -sign) {
      ++tally.inconsistent;
      reportMismatch(tally, q, "reflection", -sign, answer);
    }
  }
}

bool inWindow(WideReal x) {
  const auto magnitude = std::fabs(x);
  return magnitude < kWindowLimit && std::fmod(magnitude, kWindowUnit) == 0.0;
}

int lowestBit(WideReal x) {
  auto exponent = 0;
  const auto fraction = std::frexp(std::fabs(x), &exponent);
  const auto mantissa = static_cast<std::uint64_t>(std::ldexp(fraction, kDigits));
  return exponent - kDigits + std::countr_zero(mantissa);
}

bool exactSum(WideReal x, WideReal t) {
  const auto sum = x + t;
  const auto addend = sum - x;
  return (x - (sum - addend)) + (t - addend) == 0;
}

std::array<Point, 4> pointsOf(Quad const& q) { return {q.a, q.b, q.c, q.p}; }

Quad quadOf(std::array<Point, 4> const& points) { return {points[0], points[1], points[2], points[3]}; }

std::optional<Quad> scaledByPowers(Quad const& q, std::array<int, 3> const& shifts) {
  auto points = pointsOf(q);
  for (auto& point : points) {
    auto coordinates = coordinatesOf(point);
    for (auto axis = std::size_t{0}; axis < 3; ++axis) {
      const auto scaled = std::ldexp(coordinates[axis], shifts[axis]);
      if (!inWindow(scaled) || std::ldexp(scaled, -shifts[axis]) != coordinates[axis]) {
        return std::nullopt;
      }
      coordinates[axis] = scaled;
    }
    point = Point(coordinates[0], coordinates[1], coordinates[2]);
  }
  return quadOf(points);
}

std::optional<Quad> translatedBy(Quad const& q, Coordinates const& t) {
  auto points = pointsOf(q);
  for (auto& point : points) {
    auto coordinates = coordinatesOf(point);
    for (auto axis = std::size_t{0}; axis < 3; ++axis) {
      if (!exactSum(coordinates[axis], t[axis]) || !inWindow(coordinates[axis] + t[axis])) {
        return std::nullopt;
      }
      coordinates[axis] += t[axis];
    }
    point = Point(coordinates[0], coordinates[1], coordinates[2]);
  }
  return quadOf(points);
}

void checkKept(Tally& tally, Quad const& q, std::optional<Quad> const& moved, int sign, std::size_t& counter,
               std::string const& what) {
  if (!moved) {
    return;
  }
  ++counter;
  const auto answer = gman::planeSide(moved->a, moved->b, moved->c, moved->p);
  if (answer != sign) {
    ++tally.inconsistent;
    reportMismatch(tally, q, what, sign, answer);
  }
}

void checkScalings(Tally& tally, Quad const& q, int sign) {
  for (const auto shift : kShifts) {
    checkKept(tally, q, scaledByPowers(q, {shift, shift, shift}), sign, tally.scalingsChecked,
              "scaling every coordinate by 2^" + std::to_string(shift));
    for (auto axis = std::size_t{0}; axis < 3; ++axis) {
      auto shifts = std::array<int, 3>{0, 0, 0};
      shifts[axis] = shift;
      checkKept(tally, q, scaledByPowers(q, shifts), sign, tally.scalingsChecked,
                "scaling axis " + std::to_string(axis) + " by 2^" + std::to_string(shift));
    }
  }
}

void checkTranslations(Tally& tally, Quad const& q, int sign) {
  const auto points = pointsOf(q);
  auto step = Coordinates{};
  auto toOrigin = Coordinates{};
  for (auto axis = std::size_t{0}; axis < 3; ++axis) {
    auto lowest = std::numeric_limits<int>::max();
    for (auto const& point : points) {
      const auto x = coordinatesOf(point)[axis];
      if (x != 0) {
        lowest = std::min(lowest, lowestBit(x));
      }
    }
    step[axis] = 1;
    if (lowest != std::numeric_limits<int>::max()) {
      step[axis] = std::ldexp(WideReal{1}, lowest + 2);
    }
    toOrigin[axis] = -coordinatesOf(q.a)[axis];
  }
  const auto opposite = Coordinates{-step[0], -step[1], -step[2]};
  for (auto const& t : {toOrigin, step, opposite}) {
    checkKept(tally, q, translatedBy(q, t), sign, tally.translationsChecked,
              "a translation that keeps every value exact");
  }
}

bool hasNegativeCoordinate(Quad const& q) {
  return std::ranges::any_of(pointsOf(q), [](Point const& point) {
    return std::ranges::any_of(coordinatesOf(point), [](WideReal x) { return x < 0; });
  });
}

bool hasNegativeZero(Quad const& q) {
  return std::ranges::any_of(pointsOf(q), [](Point const& point) {
    return std::ranges::any_of(coordinatesOf(point), [](WideReal x) { return x == 0 && std::signbit(x); });
  });
}

void checkProperties(Tally& tally, Quad const& q, int sign) {
  checkOrderings(tally, q, sign);
  checkReflections(tally, q, sign);
  checkScalings(tally, q, sign);
  checkTranslations(tally, q, sign);
}

int record(Tally& tally, Quad const& q) {
  ++tally.cases;
  const auto expected = oracleSide(q.a, q.b, q.c, q.p);
  const auto actual = gman::planeSide(q.a, q.b, q.c, q.p);
  const auto naive = naiveSide(q.a, q.b, q.c, q.p);
  const auto reading = filterReading(q);
  tally.zeroCases += expected == 0 ? 1 : 0;
  tally.naiveWrong += naive != expected ? 1 : 0;
  tally.naiveWrongAtZero += (naive != 0 && expected == 0) ? 1 : 0;
  tally.filterDecided += reading.decides() ? 1 : 0;
  tally.exactDecided += reading.decides() ? 0 : 1;
  tally.exactNonzero += (!reading.decides() && expected != 0) ? 1 : 0;
  tally.belowBound += (reading.ratio() >= 0.5 && reading.ratio() <= 1) ? 1 : 0;
  tally.aboveBound += (reading.ratio() > 1 && reading.ratio() <= 2) ? 1 : 0;
  tally.negativeCoordinates += hasNegativeCoordinate(q) ? 1 : 0;
  tally.negativeZeros += hasNegativeZero(q) ? 1 : 0;
  if (actual != expected) {
    ++tally.wrong;
    reportMismatch(tally, q, "against the oracle", expected, actual);
  }
  checkProperties(tally, q, actual);
  return expected;
}

void recordBuilt(Tally& tally, Quad const& q, int built) {
  const auto expected = record(tally, q);
  if (expected != built) {
    ++tally.builtWrong;
    reportMismatch(tally, q, "the sign the construction gives", built, expected);
  }
}

void recordProperties(Tally& tally, Quad const& q) {
  ++tally.cases;
  tally.negativeCoordinates += hasNegativeCoordinate(q) ? 1 : 0;
  checkProperties(tally, q, gman::planeSide(q.a, q.b, q.c, q.p));
}

void recordRefused(Tally& tally, Quad const& q) {
  ++tally.cases;
  tally.negativeCoordinates += hasNegativeCoordinate(q) ? 1 : 0;
  const auto actual = gman::planeSide(q.a, q.b, q.c, q.p);
  if (actual != 0) {
    ++tally.wrong;
    reportMismatch(tally, q, "outside the window", 0, actual);
  }
  checkOrderings(tally, q, 0);
}

Point steppedAlong(Point const& p, std::size_t axis, WideReal direction) {
  auto coordinates = coordinatesOf(p);
  if (coordinates[axis] == 0) {
    coordinates[axis] = direction * kFineUnit;
  } else {
    coordinates[axis] = std::nextafter(coordinates[axis], direction * std::numeric_limits<WideReal>::infinity());
  }
  return Point(coordinates[0], coordinates[1], coordinates[2]);
}

Quad randomlyReflected(Quad const& q, Generator& generator) {
  const auto flip =
      std::array<bool, 3>{generator.integer(0, 1) == 0, generator.integer(0, 1) == 0, generator.integer(0, 1) == 0};
  return {reflected(q.a, flip), reflected(q.b, flip), reflected(q.c, flip), reflected(q.p, flip)};
}

void recordWithNeighbours(Tally& tally, Quad const& q) {
  record(tally, q);
  for (auto axis = std::size_t{0}; axis < 3; ++axis) {
    for (const auto direction : {WideReal{-1}, WideReal{1}}) {
      record(tally, {q.a, q.b, q.c, steppedAlong(q.p, axis, direction)});
    }
  }
}

Point latticePoint(Lattice const& k, WideReal unit) {
  return Point(kLatticeBase + static_cast<WideReal>(k[0]) * unit, kLatticeBase + static_cast<WideReal>(k[1]) * unit,
               kLatticeBase + static_cast<WideReal>(k[2]) * unit);
}

Lattice combined(Lattice const& origin, Lattice const& u, std::int64_t s, Lattice const& v, std::int64_t t) {
  return {origin[0] + s * u[0] + t * v[0], origin[1] + s * u[1] + t * v[1], origin[2] + s * u[2] + t * v[2]};
}

Lattice drawLattice(Generator& generator, std::int64_t reach) {
  return {generator.integer(-reach, reach), generator.integer(-reach, reach), generator.integer(-reach, reach)};
}

Quad coplanarLatticeQuad(Generator& generator, WideReal unit, std::int64_t reach) {
  const auto origin = drawLattice(generator, reach);
  const auto u = drawLattice(generator, reach);
  const auto v = drawLattice(generator, reach);
  const auto s = generator.integer(-4, 4);
  const auto t = generator.integer(-4, 4);
  return {latticePoint(origin, unit), latticePoint(combined(origin, u, 1, v, 0), unit),
          latticePoint(combined(origin, u, 0, v, 1), unit), latticePoint(combined(origin, u, s, v, t), unit)};
}

Point scaledAxes(Point const& p, std::array<int, 3> const& exponents) {
  return Point(std::ldexp(p.getX(), exponents[0]), std::ldexp(p.getY(), exponents[1]),
               std::ldexp(p.getZ(), exponents[2]));
}

Quad scaledAxes(Quad const& q, std::array<int, 3> const& exponents) {
  return {scaledAxes(q.a, exponents), scaledAxes(q.b, exponents), scaledAxes(q.c, exponents),
          scaledAxes(q.p, exponents)};
}

Quad gridQuad(Generator& generator, Lattice const& offset) {
  const auto u = drawLattice(generator, 12);
  const auto v = drawLattice(generator, 12);
  const auto s = static_cast<WideReal>(generator.integer(1, 7)) / 8;
  const auto t = static_cast<WideReal>(generator.integer(1, 7)) / 8;
  const auto at = [&](Lattice const& k, WideReal fs, WideReal ft, std::size_t axis) {
    const auto ua = static_cast<WideReal>(u[axis]) * kGridSpacing;
    const auto va = static_cast<WideReal>(v[axis]) * kGridSpacing;
    return kLatticeBase + fs * ua + ft * va + static_cast<WideReal>(k[axis]) * kFineUnit;
  };
  const auto none = Lattice{0, 0, 0};
  const auto a = Point(kLatticeBase, kLatticeBase, kLatticeBase);
  const auto b = Point(at(none, 1, 0, 0), at(none, 1, 0, 1), at(none, 1, 0, 2));
  const auto c = Point(at(none, 0, 1, 0), at(none, 0, 1, 1), at(none, 0, 1, 2));
  const auto p = Point(at(offset, s, t, 0), at(offset, s, t, 1), at(offset, s, t, 2));
  return {a, b, c, p};
}

Quad wideSpanQuad(Generator& generator) {
  const auto draw = [&generator](std::int64_t low, std::int64_t high) {
    return static_cast<WideReal>(generator.integer(low, high));
  };
  const auto exponent = static_cast<int>(generator.integer(kDigits + 1, kDigits + 30));
  const auto granule = exponent - (kDigits - 3);
  const auto big = std::ldexp(WideReal{1}, exponent);
  const auto ax = static_cast<WideReal>(2 * generator.integer(0, 3) + 1);
  const auto ay = draw(-8, 8);
  const auto az = draw(-8, 8);
  const auto uy = draw(-20, 20);
  const auto uz = draw(-20, 20);
  const auto vx = std::ldexp(draw(-512, 512), granule);
  const auto vy = draw(-20, 20);
  const auto vz = draw(-20, 20);
  const auto t = draw(-4, 4);
  const auto towardB = generator.integer(0, 1) == 0;
  const auto b = Point(big, ay + uy, az + uz);
  const auto c = Point(ax + vx, ay + vy, az + vz);
  const auto px = (towardB ? big : ax) + t * vx;
  const auto py = ay + (towardB ? uy : 0) + t * vy;
  const auto pz = az + (towardB ? uz : 0) + t * vz;
  return {Point(ax, ay, az), b, c, Point(px, py, pz)};
}

WideReal randomValue(Generator& generator, int mantissaBits, int lowExponent, int highExponent) {
  const auto mantissa = generator.integer(std::int64_t{1} << (mantissaBits - 1), (std::int64_t{1} << mantissaBits) - 1);
  const auto exponent = static_cast<int>(generator.integer(lowExponent, highExponent));
  const auto magnitude = std::ldexp(static_cast<WideReal>(mantissa), exponent - mantissaBits);
  if (generator.integer(0, 1) == 0) {
    return -magnitude;
  }
  return magnitude;
}

Point randomPoint(Generator& generator, int mantissaBits, int lowExponent, int highExponent) {
  const auto x = randomValue(generator, mantissaBits, lowExponent, highExponent);
  const auto y = randomValue(generator, mantissaBits, lowExponent, highExponent);
  const auto z = randomValue(generator, mantissaBits, lowExponent, highExponent);
  return Point(x, y, z);
}

void reportFamily(Tally const& tally) {
  std::printf("  %s: %zu cases, %zu exactly 0; planeSide wrong %zu, naive determinant wrong %zu (%zu nonzero at an "
              "exact 0); the filter decides %zu, the exact path %zu (%zu nonzero)\n",
              tally.name.c_str(), tally.cases, tally.zeroCases, tally.wrong, tally.naiveWrong, tally.naiveWrongAtZero,
              tally.filterDecided, tally.exactDecided, tally.exactNonzero);
  check(tally.wrong == 0, tally.name + ": planeSide answers what the exact oracle does, or 0 where it must");
  check(tally.inconsistent == 0,
        tally.name +
            ": each ordering, reflection, scaling and exact translation of a case answers as its properties say");
  check(tally.builtWrong == 0, tally.name + ": the oracle gives the sign the construction of each case gives");
}

std::int64_t integerDeterminant(std::array<Lattice, 4> const& k) {
  const auto at = [&k](std::size_t point, std::size_t axis) { return k[point][axis] - k[0][axis]; };
  const auto cx = at(1, 1) * at(2, 2) - at(1, 2) * at(2, 1);
  const auto cy = at(1, 2) * at(2, 0) - at(1, 0) * at(2, 2);
  const auto cz = at(1, 0) * at(2, 1) - at(1, 1) * at(2, 0);
  return cx * at(3, 0) + cy * at(3, 1) + cz * at(3, 2);
}

void testOracle() {
  auto generator = Generator(1);
  auto disagreements = std::size_t{0};
  auto signs = std::array<std::size_t, 3>{};
  for (auto i = 0; i < 2000; ++i) {
    const auto k = std::array<Lattice, 4>{drawLattice(generator, 9), drawLattice(generator, 9),
                                          drawLattice(generator, 9), drawLattice(generator, 9)};
    const auto determinant = integerDeterminant(k);
    auto expected = 0;
    if (determinant > 0) {
      expected = 1;
    }
    if (determinant < 0) {
      expected = -1;
    }
    const auto point = [&k](std::size_t index) {
      return Point(static_cast<WideReal>(k[index][0]), static_cast<WideReal>(k[index][1]),
                   static_cast<WideReal>(k[index][2]));
    };
    disagreements += oracleSide(point(0), point(1), point(2), point(3)) != expected ? 1 : 0;
    ++signs[static_cast<std::size_t>(expected + 1)];
  }
  std::printf("  oracle: %zu negative, %zu zero, %zu positive, %zu disagreements\n", signs[0], signs[1], signs[2],
              disagreements);
  check(disagreements == 0, "oracle: agrees with 64-bit integer determinants");
  check(signs[0] > 0 && signs[1] > 0 && signs[2] > 0, "oracle: the integer cases include every sign");
}

struct CapacityReading {
  std::size_t cases = 0;
  std::size_t disagreements = 0;
  bool allFit = true;
};

void readCapacityCases(CapacityReading& reading, Coordinates const& signs, WideReal top, WideReal bottom) {
  const auto origin = Point(0, 0, 0);
  const auto expected = signs[0] * signs[1] * signs[2] > 0 ? 1 : -1;
  for (auto const& magnitudes :
       {Coordinates{top, bottom, bottom}, Coordinates{bottom, top, bottom}, Coordinates{bottom, bottom, top},
        Coordinates{top, top, bottom}, Coordinates{top, bottom, top}, Coordinates{bottom, top, top}}) {
    const auto b = Point(signs[0] * magnitudes[0], 0, 0);
    const auto c = Point(0, signs[1] * magnitudes[1], 0);
    const auto p = Point(0, 0, signs[2] * magnitudes[2]);
    reading.allFit = reading.allFit && oracleFits({origin, b, c, p});
    reading.disagreements += oracleSide(origin, b, c, p) != expected ? 1 : 0;
    ++reading.cases;
  }
}

void testOracleCapacity() {
  const auto top = std::nextafter(std::ldexp(WideReal{1}, 339), WideReal{0});
  const auto bottom = std::ldexp(WideReal{1}, -358);
  const auto origin = Point(0, 0, 0);
  auto reading = CapacityReading{};
  for (const auto sx : {WideReal{-1}, WideReal{1}}) {
    for (const auto sy : {WideReal{-1}, WideReal{1}}) {
      for (const auto sz : {WideReal{-1}, WideReal{1}}) {
        readCapacityCases(reading, {sx, sy, sz}, top, bottom);
      }
    }
  }
  std::printf("  oracle at the widest spread: %zu cases, %zu disagreements\n", reading.cases, reading.disagreements);
  check(reading.allFit, "oracle: the widest spread the window holds fits");
  check(reading.disagreements == 0, "oracle: an axis-aligned determinant of the widest spread has its product's sign");
  const auto huge = std::ldexp(WideReal{1}, 1000);
  const auto tiny = std::ldexp(WideReal{1}, -1000);
  check(!oracleFits({origin, Point(huge, 0, 0), Point(0, tiny, 0), Point(0, 0, 1)}),
        "oracle: a spread beyond its capacity does not fit");
}

Quad underflowingPlane() {
  const auto tiny = std::ldexp(WideReal{1}, -537);
  return {Point(0, 0, 0), Point(1.25 * tiny, tiny, -std::ldexp(WideReal{1}, -476)), Point(0.75 * tiny, tiny, 0),
          Point(0, std::ldexp(WideReal{1}, 537), std::ldexp(WideReal{1}, 600))};
}

void testKnownCases() {
  const auto origin = Point(0, 0, 0);
  const auto ex = Point(1, 0, 0);
  const auto ey = Point(0, 1, 0);
  check(gman::planeSide(origin, ex, ey, Point(0, 0, 1)) == 1, "the side the winding faces answers +1");
  check(gman::planeSide(origin, ex, ey, Point(0, 0, -1)) == -1, "the far side answers -1");
  check(gman::planeSide(origin, ex, ey, Point(0.3, 0.4, 0)) == 0, "a point in the plane answers 0");
  check(gman::planeSide(origin, ex, ey, ex) == 0, "a vertex answers 0");

  const auto v0 = Point(0, 0, 0);
  const auto v1 = Point(0.25, 0.25, 1);
  const auto v2 = Point(0, 0.5, -1);
  const auto inPlane = Point(0.0625, 0.1875, 0);
  check(gman::planeSide(v0, v1, v2, inPlane) == 0, "tilted triangle: a point inside it in its plane answers 0");
  check(gman::planeSide(v0, v2, v1, inPlane) == 0, "tilted triangle, reversed: a point in its plane answers 0");
  check(gman::planeSide(v0, v1, v2, v1) == 0, "tilted triangle: its own vertex answers 0");
  check(gman::planeSide(v0, v1, v2, Point(0.0625, 0.1875, 0.001)) == 1,
        "tilted triangle: a point above its plane answers +1");
  check(gman::planeSide(v0, v1, v2, Point(0.0625, 0.1875, -0.001)) == -1,
        "tilted triangle: a point below its plane answers -1");
  check(gman::planeSide(v0, v2, v1, Point(0.0625, 0.1875, 0.001)) == -1,
        "tilted triangle, reversed: a point above the plane answers -1");

  const auto far = Point(3, 5, -7);
  check(gman::planeSide(origin, ex, Point(2, 0, 0), far) == 0, "collinear a, b, c answer 0 for any point");
  check(gman::planeSide(far, far, far, far) == 0, "four equal points answer 0");
  check(gman::planeSide(origin, ex, ey, origin) == 0, "p equal to a answers 0");

  const auto underflowing = underflowingPlane();
  check(gman::planeSide(underflowing.a, underflowing.b, underflowing.c, underflowing.p) == 0,
        "a plane through doubles whose products underflow answers 0, not the sign the underflow leaves");

  const auto nan = std::numeric_limits<WideReal>::quiet_NaN();
  const auto infinity = std::numeric_limits<WideReal>::infinity();
  check(gman::planeSide(origin, ex, ey, Point(nan, 0, 1)) == 0, "a NaN coordinate answers 0");
  check(gman::planeSide(origin, ex, ey, Point(0, 0, infinity)) == 0, "an infinite coordinate answers 0");
  check(gman::planeSide(Point(0, -infinity, 0), ex, ey, Point(0, 0, 1)) == 0, "an infinite vertex answers 0");
}

Tally testLatticePlanes(WideReal unit, std::int64_t reach, std::uint64_t seed, std::string const& name, Budget budget) {
  auto generator = Generator(seed);
  auto tally = Tally{name, seed};
  for (auto i = std::size_t{0}; i < budget.of(250); ++i) {
    recordWithNeighbours(tally, randomlyReflected(coplanarLatticeQuad(generator, unit, reach), generator));
  }
  reportFamily(tally);
  return tally;
}

void recordGridAroundPlane(Tally& tally, Generator& generator) {
  for (auto i = std::int64_t{-3}; i <= 3; ++i) {
    for (auto j = std::int64_t{-3}; j <= 3; ++j) {
      for (auto k = std::int64_t{-3}; k <= 3; ++k) {
        record(tally, randomlyReflected(gridQuad(generator, {i, j, k}), generator));
      }
    }
  }
}

Tally testGrids(Budget budget) {
  auto generator = Generator(4);
  auto tally = Tally{"grids around a point of a tilted plane", 4};
  for (auto plane = std::size_t{0}; plane < budget.of(4); ++plane) {
    recordGridAroundPlane(tally, generator);
  }
  reportFamily(tally);
  return tally;
}

Tally testScaledPlanes(WideReal unit, std::int64_t reach, std::uint64_t seed, std::string const& name, Budget budget) {
  auto generator = Generator(seed);
  auto tally = Tally{name, seed};
  for (auto i = std::size_t{0}; i < budget.of(100); ++i) {
    const auto quad = coplanarLatticeQuad(generator, unit, reach);
    const auto exponents =
        std::array<int, 3>{static_cast<int>(generator.integer(-60, 60)), static_cast<int>(generator.integer(-60, 60)),
                           static_cast<int>(generator.integer(-60, 60))};
    const auto scaled = scaledAxes(quad, exponents);
    const auto before = oracleSide(quad.a, quad.b, quad.c, quad.p);
    const auto after = oracleSide(scaled.a, scaled.b, scaled.c, scaled.p);
    tally.scaleDisagrees += before != after ? 1 : 0;
    recordWithNeighbours(tally, randomlyReflected(scaled, generator));
  }
  reportFamily(tally);
  check(tally.scaleDisagrees == 0, name + ": scaling an axis by a power of two keeps the oracle's sign");
  return tally;
}

Tally testWideSpans(Budget budget) {
  auto generator = Generator(7);
  auto tally = Tally{"planes through points a difference of which is not exact", 7};
  for (auto i = std::size_t{0}; i < budget.of(250); ++i) {
    recordWithNeighbours(tally, wideSpanQuad(generator));
  }
  reportFamily(tally);
  return tally;
}

Tally testRandomPoints(int mantissaBits, std::uint64_t seed, std::string const& name, Budget budget) {
  auto generator = Generator(seed);
  auto tally = Tally{name, seed};
  for (auto i = std::size_t{0}; i < budget.of(1200); ++i) {
    const auto a = randomPoint(generator, mantissaBits, -30, 30);
    const auto b = randomPoint(generator, mantissaBits, -30, 30);
    const auto c = randomPoint(generator, mantissaBits, -30, 30);
    const auto p = randomPoint(generator, mantissaBits, -30, 30);
    record(tally, {a, b, c, p});
    record(tally, {a, b, c, a});
    record(tally, {a, b, a, p});
  }
  reportFamily(tally);
  return tally;
}

using Exponents = std::array<int, 3>;
using LatticeQuad = std::array<Lattice, 4>;
using Rows = std::array<Lattice, 3>;

Point scaledLattice(Lattice const& k, Exponents const& e) {
  return Point(std::ldexp(static_cast<WideReal>(k[0]), e[0]), std::ldexp(static_cast<WideReal>(k[1]), e[1]),
               std::ldexp(static_cast<WideReal>(k[2]), e[2]));
}

Quad scaledQuad(LatticeQuad const& k, Exponents const& e) {
  return {scaledLattice(k[0], e), scaledLattice(k[1], e), scaledLattice(k[2], e), scaledLattice(k[3], e)};
}

LatticeQuad coplanarLattice(Generator& generator, std::int64_t reach, std::int64_t entryReach) {
  const auto a = drawLattice(generator, reach);
  const auto u = drawLattice(generator, entryReach);
  const auto v = drawLattice(generator, entryReach);
  const auto s = generator.integer(-3, 3);
  const auto t = generator.integer(-3, 3);
  return {a, combined(a, u, 1, v, 0), combined(a, u, 0, v, 1), combined(a, u, s, v, t)};
}

std::int64_t largestEntry(Rows const& rows) {
  auto largest = std::int64_t{0};
  for (auto const& row : rows) {
    for (const auto entry : row) {
      largest = std::max(largest, entry < 0 ? -entry : entry);
    }
  }
  return largest;
}

Rows smallDeterminantRows(Generator& generator, std::int64_t reach, std::int64_t determinant) {
  auto rows = Rows{Lattice{1, 0, 0}, Lattice{0, 1, 0}, Lattice{0, 0, determinant}};
  for (auto step = 0; step < 400; ++step) {
    const auto from = static_cast<std::size_t>(generator.integer(0, 2));
    const auto to = static_cast<std::size_t>(generator.integer(0, 2));
    const auto multiple = generator.integer(-3, 3);
    const auto byRow = generator.integer(0, 1) == 0;
    auto candidate = rows;
    for (auto other = std::size_t{0}; other < 3 && from != to; ++other) {
      if (byRow) {
        candidate[to][other] += multiple * rows[from][other];
      } else {
        candidate[other][to] += multiple * rows[other][from];
      }
    }
    if (largestEntry(candidate) <= reach) {
      rows = candidate;
    }
  }
  return rows;
}

LatticeQuad rowsQuad(Lattice const& a, Rows const& rows) {
  return {a, combined(a, rows[0], 1, rows[0], 0), combined(a, rows[1], 1, rows[1], 0),
          combined(a, rows[2], 1, rows[2], 0)};
}

LatticeQuad steppedLattice(LatticeQuad k, std::size_t axis, std::int64_t direction) {
  k[3][axis] += direction;
  return k;
}

std::int64_t extremeEntry(Generator& generator, int digits) {
  const auto lowest = std::int64_t{1} << (digits - 1);
  const auto full = (std::int64_t{1} << digits) - 1;
  const auto choices = std::array<std::int64_t, 8>{0, 1, 2, lowest, lowest + 1, full - 1, full, 3};
  const auto value = choices[static_cast<std::size_t>(generator.integer(0, 7))];
  return generator.integer(0, 1) == 0 ? -value : value;
}

LatticeQuad extremeLattice(Generator& generator, int digits) {
  const auto point = [&generator, digits]() {
    return Lattice{extremeEntry(generator, digits), extremeEntry(generator, digits), extremeEntry(generator, digits)};
  };
  return {point(), point(), point(), point()};
}

void recordWithLatticeNeighbours(Tally& tally, LatticeQuad const& k, Exponents const& e) {
  record(tally, scaledQuad(k, e));
  for (auto axis = std::size_t{0}; axis < 3; ++axis) {
    for (const auto direction : {std::int64_t{-1}, std::int64_t{1}}) {
      record(tally, scaledQuad(steppedLattice(k, axis, direction), e));
    }
  }
}

Exponents mixedExponents(Generator& generator) {
  constexpr auto choices = std::array<int, 8>{kBottomExponent, -300, -200, -100, 0, 100, 200, kTopExponent};
  const auto pick = [&generator, &choices]() { return choices[static_cast<std::size_t>(generator.integer(0, 7))]; };
  return {pick(), pick(), pick()};
}

Tally testWindowScale(std::string const& name, std::uint64_t seed, std::size_t cases,
                      std::optional<Exponents> const& fixed) {
  constexpr auto reach = std::int64_t{1} << 50;
  auto generator = Generator(seed);
  auto tally = Tally{name, seed};
  for (auto i = std::size_t{0}; i < cases; ++i) {
    auto exponents = Exponents{};
    if (fixed) {
      exponents = *fixed;
    } else {
      exponents = mixedExponents(generator);
    }
    recordWithLatticeNeighbours(tally, coplanarLattice(generator, reach, reach / 8), exponents);
    const auto rows = smallDeterminantRows(generator, reach / 8, generator.integer(-2, 2));
    record(tally, scaledQuad(rowsQuad(drawLattice(generator, reach), rows), exponents));
    record(tally, scaledQuad(extremeLattice(generator, kDigits), exponents));
  }
  reportFamily(tally);
  return tally;
}

Quad withCoordinate(Quad const& q, std::size_t index, WideReal value) {
  auto points = std::array<Point, 4>{q.a, q.b, q.c, q.p};
  auto coordinates = coordinatesOf(points[index / 3]);
  coordinates[index % 3] = value;
  points[index / 3] = Point(coordinates[0], coordinates[1], coordinates[2]);
  return {points[0], points[1], points[2], points[3]};
}

std::vector<Quad> windowBases(Generator& generator) {
  const auto unit = LatticeQuad{Lattice{0, 0, 0}, Lattice{1, 0, 0}, Lattice{0, 2, 0}, Lattice{0, 0, 3}};
  auto bases = std::vector<Quad>();
  for (const auto exponent : {kBottomExponent, 0, kTopExponent}) {
    bases.push_back(scaledQuad(unit, {exponent, exponent, exponent}));
  }
  for (auto i = 0; i < 3; ++i) {
    bases.push_back(scaledQuad(coplanarLattice(generator, 1000, 100), {0, 0, 0}));
  }
  return bases;
}

Tally testWindowEdgesInside() {
  auto generator = Generator(21);
  auto tally = Tally{"coordinates at the window's edges, inside it", 21};
  const auto top = std::nextafter(kWindowLimit, WideReal{0});
  const auto bottom = kWindowUnit;
  const auto edges = std::array<WideReal, 9>{top,
                                             top / 2,
                                             std::ldexp(WideReal{1}, 338),
                                             std::ldexp(top, -100),
                                             bottom,
                                             3 * bottom,
                                             std::ldexp(static_cast<WideReal>((std::int64_t{1} << 52) - 1), -358),
                                             std::ldexp(WideReal{1}, -306),
                                             std::ldexp(kFullMantissa, -358)};
  for (auto const& base : windowBases(generator)) {
    for (const auto edge : edges) {
      for (auto index = std::size_t{0}; index < 12; ++index) {
        record(tally, withCoordinate(base, index, edge));
        record(tally, withCoordinate(base, index, -edge));
      }
    }
  }
  reportFamily(tally);
  return tally;
}

Tally testBeyondWindow() {
  auto generator = Generator(22);
  auto tally = Tally{"coordinates beyond the window's edges", 22};
  const auto beyond = std::array<WideReal, 15>{kWindowLimit,
                                               std::nextafter(kWindowLimit, std::numeric_limits<WideReal>::infinity()),
                                               1.5 * kWindowLimit,
                                               2 * kWindowLimit,
                                               std::ldexp(WideReal{1}, 500),
                                               1.0e160,
                                               std::numeric_limits<WideReal>::max(),
                                               kWindowUnit / 2,
                                               3 * kWindowUnit / 2,
                                               kWindowUnit + std::ldexp(WideReal{1}, -410),
                                               std::nextafter(std::ldexp(WideReal{1}, -306), WideReal{0}),
                                               std::ldexp(WideReal{1}, -400),
                                               std::ldexp(WideReal{1}, -537),
                                               std::numeric_limits<WideReal>::min(),
                                               std::numeric_limits<WideReal>::denorm_min()};
  for (auto const& base : windowBases(generator)) {
    for (const auto value : beyond) {
      for (auto index = std::size_t{0}; index < 12; ++index) {
        recordRefused(tally, withCoordinate(base, index, value));
        recordRefused(tally, withCoordinate(base, index, -value));
      }
    }
  }
  recordRefused(tally, underflowingPlane());
  recordRefused(tally, {Point(1.0e160, 1.0e160, 1.0e160), Point(0, 0, 0), Point(1, 0, 0), Point(0, 1, 0)});
  reportFamily(tally);
  return tally;
}

Tally testUnderflowRegion(Budget budget) {
  auto generator = Generator(23);
  auto tally = Tally{"near-coplanar doubles of magnitude 2^-350 to 2^-330", 23};
  for (auto i = std::size_t{0}; i < budget.of(800); ++i) {
    const auto a = randomPoint(generator, kDigits, -350, -330);
    const auto b = randomPoint(generator, kDigits, -350, -330);
    const auto c = randomPoint(generator, kDigits, -350, -330);
    const auto s = static_cast<WideReal>(generator.integer(-8, 8)) / 4;
    const auto t = static_cast<WideReal>(generator.integer(-8, 8)) / 4;
    const auto along = [&](std::size_t axis) {
      const auto aa = coordinatesOf(a)[axis];
      return aa + s * (coordinatesOf(b)[axis] - aa) + t * (coordinatesOf(c)[axis] - aa);
    };
    recordRefused(tally, {a, b, c, Point(along(0), along(1), along(2))});
  }
  reportFamily(tally);
  return tally;
}

Exponents sameExponents(int exponent) { return {exponent, exponent, exponent}; }

Exponents randomExponents(Generator& generator, int low, int high) {
  const auto pick = [&]() { return static_cast<int>(generator.integer(low, high)); };
  return {pick(), pick(), pick()};
}

Exponents spreadExponents(Generator& generator, int spread) {
  const auto low = static_cast<int>(generator.integer(kFloatLowExponent, kFloatHighExponent - spread));
  const auto high = static_cast<int>(generator.integer(low + spread, kFloatHighExponent));
  auto exponents = Exponents{low, high, static_cast<int>(generator.integer(low, high))};
  std::swap(exponents[static_cast<std::size_t>(generator.integer(0, 2))], exponents[0]);
  std::swap(exponents[static_cast<std::size_t>(generator.integer(1, 2))], exponents[1]);
  return exponents;
}

void negateAxis(LatticeQuad& k, Rows& rows, std::size_t axis) {
  for (auto& point : k) {
    point[axis] = -point[axis];
  }
  for (auto& row : rows) {
    row[axis] = -row[axis];
  }
}

void recordRows(Tally& tally, Generator& generator, Exponents const& exponents, std::int64_t reach) {
  const auto determinant = generator.integer(-2, 2);
  auto rows = smallDeterminantRows(generator, reach, determinant);
  auto k = rowsQuad(drawLattice(generator, reach), rows);
  auto built = 0;
  if (determinant > 0) {
    built = 1;
  }
  if (determinant < 0) {
    built = -1;
  }
  for (auto axis = std::size_t{0}; axis < 3; ++axis) {
    if (generator.integer(0, 1) == 0) {
      negateAxis(k, rows, axis);
      built = -built;
    }
  }
  recordBuilt(tally, scaledQuad(rowsQuad(k[0], rows), exponents), built);
}

Tally testFloatRows(Budget budget) {
  constexpr auto reach = std::int64_t{1} << 21;
  auto generator = Generator(30);
  auto tally = Tally{"float rows of small determinant, entries to 2^21, on a 2^-20 lattice", 30};
  for (auto i = std::size_t{0}; i < budget.of(1200); ++i) {
    recordRows(tally, generator, sameExponents(-20), reach);
  }
  reportFamily(tally);
  return tally;
}

Tally testFloatScale(std::string const& name, std::uint64_t seed, std::size_t count, int low, int high, bool perAxis,
                     int spread) {
  constexpr auto reach = std::int64_t{1} << 21;
  auto generator = Generator(seed);
  auto tally = Tally{name, seed};
  for (auto i = std::size_t{0}; i < count; ++i) {
    auto exponents = sameExponents(static_cast<int>(generator.integer(low, high)));
    if (spread > 0) {
      exponents = spreadExponents(generator, spread);
    } else if (perAxis) {
      exponents = randomExponents(generator, low, high);
    }
    recordWithLatticeNeighbours(tally, coplanarLattice(generator, reach, reach / 4), exponents);
    recordRows(tally, generator, exponents, reach);
    record(tally, scaledQuad(extremeLattice(generator, kFloatDigits), exponents));
  }
  reportFamily(tally);
  return tally;
}

Tally testClusters(Budget budget) {
  constexpr auto reach = std::int64_t{1} << 22;
  auto generator = Generator(31);
  auto tally = Tally{"tiny offsets from huge points", 31};
  for (auto i = std::size_t{0}; i < budget.of(150); ++i) {
    const auto exponents = randomExponents(generator, kFloatLowExponent, kFloatHighExponent);
    recordWithLatticeNeighbours(tally, coplanarLattice(generator, reach, 6), exponents);
    recordRows(tally, generator, exponents, 6);
  }
  reportFamily(tally);
  return tally;
}

std::vector<WideReal> floatCornerValues(std::vector<WideReal> const& magnitudes) {
  auto values = std::vector<WideReal>{0};
  for (const auto magnitude : magnitudes) {
    values.push_back(magnitude);
    values.push_back(-magnitude);
  }
  return values;
}

Tally testCorners(std::string const& name, std::uint64_t seed, std::vector<WideReal> const& magnitudes,
                  std::size_t cases) {
  const auto values = floatCornerValues(magnitudes);
  auto generator = Generator(seed);
  auto tally = Tally{name, seed};
  const auto draw = [&]() {
    const auto pick = [&]() { return values[static_cast<std::size_t>(generator.integer(0, std::ssize(values) - 1))]; };
    const auto x = pick();
    const auto y = pick();
    const auto z = pick();
    return Point(x, y, z);
  };
  for (auto i = std::size_t{0}; i < cases; ++i) {
    const auto a = draw();
    const auto b = draw();
    const auto c = draw();
    record(tally, {a, b, c, draw()});
  }
  reportFamily(tally);
  return tally;
}

std::vector<Point> cubeCorners(WideReal magnitude) {
  auto corners = std::vector<Point>();
  for (const auto sx : {-1, 1}) {
    for (const auto sy : {-1, 1}) {
      for (const auto sz : {-1, 1}) {
        corners.emplace_back(sx * magnitude, sy * magnitude, sz * magnitude);
      }
    }
  }
  return corners;
}

void recordEachCornerAsP(Tally& tally, std::vector<Point> const& corners, Point const& a, Point const& b,
                         Point const& c) {
  for (auto const& p : corners) {
    record(tally, {a, b, c, p});
  }
}

Tally testCubeCorners(WideReal magnitude, std::uint64_t seed, std::string const& name) {
  auto tally = Tally{name, seed};
  const auto corners = cubeCorners(magnitude);
  for (auto const& a : corners) {
    for (auto const& b : corners) {
      for (auto const& c : corners) {
        recordEachCornerAsP(tally, corners, a, b, c);
      }
    }
  }
  reportFamily(tally);
  return tally;
}

Quad withNegativeZeros(Quad const& q, Generator& generator) {
  auto points = pointsOf(q);
  for (auto& point : points) {
    auto coordinates = coordinatesOf(point);
    for (auto& x : coordinates) {
      x = (x == 0 && generator.integer(0, 1) == 0) ? -0.0 : x;
    }
    point = Point(coordinates[0], coordinates[1], coordinates[2]);
  }
  return quadOf(points);
}

Tally testSignedZeros(Budget budget) {
  auto generator = Generator(32);
  auto tally = Tally{"signed zeros among coordinates of every magnitude", 32};
  for (auto i = std::size_t{0}; i < budget.of(200); ++i) {
    const auto entry = [&generator]() {
      if (generator.integer(0, 2) == 0) {
        return generator.integer(-2, 2);
      }
      return std::int64_t{0};
    };
    const auto point = [&entry]() { return Lattice{entry(), entry(), entry()}; };
    const auto k = LatticeQuad{point(), point(), point(), point()};
    const auto base = scaledQuad(k, randomExponents(generator, kFloatLowExponent, 100));
    record(tally, base);
    for (auto variant = 0; variant < 8; ++variant) {
      record(tally, withNegativeZeros(base, generator));
    }
  }
  reportFamily(tally);
  check(tally.negativeZeros > 0, tally.name + ": the family holds a negative zero");
  return tally;
}

Lattice affine(Lattice const& x, std::int64_t s, Lattice const& y) { return combined(x, y, s, x, -s); }

void recordSingular(Tally& tally, LatticeQuad const& k, Exponents const& exponents) {
  const auto built = [&](LatticeQuad const& q) { recordBuilt(tally, scaledQuad(q, exponents), 0); };
  auto const& a = k[0];
  auto const& b = k[1];
  auto const& c = k[2];
  auto const& p = k[3];
  built({a, a, c, p});
  built({a, b, a, p});
  built({a, b, b, p});
  built({a, b, c, a});
  built({a, b, c, b});
  built({a, b, c, c});
  built({a, a, a, a});
  for (const auto s : {std::int64_t{-2}, std::int64_t{0}, std::int64_t{2}, std::int64_t{3}}) {
    built({a, b, affine(a, s, b), p});
  }
  const auto vertices = std::array<Lattice, 3>{a, b, c};
  for (auto from = std::size_t{0}; from < 3; ++from) {
    const auto to = (from + 1) % 3;
    for (const auto s : {std::int64_t{-2}, std::int64_t{-1}, std::int64_t{2}, std::int64_t{3}}) {
      built({a, b, c, affine(vertices[from], s, vertices[to])});
    }
    auto doubled = vertices;
    doubled[to] = affine(vertices[from], 2, vertices[to]);
    built({doubled[0], doubled[1], doubled[2], affine(vertices[from], 1, vertices[to])});
  }
}

Tally testSingular(Budget budget) {
  auto generator = Generator(33);
  auto tally = Tally{"coincident, collinear and on-edge points", 33};
  constexpr auto reaches = std::array<std::int64_t, 3>{4, std::int64_t{1} << 10, std::int64_t{1} << 19};
  for (auto i = std::size_t{0}; i < budget.of(100); ++i) {
    const auto reach = reaches[i % reaches.size()];
    auto exponents = Exponents{};
    if (i % 2 == 0) {
      exponents = randomExponents(generator, kFloatLowExponent, 80);
    } else {
      exponents = sameExponents(static_cast<int>(generator.integer(kFloatLowExponent, 80)));
    }
    const auto k = LatticeQuad{drawLattice(generator, reach), drawLattice(generator, reach),
                               drawLattice(generator, reach), drawLattice(generator, reach)};
    recordSingular(tally, k, exponents);
  }
  reportFamily(tally);
  return tally;
}

void recordNearFilterBound(Tally& tally, LatticeQuad const& base, std::size_t axis, std::int64_t direction,
                           std::int64_t reach, Exponents const& exponents) {
  auto recorded = 0;
  for (auto step = std::int64_t{1}; step < reach && recorded < 3; step += std::max<std::int64_t>(1, step / 8)) {
    const auto quad = scaledQuad(steppedLattice(base, axis, direction * step), exponents);
    const auto ratio = filterReading(quad).ratio();
    if (ratio >= 0.5 && ratio <= 2) {
      record(tally, quad);
      ++recorded;
    }
  }
}

Tally testFilterThreshold(Budget budget) {
  auto generator = Generator(34);
  auto tally = Tally{"cases whose filter estimate lies within a factor of two of its bound", 34};
  for (auto i = std::size_t{0}; i < budget.of(200); ++i) {
    const auto floats = i % 2 == 0;
    const auto reach = std::int64_t{1} << (floats ? 21 : 50);
    const auto exponents = sameExponents(static_cast<int>(generator.integer(floats ? -100 : -300, floats ? 60 : 200)));
    const auto base = coplanarLattice(generator, reach, reach / 8);
    for (auto axis = std::size_t{0}; axis < 3; ++axis) {
      for (const auto direction : {std::int64_t{-1}, std::int64_t{1}}) {
        recordNearFilterBound(tally, base, axis, direction, reach, exponents);
      }
    }
  }
  reportFamily(tally);
  return tally;
}

Quad wrongAtTwoRoundoffsQuad() {
  return {Point(-0x1.28f68ba93bd9ap+25, -0x1.67e6ba774b6d7p+1, 0x1.e1eb63d391b3ep-2),
          Point(-0x1.08d1800301d81p+35, 0x1.101a49991d486p+37, -0x1.1d3c16f00667ap+39),
          Point(-0x1.5663f8a87fb2bp+10, -0x1.cd337d569a64bp+34, -0x1.161539042e02ap+3),
          Point(0x1.61caa9037d475p+35, -0x1.044056fd4ffccp+37, 0x1.7e5d6308aba49p+39)};
}

Quad wrongAtFourRoundoffsQuad() {
  return {Point(-0x1.ef4fc2cba2e1ep-24, 0x1.b26d802b20784p-20, -0x1.091834000007p-19),
          Point(0x1.0f5f882176198p-25, -0x1.5722465f14f6fp-23, 0x1.faa880000000ap-15),
          Point(-0x1.2075e350f8abp-18, -0x1.956ec8092766ap-21, 0x1.b29b39c927b9bp-21),
          Point(0x1.1d4e62dce9699p-18, 0x1.daec292610c6ep-20, 0x1.330d88546db0cp-14)};
}

Quad comparableFloatQuad() {
  return {Point(0.7700662612915039, 0.5622415542602539, -0.2217731475830078),
          Point(-0.5436162948608398, -0.22214508056640625, 0.716670036315918),
          Point(1.1655387878417969, 1.0946416854858398, -0.3867826461791992),
          Point(1.076399803161621, 0.7676324844360352, -0.4316892623901367)};
}

std::vector<Quad> nonFiniteBases(Generator& generator, Budget budget) {
  auto bases = std::vector<Quad>{{Point(0, 0, 0), Point(1, 0, 0), Point(0, 1, 0), Point(0, 0, 1)},
                                 wrongAtTwoRoundoffsQuad(),
                                 comparableFloatQuad()};
  for (auto i = std::size_t{0}; i < budget.of(4); ++i) {
    const auto coplanar = coplanarLattice(generator, std::int64_t{1} << 20, std::int64_t{1} << 18);
    bases.push_back(scaledQuad(coplanar, randomExponents(generator, kFloatLowExponent, 60)));
    const auto rows = smallDeterminantRows(generator, std::int64_t{1} << 21, generator.integer(-2, 2));
    bases.push_back(scaledQuad(rowsQuad(drawLattice(generator, std::int64_t{1} << 21), rows), sameExponents(-20)));
    const auto extremeFloat = extremeLattice(generator, kFloatDigits);
    bases.push_back(scaledQuad(extremeFloat, randomExponents(generator, kFloatLowExponent, kFloatHighExponent)));
    const auto extremeDouble = extremeLattice(generator, kDigits);
    bases.push_back(scaledQuad(extremeDouble, randomExponents(generator, kBottomExponent, kTopExponent)));
  }
  return bases;
}

void recordWithSecondNonFinite(Tally& tally, Quad const& single, std::size_t first,
                               std::array<WideReal, 3> const& values) {
  for (auto j = first + 1; j < 12; ++j) {
    for (const auto other : values) {
      recordRefused(tally, withCoordinate(single, j, other));
    }
  }
}

Tally testNonFinite(Budget budget) {
  auto generator = Generator(35);
  auto tally = Tally{"a coordinate that is NaN or infinite, alone and in pairs", 35};
  const auto bases = nonFiniteBases(generator, budget);
  const auto values =
      std::array<WideReal, 3>{std::numeric_limits<WideReal>::quiet_NaN(), std::numeric_limits<WideReal>::infinity(),
                              -std::numeric_limits<WideReal>::infinity()};
  for (auto const& base : bases) {
    for (auto i = std::size_t{0}; i < 12; ++i) {
      for (const auto value : values) {
        const auto single = withCoordinate(base, i, value);
        recordRefused(tally, single);
        recordWithSecondNonFinite(tally, single, i, values);
      }
    }
  }
  reportFamily(tally);
  return tally;
}

WideReal randomFloat(Generator& generator, std::int64_t lowField, std::int64_t highField) {
  const auto field = static_cast<std::uint32_t>(generator.integer(lowField, highField));
  const auto mantissa = static_cast<std::uint32_t>(generator.integer(0, (std::int64_t{1} << 23) - 1));
  const auto magnitude = std::bit_cast<float>((field << 23) | mantissa);
  return generator.integer(0, 1) == 0 ? -static_cast<WideReal>(magnitude) : static_cast<WideReal>(magnitude);
}

Point randomFloatPoint(Generator& generator, std::int64_t lowField, std::int64_t highField) {
  const auto x = randomFloat(generator, lowField, highField);
  const auto y = randomFloat(generator, lowField, highField);
  const auto z = randomFloat(generator, lowField, highField);
  return Point(x, y, z);
}

std::optional<Point> roundedPlanePoint(Generator& generator, Point const& a, Point const& b, Point const& c) {
  const auto s = static_cast<WideReal>(generator.integer(-8, 8)) / 4;
  const auto t = static_cast<WideReal>(generator.integer(-8, 8)) / 4;
  auto rounded = Coordinates{};
  for (auto axis = std::size_t{0}; axis < 3; ++axis) {
    const auto base = coordinatesOf(a)[axis];
    const auto exact = base + s * (coordinatesOf(b)[axis] - base) + t * (coordinatesOf(c)[axis] - base);
    rounded[axis] = static_cast<WideReal>(static_cast<float>(exact));
    if (!std::isfinite(rounded[axis])) {
      return std::nullopt;
    }
  }
  return Point(rounded[0], rounded[1], rounded[2]);
}

Tally testFullRange(Budget budget, int mode) {
  const auto names = std::array<std::string, 4>{
      "random float points over the whole range", "float points near a plane over the whole range",
      "float points near a plane at one magnitude", "float points near a plane among the subnormals"};
  auto generator = Generator(36 + static_cast<std::uint64_t>(mode));
  auto tally = Tally{names[static_cast<std::size_t>(mode)], 36 + static_cast<std::uint64_t>(mode)};
  for (auto i = std::size_t{0}; i < budget.of(1500); ++i) {
    auto low = std::int64_t{0};
    auto high = std::int64_t{254};
    if (mode == 2) {
      low = generator.integer(3, 250);
      high = low + 3;
    } else if (mode == 3) {
      high = 6;
    }
    const auto a = randomFloatPoint(generator, low, high);
    const auto b = randomFloatPoint(generator, low, high);
    const auto c = randomFloatPoint(generator, low, high);
    auto p = std::optional<Point>{};
    if (mode == 0) {
      p = randomFloatPoint(generator, low, high);
    } else {
      p = roundedPlanePoint(generator, a, b, c);
    }
    if (p) {
      record(tally, {a, b, c, *p});
    }
  }
  reportFamily(tally);
  return tally;
}

WideReal windowCoordinate(Generator& generator) {
  if (generator.integer(0, 9) == 0) {
    return WideReal{0};
  }
  return randomValue(generator, kDigits, -305, 339);
}

Tally testPropertyFuzz(Budget budget) {
  auto generator = Generator(40);
  auto tally = Tally{"near-coplanar doubles across the window, by properties alone", 40};
  for (auto i = std::size_t{0}; i < budget.of(2500); ++i) {
    const auto draw = [&generator]() {
      const auto x = windowCoordinate(generator);
      const auto y = windowCoordinate(generator);
      const auto z = windowCoordinate(generator);
      return Point(x, y, z);
    };
    const auto a = draw();
    const auto b = draw();
    const auto c = draw();
    const auto s = static_cast<WideReal>(generator.integer(-8, 8)) / 4;
    const auto t = static_cast<WideReal>(generator.integer(-8, 8)) / 4;
    const auto along = [&](std::size_t axis) {
      const auto base = coordinatesOf(a)[axis];
      return base + s * (coordinatesOf(b)[axis] - base) + t * (coordinatesOf(c)[axis] - base);
    };
    const auto p = Point(along(0), along(1), along(2));
    if (inWindow(p.getX()) && inWindow(p.getY()) && inWindow(p.getZ())) {
      recordProperties(tally, {a, b, c, p});
    }
  }
  reportFamily(tally);
  return tally;
}

void testHardCases() {
  const auto comparable = comparableFloatQuad();
  auto allFloats = true;
  for (auto const& point : pointsOf(comparable)) {
    for (const auto x : coordinatesOf(point)) {
      allFloats = allFloats && static_cast<WideReal>(static_cast<float>(x)) == x;
    }
  }
  check(allFloats, "comparable-magnitude case: every coordinate is a float");
  check(oracleSide(comparable.a, comparable.b, comparable.c, comparable.p) == -1 &&
            naiveSide(comparable.a, comparable.b, comparable.c, comparable.p) == 0 &&
            gman::planeSide(comparable.a, comparable.b, comparable.c, comparable.p) == -1,
        "float points of comparable magnitude: the exact sign is -1 where the naive determinant reads 0");

  const auto atTwo = wrongAtTwoRoundoffsQuad();
  const auto reading = filterReading(atTwo);
  const auto expected = oracleSide(atTwo.a, atTwo.b, atTwo.c, atTwo.p);
  std::printf("  comparable case: oracle %d, naive %d, planeSide %d\n",
              oracleSide(comparable.a, comparable.b, comparable.c, comparable.p),
              naiveSide(comparable.a, comparable.b, comparable.c, comparable.p),
              gman::planeSide(comparable.a, comparable.b, comparable.c, comparable.p));
  std::printf("  threshold case: oracle %d, estimate %a, permanent %a, estimate over unit roundoff times permanent %g, "
              "ratio to the bound %g\n",
              expected, reading.determinant, reading.permanent, reading.determinant / (kFineUnit * reading.permanent),
              reading.ratio());
  check(expected != 0 && (reading.determinant > 0) != (expected > 0),
        "filter threshold case: the filter's estimate has the wrong sign");
  check(
      std::fabs(reading.determinant) > 2 * kFineUnit * reading.permanent && !reading.decides(),
      "filter threshold case: the estimate lies above twice the unit roundoff times the permanent and below the bound");
  check(gman::planeSide(atTwo.a, atTwo.b, atTwo.c, atTwo.p) == expected,
        "filter threshold case: planeSide answers the exact sign");

  const auto engineered = wrongAtFourRoundoffsQuad();
  const auto engineeredReading = filterReading(engineered);
  const auto engineeredSign = oracleSide(engineered.a, engineered.b, engineered.c, engineered.p);
  std::printf("  threshold case: oracle %d, estimate over unit roundoff times permanent %g, ratio to the bound %g\n",
              engineeredSign, engineeredReading.determinant / (kFineUnit * engineeredReading.permanent),
              engineeredReading.ratio());
  check(engineeredSign != 0 && (engineeredReading.determinant > 0) != (engineeredSign > 0),
        "filter threshold case: the filter's estimate has the wrong sign");
  check(std::fabs(engineeredReading.determinant) > 4 * kFineUnit * engineeredReading.permanent &&
            !engineeredReading.decides(),
        "filter threshold case: the estimate lies above four times the unit roundoff times the permanent and below the "
        "bound");
  check(gman::planeSide(engineered.a, engineered.b, engineered.c, engineered.p) == engineeredSign,
        "filter threshold case: planeSide answers the exact sign");

  const auto negativeZero = -0.0;
  check(gman::planeSide(Point(negativeZero, negativeZero, negativeZero), Point(1, 0, 0), Point(0, 1, 0),
                        Point(negativeZero, negativeZero, 1)) == 1,
        "negative zeros as coordinates answer as zeros do");
}

Budget budgetFor(int argc, char** argv) {
  if (argc < 2) {
    return {1};
  }
  const auto cases = static_cast<std::size_t>(std::strtoull(argv[1], nullptr, 10));
  return {std::max<std::size_t>(1, cases / kDefaultCases)};
}

struct Families {
  std::vector<Tally> all;
  Tally grids;
  Tally floatRows;
  Tally threshold;
};

Families runFamilies(Budget budget) {
  auto all = std::vector<Tally>{};
  all.push_back(testLatticePlanes(kFineUnit, kFineReach, 2, "double lattice planes", budget));
  all.push_back(testLatticePlanes(kFloatUnit, kFloatReach, 3, "float lattice planes", budget));
  const auto grids = testGrids(budget);
  all.push_back(grids);
  all.push_back(testScaledPlanes(kFineUnit, kFineReach, 5, "scaled double lattice planes", budget));
  all.push_back(testScaledPlanes(kFloatUnit, kFloatReach, 6, "scaled float lattice planes", budget));
  all.push_back(testWideSpans(budget));
  all.push_back(testRandomPoints(kDigits, 8, "random double points", budget));
  all.push_back(testRandomPoints(kFloatDigits, 9, "random float points", budget));

  const auto floatRows = testFloatRows(budget);
  all.push_back(floatRows);
  all.push_back(testClusters(budget));
  all.push_back(
      testFloatScale("floats of magnitude 2^64 and up", 50, budget.of(160), 64, kFloatHighExponent, false, 0));
  all.push_back(testFloatScale("floats of magnitude 2^64 and up, an exponent per axis", 51, budget.of(160), 64,
                               kFloatHighExponent, true, 0));
  all.push_back(testFloatScale("subnormal floats and magnitudes below 2^-100", 52, budget.of(160), kFloatLowExponent,
                               -127, false, 0));
  all.push_back(testFloatScale("subnormal floats and magnitudes below 2^-100, an exponent per axis", 53, budget.of(160),
                               kFloatLowExponent, -127, true, 0));
  all.push_back(testFloatScale("exponent spreads from 2^130 across the float range", 54, budget.of(200),
                               kFloatLowExponent, kFloatHighExponent, true, 130));
  all.push_back(testFloatScale("exponent spreads of 2^200 and more", 55, budget.of(200), kFloatLowExponent,
                               kFloatHighExponent, true, 200));
  const auto fltMax = std::numeric_limits<float>::max();
  all.push_back(testCubeCorners(fltMax, 56, "the corners of the cube of side 2 FLT_MAX"));
  all.push_back(testCubeCorners(std::nextafter(fltMax, 0.0f), 57, "the corners of the cube one step below FLT_MAX"));
  all.push_back(
      testCubeCorners(std::nextafter(kWindowLimit, WideReal{0}), 58, "the corners of the cube at the window's top"));
  all.push_back(
      testCorners("float points at and below FLT_MAX", 59,
                  {fltMax, std::nextafter(fltMax, 0.0f), std::ldexp(WideReal{1}, 127), std::ldexp(WideReal{1}, 64), 1},
                  budget.of(1500)));
  const auto smallest = std::numeric_limits<float>::denorm_min();
  const auto normal = std::numeric_limits<float>::min();
  all.push_back(testCorners("float points at the smallest normal and the subnormals", 60,
                            {smallest, 2 * smallest, normal, std::nextafter(normal, 0.0f), std::nextafter(normal, 1.0f),
                             std::ldexp(WideReal{1}, -120)},
                            budget.of(1500)));
  all.push_back(testSignedZeros(budget));
  all.push_back(testSingular(budget));
  const auto threshold = testFilterThreshold(budget);
  all.push_back(threshold);
  all.push_back(testNonFinite(budget));
  for (auto mode = 0; mode < 4; ++mode) {
    all.push_back(testFullRange(budget, mode));
  }

  all.push_back(testWindowScale("doubles at the window's top", 20, budget.of(100),
                                Exponents{kTopExponent, kTopExponent, kTopExponent}));
  all.push_back(testWindowScale("doubles at the window's bottom", 24, budget.of(100),
                                Exponents{kBottomExponent, kBottomExponent, kBottomExponent}));
  all.push_back(testWindowScale("doubles across the window", 25, budget.of(100), std::nullopt));
  all.push_back(testWindowEdgesInside());
  all.push_back(testBeyondWindow());
  all.push_back(testUnderflowRegion(budget));
  all.push_back(testPropertyFuzz(budget));

  return {std::move(all), grids, floatRows, threshold};
}

void checkFamilies(Families const& families) {
  auto naiveWrong = std::size_t{0};
  auto naiveWrongAtZero = std::size_t{0};
  auto cases = std::size_t{0};
  auto scalings = std::size_t{0};
  auto translations = std::size_t{0};
  for (auto const& tally : families.all) {
    naiveWrong += tally.naiveWrong;
    naiveWrongAtZero += tally.naiveWrongAtZero;
    cases += tally.cases;
    scalings += tally.scalingsChecked;
    translations += tally.translationsChecked;
    check(tally.negativeCoordinates > 0, tally.name + ": the family holds negative coordinates");
  }
  std::printf("  all families: %zu cases, the naive determinant wrong on %zu, %zu of them nonzero at an exact 0\n",
              cases, naiveWrong, naiveWrongAtZero);
  std::printf("  properties: %zu scalings and %zu exact translations checked\n", scalings, translations);
  check(families.grids.naiveWrong > 0, "grids: at least one case defeats the naive determinant");
  check(naiveWrongAtZero > 0, "at least one case reads nonzero in the naive determinant at an exact 0");
  check(families.floatRows.naiveWrong > 0, "float rows: the naive determinant errs on some case");
  check(families.floatRows.exactNonzero > 0, "float rows: the exact path decides some nonzero sign");
  std::printf(
      "  filter threshold: %zu cases within a factor of two below the bound (the exact path), %zu above it (the "
      "filter)\n",
      families.threshold.belowBound, families.threshold.aboveBound);
  check(families.threshold.belowBound > 0 && families.threshold.aboveBound > 0,
        "filter threshold: cases fall within a factor of two of the bound on both sides");
  check(scalings > 0 && translations > 0, "properties: scalings and exact translations were checked");
}

} // namespace

int main(int argc, char** argv) {
  const auto budget = budgetFor(argc, argv);
  std::printf("  budget: %zu times the default cases of each family\n", budget.multiplier);
  testOracle();
  testOracleCapacity();
  testKnownCases();
  testHardCases();
  checkFamilies(runFamilies(budget));

  return checkSummary("gman::planeSide gives the exact sign where the naive determinant does not");
}
