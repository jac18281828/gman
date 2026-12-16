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
 * gman::Matrix4<T> for RtFloat and gman::PartnerReal, one named check per
 * member and instance: constructors, copies and copies through std::move,
 * the transform builders and their composition, determinant and inverse, p3m
 * and p4m, the scalar and matrix operators, indexing and get(). A
 * failure names the member, the instance, the matrix entry, and the expected
 * and actual values. gman::transformPoint and gman::transformDirection, which
 * exist for RtFloat alone, are checked at the end.
 */

#include <cmath>
#include <cstddef>
#include <format>
#include <limits>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "geometrycheck.h"
#include "gmanerror.h"
#include "gmanmatrix4.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

using namespace geometrycheck;

template <typename T> std::string label(std::string const& name) { return member<T>("Matrix4", name); }

template <typename T> std::vector<T> identityEntries() { return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; }

template <typename T> gman::Matrix4<T> matrixOf(std::vector<T> const& entries) {
  T array[4][4];
  for (auto i = std::size_t{0}; i < 4; ++i) {
    for (auto j = std::size_t{0}; j < 4; ++j) {
      array[i][j] = entries[4 * i + j];
    }
  }
  return gman::Matrix4<T>(array);
}

template <typename T> gman::Matrix4<T> identityWith(std::size_t i, std::size_t j, T value) {
  T array[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
  array[i][j] = value;
  return gman::Matrix4<T>(array);
}

template <typename T> std::vector<T> inverseEntries(gman::Matrix4<T> const& m) {
  const auto inverse = m.inverted();
  if (!inverse) {
    return {};
  }
  return partsOf(*inverse);
}

template <typename T> gman::Matrix4<T> denseMatrix() {
  return matrixOf<T>({2, 0, 1, 0, 1, 3, 0, 1, 0, 1, 4, 2, 1, 0, 2, 5});
}

template <typename T> gman::Matrix4<T> evenDeterminantMatrix() {
  return matrixOf<T>({1, 2, 2, 0, 4, 3, 4, 1, 1, 3, 3, 0, 4, 1, 3, 0});
}

template <typename T> gman::Matrix4<T> zeroRowMatrix() {
  return matrixOf<T>({1, 2, 3, 4, 5, 6, 7, 8, 0, 0, 0, 0, 13, 14, 15, 16});
}

template <typename T> gman::Matrix4<T> oddDeterminantMatrix() {
  return matrixOf<T>({2, 3, 3, 3, 1, 1, 0, 0, 2, 2, 2, 3, 2, 3, 4, 1});
}

template <typename T> void testDefaultConstructorIsTheIdentity() {
  expectExact(label<T>("Matrix4() is the identity"), gman::Matrix4<T>(), identityEntries<T>());
}

template <typename T> void testArrayConstructorFromRtFloat() {
  const RtFloat source[4][4] = {{0.5, 1, 1.5, 2}, {2.5, 3, 3.5, 4}, {4.5, 5, 5.5, 6}, {6.5, 7, 7.5, 8}};
  const auto m = gman::Matrix4<T>(source);
  expectExact(label<T>("Matrix4(RtFloat const (*)[4])"), m,
              {0.5, 1, 1.5, 2, 2.5, 3, 3.5, 4, 4.5, 5, 5.5, 6, 6.5, 7, 7.5, 8});
}

template <typename T> void testArrayConstructorFromPartnerReal() {
  const gman::PartnerReal source[4][4] = {{0.5, 1, 1.5, 2}, {2.5, 3, 3.5, 4}, {4.5, 5, 5.5, 6}, {6.5, 7, 7.5, 8}};
  const auto m = gman::Matrix4<T>(source);
  expectExact(label<T>("Matrix4(PartnerReal const (*)[4])"), m,
              {0.5, 1, 1.5, 2, 2.5, 3, 3.5, 4, 4.5, 5, 5.5, 6, 6.5, 7, 7.5, 8});
}

template <typename T> void testConvertingConstructor() {
  using U = OtherInstance<T>;
  U entries[4][4];
  auto expected = std::vector<T>();
  for (auto i = std::size_t{0}; i < 4; ++i) {
    for (auto j = std::size_t{0}; j < 4; ++j) {
      entries[i][j] = static_cast<U>(4 * i + j + 1) / 3;
      expected.push_back(static_cast<T>(entries[i][j]));
    }
  }
  const auto source = gman::Matrix4<U>(entries);
  expectExact(label<T>("Matrix4(Matrix4<U> const&)"), gman::Matrix4<T>(source), expected);
}

template <typename T> void testCopyConstruct() {
  const auto source = sequentialMatrix<T>();
  const auto copy = source;
  expectExact(label<T>("Matrix4(Matrix4 const&)"), copy, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16});
}

template <typename T> void testCopyConstructIsIndependent() {
  const auto source = sequentialMatrix<T>();
  auto copy = source;
  copy = copy * T(99);
  expectExact(label<T>("Matrix4(Matrix4 const&) copies, not aliases"), source,
              {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16});
}

template <typename T> void testCopyAssign() {
  const auto source = sequentialMatrix<T>();
  auto target = gman::Matrix4<T>();
  auto const& result = (target = source);
  expectExact(label<T>("operator=(Matrix4 const&)"), target, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16});
  expectBool(label<T>("operator=(Matrix4 const&) returns *this"), &result == &target, true);
}

template <typename T> void testCopyConstructViaStdMove() {
  auto source = sequentialMatrix<T>();
  const auto moved = std::move(source);
  expectExact(label<T>("Matrix4(Matrix4 const&) via std::move"), moved,
              {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16});
}

template <typename T> void testCopyAssignViaStdMove() {
  auto source = sequentialMatrix<T>();
  auto target = gman::Matrix4<T>();
  target = std::move(source);
  expectExact(label<T>("operator=(Matrix4 const&) via std::move"), target,
              {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16});
}

template <typename T> void testProductAppliesTheRightOperandAfterTheLeft() {
  const auto translation = gman::trans<T>(1, 2, 3);
  const auto scaling = gman::scale<T>(2, 3, 4);
  expectExact(label<T>("product of a translation and a scale"), translation * scaling,
              {2, 0, 0, 0, 0, 3, 0, 0, 0, 0, 4, 0, 2, 6, 12, 1});
}

template <typename T> void testProductTheOtherWay() {
  const auto translation = gman::trans<T>(1, 2, 3);
  const auto scaling = gman::scale<T>(2, 3, 4);
  expectExact(label<T>("product of a scale and a translation"), scaling * translation,
              {2, 0, 0, 0, 0, 3, 0, 0, 0, 0, 4, 0, 1, 2, 3, 1});
}

template <typename T> void testPersp() {
  const auto m = gman::persp<T>(90);
  expectClose(label<T>("persp of 90 degrees"), m, {1, 0, 0, 1, 0, 1, 0, -1, 0, 0, 1, 1, 0, 0, 0, 0}, 2);
}

template <typename T> void testPerspRoundsAtItsOwnPrecision() {
  const auto m = gman::persp<T>(60);
  constexpr T t = std::numbers::inv_sqrt3_v<T>;
  expectClose(label<T>("persp of 60 degrees"), m, {1, 0, 0, t, 0, 1, 0, -t, 0, 0, 1, t, 0, 0, 0, 0}, 2);
}

template <typename T> void testTrans() {
  const auto m = gman::trans<T>(1, 2, 3);
  expectExact(label<T>("trans"), m, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1, 2, 3, 1});
}

template <typename T> void testRotQuarterTurnAboutZ() {
  const auto m = gman::rot<T>(std::numbers::pi_v<T> / 2, 0, 0, 1);
  expectClose(label<T>("rot a quarter turn about z"), m, {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, 4);
}

template <typename T> void testRotQuarterTurnAboutANormalizedAxisOfLengthTwo() {
  const auto axis = gman::normalized(gman::Vector<T>(0, 0, 2)).value();
  const auto m = gman::rot<T>(std::numbers::pi_v<T> / 2, axis.getX(), axis.getY(), axis.getZ());
  expectClose(label<T>("rot about a normalized axis of length 2"), m, {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1},
              4);
}

template <typename T> void testRotThirdTurnAboutTheDiagonal() {
  const auto axis = gman::normalized(gman::Vector<T>(1, 1, 1)).value();
  const auto m = gman::rot<T>(T(2) * std::numbers::pi_v<T> / 3, axis.getX(), axis.getY(), axis.getZ());
  expectClose(label<T>("rot a third turn about (1, 1, 1)"), m, {0, 1, 0, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 1}, 8);
}

template <typename T> void testScale() {
  const auto m = gman::scale<T>(2, 3, 4);
  expectExact(label<T>("scale"), m, {2, 0, 0, 0, 0, 3, 0, 0, 0, 0, 4, 0, 0, 0, 0, 1});
}

template <typename T> void testSkew() {
  auto a = gman::Vector<T>(0, 1, 0);
  auto b = gman::Vector<T>(1, 0, 0);
  const auto m = gman::skew<T>(45, a, b);
  expectClose(label<T>("skew of 45 degrees"), m, {1, 0, 0, 0, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, 4);
}

template <typename T> void testSkewRoundsAtItsOwnPrecision() {
  auto a = gman::Vector<T>(0, 1, 0);
  auto b = gman::Vector<T>(1, 0, 0);
  const auto m = gman::skew<T>(30, a, b);
  constexpr T t = std::numbers::inv_sqrt3_v<T>;
  expectClose(label<T>("skew of 30 degrees"), m, {1, 0, 0, 0, t, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, 8);
}

template <typename F> void expectGMANError(std::string const& what, RtInt code, F&& action) {
  auto thrownCode = RtInt{0};
  auto thrownSeverity = RtInt{0};
  auto thrown = false;
  try {
    action();
  } catch (GMANError const& error) {
    thrown = true;
    thrownCode = error.getCode();
    thrownSeverity = error.getSeverity();
  }
  check(thrown, std::format("{} : expected a throw", what));
  check(thrown && thrownCode == code && thrownSeverity == RIE_ERROR,
        std::format("{} : expected code {} at severity {}, got code {} at severity {}", what, code, RIE_ERROR,
                    thrownCode, thrownSeverity));
}

template <typename T> void testSkewTooLargeThrows() {
  const auto a = gman::Vector<T>(0, 1, 0);
  const auto b = gman::Vector<T>(1, 0, 0);
  expectGMANError(label<T>("skew of 135 degrees"), RIE_CONSISTENCY,
                  [&] { static_cast<void>(gman::skew<T>(135, a, b)); });
}

template <typename T> void testSkewRefusesADegeneratePair() {
  const auto zero = gman::Vector<T>(0, 0, 0);
  const auto unitX = gman::Vector<T>(1, 0, 0);
  const auto unitY = gman::Vector<T>(0, 1, 0);
  const auto negativeX = gman::Vector<T>(-1, 0, 0);
  for (const auto angle : {T(30), T(-30)}) {
    const auto suffix = std::format(" at {} degrees", angle);
    expectGMANError(label<T>("skew with a zero b" + suffix), RIE_MATH,
                    [&] { static_cast<void>(gman::skew<T>(angle, unitY, zero)); });
    expectGMANError(label<T>("skew with a zero a" + suffix), RIE_MATH,
                    [&] { static_cast<void>(gman::skew<T>(angle, zero, unitY)); });
    expectGMANError(label<T>("skew with a parallel pair" + suffix), RIE_MATH,
                    [&] { static_cast<void>(gman::skew<T>(angle, unitX, unitX)); });
    expectGMANError(label<T>("skew with an antiparallel pair" + suffix), RIE_MATH,
                    [&] { static_cast<void>(gman::skew<T>(angle, unitX, negativeX)); });
  }
  expectGMANError(label<T>("skew of a parallel pair at 135 degrees"), RIE_MATH,
                  [&] { static_cast<void>(gman::skew<T>(135, unitX, unitX)); });
}

template <typename T> void testSkewRefusesWhatEachGuardAloneCatches() {
  const auto unitX = gman::Vector<T>(1, 0, 0);
  const auto unitY = gman::Vector<T>(0, 1, 0);
  const auto infinite = gman::Vector<T>(std::numeric_limits<T>::infinity(), 0, 0);
  expectGMANError(label<T>("skew with an infinite a at 30 degrees"), RIE_MATH,
                  [&] { static_cast<void>(gman::skew<T>(30, infinite, unitY)); });

  const auto nearlyParallel = gman::normalized(gman::Vector<T>(1, std::numeric_limits<T>::epsilon() / 4, 0)).value();
  expectGMANError(label<T>("skew with a nearly parallel pair whose remainder is orthogonal to a at -30 degrees"),
                  RIE_MATH, [&] { static_cast<void>(gman::skew<T>(-30, unitX, nearlyParallel)); });
}

template <typename T> void testPrjPersp() {
  const auto m = gman::prjPersp<T>(90, 1, 3);
  expectClose(label<T>("prjPersp of 90 degrees from 1 to 3"), m, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 2, -3, 0, 0, 1, 0}, 2);
}

template <typename T> void testPrjPerspRoundsAtItsOwnPrecision() {
  const auto m = gman::prjPersp<T>(60, 1, 4);
  constexpr T s = std::numbers::sqrt3_v<T>;
  expectClose(label<T>("prjPersp of 60 degrees from 1 to 4"), m,
              {s, 0, 0, 0, 0, s, 0, 0, 0, 0, T(5) / 3, -T(8) / 3, 0, 0, 1, 0}, 4);
}

template <typename T> void testPrjOrtho() {
  const auto m = gman::prjOrtho<T>(1, 5);
  expectExact(label<T>("prjOrtho from 1 to 5"), m, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0.5, -1.5, 0, 0, 0, 1});
}

template <typename T> void testPrjOrthoRoundsAtItsOwnPrecision() {
  const auto m = gman::prjOrtho<T>(1, 4);
  expectClose(label<T>("prjOrtho from 1 to 4"), m, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, T(2) / 3, -T(5) / 3, 0, 0, 0, 1}, 2);
}

template <typename T> void testDeterminantOfTheIdentity() {
  auto m = gman::Matrix4<T>();
  expectExact(label<T>("determinant of the identity"), m.determinant(), 1);
}

template <typename T> void testDeterminantOfAScale() {
  const auto m = gman::scale<T>(2, 3, 4);
  expectExact(label<T>("determinant of a scale"), m.determinant(), 24);
}

template <typename T> void testDeterminantOfADenseMatrix() {
  auto m = denseMatrix<T>();
  expectClose(label<T>("determinant of a dense matrix"), m.determinant(), 110, 4);
}

template <typename T> void testDeterminantOfASingularMatrix() {
  auto m = sequentialMatrix<T>();
  expectClose(label<T>("determinant of a singular matrix"), m.determinant(), 0, 4);
}

template <typename T> void testInvertAScale() {
  const auto m = gman::scale<T>(2, 4, 8);
  expectExact(label<T>("invert of a scale"), inverseEntries(m),
              {0.5, 0, 0, 0, 0, 0.25, 0, 0, 0, 0, 0.125, 0, 0, 0, 0, 1});
}

template <typename T> void testInvertWithAPowerOfTwoDeterminant() {
  expectClose(label<T>("invert of a matrix with determinant 2"), inverseEntries(evenDeterminantMatrix<T>()),
              {3, 0, -2, 0, 4.5, 0, -2.5, -0.5, -5.5, 0, 3.5, 0.5, -3.5, 1, 1.5, -0.5}, 4);
}

template <typename T> void testInvertRoundsAtItsOwnPrecision() {
  constexpr T numerators[16] = {-10, 3, 9, 3, 10, 4, -9, -3, -3, -4, 2, 3, 2, -2, 1, -2};
  auto expected = std::vector<T>();
  for (const auto numerator : numerators) {
    expected.push_back(numerator / 7);
  }
  expectClose(label<T>("invert of a matrix with determinant 7"), inverseEntries(oddDeterminantMatrix<T>()), expected,
              4);
}

template <typename T> void testInvertASingularMatrixHasNoInverse() {
  expectBool(label<T>("invert of a singular matrix"), zeroRowMatrix<T>().inverted().has_value(), false);
}

template <typename T> void testInvertAUniformScaleWhoseCofactorProductsUnderflow() {
  constexpr T s = std::numeric_limits<T>::min() * 16;
  constexpr T reciprocalOfS = T(1) / s;
  expectClose(label<T>("invert of a uniform scale whose cofactor products underflow"),
              inverseEntries(gman::scale<T>(s, s, s)),
              {reciprocalOfS, 0, 0, 0, 0, reciprocalOfS, 0, 0, 0, 0, reciprocalOfS, 0, 0, 0, 0, 1}, 4);
}

template <typename T> void testInvertAMatrixWhoseInverseOverflowsHasNoInverse() {
  const auto m = gman::scale<T>(std::numeric_limits<T>::denorm_min(), 1, 1);
  expectBool(label<T>("invert of a matrix whose inverse overflows"), m.inverted().has_value(), false);
}

template <typename T> void testInvertAMatrixHoldingNaNHasNoInverse() {
  const auto m = gman::trans<T>(std::numeric_limits<T>::quiet_NaN(), 0, 0);
  expectBool(label<T>("invert of a matrix holding NaN"), m.inverted().has_value(), false);
}

template <typename T> void testInvertAMatrixHoldingAnInfinityHasNoInverse() {
  const auto m = gman::trans<T>(std::numeric_limits<T>::infinity(), 0, 0);
  expectBool(label<T>("invert of a matrix holding infinity"), m.inverted().has_value(), false);
}

template <typename T> void testMultiplyScalar() {
  const auto scaled = sequentialMatrix<T>() * T(2);
  expectExact(label<T>("operator*(T)"), scaled, {2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30, 32});
}

template <typename T> void testMultiplyScalarLeavesItsOperand() {
  const auto m = sequentialMatrix<T>();
  static_cast<void>(m * T(2));
  expectExact(label<T>("operator*(T) leaves its operand"), m, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16});
}

template <typename T> void testMultiplyMatrix() {
  const auto product = sequentialMatrix<T>() * denseMatrix<T>();
  expectExact(label<T>("operator*(Matrix4)"), product,
              {8, 9, 21, 28, 24, 25, 49, 60, 40, 41, 77, 92, 56, 57, 105, 124});
}

template <typename T> void testMultiplyMatrixTheOtherWay() {
  const auto product = denseMatrix<T>() * sequentialMatrix<T>();
  expectExact(label<T>("operator*(Matrix4) in the other order"), product,
              {11, 14, 17, 20, 29, 34, 39, 44, 67, 74, 81, 88, 84, 92, 100, 108});
}

template <typename T> void testMultiplyMatrixLeavesItsOperands() {
  const auto a = sequentialMatrix<T>();
  const auto b = denseMatrix<T>();
  static_cast<void>(a * b);
  expectExact(label<T>("operator*(Matrix4) leaves the left operand"), a,
              {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16});
  expectExact(label<T>("operator*(Matrix4) leaves the right operand"), b,
              {2, 0, 1, 0, 1, 3, 0, 1, 0, 1, 4, 2, 1, 0, 2, 5});
}

template <typename T> void testAddition() {
  const auto sum = sequentialMatrix<T>() + denseMatrix<T>();
  expectExact(label<T>("operator+(Matrix4)"), sum, {3, 2, 4, 4, 6, 9, 7, 9, 9, 11, 15, 14, 14, 14, 17, 21});
}

template <typename T> void testIndexRead() {
  auto m = sequentialMatrix<T>();
  expectExact(label<T>("operator[](0)[0]"), m[0][0], 1);
  expectExact(label<T>("operator[](1)[2]"), m[1][2], 7);
  expectExact(label<T>("operator[](3)[1]"), m[3][1], 14);
}

template <typename T> void testIndexReadConst() {
  const auto m = sequentialMatrix<T>();
  expectExact(label<T>("operator[](0)[0] const"), m[0][0], 1);
  expectExact(label<T>("operator[](1)[2] const"), m[1][2], 7);
  expectExact(label<T>("operator[](3)[1] const"), m[3][1], 14);
}

template <typename T> void testGet() {
  const auto m = sequentialMatrix<T>();
  expectExact(label<T>("get"), m.get(), {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16});
}

template <typename T> void testGetRefersToTheMatrixStorage() {
  const auto m = sequentialMatrix<T>();
  expectBool(label<T>("get refers to the matrix's own storage"), &m.get()[0][0] == &m[0][0], true);
}

template <typename T> void testP3mTranslates() {
  const auto m = gman::trans<T>(10, 20, 30);
  T source[3] = {1, 2, 3};
  T destination[3];
  m.p3m(1, source, destination);
  expectExact(label<T>("p3m by a translation"), std::vector<T>(destination, destination + 3), {11, 22, 33});
}

template <typename T> void testP3mTransformsEachPoint() {
  const auto m = matrixOf<T>({1, 2, 3, 0, 4, 5, 6, 0, 7, 8, 9, 0, 10, 11, 12, 1});
  T source[6] = {1, 2, 3, 4, 5, 6};
  T destination[6];
  m.p3m(2, source, destination);
  expectExact(label<T>("p3m of two points"), std::vector<T>(destination, destination + 6), {40, 47, 54, 76, 92, 108});
}

template <typename T> void testP3mDividesByW() {
  const auto m = identityWith<T>(3, 3, 2);
  T source[3] = {2, 4, 6};
  T destination[3];
  m.p3m(1, source, destination);
  expectExact(label<T>("p3m divides by w of 2"), std::vector<T>(destination, destination + 3), {1, 2, 3});
}

template <typename T> void testP3mDividesByWRoundsAtItsOwnPrecision() {
  const auto m = identityWith<T>(3, 3, 3);
  T source[3] = {1, 2, 3};
  T destination[3];
  m.p3m(1, source, destination);
  expectClose(label<T>("p3m divides by w of 3"), std::vector<T>(destination, destination + 3), {T(1) / 3, T(2) / 3, 1},
              2);
}

template <typename T> void testP3mLeavesAPointWhoseWIsZero() {
  const auto m = identityWith<T>(3, 3, 0);
  T source[3] = {1, 2, 3};
  T destination[3];
  m.p3m(1, source, destination);
  expectExact(label<T>("p3m with w of 0 does not divide"), std::vector<T>(destination, destination + 3), {1, 2, 3});
}

template <typename T> void testP4m() {
  const auto m = sequentialMatrix<T>();
  T source[4] = {1, 2, 3, 4};
  T destination[4];
  m.p4m(1, source, destination);
  expectExact(label<T>("p4m"), std::vector<T>(destination, destination + 4), {90, 100, 110, 120});
}

template <typename T> void testP4mTransformsEachPoint() {
  const auto m = sequentialMatrix<T>();
  T source[8] = {1, 2, 3, 4, 0, 1, 0, 0};
  T destination[8];
  m.p4m(2, source, destination);
  expectExact(label<T>("p4m of two points"), std::vector<T>(destination, destination + 8),
              {90, 100, 110, 120, 5, 6, 7, 8});
}

template <typename T> void testP4mKeepsW() {
  const auto m = identityWith<T>(3, 3, 2);
  T source[4] = {1, 2, 3, 4};
  T destination[4];
  m.p4m(1, source, destination);
  expectExact(label<T>("p4m does not divide by w"), std::vector<T>(destination, destination + 4), {1, 2, 3, 8});
}

void testTransformPoint() {
  const auto m = gman::scale<RtFloat>(2, 3, 4) * gman::trans<RtFloat>(10, 20, 30);
  const auto p = gman::transformPoint(m, gman::Point<RtFloat>(1, 2, 3));
  expectExact("gman::transformPoint", p, {12, 26, 42});
}

void testTransformDirection() {
  const auto m = gman::scale<RtFloat>(2, 3, 4) * gman::trans<RtFloat>(10, 20, 30);
  const auto v = gman::transformDirection(m, gman::Vector<RtFloat>(1, 2, 3));
  expectExact("gman::transformDirection", v, {2, 6, 12});
}

void testTransformDirectionIgnoresTheTranslationRow() {
  constexpr RtFloat infinity = std::numeric_limits<RtFloat>::infinity();
  constexpr RtFloat nan = std::numeric_limits<RtFloat>::quiet_NaN();
  const RtFloat poisoned[4][4] = {{2, 0, 0, 0}, {0, 3, 0, 0}, {0, 0, 4, 0}, {infinity, nan, 5, 1}};
  const RtFloat zeroed[4][4] = {{2, 0, 0, 0}, {0, 3, 0, 0}, {0, 0, 4, 0}, {0, 0, 0, 0}};
  const auto direction = gman::Vector<RtFloat>(1, 2, 3);
  const auto got = gman::transformDirection(gman::Matrix4<RtFloat>(poisoned), direction);
  expectExact("gman::transformDirection with infinity and NaN in row 3", got,
              partsOf(gman::transformDirection(gman::Matrix4<RtFloat>(zeroed), direction)));
  expectBool("gman::transformDirection with infinity and NaN in row 3 is finite",
             std::isfinite(got.getX()) && std::isfinite(got.getY()) && std::isfinite(got.getZ()), true);
}

template <typename T> gman::Matrix4<T> diagonalMatrix(T a, T b, T c, T d) {
  const T array[4][4] = {{a, 0, 0, 0}, {0, b, 0, 0}, {0, 0, c, 0}, {0, 0, 0, d}};
  return gman::Matrix4<T>(array);
}

template <typename T> std::vector<T> diagonalEntries(T a, T b, T c, T d) {
  return {a, 0, 0, 0, 0, b, 0, 0, 0, 0, c, 0, 0, 0, 0, d};
}

template <typename T> gman::Matrix4<T> firstWitness() {
  return diagonalMatrix<T>(reciprocal<T, 3>, reciprocal<T, 7>, reciprocal<T, 11>, 1);
}

template <typename T> gman::Matrix4<T> secondWitness() {
  return diagonalMatrix<T>(reciprocal<T, 5>, reciprocal<T, 13>, reciprocal<T, 17>, 1);
}

template <typename T> void testMultiplyMatrixRoundsAtItsOwnPrecision() {
  expectClose(label<T>("operator*(Matrix4) of non-dyadic entries"), firstWitness<T>() * secondWitness<T>(),
              diagonalEntries<T>(T(1) / 15, T(1) / 91, T(1) / 187, 1), 2);
}

template <typename T> void testAdditionRoundsAtItsOwnPrecision() {
  expectClose(label<T>("operator+(Matrix4) of non-dyadic entries"), firstWitness<T>() + secondWitness<T>(),
              diagonalEntries<T>(T(8) / 15, T(20) / 91, T(28) / 187, 2), 2);
}

template <typename T> void testMultiplyScalarRoundsAtItsOwnPrecision() {
  expectClose(label<T>("operator*(T) of non-dyadic entries"), firstWitness<T>() * reciprocal<T, 19>,
              diagonalEntries<T>(T(1) / 57, T(1) / 133, T(1) / 209, T(1) / 19), 2);
}

template <typename T> void runAll() {
  testDefaultConstructorIsTheIdentity<T>();
  testArrayConstructorFromRtFloat<T>();
  testArrayConstructorFromPartnerReal<T>();
  testConvertingConstructor<T>();
  testCopyConstruct<T>();
  testCopyConstructIsIndependent<T>();
  testCopyAssign<T>();
  testCopyConstructViaStdMove<T>();
  testCopyAssignViaStdMove<T>();
  testProductAppliesTheRightOperandAfterTheLeft<T>();
  testProductTheOtherWay<T>();
  testPersp<T>();
  testPerspRoundsAtItsOwnPrecision<T>();
  testTrans<T>();
  testRotQuarterTurnAboutZ<T>();
  testRotQuarterTurnAboutANormalizedAxisOfLengthTwo<T>();
  testRotThirdTurnAboutTheDiagonal<T>();
  testScale<T>();
  testSkew<T>();
  testSkewRoundsAtItsOwnPrecision<T>();
  testSkewTooLargeThrows<T>();
  testSkewRefusesADegeneratePair<T>();
  testSkewRefusesWhatEachGuardAloneCatches<T>();
  testPrjPersp<T>();
  testPrjPerspRoundsAtItsOwnPrecision<T>();
  testPrjOrtho<T>();
  testPrjOrthoRoundsAtItsOwnPrecision<T>();
  testDeterminantOfTheIdentity<T>();
  testDeterminantOfAScale<T>();
  testDeterminantOfADenseMatrix<T>();
  testDeterminantOfASingularMatrix<T>();
  testInvertAScale<T>();
  testInvertWithAPowerOfTwoDeterminant<T>();
  testInvertRoundsAtItsOwnPrecision<T>();
  testInvertASingularMatrixHasNoInverse<T>();
  testInvertAUniformScaleWhoseCofactorProductsUnderflow<T>();
  testInvertAMatrixWhoseInverseOverflowsHasNoInverse<T>();
  testInvertAMatrixHoldingNaNHasNoInverse<T>();
  testInvertAMatrixHoldingAnInfinityHasNoInverse<T>();
  testMultiplyScalar<T>();
  testMultiplyScalarLeavesItsOperand<T>();
  testMultiplyMatrix<T>();
  testMultiplyMatrixTheOtherWay<T>();
  testMultiplyMatrixLeavesItsOperands<T>();
  testAddition<T>();
  testIndexRead<T>();
  testIndexReadConst<T>();
  testGet<T>();
  testGetRefersToTheMatrixStorage<T>();
  testP3mTranslates<T>();
  testP3mTransformsEachPoint<T>();
  testP3mDividesByW<T>();
  testP3mDividesByWRoundsAtItsOwnPrecision<T>();
  testP3mLeavesAPointWhoseWIsZero<T>();
  testP4m<T>();
  testP4mTransformsEachPoint<T>();
  testP4mKeepsW<T>();
  testMultiplyMatrixRoundsAtItsOwnPrecision<T>();
  testAdditionRoundsAtItsOwnPrecision<T>();
  testMultiplyScalarRoundsAtItsOwnPrecision<T>();
}

} // namespace

int main() {
  runAll<RtFloat>();
  runAll<gman::PartnerReal>();
  testTransformPoint();
  testTransformDirection();
  testTransformDirectionIgnoresTheTranslationRow();
  return checkSummary("matrix4template: all checks passed");
}
