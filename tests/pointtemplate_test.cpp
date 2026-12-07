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
 * gman::Point<T> for RtFloat and gman::PartnerReal, one named check per
 * member and instance: constructors, copies and copies through std::move,
 * accessors, the const indexing, equality, addition, scaling and the matrix
 * transform. A failure names the member, the instance, the component, and the
 * expected and actual values. The constructor from an HPoint is checked for its
 * value here; pointfromhpoint_pin_test.cpp checks that it leaves its argument
 * unchanged.
 */

#include <string>
#include <utility>

#include "check.h"
#include "geometrycheck.h"
#include "gmanhpoint.h"
#include "gmanmatrix4.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "ri.h"

namespace {

using namespace geometrycheck;

template <typename T> std::string label(std::string const& name) { return member<T>("Point", name); }

template <typename T> void testDefaultConstructor() {
  const auto p = gman::Point<T>();
  expectExact(label<T>("Point()"), p, {0, 0, 0});
}

template <typename T> void testComponentConstructor() {
  const auto p = gman::Point<T>(1, 2, 3);
  expectExact(label<T>("Point(x, y, z)"), p, {1, 2, 3});
}

template <typename T> void testPointerConstructorFromRtFloat() {
  constexpr RtFloat parts[3] = {4.5, 5.25, 6.125};
  const auto v = gman::Point<T>(parts);
  expectExact(label<T>("Point(RtFloat const*)"), v, {4.5, 5.25, 6.125});
}

template <typename T> void testPointerConstructorFromPartnerReal() {
  constexpr gman::PartnerReal parts[3] = {4.5, 5.25, 6.125};
  const auto v = gman::Point<T>(parts);
  expectExact(label<T>("Point(PartnerReal const*)"), v, {4.5, 5.25, 6.125});
}

template <typename T> void testConvertingConstructor() {
  using U = OtherInstance<T>;
  const auto source = gman::Point<U>(U(1) / 3, U(2) / 7, U(-5) / 11);
  const auto converted = gman::Point<T>(source);
  expectExact(label<T>("Point(Point<U> const&)"), converted,
              {static_cast<T>(source.getX()), static_cast<T>(source.getY()), static_cast<T>(source.getZ())});
}

template <typename T> void testConstructFromHPoint() {
  const auto h = gman::HPoint<T>(2, 4, 6, 2);
  const auto p = gman::Point<T>(h);
  expectExact(label<T>("Point(HPoint const&) divides by w"), p, {1, 2, 3});
}

template <typename T> void testCopyConstruct() {
  const auto source = gman::Point<T>(1, 2, 3);
  const auto copy = source;
  expectExact(label<T>("Point(Point const&)"), copy, {1, 2, 3});
}

template <typename T> void testCopyAssign() {
  const auto source = gman::Point<T>(1, 2, 3);
  auto target = gman::Point<T>(9, 9, 9);
  auto const& result = (target = source);
  expectExact(label<T>("operator=(Point const&)"), target, {1, 2, 3});
  expectBool(label<T>("operator=(Point const&) returns *this"), &result == &target, true);
}

template <typename T> void testCopyConstructViaStdMove() {
  auto source = gman::Point<T>(1, 2, 3);
  const auto moved = std::move(source);
  expectExact(label<T>("Point(Point const&) via std::move"), moved, {1, 2, 3});
}

template <typename T> void testCopyAssignViaStdMove() {
  auto source = gman::Point<T>(1, 2, 3);
  auto target = gman::Point<T>(9, 9, 9);
  target = std::move(source);
  expectExact(label<T>("operator=(Point const&) via std::move"), target, {1, 2, 3});
}

template <typename T> void testGetters() {
  const auto p = gman::Point<T>(1, 2, 3);
  expectExact(label<T>("getX"), p.getX(), 1);
  expectExact(label<T>("getY"), p.getY(), 2);
  expectExact(label<T>("getZ"), p.getZ(), 3);
}

template <typename T> void testIndexRead() {
  const auto p = gman::Point<T>(1, 2, 3);
  expectExact(label<T>("operator[](0)"), p[0], 1);
  expectExact(label<T>("operator[](1)"), p[1], 2);
  expectExact(label<T>("operator[](2)"), p[2], 3);
}

template <typename T> void testIndexReadOnNonConstPoint() {
  auto p = gman::Point<T>(1, 2, 3);
  expectExact(label<T>("operator[](0) on a non-const Point"), p[0], 1);
  expectExact(label<T>("operator[](1) on a non-const Point"), p[1], 2);
  expectExact(label<T>("operator[](2) on a non-const Point"), p[2], 3);
}

template <typename T> void testEqualityHolds() {
  expectBool(label<T>("operator== of equal points"), gman::Point<T>(1, 2, 3) == gman::Point<T>(1, 2, 3), true);
}

template <typename T> void testEqualityFailsWhenAComponentDiffers() {
  const auto p = gman::Point<T>(1, 2, 3);
  expectBool(label<T>("operator== differing in x"), p == gman::Point<T>(9, 2, 3), false);
  expectBool(label<T>("operator== differing in y"), p == gman::Point<T>(1, 9, 3), false);
  expectBool(label<T>("operator== differing in z"), p == gman::Point<T>(1, 2, 9), false);
}

template <typename T> void testInequalityFailsForEqualPoints() {
  expectBool(label<T>("operator!= of equal points"), gman::Point<T>(1, 2, 3) != gman::Point<T>(1, 2, 3), false);
}

template <typename T> void testInequalityHoldsWhenAComponentDiffers() {
  const auto p = gman::Point<T>(1, 2, 3);
  expectBool(label<T>("operator!= differing in x"), p != gman::Point<T>(9, 2, 3), true);
  expectBool(label<T>("operator!= differing in y"), p != gman::Point<T>(1, 9, 3), true);
  expectBool(label<T>("operator!= differing in z"), p != gman::Point<T>(1, 2, 9), true);
}

template <typename T> void testAddition() {
  const auto sum = gman::Point<T>(1, 2, 3) + gman::Point<T>(10, 20, 40);
  expectExact(label<T>("operator+(Point)"), sum, {11, 22, 43});
}

template <typename T> void testAdditionLeavesItsOperands() {
  const auto a = gman::Point<T>(1, 2, 3);
  const auto b = gman::Point<T>(10, 20, 40);
  static_cast<void>(a + b);
  expectExact(label<T>("operator+(Point) leaves the left operand"), a, {1, 2, 3});
  expectExact(label<T>("operator+(Point) leaves the right operand"), b, {10, 20, 40});
}

template <typename T> void testMultiplyScalar() {
  const auto scaled = gman::Point<T>(1, 2, 3) * T(4);
  expectExact(label<T>("operator*(T)"), scaled, {4, 8, 12});
}

template <typename T> void testMultiplyScalarLeavesItsOperand() {
  const auto p = gman::Point<T>(1, 2, 3);
  static_cast<void>(p * T(4));
  expectExact(label<T>("operator*(T) leaves its operand"), p, {1, 2, 3});
}

template <typename T> gman::Matrix4<T> rowAffineMatrix() {
  const T entries[4][4] = {{1, 2, 3, 0}, {4, 5, 6, 0}, {7, 8, 9, 0}, {10, 11, 12, 1}};
  return gman::Matrix4<T>(entries);
}

template <typename T> void testMatrixMultiply() {
  const auto p = gman::Point<T>(1, 2, 3);
  expectExact(label<T>("operator*(Matrix4) applies the matrix to a row"), p * rowAffineMatrix<T>(), {40, 47, 54});
}

template <typename T> void testMatrixMultiplyTranslates() {
  const auto p = gman::Point<T>(1, 2, 3);
  expectExact(label<T>("operator*(Matrix4) by a translation moves the point"), p * gman::trans<T>(10, 20, 30),
              {11, 22, 33});
}

template <typename T> void testMatrixMultiplyDividesByW() {
  const T entries[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {2, 4, 6, 2}};
  const auto p = gman::Point<T>(1, 2, 3);
  expectExact(label<T>("operator*(Matrix4) divides by a w of 2"), p * gman::Matrix4<T>(entries),
              {T(3) / 2, 3, T(9) / 2});
}

template <typename T> void testMatrixMultiplyLeavesAZeroWUndivided() {
  const T entries[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {2, 4, 6, 0}};
  const auto p = gman::Point<T>(1, 2, 3);
  expectExact(label<T>("operator*(Matrix4) leaves a w of 0 undivided"), p * gman::Matrix4<T>(entries), {3, 6, 9});
}

template <typename T> gman::Point<T> firstWitness() {
  return gman::Point<T>(reciprocal<T, 3>, reciprocal<T, 7>, reciprocal<T, 11>);
}

template <typename T> gman::Point<T> secondWitness() {
  return gman::Point<T>(reciprocal<T, 5>, reciprocal<T, 13>, reciprocal<T, 17>);
}

template <typename T> void testAdditionRoundsAtItsOwnPrecision() {
  expectClose(label<T>("operator+(Point) of non-dyadic components"), firstWitness<T>() + secondWitness<T>(),
              {T(8) / 15, T(20) / 91, T(28) / 187}, 2);
}

template <typename T> void testMultiplyScalarRoundsAtItsOwnPrecision() {
  expectClose(label<T>("operator*(T) of non-dyadic components"), firstWitness<T>() * reciprocal<T, 19>,
              {T(1) / 57, T(1) / 133, T(1) / 209}, 2);
}

template <typename T> void testMatrixMultiplyRoundsAtItsOwnPrecision() {
  expectClose(label<T>("operator*(Matrix4) of non-dyadic entries"), firstWitness<T>() * rowWitnessMatrix<T>(),
              {T(14) / 45, T(62) / 637, T(138) / 2057}, 4);
}

template <typename T> void runAll() {
  testDefaultConstructor<T>();
  testComponentConstructor<T>();
  testPointerConstructorFromRtFloat<T>();
  testPointerConstructorFromPartnerReal<T>();
  testConvertingConstructor<T>();
  testConstructFromHPoint<T>();
  testCopyConstruct<T>();
  testCopyAssign<T>();
  testCopyConstructViaStdMove<T>();
  testCopyAssignViaStdMove<T>();
  testGetters<T>();
  testIndexRead<T>();
  testIndexReadOnNonConstPoint<T>();
  testEqualityHolds<T>();
  testEqualityFailsWhenAComponentDiffers<T>();
  testInequalityFailsForEqualPoints<T>();
  testInequalityHoldsWhenAComponentDiffers<T>();
  testAddition<T>();
  testAdditionLeavesItsOperands<T>();
  testMultiplyScalar<T>();
  testMultiplyScalarLeavesItsOperand<T>();
  testMatrixMultiply<T>();
  testMatrixMultiplyTranslates<T>();
  testMatrixMultiplyDividesByW<T>();
  testMatrixMultiplyLeavesAZeroWUndivided<T>();
  testAdditionRoundsAtItsOwnPrecision<T>();
  testMultiplyScalarRoundsAtItsOwnPrecision<T>();
  testMatrixMultiplyRoundsAtItsOwnPrecision<T>();
}

} // namespace

int main() {
  runAll<RtFloat>();
  runAll<gman::PartnerReal>();
  return checkSummary("pointtemplate: all checks passed");
}
