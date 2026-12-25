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
 * lu::factor, determinant, invert and allFinite called directly, for
 * RtFloat and gman::WideReal at N of 3 and 4. A factorization that swaps rows
 * reports the sign and the row order of the swaps. An exactly zero pivot is
 * singular, with determinant exactly 0 and no inverse. A NaN entry gives a NaN
 * determinant; an infinite entry gives the infinity elimination produces or
 * NaN, never a finite value, also beside a zero column; neither has an inverse.
 * An inverse that overflows is refused and leaves the caller's matrix as it
 * was. An integer matrix's determinant and inverse match the exact fractions.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <limits>
#include <string>
#include <vector>

#include "check.h"
#include "geometrycheck.h"
#include "gmanmatrixlu.h"
#include "gmanreal.h"
#include "ri.h"

namespace {

using namespace geometrycheck;
namespace lu = gman::lu;

template <typename T, std::size_t N> std::string label(std::string const& name) {
  return member<T>("lu", std::format("{} at N of {}", name, N));
}

template <typename T, std::size_t N> struct Grid {
  T cells[N][N];
};

template <typename T, std::size_t N> Grid<T, N> gridOf(std::vector<T> const& entries) {
  auto grid = Grid<T, N>();
  for (std::size_t i = 0; i < N; ++i) {
    for (std::size_t j = 0; j < N; ++j) {
      grid.cells[i][j] = entries[N * i + j];
    }
  }
  return grid;
}

template <typename T, std::size_t N> std::vector<T> entriesOf(T const (&cells)[N][N]) {
  auto entries = std::vector<T>();
  for (std::size_t i = 0; i < N; ++i) {
    for (std::size_t j = 0; j < N; ++j) {
      entries.push_back(cells[i][j]);
    }
  }
  return entries;
}

template <typename T, std::size_t N> std::vector<T> identityEntries() {
  auto entries = std::vector<T>(N * N, 0);
  for (std::size_t i = 0; i < N; ++i) {
    entries[N * i + i] = 1;
  }
  return entries;
}

template <typename T, std::size_t N> std::vector<T> embeddedBlock(std::vector<T> const& block) {
  auto entries = identityEntries<T, N>();
  for (std::size_t i = 0; i < 3; ++i) {
    for (std::size_t j = 0; j < 3; ++j) {
      entries[N * i + j] = block[3 * i + j];
    }
  }
  return entries;
}

template <typename T> std::vector<T> oneSwapBlock() { return {1, 0, 0, 4, 8, 0, 0, 2, 1}; }

template <typename T> std::vector<T> twoSwapBlock() { return {1, 2, 3, 4, 5, 6, 7, 8, 10}; }

template <std::size_t N> std::array<std::size_t, N> rowOrder(std::size_t first, std::size_t second, std::size_t third) {
  auto order = std::array<std::size_t, N>();
  for (std::size_t i = 0; i < N; ++i) {
    order[i] = i;
  }
  order[0] = first;
  order[1] = second;
  order[2] = third;
  return order;
}

template <typename T, std::size_t N> std::vector<T> productOfFactors(lu::Factors<T, N> const& f) {
  auto entries = std::vector<T>();
  for (std::size_t i = 0; i < N; ++i) {
    for (std::size_t j = 0; j < N; ++j) {
      auto sum = T(0);
      for (std::size_t k = 0; k <= std::min(i, j); ++k) {
        const auto lower = k == i ? T(1) : f.lu[i][k];
        sum += lower * f.lu[k][j];
      }
      entries.push_back(sum);
    }
  }
  return entries;
}

template <typename T, std::size_t N>
std::vector<T> rowsInOrder(std::vector<T> const& entries, std::array<std::size_t, N> const& order) {
  auto permuted = std::vector<T>();
  for (std::size_t i = 0; i < N; ++i) {
    for (std::size_t j = 0; j < N; ++j) {
      permuted.push_back(entries[N * order[i] + j]);
    }
  }
  return permuted;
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

template <typename T, std::size_t N> std::vector<T> withZeroColumn(std::size_t column) {
  auto entries = OddDeterminantCase<T, N>::matrix();
  for (std::size_t i = 0; i < N; ++i) {
    entries[N * i + column] = 0;
  }
  return entries;
}

template <typename T, std::size_t N> std::vector<T> withZeroRow(std::size_t row) {
  auto entries = OddDeterminantCase<T, N>::matrix();
  for (std::size_t j = 0; j < N; ++j) {
    entries[N * row + j] = 0;
  }
  return entries;
}

template <typename T, std::size_t N> std::vector<T> withEntry(std::size_t i, std::size_t j, T value) {
  auto entries = OddDeterminantCase<T, N>::matrix();
  entries[N * i + j] = value;
  return entries;
}

template <typename T, std::size_t N> struct Inversion {
  bool inverted;
  std::vector<T> inverse;
};

template <typename T, std::size_t N> std::vector<T> sentinelEntries() { return std::vector<T>(N * N, 7); }

template <typename T, std::size_t N> Inversion<T, N> invertOnto(Grid<T, N> const& m) {
  auto inverse = gridOf<T, N>(sentinelEntries<T, N>());
  const auto inverted = lu::invert(m.cells, inverse.cells);
  return {inverted, entriesOf(inverse.cells)};
}

template <typename T, std::size_t N> void expectRefused(std::string const& what, Grid<T, N> const& m) {
  const auto result = invertOnto(m);
  expectBool(label<T, N>(what + ": invert is refused"), result.inverted, false);
  expectExact(label<T, N>(what + ": invert leaves inverse untouched"), result.inverse, sentinelEntries<T, N>());
}

template <typename T, std::size_t N> void testRowSwapFactorization() {
  const auto once = gridOf<T, N>(embeddedBlock<T, N>(oneSwapBlock<T>()));
  const auto onceFactors = lu::factor(once.cells);
  expectBool(label<T, N>("factor with one swap is not singular"), onceFactors.singular, false);
  expectExact(label<T, N>("factor sign after one swap"), onceFactors.sign, -1);
  expectBool(label<T, N>("factor row order after one swap"), onceFactors.row == rowOrder<N>(1, 0, 2), true);
  expectExact(label<T, N>("factor product after one swap equals the permuted matrix"), productOfFactors(onceFactors),
              rowsInOrder(entriesOf(once.cells), onceFactors.row));
  expectExact(label<T, N>("determinant after one swap"), lu::determinant(once.cells), 8);

  const auto twice = gridOf<T, N>(embeddedBlock<T, N>(twoSwapBlock<T>()));
  const auto twiceFactors = lu::factor(twice.cells);
  expectExact(label<T, N>("factor sign after two swaps"), twiceFactors.sign, 1);
  expectBool(label<T, N>("factor row order after two swaps"), twiceFactors.row == rowOrder<N>(2, 0, 1), true);
  expectClose(label<T, N>("factor product after two swaps equals the permuted matrix"), productOfFactors(twiceFactors),
              rowsInOrder(entriesOf(twice.cells), twiceFactors.row), 4);
  expectClose(label<T, N>("determinant after two swaps"), lu::determinant(twice.cells), -3, 4);
}

template <typename T, std::size_t N> void testExactZeroPivot() {
  const auto column = gridOf<T, N>(withZeroColumn<T, N>(1));
  expectBool(label<T, N>("factor with a zero column is singular"), lu::factor(column.cells).singular, true);
  expectExact(label<T, N>("determinant with a zero column"), lu::determinant(column.cells), 0);
  expectRefused("a zero column", column);

  const auto row = gridOf<T, N>(withZeroRow<T, N>(N - 1));
  expectBool(label<T, N>("factor with a zero last row is singular"), lu::factor(row.cells).singular, true);
  expectExact(label<T, N>("determinant with a zero last row"), lu::determinant(row.cells), 0);
  expectRefused("a zero last row", row);
}

template <std::size_t N> std::array<std::array<std::size_t, 2>, 3> nonFinitePositions() {
  return {std::array<std::size_t, 2>{0, N - 1}, std::array<std::size_t, 2>{N - 1, 0}, std::array<std::size_t, 2>{1, 1}};
}

template <typename T, std::size_t N> void testNaN() {
  constexpr T nan = std::numeric_limits<T>::quiet_NaN();
  for (const auto at : nonFinitePositions<N>()) {
    const auto m = gridOf<T, N>(withEntry<T, N>(at[0], at[1], nan));
    const auto where = std::format("NaN at [{}][{}]", at[0], at[1]);
    expectBool(label<T, N>("allFinite with " + where), lu::allFinite(m.cells), false);
    expectBool(label<T, N>("determinant with " + where + " is NaN"), std::isnan(lu::determinant(m.cells)), true);
    expectRefused(where, m);
  }
}

template <typename T, std::size_t N> void testInfinity() {
  constexpr T infinity = std::numeric_limits<T>::infinity();
  for (const auto at : nonFinitePositions<N>()) {
    for (const auto value : {infinity, -infinity}) {
      const auto m = gridOf<T, N>(withEntry<T, N>(at[0], at[1], value));
      const auto where = std::format("{}infinity at [{}][{}]", value < 0 ? "negative " : "", at[0], at[1]);
      expectBool(label<T, N>("allFinite with " + where), lu::allFinite(m.cells), false);
      expectBool(label<T, N>("determinant with " + where + " is not finite"), std::isfinite(lu::determinant(m.cells)),
                 false);
      expectRefused(where, m);
    }
  }
}

template <typename T, std::size_t N> void testInfinityTakesTheValueElimination() {
  constexpr T infinity = std::numeric_limits<T>::infinity();
  auto positive = identityEntries<T, N>();
  positive[0] = infinity;
  expectExact(label<T, N>("determinant of an infinite pivot"), lu::determinant(gridOf<T, N>(positive).cells), infinity);

  auto negative = identityEntries<T, N>();
  negative[0] = -infinity;
  expectExact(label<T, N>("determinant of a negative infinite pivot"), lu::determinant(gridOf<T, N>(negative).cells),
              -infinity);

  const auto swapped = embeddedBlock<T, N>({0, infinity, 0, 1, 0, 0, 0, 0, 1});
  expectExact(label<T, N>("determinant of an infinite entry under a row swap"),
              lu::determinant(gridOf<T, N>(swapped).cells), -infinity);
}

template <typename T, std::size_t N> void testNonFiniteBesideAZeroColumn() {
  constexpr T infinity = std::numeric_limits<T>::infinity();
  constexpr T nan = std::numeric_limits<T>::quiet_NaN();
  for (const auto value : {infinity, -infinity, nan}) {
    auto entries = withZeroColumn<T, N>(0);
    entries[N * (N - 1) + 1] = value;
    const auto m = gridOf<T, N>(entries);
    auto kind = std::string("NaN");
    if (value == infinity)
      kind = "infinity";
    if (value == -infinity)
      kind = "negative infinity";
    expectBool(label<T, N>(std::string("factor with ") + kind + " beside a zero column is singular"),
               lu::factor(m.cells).singular, true);
    expectBool(label<T, N>(std::string("determinant with ") + kind + " beside a zero column is NaN"),
               std::isnan(lu::determinant(m.cells)), true);
    expectRefused(std::string(kind) + " beside a zero column", m);
  }
}

template <typename T, std::size_t N> void testOverflowingInverse() {
  constexpr T tiny = std::numeric_limits<T>::denorm_min();
  for (const auto at : {std::size_t(0), N - 1}) {
    auto entries = identityEntries<T, N>();
    entries[N * at + at] = tiny;
    const auto m = gridOf<T, N>(entries);
    expectBool(label<T, N>(std::format("allFinite with a tiny pivot at {}", at)), lu::allFinite(m.cells), true);
    expectExact(label<T, N>(std::format("determinant with a tiny pivot at {}", at)), lu::determinant(m.cells), tiny);
    expectRefused(std::format("an inverse that overflows in column {}", at), m);
  }
}

template <typename T, std::size_t N> void testIntegerMatrix() {
  using Case = OddDeterminantCase<T, N>;
  const auto m = gridOf<T, N>(Case::matrix());
  expectBool(label<T, N>("allFinite of an integer matrix"), lu::allFinite(m.cells), true);
  expectClose(label<T, N>("determinant of an integer matrix"), lu::determinant(m.cells), Case::determinant, 4);
  const auto result = invertOnto(m);
  expectBool(label<T, N>("invert of an integer matrix succeeds"), result.inverted, true);
  auto expected = std::vector<T>();
  for (const auto numerator : Case::numerators()) {
    expected.push_back(numerator / Case::determinant);
  }
  expectClose(label<T, N>("invert of an integer matrix"), result.inverse, expected, 4);
}

template <typename T, std::size_t N> void runAll() {
  testRowSwapFactorization<T, N>();
  testExactZeroPivot<T, N>();
  testNaN<T, N>();
  testInfinity<T, N>();
  testInfinityTakesTheValueElimination<T, N>();
  testNonFiniteBesideAZeroColumn<T, N>();
  testOverflowingInverse<T, N>();
  testIntegerMatrix<T, N>();
}

} // namespace

int main() {
  runAll<RtFloat, 3>();
  runAll<RtFloat, 4>();
  runAll<gman::WideReal, 3>();
  runAll<gman::WideReal, 4>();
  return checkSummary("matrixlu: all checks passed");
}
