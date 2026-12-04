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
 * determinant in WideReal, over:
 *    tilted planes: points exactly coplanar on a lattice of floats or doubles,
 *       and the same points one step off the plane on either side of every
 *       axis;
 *    grids: points on the 2^-53 grid around a point of a tilted plane, where
 *       the naive determinant misreads the sign;
 *    scaled planes: the same planes with each axis scaled by its own power of
 *       two, which keeps every sign;
 *    wide spans: planes through points whose coordinates differ by more than
 *       WideReal holds, so a difference is not exact;
 *    random points of float and double mantissas at a wide range of
 *       exponents;
 *    the exact window of doubles, every coordinate zero or a multiple of
 *       2^-358 and below 2^339: lattices at its top, at its bottom and with
 *       a different scale per axis, coplanar, one step off the plane, of small
 *       determinant and at the largest entries, and single coordinates at the
 *       window's edges, which agree with the oracle.
 * Beyond the window, single coordinates past either edge, and near-coplanar
 * doubles of magnitude 2^-350 to 2^-330, answer 0 in every ordering of a, b, c
 * and p. Each case also answers its ordering's parity times the sign in each of
 * the 24 orderings and the opposite sign when every coordinate, or one axis,
 * is negated. A plane through doubles whose products underflow answers 0, and
 * inputs that are not finite answer 0.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include "check.h"
#include "gmanplaneside.h"
#include "gmanreal.h"
#include "gmanvector.h"

namespace {

using gman::WideReal;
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
constexpr std::uint64_t kMultiplier = 6364136223846793005ULL;
constexpr std::uint64_t kIncrement = 1442695040888963407ULL;
constexpr unsigned kDiscardedBits = 11;
constexpr std::size_t kReportedMismatches = 4;
constexpr WideReal kWindowLimit = 0x1p339;
constexpr WideReal kWindowUnit = 0x1p-358;
constexpr std::int64_t kFullMantissa = (std::int64_t{1} << kDigits) - 1;
constexpr int kTopExponent = 286;
constexpr int kBottomExponent = -358;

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

class Generator {
public:
  explicit Generator(std::uint64_t seed) : state(seed) {}

  std::int64_t between(std::int64_t low, std::int64_t high) {
    state = state * kMultiplier + kIncrement;
    const auto span = static_cast<std::uint64_t>(high - low) + 1;
    return low + static_cast<std::int64_t>((state >> kDiscardedBits) % span);
  }

private:
  std::uint64_t state;
};

struct Quad {
  Point a;
  Point b;
  Point c;
  Point p;
};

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
  const auto at = [&](std::size_t axis) { return flip[axis] ? -coordinatesOf(p)[axis] : coordinatesOf(p)[axis]; };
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

void record(Tally& tally, Quad const& q) {
  ++tally.cases;
  const auto expected = oracleSide(q.a, q.b, q.c, q.p);
  const auto actual = gman::planeSide(q.a, q.b, q.c, q.p);
  const auto naive = naiveSide(q.a, q.b, q.c, q.p);
  tally.zeroCases += expected == 0 ? 1 : 0;
  tally.naiveWrong += naive != expected ? 1 : 0;
  tally.naiveWrongAtZero += (naive != 0 && expected == 0) ? 1 : 0;
  if (actual != expected) {
    ++tally.wrong;
    reportMismatch(tally, q, "against the oracle", expected, actual);
  }
  checkOrderings(tally, q, actual);
  checkReflections(tally, q, actual);
}

void recordRefused(Tally& tally, Quad const& q) {
  ++tally.cases;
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
  return {generator.between(-reach, reach), generator.between(-reach, reach), generator.between(-reach, reach)};
}

Quad coplanarLatticeQuad(Generator& generator, WideReal unit, std::int64_t reach) {
  const auto origin = drawLattice(generator, reach);
  const auto u = drawLattice(generator, reach);
  const auto v = drawLattice(generator, reach);
  const auto s = generator.between(-4, 4);
  const auto t = generator.between(-4, 4);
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
  const auto s = static_cast<WideReal>(generator.between(1, 7)) / 8;
  const auto t = static_cast<WideReal>(generator.between(1, 7)) / 8;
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
    return static_cast<WideReal>(generator.between(low, high));
  };
  const auto exponent = static_cast<int>(generator.between(kDigits + 1, kDigits + 30));
  const auto granule = exponent - (kDigits - 3);
  const auto big = std::ldexp(WideReal{1}, exponent);
  const auto ax = static_cast<WideReal>(2 * generator.between(0, 3) + 1);
  const auto ay = draw(-8, 8);
  const auto az = draw(-8, 8);
  const auto uy = draw(-20, 20);
  const auto uz = draw(-20, 20);
  const auto vx = std::ldexp(draw(-512, 512), granule);
  const auto vy = draw(-20, 20);
  const auto vz = draw(-20, 20);
  const auto t = draw(-4, 4);
  const auto towardB = generator.between(0, 1) == 0;
  const auto b = Point(big, ay + uy, az + uz);
  const auto c = Point(ax + vx, ay + vy, az + vz);
  const auto px = (towardB ? big : ax) + t * vx;
  const auto py = ay + (towardB ? uy : 0) + t * vy;
  const auto pz = az + (towardB ? uz : 0) + t * vz;
  return {Point(ax, ay, az), b, c, Point(px, py, pz)};
}

WideReal randomValue(Generator& generator, int mantissaBits, int lowExponent, int highExponent) {
  const auto mantissa = generator.between(std::int64_t{1} << (mantissaBits - 1), (std::int64_t{1} << mantissaBits) - 1);
  const auto exponent = static_cast<int>(generator.between(lowExponent, highExponent));
  const auto magnitude = std::ldexp(static_cast<WideReal>(mantissa), exponent - mantissaBits);
  if (generator.between(0, 1) == 0) {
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
              "exact 0)\n",
              tally.name.c_str(), tally.cases, tally.zeroCases, tally.wrong, tally.naiveWrong, tally.naiveWrongAtZero);
  check(tally.wrong == 0, tally.name + ": planeSide answers what the exact oracle does, or 0 where it must");
  check(tally.inconsistent == 0,
        tally.name + ": each ordering of a, b, c and p answers its parity times the sign, and a reflection flips it");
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

void testOracleCapacity() {
  const auto top = std::nextafter(std::ldexp(WideReal{1}, 339), WideReal{0});
  const auto bottom = std::ldexp(WideReal{1}, -358);
  const auto origin = Point(0, 0, 0);
  auto disagreements = std::size_t{0};
  auto cases = std::size_t{0};
  auto allFit = true;
  for (const auto sx : {WideReal{-1}, WideReal{1}}) {
    for (const auto sy : {WideReal{-1}, WideReal{1}}) {
      for (const auto sz : {WideReal{-1}, WideReal{1}}) {
        const auto expected = sx * sy * sz > 0 ? 1 : -1;
        for (auto const& magnitudes :
             {Coordinates{top, bottom, bottom}, Coordinates{bottom, top, bottom}, Coordinates{bottom, bottom, top},
              Coordinates{top, top, bottom}, Coordinates{top, bottom, top}, Coordinates{bottom, top, top}}) {
          const auto b = Point(sx * magnitudes[0], 0, 0);
          const auto c = Point(0, sy * magnitudes[1], 0);
          const auto p = Point(0, 0, sz * magnitudes[2]);
          allFit = allFit && oracleFits({origin, b, c, p});
          disagreements += oracleSide(origin, b, c, p) != expected ? 1 : 0;
          ++cases;
        }
      }
    }
  }
  std::printf("  oracle at the widest spread: %zu cases, %zu disagreements\n", cases, disagreements);
  check(allFit, "oracle: the widest spread the window holds fits");
  check(disagreements == 0, "oracle: an axis-aligned determinant of the widest spread has its product's sign");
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

Tally testLatticePlanes(WideReal unit, std::int64_t reach, std::uint64_t seed, std::string const& name) {
  auto generator = Generator(seed);
  auto tally = Tally{name, seed};
  for (auto i = 0; i < 1500; ++i) {
    recordWithNeighbours(tally, coplanarLatticeQuad(generator, unit, reach));
  }
  reportFamily(tally);
  return tally;
}

Tally testGrids() {
  auto generator = Generator(4);
  auto tally = Tally{"grids around a point of a tilted plane", 4};
  for (auto plane = 0; plane < 12; ++plane) {
    for (auto i = std::int64_t{-3}; i <= 3; ++i) {
      for (auto j = std::int64_t{-3}; j <= 3; ++j) {
        for (auto k = std::int64_t{-3}; k <= 3; ++k) {
          record(tally, gridQuad(generator, {i, j, k}));
        }
      }
    }
  }
  reportFamily(tally);
  return tally;
}

Tally testScaledPlanes(WideReal unit, std::int64_t reach, std::uint64_t seed, std::string const& name) {
  auto generator = Generator(seed);
  auto tally = Tally{name, seed};
  for (auto i = 0; i < 800; ++i) {
    const auto quad = coplanarLatticeQuad(generator, unit, reach);
    const auto exponents =
        std::array<int, 3>{static_cast<int>(generator.between(-60, 60)), static_cast<int>(generator.between(-60, 60)),
                           static_cast<int>(generator.between(-60, 60))};
    const auto scaled = scaledAxes(quad, exponents);
    const auto before = oracleSide(quad.a, quad.b, quad.c, quad.p);
    const auto after = oracleSide(scaled.a, scaled.b, scaled.c, scaled.p);
    tally.scaleDisagrees += before != after ? 1 : 0;
    recordWithNeighbours(tally, scaled);
  }
  reportFamily(tally);
  check(tally.scaleDisagrees == 0, name + ": scaling an axis by a power of two keeps the oracle's sign");
  return tally;
}

Tally testWideSpans() {
  auto generator = Generator(7);
  auto tally = Tally{"planes through points a difference of which is not exact", 7};
  for (auto i = 0; i < 600; ++i) {
    recordWithNeighbours(tally, wideSpanQuad(generator));
  }
  reportFamily(tally);
  return tally;
}

Tally testRandomPoints(int mantissaBits, std::uint64_t seed, std::string const& name) {
  auto generator = Generator(seed);
  auto tally = Tally{name, seed};
  for (auto i = 0; i < 3000; ++i) {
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
  const auto s = generator.between(-3, 3);
  const auto t = generator.between(-3, 3);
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
    const auto from = static_cast<std::size_t>(generator.between(0, 2));
    const auto to = static_cast<std::size_t>(generator.between(0, 2));
    const auto multiple = generator.between(-3, 3);
    const auto byRow = generator.between(0, 1) == 0;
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

std::int64_t extremeEntry(Generator& generator) {
  constexpr auto choices = std::array<std::int64_t, 8>{0,
                                                       1,
                                                       2,
                                                       std::int64_t{1} << (kDigits - 1),
                                                       (std::int64_t{1} << (kDigits - 1)) + 1,
                                                       kFullMantissa - 1,
                                                       kFullMantissa,
                                                       3};
  const auto value = choices[static_cast<std::size_t>(generator.between(0, 7))];
  return generator.between(0, 1) == 0 ? -value : value;
}

LatticeQuad extremeLattice(Generator& generator) {
  const auto point = [&generator]() {
    return Lattice{extremeEntry(generator), extremeEntry(generator), extremeEntry(generator)};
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
  const auto pick = [&generator, &choices]() { return choices[static_cast<std::size_t>(generator.between(0, 7))]; };
  return {pick(), pick(), pick()};
}

Tally testWindowScale(std::string const& name, std::uint64_t seed, int cases, std::optional<Exponents> const& fixed) {
  constexpr auto reach = std::int64_t{1} << 50;
  auto generator = Generator(seed);
  auto tally = Tally{name, seed};
  for (auto i = 0; i < cases; ++i) {
    const auto exponents = fixed ? *fixed : mixedExponents(generator);
    recordWithLatticeNeighbours(tally, coplanarLattice(generator, reach, reach / 8), exponents);
    const auto rows = smallDeterminantRows(generator, reach / 8, generator.between(-2, 2));
    record(tally, scaledQuad(rowsQuad(drawLattice(generator, reach), rows), exponents));
    record(tally, scaledQuad(extremeLattice(generator), exponents));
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
  reportFamily(tally);
  return tally;
}

Tally testUnderflowRegion() {
  auto generator = Generator(23);
  auto tally = Tally{"near-coplanar doubles of magnitude 2^-350 to 2^-330", 23};
  for (auto i = 0; i < 2000; ++i) {
    const auto a = randomPoint(generator, kDigits, -350, -330);
    const auto b = randomPoint(generator, kDigits, -350, -330);
    const auto c = randomPoint(generator, kDigits, -350, -330);
    const auto s = static_cast<WideReal>(generator.between(-8, 8)) / 4;
    const auto t = static_cast<WideReal>(generator.between(-8, 8)) / 4;
    const auto along = [&](std::size_t axis) {
      const auto aa = coordinatesOf(a)[axis];
      return aa + s * (coordinatesOf(b)[axis] - aa) + t * (coordinatesOf(c)[axis] - aa);
    };
    recordRefused(tally, {a, b, c, Point(along(0), along(1), along(2))});
  }
  reportFamily(tally);
  return tally;
}

} // namespace

int main() {
  testOracle();
  testOracleCapacity();
  testKnownCases();

  auto all = std::vector<Tally>{};
  all.push_back(testLatticePlanes(kFineUnit, kFineReach, 2, "double lattice planes"));
  all.push_back(testLatticePlanes(kFloatUnit, kFloatReach, 3, "float lattice planes"));
  const auto grids = testGrids();
  all.push_back(grids);
  all.push_back(testScaledPlanes(kFineUnit, kFineReach, 5, "scaled double lattice planes"));
  all.push_back(testScaledPlanes(kFloatUnit, kFloatReach, 6, "scaled float lattice planes"));
  all.push_back(testWideSpans());
  all.push_back(testRandomPoints(kDigits, 8, "random double points"));
  all.push_back(testRandomPoints(kFloatDigits, 9, "random float points"));
  all.push_back(
      testWindowScale("doubles at the window's top", 20, 300, Exponents{kTopExponent, kTopExponent, kTopExponent}));
  all.push_back(testWindowScale("doubles at the window's bottom", 24, 300,
                                Exponents{kBottomExponent, kBottomExponent, kBottomExponent}));
  all.push_back(testWindowScale("doubles across the window", 25, 300, std::nullopt));
  all.push_back(testWindowEdgesInside());
  all.push_back(testBeyondWindow());
  all.push_back(testUnderflowRegion());

  auto naiveWrong = std::size_t{0};
  auto naiveWrongAtZero = std::size_t{0};
  auto cases = std::size_t{0};
  for (auto const& tally : all) {
    naiveWrong += tally.naiveWrong;
    naiveWrongAtZero += tally.naiveWrongAtZero;
    cases += tally.cases;
  }
  std::printf("  all families: %zu cases, the naive determinant wrong on %zu, %zu of them nonzero at an exact 0\n",
              cases, naiveWrong, naiveWrongAtZero);
  check(grids.naiveWrong > 0, "grids: at least one case defeats the naive determinant");
  check(naiveWrongAtZero > 0, "at least one case reads nonzero in the naive determinant at an exact 0");

  return checkSummary("gman::planeSide gives the exact sign where the naive determinant does not");
}
