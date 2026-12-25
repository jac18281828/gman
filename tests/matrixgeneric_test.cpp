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
 * gman::Matrix<T, N> for RtFloat and gman::WideReal at N of 3 and 4: the
 * identity, the determinant and inverse of an integer matrix against the exact
 * fractions, transposed and rowProduct, and the singularity contract. A matrix
 * with an exactly zero row or column has determinant exactly 0 and no inverse;
 * an entry that is NaN makes the determinant NaN and an infinite entry makes it
 * non-finite, also beside a zero column, and neither has an inverse; an inverse
 * that overflows is empty.
 */

#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <limits>
#include <string>
#include <vector>

#include "check.h"
#include "geometrycheck.h"
#include "gmanmatrix.h"
#include "gmanreal.h"
#include "ri.h"

namespace {

using namespace geometrycheck;

template <typename T, std::size_t N> std::string label(std::string const& name) {
  return member<T>("Matrix", std::format("{} at N of {}", name, N));
}

template <typename T, std::size_t N> gman::Matrix<T, N> matrixOf(std::vector<T> const& entries) {
  T array[N][N];
  for (std::size_t i = 0; i < N; ++i) {
    for (std::size_t j = 0; j < N; ++j) {
      array[i][j] = entries[N * i + j];
    }
  }
  return gman::Matrix<T, N>(array);
}

template <typename T, std::size_t N> std::vector<T> identityEntries() {
  auto entries = std::vector<T>();
  for (std::size_t i = 0; i < N; ++i) {
    for (std::size_t j = 0; j < N; ++j) {
      entries.push_back(i == j ? 1 : 0);
    }
  }
  return entries;
}

template <typename T, std::size_t N> std::vector<T> sequentialEntries() {
  auto entries = std::vector<T>();
  for (std::size_t i = 0; i < N * N; ++i) {
    entries.push_back(static_cast<T>(i + 1));
  }
  return entries;
}

template <typename T, std::size_t N> std::vector<T> denseEntries() {
  auto entries = std::vector<T>();
  for (std::size_t i = 0; i < N; ++i) {
    for (std::size_t j = 0; j < N; ++j) {
      entries.push_back(static_cast<T>(1 + (2 * i + 3 * j + i * j) % 5));
    }
  }
  return entries;
}

template <typename T, std::size_t N> std::vector<T> withZeroRow(std::size_t row) {
  auto entries = denseEntries<T, N>();
  for (std::size_t j = 0; j < N; ++j) {
    entries[N * row + j] = 0;
  }
  return entries;
}

template <typename T, std::size_t N> std::vector<T> withZeroColumn(std::size_t column) {
  auto entries = denseEntries<T, N>();
  for (std::size_t i = 0; i < N; ++i) {
    entries[N * i + column] = 0;
  }
  return entries;
}

template <typename T, std::size_t N> std::vector<T> inverseEntries(gman::Matrix<T, N> const& m) {
  const auto inverse = m.inverted();
  if (!inverse) {
    return {};
  }
  return partsOf(*inverse);
}

template <typename T, std::size_t N> struct OddDeterminantCase;

template <typename T> struct OddDeterminantCase<T, 3> {
  static std::vector<T> matrix() { return {2, 0, 1, 1, 3, 0, 0, 1, 4}; }
  static std::vector<T> numerators() { return {12, 1, -3, -4, 8, 1, 1, -2, 6}; }
  static constexpr int determinant = 25;
};

template <typename T> struct OddDeterminantCase<T, 4> {
  static std::vector<T> matrix() { return {2, 3, 3, 3, 1, 1, 0, 0, 2, 2, 2, 3, 2, 3, 4, 1}; }
  static std::vector<T> numerators() { return {-10, 3, 9, 3, 10, 4, -9, -3, -3, -4, 2, 3, 2, -2, 1, -2}; }
  static constexpr int determinant = 7;
};

template <typename T, std::size_t N> void testDefaultConstructorIsTheIdentity() {
  expectExact(label<T, N>("Matrix() is the identity"), gman::Matrix<T, N>(), identityEntries<T, N>());
}

template <typename T, std::size_t N> void testDeterminantAndInverseOfAnIntegerMatrix() {
  using Case = OddDeterminantCase<T, N>;
  const auto m = matrixOf<T, N>(Case::matrix());
  expectClose(label<T, N>("determinant of an integer matrix"), m.determinant(), Case::determinant, 4);
  auto expected = std::vector<T>();
  for (const auto numerator : Case::numerators()) {
    expected.push_back(numerator / Case::determinant);
  }
  expectClose(label<T, N>("inverted of an integer matrix"), inverseEntries(m), expected, 4);
}

template <typename T, std::size_t N> void testTransposed() {
  const auto m = matrixOf<T, N>(sequentialEntries<T, N>());
  auto expected = std::vector<T>();
  for (std::size_t i = 0; i < N; ++i) {
    for (std::size_t j = 0; j < N; ++j) {
      expected.push_back(static_cast<T>(N * j + i + 1));
    }
  }
  expectExact(label<T, N>("transposed"), m.transposed(), expected);
}

template <typename T, std::size_t N> std::vector<T> rowProductExpectation() {
  if constexpr (N == 3) {
    return {30, 36, 42};
  } else {
    return {90, 100, 110, 120};
  }
}

template <typename T, std::size_t N> void testRowProduct() {
  const auto m = matrixOf<T, N>(sequentialEntries<T, N>());
  auto row = std::array<T, N>();
  for (std::size_t i = 0; i < N; ++i) {
    row[i] = static_cast<T>(i + 1);
  }
  const auto product = m.rowProduct(row);
  expectExact(label<T, N>("rowProduct"), std::vector<T>(product.begin(), product.end()), rowProductExpectation<T, N>());
}

template <typename T, std::size_t N> void testOperators() {
  const auto m = matrixOf<T, N>(sequentialEntries<T, N>());
  auto doubled = std::vector<T>();
  auto squared = std::vector<T>();
  for (std::size_t i = 0; i < N; ++i) {
    for (std::size_t j = 0; j < N; ++j) {
      doubled.push_back(static_cast<T>(2 * (N * i + j + 1)));
      auto sum = T(0);
      for (std::size_t k = 0; k < N; ++k) {
        sum += static_cast<T>(N * i + k + 1) * static_cast<T>(N * k + j + 1);
      }
      squared.push_back(sum);
    }
  }
  expectExact(label<T, N>("operator*(T)"), m * T(2), doubled);
  expectExact(label<T, N>("operator+"), m + m, doubled);
  expectExact(label<T, N>("operator*(Matrix)"), m * m, squared);
}

template <typename T, std::size_t N> void testZeroRowsAndColumns() {
  for (std::size_t index = 0; index < N; ++index) {
    const auto row = matrixOf<T, N>(withZeroRow<T, N>(index));
    expectExact(label<T, N>(std::format("determinant with a zero row at {}", index)), row.determinant(), 0);
    expectBool(label<T, N>(std::format("inverted with a zero row at {} is empty", index)), row.inverted().has_value(),
               false);
    const auto column = matrixOf<T, N>(withZeroColumn<T, N>(index));
    expectExact(label<T, N>(std::format("determinant with a zero column at {}", index)), column.determinant(), 0);
    expectBool(label<T, N>(std::format("inverted with a zero column at {} is empty", index)),
               column.inverted().has_value(), false);
  }
}

template <typename T, std::size_t N> std::vector<T> denseWith(std::size_t i, std::size_t j, T value) {
  auto entries = denseEntries<T, N>();
  entries[N * i + j] = value;
  return entries;
}

template <typename T, std::size_t N> void testNaN() {
  constexpr T nan = std::numeric_limits<T>::quiet_NaN();
  for (const auto at :
       {std::array<std::size_t, 2>{0, N - 1}, std::array<std::size_t, 2>{N - 1, 0}, std::array<std::size_t, 2>{1, 1}}) {
    const auto m = matrixOf<T, N>(denseWith<T, N>(at[0], at[1], nan));
    const auto where = std::format("NaN at [{}][{}]", at[0], at[1]);
    expectBool(label<T, N>("determinant with " + where + " is NaN"), std::isnan(m.determinant()), true);
    expectBool(label<T, N>("inverted with " + where + " is empty"), m.inverted().has_value(), false);
  }
}

template <typename T, std::size_t N> void testInfinity() {
  constexpr T infinity = std::numeric_limits<T>::infinity();
  for (const auto at :
       {std::array<std::size_t, 2>{0, N - 1}, std::array<std::size_t, 2>{N - 1, 0}, std::array<std::size_t, 2>{1, 1}}) {
    const auto m = matrixOf<T, N>(denseWith<T, N>(at[0], at[1], infinity));
    const auto where = std::format("infinity at [{}][{}]", at[0], at[1]);
    expectBool(label<T, N>("determinant with " + where + " is non-finite"), !std::isfinite(m.determinant()), true);
    expectBool(label<T, N>("inverted with " + where + " is empty"), m.inverted().has_value(), false);
  }
}

template <typename T, std::size_t N> void testInfinityBesideAZeroColumn() {
  auto entries = withZeroColumn<T, N>(0);
  entries[N * (N - 1) + 1] = std::numeric_limits<T>::infinity();
  const auto m = matrixOf<T, N>(entries);
  expectBool(label<T, N>("determinant with infinity beside a zero column is non-finite"),
             !std::isfinite(m.determinant()), true);
  expectBool(label<T, N>("inverted with infinity beside a zero column is empty"), m.inverted().has_value(), false);
}

template <typename T, std::size_t N> void testOverflowingInverse() {
  auto entries = identityEntries<T, N>();
  entries[0] = std::numeric_limits<T>::denorm_min();
  const auto m = matrixOf<T, N>(entries);
  expectBool(label<T, N>("inverted of a matrix whose inverse overflows is empty"), m.inverted().has_value(), false);
}

template <typename T, std::size_t N> void runAll() {
  testDefaultConstructorIsTheIdentity<T, N>();
  testDeterminantAndInverseOfAnIntegerMatrix<T, N>();
  testTransposed<T, N>();
  testRowProduct<T, N>();
  testOperators<T, N>();
  testZeroRowsAndColumns<T, N>();
  testNaN<T, N>();
  testInfinity<T, N>();
  testInfinityBesideAZeroColumn<T, N>();
  testOverflowingInverse<T, N>();
}

} // namespace

int main() {
  runAll<RtFloat, 3>();
  runAll<RtFloat, 4>();
  runAll<gman::WideReal, 3>();
  runAll<gman::WideReal, 4>();
  return checkSummary("matrixgeneric: all checks passed");
}
