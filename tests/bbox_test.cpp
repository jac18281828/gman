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
 * GMANBBox: its constructors, its getMin()/getMax() accessors and each
 * helper it owns -- unionWith, centroid, surfaceArea, hasNaN, isBounded,
 * magnitude and padded -- against hand-computed values.
 */

#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string>

#include "check.h"
#include "gmanbbox.h"
#include "gmanpoint.h"
#include "ri.h"

namespace {

constexpr RtFloat kTolerance = (RtFloat)1.0e-5;

bool isNear(RtFloat actual, RtFloat expected) { return std::fabs(actual - expected) <= kTolerance; }

bool samePoint(GMANPoint const& actual, RtFloat x, RtFloat y, RtFloat z) {
  return actual.getX() == x && actual.getY() == y && actual.getZ() == z;
}

bool nearPoint(GMANPoint const& actual, RtFloat x, RtFloat y, RtFloat z) {
  return isNear(actual.getX(), x) && isNear(actual.getY(), y) && isNear(actual.getZ(), z);
}

// ---- check 1: the two-point constructor round trips the points given ----
void testTwoPointConstructorRoundTrips() {
  const auto min = GMANPoint(-1.0, -2.0, -3.0);
  const auto max = GMANPoint(4.0, 5.0, 6.0);
  const auto box = GMANBBox(min, max);

  const auto gotMin = box.getMin();
  const auto gotMax = box.getMax();
  check(gotMin.getX() == min.getX() && gotMin.getY() == min.getY() && gotMin.getZ() == min.getZ(),
        "two-point ctor: getMin() == the point given as min");
  check(gotMax.getX() == max.getX() && gotMax.getY() == max.getY() && gotMax.getZ() == max.getZ(),
        "two-point ctor: getMax() == the point given as max");
}

// ---- check 2: a default-constructed box spans -RI_INFINITY/RI_INFINITY
// on every axis ----
void testDefaultBoxIsUnbounded() {
  const auto box = GMANBBox();
  const auto gotMin = box.getMin();
  const auto gotMax = box.getMax();

  check(gotMin.getX() == -RI_INFINITY && gotMin.getY() == -RI_INFINITY && gotMin.getZ() == -RI_INFINITY,
        "default ctor: getMin() == -RI_INFINITY on every axis");
  check(gotMax.getX() == RI_INFINITY && gotMax.getY() == RI_INFINITY && gotMax.getZ() == RI_INFINITY,
        "default ctor: getMax() == RI_INFINITY on every axis");
}

// ---- check 3: the two-point constructor orders each axis; the RtBound
// constructor stores its six values as given ----
void testConstructorsOrderAndStore() {
  const auto swapped = GMANBBox(GMANPoint(4.0, -2.0, 6.0), GMANPoint(-1.0, 5.0, -3.0));
  check(samePoint(swapped.getMin(), -1.0, -2.0, -3.0), "two-point ctor: each axis's lesser value is the min");
  check(samePoint(swapped.getMax(), 4.0, 5.0, 6.0), "two-point ctor: each axis's greater value is the max");

  const RtBound bound = {5.0, 1.0, 8.0, 2.0, 9.0, 3.0};
  const auto asGiven = GMANBBox(bound);
  check(samePoint(asGiven.getMin(), 5.0, 8.0, 9.0), "RtBound ctor: the min is xmin, ymin, zmin as given");
  check(samePoint(asGiven.getMax(), 1.0, 2.0, 3.0), "RtBound ctor: the max is xmax, ymax, zmax as given");
}

// ---- check 4: a union takes each axis's least min and greatest max ----
void testUnionWith() {
  const auto a = GMANBBox(GMANPoint(0.0, 5.0, 0.0), GMANPoint(1.0, 6.0, 1.0));
  const auto b = GMANBBox(GMANPoint(2.0, 0.0, 3.0), GMANPoint(3.0, 1.0, 4.0));
  const auto merged = a.unionWith(b);
  check(samePoint(merged.getMin(), 0.0, 0.0, 0.0), "unionWith: the min is each axis's least min");
  check(samePoint(merged.getMax(), 3.0, 6.0, 4.0), "unionWith: the max is each axis's greatest max");

  const auto reversed = b.unionWith(a);
  check(samePoint(reversed.getMin(), 0.0, 0.0, 0.0) && samePoint(reversed.getMax(), 3.0, 6.0, 4.0),
        "unionWith: the order of the operands changes nothing");
}

// ---- check 5: a centroid is each axis's midpoint, 0 where that is not
// finite ----
void testCentroid() {
  const auto box = GMANBBox(GMANPoint(0.0, 2.0, -4.0), GMANPoint(4.0, 4.0, 0.0));
  check(samePoint(box.centroid(), 2.0, 3.0, -2.0), "centroid: each axis reads its midpoint");

  check(samePoint(GMANBBox().centroid(), 0.0, 0.0, 0.0), "centroid: the unbounded box reads 0");

  constexpr RtFloat largest = std::numeric_limits<RtFloat>::max();
  const RtBound overflowing = {largest, largest, largest, largest, 0.0, 2.0};
  const auto centre = GMANBBox(overflowing).centroid();
  check(centre.getX() == 0.0 && centre.getY() == 0.0 && centre.getZ() == 1.0,
        "centroid: an axis whose midpoint overflows reads 0, the others keep theirs");

  const RtBound withNaN = {std::numeric_limits<RtFloat>::quiet_NaN(), 1.0, 0.0, 2.0, 0.0, 4.0};
  const auto nanCentre = GMANBBox(withNaN).centroid();
  check(nanCentre.getX() == 0.0 && nanCentre.getY() == 1.0 && nanCentre.getZ() == 2.0,
        "centroid: an axis with a NaN reads 0, the others keep theirs");
}

// ---- check 6: the surface area is 2 * (dx*dy + dz*(dx + dy)) ----
void testSurfaceArea() {
  const auto first = GMANBBox(GMANPoint(0.0, 0.0, 0.0), GMANPoint(1.0, 2.0, 3.0));
  check(first.surfaceArea() == 22.0, "surfaceArea: a 1 x 2 x 3 box has area 22");

  const auto second = GMANBBox(GMANPoint(1.0, 1.0, 1.0), GMANPoint(3.0, 4.0, 6.0));
  check(second.surfaceArea() == 62.0, "surfaceArea: a 2 x 3 x 5 box has area 62");

  const auto flat = GMANBBox(GMANPoint(0.0, 0.0, 7.0), GMANPoint(2.0, 3.0, 7.0));
  check(flat.surfaceArea() == 12.0, "surfaceArea: a flat 2 x 3 box has area 12");
}

// ---- check 7: hasNaN finds a NaN on any one of the six coordinates ----
void testHasNaN() {
  check(!GMANBBox().hasNaN(), "hasNaN: the default box has none");
  check(!GMANBBox(GMANPoint(-1.0, -2.0, -3.0), GMANPoint(4.0, 5.0, 6.0)).hasNaN(), "hasNaN: a finite box has none");

  for (auto index = std::size_t{0}; index < 6; ++index) {
    RtBound bound = {-1.0, 1.0, -2.0, 2.0, -3.0, 3.0};
    bound[index] = std::numeric_limits<RtFloat>::quiet_NaN();
    check(GMANBBox(bound).hasNaN(),
          std::string("hasNaN: a NaN on a ") + (index % 2 == 0 ? "min" : "max") + " coordinate is found");
  }
}

// ---- check 8: isBounded is true only while every coordinate is below
// RI_INFINITY in magnitude ----
void testIsBounded() {
  check(GMANBBox(GMANPoint(-1.0, -2.0, -3.0), GMANPoint(4.0, 5.0, 6.0)).isBounded(), "isBounded: a finite box is");
  check(!GMANBBox().isBounded(), "isBounded: the default box is not");

  for (auto index = std::size_t{0}; index < 6; ++index) {
    RtBound upper = {-1.0, 1.0, -2.0, 2.0, -3.0, 3.0};
    upper[index] = RI_INFINITY;
    check(!GMANBBox(upper).isBounded(), "isBounded: one coordinate at RI_INFINITY is not");

    RtBound lower = {-1.0, 1.0, -2.0, 2.0, -3.0, 3.0};
    lower[index] = -RI_INFINITY;
    check(!GMANBBox(lower).isBounded(), "isBounded: one coordinate at -RI_INFINITY is not");
  }
}

// ---- check 9: a default-constructed box has magnitude 0 ----
void testMagnitudeOfDefaultBoxIsZero() {
  const auto box = GMANBBox();
  check(box.magnitude() == 0.0, "magnitude: a default-constructed box reads 0");
}

// ---- check 10: one coordinate at +/-RI_INFINITY makes the magnitude 0
// however large the finite ones are ----
void testMagnitudeWithOneInfiniteCoordinateIsZero() {
  const auto infiniteMax = GMANBBox(GMANPoint(-1.0, -2.0, -3.0), GMANPoint(4.0, RI_INFINITY, 6.0));
  check(infiniteMax.magnitude() == 0.0, "magnitude: one max coordinate at RI_INFINITY reads 0");

  const auto infiniteMin = GMANBBox(GMANPoint(-1.0, -2.0, -RI_INFINITY), GMANPoint(4.0, 5.0, 6.0));
  check(infiniteMin.magnitude() == 0.0, "magnitude: one min coordinate at -RI_INFINITY reads 0");
}

// ---- check 11: a finite box reads the largest absolute coordinate,
// whether that coordinate is positive or negative ----
void testMagnitudeIsLargestAbsoluteCoordinate() {
  const auto positiveLargest = GMANBBox(GMANPoint(-1.0, -2.0, -3.0), GMANPoint(4.0, 5.0, 6.0));
  check(positiveLargest.magnitude() == 6.0, "magnitude: a positive largest coordinate (6) is read");

  const auto negativeLargest = GMANBBox(GMANPoint(-8.0, -2.0, -3.0), GMANPoint(4.0, 5.0, 6.0));
  check(negativeLargest.magnitude() == 8.0, "magnitude: a negative largest coordinate (-8) reads 8");
}

// ---- check 12: padded grows every side by the greater of scale times the
// magnitude and the floor ----
void testPadded() {
  const auto box = GMANBBox(GMANPoint(-1.0, -2.0, -3.0), GMANPoint(4.0, 5.0, 6.0));

  const auto scaled = box.padded((RtFloat)0.01, (RtFloat)0.001);
  check(nearPoint(scaled.getMin(), -1.06f, -2.06f, -3.06f), "padded: the scale term (0.01 * 6) grows the min");
  check(nearPoint(scaled.getMax(), 4.06f, 5.06f, 6.06f), "padded: the scale term (0.01 * 6) grows the max");

  const auto floored = box.padded((RtFloat)0.001, (RtFloat)0.5);
  check(nearPoint(floored.getMin(), -1.5f, -2.5f, -3.5f), "padded: the floor (0.5) grows the min");
  check(nearPoint(floored.getMax(), 4.5f, 5.5f, 6.5f), "padded: the floor (0.5) grows the max");

  const auto unbounded = GMANBBox().padded((RtFloat)0.01, (RtFloat)0.5);
  check(unbounded.getMin().getX() < -RI_INFINITY && unbounded.getMax().getX() > RI_INFINITY,
        "padded: the unbounded box still grows, with no RI_INFINITY cutoff on its largest coordinate");

  const auto negativeLargest = GMANBBox(GMANPoint(-8.0, 0.0, 0.0), GMANPoint(1.0, 1.0, 1.0));
  const auto fromNegative = negativeLargest.padded((RtFloat)0.5, 0.0);
  check(nearPoint(fromNegative.getMin(), -12.0f, -4.0f, -4.0f) && nearPoint(fromNegative.getMax(), 5.0f, 5.0f, 5.0f),
        "padded: a negative largest coordinate (-8) sets the pad by its magnitude");
}

} // namespace

int main() {
  testTwoPointConstructorRoundTrips();
  testDefaultBoxIsUnbounded();
  testConstructorsOrderAndStore();
  testUnionWith();
  testCentroid();
  testSurfaceArea();
  testHasNaN();
  testIsBounded();
  testMagnitudeOfDefaultBoxIsZero();
  testMagnitudeWithOneInfiniteCoordinateIsZero();
  testMagnitudeIsLargestAbsoluteCoordinate();
  testPadded();

  return checkSummary("GMANBBox: its constructors, accessors and helpers");
}
