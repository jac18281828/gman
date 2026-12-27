/* SPDX-License-Identifier: LGPL-2.1-or-later */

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

#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <type_traits>

#include "gman/export.h"
#include "gmanreal.h"
#include "ri.h"

namespace gman {

template <typename T, std::size_t N> class GMAN_EXPORT Matrix;

/// An N x N matrix over the real scalar T, an immutable value: every operation is const and
/// returns a new matrix, so the scene freezes at RiWorldEnd and threads share a matrix without
/// locks. The default constructor is the identity; an array of any arithmetic type builds a
/// matrix and Matrix<U, N> converts explicitly to Matrix<T, N>. A matrix applies as a row
/// vector, v * m.
template <typename T, std::size_t N> class GMAN_EXPORT Matrix {
protected:
  T mtrx[N][N];

public:
  Matrix();

  template <typename U>
    requires std::is_arithmetic_v<U>
  explicit Matrix(U const (*m)[N]) {
    for (std::size_t i = 0; i < N; i++)
      for (std::size_t j = 0; j < N; j++)
        mtrx[i][j] = static_cast<T>(m[i][j]);
  }

  template <typename U> explicit Matrix(Matrix<U, N> const& m) {
    for (std::size_t i = 0; i < N; i++)
      for (std::size_t j = 0; j < N; j++)
        mtrx[i][j] = static_cast<T>(m[i][j]);
  }

  /// The signed product of the LU pivots: exactly 0 when a finite matrix has a pivot column of
  /// zeros, NaN when an entry is NaN, and never finite when an entry is infinite.
  [[nodiscard]] T determinant() const;

  /// The inverse, computed in WideReal and rounded once to T. Empty when an entry is non-finite,
  /// a WideReal pivot is exactly 0 or an entry of the inverse is non-finite in T. Never throws and
  /// never holds a non-finite entry.
  [[nodiscard]] std::optional<Matrix> inverted() const;

  [[nodiscard]] Matrix transposed() const;

  /// The row vector times this matrix.
  [[nodiscard]] std::array<T, N> rowProduct(std::array<T, N> const& row) const;

  [[nodiscard]] Matrix operator*(T f) const;
  [[nodiscard]] Matrix operator*(Matrix const& m) const;
  [[nodiscard]] Matrix operator+(Matrix const& m) const;

  void invert() = delete;
  void transpose() = delete;
  Matrix& operator*=(T f) = delete;
  Matrix& operator*=(Matrix const& m) = delete;
  Matrix& operator+=(Matrix const& m) = delete;

  T const* operator[](std::size_t i) const { return mtrx[i]; }

  T const (&get() const)[N][N] { return mtrx; }
};

} // namespace gman

extern template class gman::Matrix<RtFloat, 3>;
extern template class gman::Matrix<RtFloat, 4>;
extern template class gman::Matrix<gman::WideReal, 3>;
extern template class gman::Matrix<gman::WideReal, 4>;
