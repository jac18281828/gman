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
 * gman::BBox<T> for RtFloat (GMANBBox) and gman::PartnerReal: its constructors,
 * the unbounded() box, its getMin()/getMax() accessors, each helper it owns --
 * centroid, surfaceArea, hasNaN, isBounded, magnitude and padded -- the free
 * functions unionOf and boundsOf, the six-value pointer constructor for float
 * and double, and the explicit conversion between the two instances, against
 * hand-computed values.
 */

#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

#include "check.h"
#include "gmanbbox.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "ri.h"

namespace {

using Real = RtFloat;
using Partner = gman::PartnerReal;

static_assert(std::is_same_v<GMANBBox, gman::BBox<Real>>);
static_assert(std::is_constructible_v<gman::BBox<Partner>, gman::BBox<Real> const&>);
static_assert(std::is_constructible_v<gman::BBox<Real>, gman::BBox<Partner> const&>);
static_assert(!std::is_convertible_v<gman::BBox<Partner>, gman::BBox<Real>>);
static_assert(!std::is_convertible_v<gman::BBox<Real>, gman::BBox<Partner>>);
static_assert(!std::is_default_constructible_v<GMANBBox>);
static_assert(!std::is_default_constructible_v<gman::BBox<Partner>>);

template <typename T> constexpr const char* scalarName() { return std::is_same_v<T, float> ? "float" : "double"; }

template <typename T> void expect(bool ok, std::string const& what) {
  check(ok, std::format("{}: {}", scalarName<T>(), what));
}

template <typename T> constexpr T real(double value) { return static_cast<T>(value); }

template <typename T> bool isNear(T actual, T expected) {
  constexpr T kTolerance = static_cast<T>(1.0e-5);
  return std::fabs(actual - expected) <= kTolerance;
}

template <typename T> bool samePoint(gman::Point<T> const& actual, double x, double y, double z) {
  return actual.getX() == real<T>(x) && actual.getY() == real<T>(y) && actual.getZ() == real<T>(z);
}

template <typename T> bool nearPoint(gman::Point<T> const& actual, double x, double y, double z) {
  return isNear(actual.getX(), real<T>(x)) && isNear(actual.getY(), real<T>(y)) && isNear(actual.getZ(), real<T>(z));
}

template <typename T> gman::BBox<T> boxOf(std::array<T, 6> const& six) { return gman::BBox<T>(six.data()); }

// ---- check 1: the two-point constructor round trips the points given ----
template <typename T> void testTwoPointConstructorRoundTrips() {
  const auto min = gman::Point<T>(real<T>(-1.0), real<T>(-2.0), real<T>(-3.0));
  const auto max = gman::Point<T>(real<T>(4.0), real<T>(5.0), real<T>(6.0));
  const auto box = gman::BBox<T>(min, max);

  const auto gotMin = box.getMin();
  const auto gotMax = box.getMax();
  expect<T>(gotMin.getX() == min.getX() && gotMin.getY() == min.getY() && gotMin.getZ() == min.getZ(),
            "two-point ctor: getMin() == the point given as min");
  expect<T>(gotMax.getX() == max.getX() && gotMax.getY() == max.getY() && gotMax.getZ() == max.getZ(),
            "two-point ctor: getMax() == the point given as max");
}

// ---- check 2: the unbounded box spans -kRiInfinity/kRiInfinity on every
// axis, is not bounded, and reads magnitude 0 and centroid 0 ----
template <typename T> void testUnboundedBox() {
  constexpr T kInfinity = gman::kRiInfinity<T>;
  const auto box = gman::BBox<T>::unbounded();
  const auto gotMin = box.getMin();
  const auto gotMax = box.getMax();

  expect<T>(gotMin.getX() == -kInfinity && gotMin.getY() == -kInfinity && gotMin.getZ() == -kInfinity,
            "unbounded: getMin() == -kRiInfinity on every axis");
  expect<T>(gotMax.getX() == kInfinity && gotMax.getY() == kInfinity && gotMax.getZ() == kInfinity,
            "unbounded: getMax() == kRiInfinity on every axis");
  expect<T>(!box.isBounded(), "unbounded: the box is not bounded");
  expect<T>(box.magnitude() == 0.0, "unbounded: the magnitude reads 0");
  expect<T>(samePoint(box.centroid(), 0.0, 0.0, 0.0), "unbounded: the centroid reads 0");
}

// ---- check 3: the two-point constructor orders each axis; the six-value
// constructor stores its values as given ----
template <typename T> void testConstructorsOrderAndStore() {
  const auto swapped = gman::BBox<T>(gman::Point<T>(real<T>(4.0), real<T>(-2.0), real<T>(6.0)),
                                     gman::Point<T>(real<T>(-1.0), real<T>(5.0), real<T>(-3.0)));
  expect<T>(samePoint(swapped.getMin(), -1.0, -2.0, -3.0), "two-point ctor: each axis's lesser value is the min");
  expect<T>(samePoint(swapped.getMax(), 4.0, 5.0, 6.0), "two-point ctor: each axis's greater value is the max");

  const auto asGiven = boxOf<T>({real<T>(5.0), real<T>(1.0), real<T>(8.0), real<T>(2.0), real<T>(9.0), real<T>(3.0)});
  expect<T>(samePoint(asGiven.getMin(), 5.0, 8.0, 9.0), "six-value ctor: the min is xmin, ymin, zmin as given");
  expect<T>(samePoint(asGiven.getMax(), 1.0, 2.0, 3.0), "six-value ctor: the max is xmax, ymax, zmax as given");
}

// ---- check 4: a union takes each axis's least min and greatest max ----
template <typename T> void testUnionOf() {
  using Point = gman::Point<T>;
  using Box = gman::BBox<T>;
  const auto a = Box(Point(real<T>(0.0), real<T>(5.0), real<T>(0.0)), Point(real<T>(1.0), real<T>(6.0), real<T>(1.0)));
  const auto b = Box(Point(real<T>(2.0), real<T>(0.0), real<T>(3.0)), Point(real<T>(3.0), real<T>(1.0), real<T>(4.0)));
  const auto merged = gman::unionOf(a, b);
  expect<T>(samePoint(merged.getMin(), 0.0, 0.0, 0.0), "unionOf: the min is each axis's least min");
  expect<T>(samePoint(merged.getMax(), 3.0, 6.0, 4.0), "unionOf: the max is each axis's greatest max");

  const auto reversed = gman::unionOf(b, a);
  expect<T>(samePoint(reversed.getMin(), 0.0, 0.0, 0.0) && samePoint(reversed.getMax(), 3.0, 6.0, 4.0),
            "unionOf: the order of the operands changes nothing");
}

template <typename T> struct Held {
  int tag;
  gman::BBox<T> box;
};

template <typename T> gman::BBox<T> cube(double low, double high) {
  using Point = gman::Point<T>;
  return gman::BBox<T>(Point(real<T>(low), real<T>(low), real<T>(low)),
                       Point(real<T>(high), real<T>(high), real<T>(high)));
}

// ---- check 4b: boundsOf folds a range from its first box: an empty range
// has no bounds, one box answers itself, several answer their exact union in
// any order, a projection reaches a box inside a larger element, and a range
// holding the unbounded box answers unbounded ----
template <typename T> void testBoundsOf() {
  using Box = gman::BBox<T>;
  const auto none = std::vector<Box>();
  expect<T>(!gman::boundsOf(none).has_value(), "boundsOf: an empty range has no bounds");

  const auto one = std::vector<Box>{cube<T>(2.0, 3.0)};
  const auto single = gman::boundsOf(one);
  expect<T>(single.has_value() && single->isBounded() && samePoint(single->getMin(), 2.0, 2.0, 2.0) &&
                samePoint(single->getMax(), 3.0, 3.0, 3.0),
            "boundsOf: one box answers itself, finite");

  const auto forward = std::vector<Box>{cube<T>(2.0, 3.0), cube<T>(-1.0, 0.0), cube<T>(5.0, 9.0)};
  const auto backward = std::vector<Box>{forward[2], forward[1], forward[0]};
  const auto shuffled = std::vector<Box>{forward[1], forward[2], forward[0]};
  for (auto const* order : {&forward, &backward, &shuffled}) {
    const auto bounds = gman::boundsOf(*order);
    expect<T>(bounds.has_value() && samePoint(bounds->getMin(), -1.0, -1.0, -1.0) &&
                  samePoint(bounds->getMax(), 9.0, 9.0, 9.0),
              "boundsOf: several boxes answer their exact union whatever the order");
  }

  const auto held = std::vector<Held<T>>{{1, cube<T>(4.0, 5.0)}, {2, cube<T>(-3.0, -2.0)}};
  const auto projected = gman::boundsOf(held, &Held<T>::box);
  expect<T>(projected.has_value() && samePoint(projected->getMin(), -3.0, -3.0, -3.0) &&
                samePoint(projected->getMax(), 5.0, 5.0, 5.0),
            "boundsOf: a projection reaches a box held in a larger element");

  const auto withUnbounded = std::vector<Box>{cube<T>(2.0, 3.0), Box::unbounded(), cube<T>(5.0, 9.0)};
  const auto open = gman::boundsOf(withUnbounded);
  expect<T>(open.has_value() && !open->isBounded(), "boundsOf: a range holding the unbounded box answers unbounded");
}

// ---- check 5: a centroid is each axis's midpoint, 0 where that is not
// finite ----
template <typename T> void testCentroid() {
  using Point = gman::Point<T>;
  const auto box =
      gman::BBox<T>(Point(real<T>(0.0), real<T>(2.0), real<T>(-4.0)), Point(real<T>(4.0), real<T>(4.0), real<T>(0.0)));
  expect<T>(samePoint(box.centroid(), 2.0, 3.0, -2.0), "centroid: each axis reads its midpoint");

  expect<T>(samePoint(gman::BBox<T>::unbounded().centroid(), 0.0, 0.0, 0.0), "centroid: the unbounded box reads 0");

  constexpr T largest = std::numeric_limits<T>::max();
  const auto centre = boxOf<T>({largest, largest, largest, largest, real<T>(0.0), real<T>(2.0)}).centroid();
  expect<T>(centre.getX() == 0.0 && centre.getY() == 0.0 && centre.getZ() == 1.0,
            "centroid: an axis whose midpoint overflows reads 0, the others keep theirs");

  constexpr T notANumber = std::numeric_limits<T>::quiet_NaN();
  const auto nanCentre =
      boxOf<T>({notANumber, real<T>(1.0), real<T>(0.0), real<T>(2.0), real<T>(0.0), real<T>(4.0)}).centroid();
  expect<T>(nanCentre.getX() == 0.0 && nanCentre.getY() == 1.0 && nanCentre.getZ() == 2.0,
            "centroid: an axis with a NaN reads 0, the others keep theirs");
}

// ---- check 6: the surface area is 2 * (dx*dy + dz*(dx + dy)) ----
template <typename T> void testSurfaceArea() {
  using Point = gman::Point<T>;
  using Box = gman::BBox<T>;
  const auto first =
      Box(Point(real<T>(0.0), real<T>(0.0), real<T>(0.0)), Point(real<T>(1.0), real<T>(2.0), real<T>(3.0)));
  expect<T>(first.surfaceArea() == real<T>(22.0), "surfaceArea: a 1 x 2 x 3 box has area 22");

  const auto second =
      Box(Point(real<T>(1.0), real<T>(1.0), real<T>(1.0)), Point(real<T>(3.0), real<T>(4.0), real<T>(6.0)));
  expect<T>(second.surfaceArea() == real<T>(62.0), "surfaceArea: a 2 x 3 x 5 box has area 62");

  const auto flat =
      Box(Point(real<T>(0.0), real<T>(0.0), real<T>(7.0)), Point(real<T>(2.0), real<T>(3.0), real<T>(7.0)));
  expect<T>(flat.surfaceArea() == real<T>(12.0), "surfaceArea: a flat 2 x 3 box has area 12");
}

// ---- check 7: hasNaN finds a NaN on any one of the six coordinates ----
template <typename T> void testHasNaN() {
  using Point = gman::Point<T>;
  expect<T>(!gman::BBox<T>::unbounded().hasNaN(), "hasNaN: the unbounded box has none");
  expect<T>(!gman::BBox<T>(Point(real<T>(-1.0), real<T>(-2.0), real<T>(-3.0)),
                           Point(real<T>(4.0), real<T>(5.0), real<T>(6.0)))
                 .hasNaN(),
            "hasNaN: a finite box has none");

  for (auto index = std::size_t{0}; index < 6; ++index) {
    auto six = std::array<T, 6>{real<T>(-1.0), real<T>(1.0), real<T>(-2.0), real<T>(2.0), real<T>(-3.0), real<T>(3.0)};
    six[index] = std::numeric_limits<T>::quiet_NaN();
    expect<T>(boxOf(six).hasNaN(),
              std::string("hasNaN: a NaN on a ") + (index % 2 == 0 ? "min" : "max") + " coordinate is found");
  }
}

// ---- check 8: isBounded is true only while every coordinate is below
// kRiInfinity in magnitude ----
template <typename T> void testIsBounded() {
  using Point = gman::Point<T>;
  constexpr T kInfinity = gman::kRiInfinity<T>;
  expect<T>(
      gman::BBox<T>(Point(real<T>(-1.0), real<T>(-2.0), real<T>(-3.0)), Point(real<T>(4.0), real<T>(5.0), real<T>(6.0)))
          .isBounded(),
      "isBounded: a finite box is");
  expect<T>(!gman::BBox<T>::unbounded().isBounded(), "isBounded: the unbounded box is not");

  for (auto index = std::size_t{0}; index < 6; ++index) {
    auto upper =
        std::array<T, 6>{real<T>(-1.0), real<T>(1.0), real<T>(-2.0), real<T>(2.0), real<T>(-3.0), real<T>(3.0)};
    upper[index] = kInfinity;
    expect<T>(!boxOf(upper).isBounded(), "isBounded: one coordinate at kRiInfinity is not");

    auto lower =
        std::array<T, 6>{real<T>(-1.0), real<T>(1.0), real<T>(-2.0), real<T>(2.0), real<T>(-3.0), real<T>(3.0)};
    lower[index] = -kInfinity;
    expect<T>(!boxOf(lower).isBounded(), "isBounded: one coordinate at -kRiInfinity is not");
  }
}

// ---- check 10: one coordinate at +/-kRiInfinity makes the magnitude 0
// however large the finite ones are ----
template <typename T> void testMagnitudeWithOneInfiniteCoordinateIsZero() {
  using Point = gman::Point<T>;
  constexpr T kInfinity = gman::kRiInfinity<T>;
  const auto infiniteMax =
      gman::BBox<T>(Point(real<T>(-1.0), real<T>(-2.0), real<T>(-3.0)), Point(real<T>(4.0), kInfinity, real<T>(6.0)));
  expect<T>(infiniteMax.magnitude() == 0.0, "magnitude: one max coordinate at kRiInfinity reads 0");

  const auto infiniteMin =
      gman::BBox<T>(Point(real<T>(-1.0), real<T>(-2.0), -kInfinity), Point(real<T>(4.0), real<T>(5.0), real<T>(6.0)));
  expect<T>(infiniteMin.magnitude() == 0.0, "magnitude: one min coordinate at -kRiInfinity reads 0");
}

// ---- check 11: a finite box reads the largest absolute coordinate,
// whether that coordinate is positive or negative ----
template <typename T> void testMagnitudeIsLargestAbsoluteCoordinate() {
  using Point = gman::Point<T>;
  using Box = gman::BBox<T>;
  const auto positiveLargest =
      Box(Point(real<T>(-1.0), real<T>(-2.0), real<T>(-3.0)), Point(real<T>(4.0), real<T>(5.0), real<T>(6.0)));
  expect<T>(positiveLargest.magnitude() == 6.0, "magnitude: a positive largest coordinate (6) is read");

  const auto negativeLargest =
      Box(Point(real<T>(-8.0), real<T>(-2.0), real<T>(-3.0)), Point(real<T>(4.0), real<T>(5.0), real<T>(6.0)));
  expect<T>(negativeLargest.magnitude() == 8.0, "magnitude: a negative largest coordinate (-8) reads 8");
}

// ---- check 12: padded grows every side by the greater of scale times the
// magnitude and the floor ----
template <typename T> void testPadded() {
  using Point = gman::Point<T>;
  using Box = gman::BBox<T>;
  constexpr T kInfinity = gman::kRiInfinity<T>;
  const auto box =
      Box(Point(real<T>(-1.0), real<T>(-2.0), real<T>(-3.0)), Point(real<T>(4.0), real<T>(5.0), real<T>(6.0)));

  const auto scaled = box.padded(real<T>(0.01), real<T>(0.001));
  expect<T>(nearPoint(scaled.getMin(), -1.06, -2.06, -3.06), "padded: the scale term (0.01 * 6) grows the min");
  expect<T>(nearPoint(scaled.getMax(), 4.06, 5.06, 6.06), "padded: the scale term (0.01 * 6) grows the max");

  const auto floored = box.padded(real<T>(0.001), real<T>(0.5));
  expect<T>(nearPoint(floored.getMin(), -1.5, -2.5, -3.5), "padded: the floor (0.5) grows the min");
  expect<T>(nearPoint(floored.getMax(), 4.5, 5.5, 6.5), "padded: the floor (0.5) grows the max");

  const auto unbounded = Box::unbounded().padded(real<T>(0.01), real<T>(0.5));
  expect<T>(unbounded.getMin().getX() < -kInfinity && unbounded.getMax().getX() > kInfinity,
            "padded: the unbounded box still grows, with no kRiInfinity cutoff on its largest coordinate");

  const auto negativeLargest =
      Box(Point(real<T>(-8.0), real<T>(0.0), real<T>(0.0)), Point(real<T>(1.0), real<T>(1.0), real<T>(1.0)));
  const auto fromNegative = negativeLargest.padded(real<T>(0.5), real<T>(0.0));
  expect<T>(nearPoint(fromNegative.getMin(), -12.0, -4.0, -4.0) && nearPoint(fromNegative.getMax(), 5.0, 5.0, 5.0),
            "padded: a negative largest coordinate (-8) sets the pad by its magnitude");
}

// ---- check 13: a pointer to six values of either arithmetic type lands as
// xmin xmax ymin ymax zmin zmax, unordered and NaN kept ----
template <typename T, typename U> void testSixValueConstructor() {
  const auto name = std::format("six {} values", scalarName<U>());
  const U unordered[6] = {static_cast<U>(5.0), static_cast<U>(1.0), static_cast<U>(8.0),
                          static_cast<U>(2.0), static_cast<U>(9.0), static_cast<U>(3.0)};
  const auto box = gman::BBox<T>(unordered);
  expect<T>(samePoint(box.getMin(), 5.0, 8.0, 9.0), name + ": the min is xmin, ymin, zmin, unordered");
  expect<T>(samePoint(box.getMax(), 1.0, 2.0, 3.0), name + ": the max is xmax, ymax, zmax, unordered");

  const U withNaN[6] = {std::numeric_limits<U>::quiet_NaN(),
                        static_cast<U>(1.0),
                        static_cast<U>(0.0),
                        static_cast<U>(2.0),
                        static_cast<U>(0.0),
                        static_cast<U>(4.0)};
  const auto nanBox = gman::BBox<T>(withNaN);
  expect<T>(std::isnan(nanBox.getMin().getX()) && nanBox.getMax().getX() == real<T>(1.0) && nanBox.hasNaN(),
            name + ": a NaN is stored, not ordered away");
}

void testRtBoundConstructor() {
  const RtBound bound = {5.0, 1.0, 8.0, 2.0, 9.0, 3.0};
  const auto box = GMANBBox(bound);
  expect<Real>(samePoint(box.getMin(), 5.0, 8.0, 9.0) && samePoint(box.getMax(), 1.0, 2.0, 3.0),
               "RtBound ctor: the six values are stored as given");
}

void testAliasAndInfinity() {
  expect<Real>(gman::kRiInfinity<Real> == RI_INFINITY, "kRiInfinity<RtFloat> equals RI_INFINITY");
  expect<Real>(std::is_same_v<GMANBBox, gman::BBox<Real>>, "GMANBBox is gman::BBox<RtFloat>");
}

// ---- check 14: a box converts between the two instances corner by corner:
// a finite box casts each coordinate, an unordered box stays unordered, the
// unbounded box stays unbounded ----
template <typename From, typename To> void testConversion() {
  const auto name = std::format("{} to {}", scalarName<From>(), scalarName<To>());
  const auto source = boxOf<From>({static_cast<From>(-1.1), static_cast<From>(4.4), static_cast<From>(-2.2),
                                   static_cast<From>(5.5), static_cast<From>(-3.3), static_cast<From>(6.6)});
  const auto converted = gman::BBox<To>(source);
  const auto min = source.getMin();
  const auto max = source.getMax();
  expect<To>(converted.getMin().getX() == static_cast<To>(min.getX()) &&
                 converted.getMin().getY() == static_cast<To>(min.getY()) &&
                 converted.getMin().getZ() == static_cast<To>(min.getZ()),
             name + ": the min takes each coordinate's static_cast");
  expect<To>(converted.getMax().getX() == static_cast<To>(max.getX()) &&
                 converted.getMax().getY() == static_cast<To>(max.getY()) &&
                 converted.getMax().getZ() == static_cast<To>(max.getZ()),
             name + ": the max takes each coordinate's static_cast");

  if constexpr (std::numeric_limits<To>::digits > std::numeric_limits<From>::digits) {
    const auto back = gman::BBox<From>(converted);
    expect<To>(back.getMin().getX() == min.getX() && back.getMin().getY() == min.getY() &&
                   back.getMin().getZ() == min.getZ() && back.getMax().getX() == max.getX() &&
                   back.getMax().getY() == max.getY() && back.getMax().getZ() == max.getZ(),
               name + ": a wider box holds every coordinate exactly");
  }

  const auto unordered = boxOf<From>({static_cast<From>(5.0), static_cast<From>(1.0), static_cast<From>(8.0),
                                      static_cast<From>(2.0), static_cast<From>(9.0), static_cast<From>(3.0)});
  const auto unorderedConverted = gman::BBox<To>(unordered);
  expect<To>(samePoint(unorderedConverted.getMin(), 5.0, 8.0, 9.0) &&
                 samePoint(unorderedConverted.getMax(), 1.0, 2.0, 3.0),
             name + ": an unordered box converts unordered");

  const auto unbounded = gman::BBox<To>(gman::BBox<From>::unbounded());
  expect<To>(!unbounded.isBounded(), name + ": the unbounded box stays unbounded");
  expect<To>(unbounded.magnitude() == 0.0, name + ": the converted unbounded box reads magnitude 0");
}

template <typename T> void runChecks() {
  testTwoPointConstructorRoundTrips<T>();
  testUnboundedBox<T>();
  testConstructorsOrderAndStore<T>();
  testUnionOf<T>();
  testBoundsOf<T>();
  testCentroid<T>();
  testSurfaceArea<T>();
  testHasNaN<T>();
  testIsBounded<T>();
  testMagnitudeWithOneInfiniteCoordinateIsZero<T>();
  testMagnitudeIsLargestAbsoluteCoordinate<T>();
  testPadded<T>();
  testSixValueConstructor<T, float>();
  testSixValueConstructor<T, double>();
}

} // namespace

int main() {
  runChecks<Real>();
  runChecks<Partner>();
  testRtBoundConstructor();
  testAliasAndInfinity();
  testConversion<Real, Partner>();
  testConversion<Partner, Real>();

  return checkSummary("gman::BBox: its constructors, accessors, helpers and conversions");
}
