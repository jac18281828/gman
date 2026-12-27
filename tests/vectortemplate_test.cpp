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
 * gman::Vector<T> for RtFloat and gman::WideReal, one named check per member
 * and instance: constructors, copies and copies through std::move, accessors,
 * indexing, every arithmetic operator, dot, cross, gman::magnitude and
 * gman::normalized. A failure names the member, the instance, the component, and
 * the expected and actual values.
 */

#include <cmath>
#include <limits>
#include <numbers>
#include <string>
#include <utility>

#include "check.h"
#include "geometrycheck.h"
#include "gmanmatrix4.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

using namespace geometrycheck;

template <typename T> std::string label(std::string const& name) { return member<T>("Vector", name); }

template <typename T> void testDefaultConstructor() {
  const auto v = gman::Vector<T>();
  expectExact(label<T>("Vector()"), v, {0, 0, 0});
}

template <typename T> void testComponentConstructor() {
  const auto v = gman::Vector<T>(1, 2, 3);
  expectExact(label<T>("Vector(x, y, z)"), v, {1, 2, 3});
}

template <typename T> void testPointerConstructorFromRtFloat() {
  constexpr RtFloat parts[3] = {4.5, 5.25, 6.125};
  const auto v = gman::Vector<T>(parts);
  expectExact(label<T>("Vector(RtFloat const*)"), v, {4.5, 5.25, 6.125});
}

template <typename T> void testPointerConstructorFromWideReal() {
  constexpr gman::WideReal parts[3] = {4.5, 5.25, 6.125};
  const auto v = gman::Vector<T>(parts);
  expectExact(label<T>("Vector(WideReal const*)"), v, {4.5, 5.25, 6.125});
}

template <typename T> void testConvertingConstructor() {
  using U = OtherInstance<T>;
  const auto source = gman::Vector<U>(U(1) / 3, U(2) / 7, U(-5) / 11);
  const auto converted = gman::Vector<T>(source);
  expectExact(label<T>("Vector(Vector<U> const&)"), converted,
              {static_cast<T>(source.getX()), static_cast<T>(source.getY()), static_cast<T>(source.getZ())});
}

template <typename T> void testPointConstructor() {
  const auto v = gman::Vector<T>(gman::Point<T>(1, 2, 3));
  expectExact(label<T>("Vector(Point const&)"), v, {1, 2, 3});
}

template <typename T> void testPointPairConstructor() {
  const auto v = gman::Vector<T>(gman::Point<T>(1, 2, 3), gman::Point<T>(5, 9, 14));
  expectExact(label<T>("Vector(Point a, Point b) is b - a"), v, {4, 7, 11});
}

template <typename T> void testCopyConstruct() {
  const auto source = gman::Vector<T>(1, 2, 3);
  const auto copy = source;
  expectExact(label<T>("Vector(Vector const&)"), copy, {1, 2, 3});
}

template <typename T> void testCopyConstructIsIndependent() {
  const auto source = gman::Vector<T>(1, 2, 3);
  auto copy = source;
  copy = copy.withX(99);
  expectExact(label<T>("Vector(Vector const&) copies, not aliases"), source, {1, 2, 3});
}

template <typename T> void testCopyAssign() {
  const auto source = gman::Vector<T>(1, 2, 3);
  auto target = gman::Vector<T>(9, 9, 9);
  auto const& result = (target = source);
  expectExact(label<T>("operator=(Vector const&)"), target, {1, 2, 3});
  expectBool(label<T>("operator=(Vector const&) returns *this"), &result == &target, true);
}

template <typename T> void testCopyConstructViaStdMove() {
  auto source = gman::Vector<T>(1, 2, 3);
  const auto moved = std::move(source);
  expectExact(label<T>("Vector(Vector const&) via std::move"), moved, {1, 2, 3});
}

template <typename T> void testCopyAssignViaStdMove() {
  auto source = gman::Vector<T>(1, 2, 3);
  auto target = gman::Vector<T>(9, 9, 9);
  target = std::move(source);
  expectExact(label<T>("operator=(Vector const&) via std::move"), target, {1, 2, 3});
}

template <typename T> void testGetters() {
  const auto v = gman::Vector<T>(1, 2, 3);
  expectExact(label<T>("getX"), v.getX(), 1);
  expectExact(label<T>("getY"), v.getY(), 2);
  expectExact(label<T>("getZ"), v.getZ(), 3);
}

template <typename T> void testIndexRead() {
  auto v = gman::Vector<T>(1, 2, 3);
  expectExact(label<T>("operator[](0)"), v[0], 1);
  expectExact(label<T>("operator[](1)"), v[1], 2);
  expectExact(label<T>("operator[](2)"), v[2], 3);
}

template <typename T> void testIndexReadConst() {
  const auto v = gman::Vector<T>(1, 2, 3);
  expectExact(label<T>("operator[](0) const"), v[0], 1);
  expectExact(label<T>("operator[](1) const"), v[1], 2);
  expectExact(label<T>("operator[](2) const"), v[2], 3);
}

template <typename T> void testConvertToPoint() {
  auto v = gman::Vector<T>(1, 2, 3);
  const auto p = static_cast<gman::Point<T>>(v);
  expectExact(label<T>("operator Point<T>()"), p, {1, 2, 3});
}

template <typename T> void testAssignPoint() {
  auto v = gman::Vector<T>(9, 9, 9);
  auto const& result = (v = gman::Point<T>(1, 2, 3));
  expectExact(label<T>("operator=(Point const&)"), v, {1, 2, 3});
  expectBool(label<T>("operator=(Point const&) returns *this"), &result == &v, true);
}

template <typename T> void testAddition() {
  const auto sum = gman::Vector<T>(1, 2, 3) + gman::Vector<T>(10, 20, 40);
  expectExact(label<T>("operator+(Vector)"), sum, {11, 22, 43});
}

template <typename T> void testSubtraction() {
  const auto difference = gman::Vector<T>(10, 20, 40) - gman::Vector<T>(1, 2, 3);
  expectExact(label<T>("operator-(Vector)"), difference, {9, 18, 37});
}

template <typename T> void testUnaryMinus() {
  const auto negated = -gman::Vector<T>(1, -2, 3);
  expectExact(label<T>("operator-()"), negated, {-1, 2, -3});
}

template <typename T> void testAddScalar() {
  const auto shifted = gman::Vector<T>(1, 2, 3) + T(10);
  expectExact(label<T>("operator+(T)"), shifted, {11, 12, 13});
}

template <typename T> void testSubtractScalar() {
  const auto shifted = gman::Vector<T>(11, 12, 13) - T(10);
  expectExact(label<T>("operator-(T)"), shifted, {1, 2, 3});
}

template <typename T> void testMultiplyScalar() {
  const auto scaled = gman::Vector<T>(1, 2, 3) * T(4);
  expectExact(label<T>("operator*(T)"), scaled, {4, 8, 12});
}

template <typename T> void testDivideScalar() {
  const auto scaled = gman::Vector<T>(1, 2, 3) / T(2);
  expectExact(label<T>("operator/(T)"), scaled, {T(1) / 2, 1, T(3) / 2});
}

template <typename T> void testDivideScalarRoundsAtItsOwnPrecision() {
  const auto scaled = gman::Vector<T>(1, 2, 3) / T(3);
  expectClose(label<T>("operator/(T) by 3"), scaled, {T(1) / 3, T(2) / 3, 1}, 1);
}

template <typename T> void testMatrixMultiply() {
  const auto v = gman::Vector<T>(1, 2, 3);
  expectExact(label<T>("operator*(Matrix4) applies the matrix to a row"), v * sequentialMatrix<T>(), {38, 44, 50});
}

template <typename T> void testMatrixMultiplyDropsTranslation() {
  const auto v = gman::Vector<T>(1, 2, 3);
  expectExact(label<T>("operator*(Matrix4) by a translation leaves the vector"), v * gman::trans<T>(10, 20, 30),
              {1, 2, 3});
}

template <typename T> void testMatrixMultiplyIgnoresW() {
  const T entries[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {2, 4, 6, 2}};
  const auto v = gman::Vector<T>(1, 2, 3);
  expectExact(label<T>("operator*(Matrix4) does not divide by w"), v * gman::Matrix4<T>(entries), {1, 2, 3});
}

template <typename T> void testMatrixMultiplyIgnoresTheTranslationRow() {
  constexpr T infinity = std::numeric_limits<T>::infinity();
  constexpr T nan = std::numeric_limits<T>::quiet_NaN();
  const T poisoned[4][4] = {{2, 1, 0, 0}, {0, 3, 1, 0}, {1, 0, 4, 0}, {infinity, nan, 5, 1}};
  const T zeroed[4][4] = {{2, 1, 0, 0}, {0, 3, 1, 0}, {1, 0, 4, 0}, {0, 0, 0, 0}};
  const auto v = gman::Vector<T>(1, 2, 3);
  const auto got = v * gman::Matrix4<T>(poisoned);
  expectExact(label<T>("operator*(Matrix4) with infinity and NaN in row 3"), got,
              partsOf(v * gman::Matrix4<T>(zeroed)));
  expectBool(label<T>("operator*(Matrix4) with infinity and NaN in row 3 is finite"),
             std::isfinite(got.getX()) && std::isfinite(got.getY()) && std::isfinite(got.getZ()), true);
}

template <typename T> void testDot() {
  const auto d = gman::Vector<T>(1, 2, 3).dot(gman::Vector<T>(4, 5, 6));
  expectExact(label<T>("dot"), d, 32);
}

template <typename T> void testDotRoundsAtItsOwnPrecision() {
  constexpr T ax = T(1) / 3;
  constexpr T ay = T(1) / 7;
  constexpr T az = T(1) / 11;
  constexpr T bx = T(1) / 5;
  constexpr T by = T(1) / 13;
  constexpr T bz = T(1) / 17;
  constexpr T expected = ax * bx + ay * by + az * bz;
  const auto d = gman::Vector<T>(ax, ay, az).dot(gman::Vector<T>(bx, by, bz));
  expectClose(label<T>("dot of non-dyadic components"), d, expected, 2);
}

template <typename T> void testCross() {
  const auto c = gman::Vector<T>(1, 2, 3).cross(gman::Vector<T>(4, 5, 6));
  expectExact(label<T>("cross"), c, {-3, 6, -3});
}

template <typename T> void testCrossFollowsTheRightHandRule() {
  const auto c = gman::Vector<T>(1, 0, 0).cross(gman::Vector<T>(0, 1, 0));
  expectExact(label<T>("cross of x and y is z"), c, {0, 0, 1});
}

template <typename T> void testCrossOfParallelVectorsIsZero() {
  for (auto i = 1; i <= 100; ++i) {
    const auto v = gman::Vector<T>(T(1) / T(i), T(1) / T(i + 2), T(1) / T(i + 5));
    expectExact(label<T>("cross with twice itself"), v.cross(v * T(2)), {0, 0, 0});
    expectExact(label<T>("cross with its own negative"), v.cross(-v), {0, 0, 0});
  }
}

template <typename T> void testMagnitude() {
  auto v = gman::Vector<T>(3, 4, 12);
  expectExact(label<T>("magnitude"), gman::magnitude(v), 13);
}

template <typename T> void testMagnitudeRoundsAtItsOwnPrecision() {
  auto v = gman::Vector<T>(1, 1, 1);
  expectClose(label<T>("magnitude of (1, 1, 1)"), gman::magnitude(v), std::numbers::sqrt3_v<T>, 2);
}

template <typename T> void testNormalized() {
  const auto v = gman::Vector<T>(0, 3, 4);
  expectNormalizedClose(label<T>("normalized"), v, {0, T(3) / 5, T(4) / 5}, 2);
}

template <typename T> void testNormalizedRoundsAtItsOwnPrecision() {
  const auto v = gman::Vector<T>(1, 1, 1);
  constexpr T unit = std::numbers::inv_sqrt3_v<T>;
  expectNormalizedClose(label<T>("normalized of (1, 1, 1)"), v, {unit, unit, unit}, 4);
}

template <typename T> void testNormalizedOfTheZeroVectorIsEmpty() {
  const auto v = gman::Vector<T>(0, 0, 0);
  expectBool(label<T>("normalized of the zero vector"), gman::normalized(v).has_value(), false);
}

template <typename T> void testNormalizedScalesATinyVector() {
  const auto v = gman::Vector<T>(T(1e-11), 0, 0);
  expectNormalizedClose(label<T>("normalized of (1e-11, 0, 0)"), v, {1, 0, 0}, 2);
}

template <typename T> gman::Vector<T> firstWitness() {
  return gman::Vector<T>(reciprocal<T, 3>, reciprocal<T, 7>, reciprocal<T, 11>);
}

template <typename T> gman::Vector<T> secondWitness() {
  return gman::Vector<T>(reciprocal<T, 5>, reciprocal<T, 13>, reciprocal<T, 17>);
}

template <typename T> void testAdditionRoundsAtItsOwnPrecision() {
  expectClose(label<T>("operator+(Vector) of non-dyadic components"), firstWitness<T>() + secondWitness<T>(),
              {T(8) / 15, T(20) / 91, T(28) / 187}, 2);
}

template <typename T> void testSubtractionRoundsAtItsOwnPrecision() {
  expectClose(label<T>("operator-(Vector) of non-dyadic components"), firstWitness<T>() - secondWitness<T>(),
              {T(2) / 15, T(6) / 91, T(6) / 187}, 2);
}

template <typename T> void testAddScalarRoundsAtItsOwnPrecision() {
  expectClose(label<T>("operator+(T) of non-dyadic components"), firstWitness<T>() + reciprocal<T, 19>,
              {T(22) / 57, T(26) / 133, T(30) / 209}, 2);
}

template <typename T> void testSubtractScalarRoundsAtItsOwnPrecision() {
  expectClose(label<T>("operator-(T) of non-dyadic components"), firstWitness<T>() - reciprocal<T, 19>,
              {T(16) / 57, T(12) / 133, T(8) / 209}, 2);
}

template <typename T> void testMultiplyScalarRoundsAtItsOwnPrecision() {
  expectClose(label<T>("operator*(T) of non-dyadic components"), firstWitness<T>() * reciprocal<T, 19>,
              {T(1) / 57, T(1) / 133, T(1) / 209}, 2);
}

template <typename T> void testMatrixMultiplyRoundsAtItsOwnPrecision() {
  expectClose(label<T>("operator*(Matrix4) of non-dyadic entries"), firstWitness<T>() * rowWitnessMatrix<T>(),
              {T(1) / 9, T(1) / 49, T(1) / 121}, 4);
}

template <typename T> void testCrossRoundsAtItsOwnPrecision() {
  expectClose(label<T>("cross of non-dyadic components"), firstWitness<T>().cross(secondWitness<T>()),
              {T(24) / 17017, -T(4) / 2805, -T(4) / 1365}, 2);
}

template <typename T> void runAll() {
  testDefaultConstructor<T>();
  testComponentConstructor<T>();
  testPointerConstructorFromRtFloat<T>();
  testPointerConstructorFromWideReal<T>();
  testConvertingConstructor<T>();
  testPointConstructor<T>();
  testPointPairConstructor<T>();
  testCopyConstruct<T>();
  testCopyConstructIsIndependent<T>();
  testCopyAssign<T>();
  testCopyConstructViaStdMove<T>();
  testCopyAssignViaStdMove<T>();
  testGetters<T>();
  testIndexRead<T>();
  testIndexReadConst<T>();
  testConvertToPoint<T>();
  testAssignPoint<T>();
  testAddition<T>();
  testSubtraction<T>();
  testUnaryMinus<T>();
  testAddScalar<T>();
  testSubtractScalar<T>();
  testMultiplyScalar<T>();
  testDivideScalar<T>();
  testDivideScalarRoundsAtItsOwnPrecision<T>();
  testMatrixMultiply<T>();
  testMatrixMultiplyDropsTranslation<T>();
  testMatrixMultiplyIgnoresW<T>();
  testMatrixMultiplyIgnoresTheTranslationRow<T>();
  testDot<T>();
  testDotRoundsAtItsOwnPrecision<T>();
  testCross<T>();
  testCrossFollowsTheRightHandRule<T>();
  testCrossOfParallelVectorsIsZero<T>();
  testMagnitude<T>();
  testMagnitudeRoundsAtItsOwnPrecision<T>();
  testNormalized<T>();
  testNormalizedRoundsAtItsOwnPrecision<T>();
  testNormalizedOfTheZeroVectorIsEmpty<T>();
  testNormalizedScalesATinyVector<T>();
  testAdditionRoundsAtItsOwnPrecision<T>();
  testSubtractionRoundsAtItsOwnPrecision<T>();
  testAddScalarRoundsAtItsOwnPrecision<T>();
  testSubtractScalarRoundsAtItsOwnPrecision<T>();
  testMultiplyScalarRoundsAtItsOwnPrecision<T>();
  testMatrixMultiplyRoundsAtItsOwnPrecision<T>();
  testCrossRoundsAtItsOwnPrecision<T>();
}

} // namespace

int main() {
  runAll<RtFloat>();
  runAll<gman::WideReal>();
  return checkSummary("vectortemplate: all checks passed");
}
