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

#include <array>
#include <cstddef>
#include <optional>

#include "gman/export.h"
#include "gmanmatrix.h"
#include "gmanmatrixlu.h"
#include "gmanreal.h"
#include "ri.h"

namespace gman {

template <typename T, std::size_t N> Matrix<T, N>::Matrix() {
  for (std::size_t i = 0; i < N; i++)
    for (std::size_t j = 0; j < N; j++)
      mtrx[i][j] = i == j ? 1 : 0;
}

template <typename T, std::size_t N> T Matrix<T, N>::determinant() const { return lu::determinant(mtrx); }

template <typename T, std::size_t N> std::optional<Matrix<T, N>> Matrix<T, N>::inverted() const {
  const auto wide = Matrix<WideReal, N>(*this);
  WideReal inverse[N][N];
  if (!lu::invert(wide.get(), inverse)) {
    return std::nullopt;
  }
  const auto rounded = Matrix(inverse);
  if (!lu::allFinite(rounded.mtrx)) {
    return std::nullopt;
  }
  return rounded;
}

template <typename T, std::size_t N> Matrix<T, N> Matrix<T, N>::transposed() const {
  Matrix res;
  for (std::size_t i = 0; i < N; i++)
    for (std::size_t j = 0; j < N; j++)
      res.mtrx[i][j] = mtrx[j][i];
  return res;
}

template <typename T, std::size_t N> std::array<T, N> Matrix<T, N>::rowProduct(std::array<T, N> const& row) const {
  auto out = std::array<T, N>{};
  for (std::size_t j = 0; j < N; ++j) {
    auto sum = row[0] * mtrx[0][j];
    for (std::size_t i = 1; i < N; ++i) {
      sum += row[i] * mtrx[i][j];
    }
    out[j] = sum;
  }
  return out;
}

template <typename T, std::size_t N> Matrix<T, N> Matrix<T, N>::operator*(T f) const {
  Matrix res;
  for (std::size_t i = 0; i < N; i++)
    for (std::size_t j = 0; j < N; j++)
      res.mtrx[i][j] = mtrx[i][j] * f;
  return res;
}

template <typename T, std::size_t N> Matrix<T, N> Matrix<T, N>::operator*(Matrix const& m) const {
  Matrix res;
  for (std::size_t i = 0; i < N; i++) {
    for (std::size_t j = 0; j < N; j++) {
      res.mtrx[i][j] = 0;
      for (std::size_t k = 0; k < N; k++) {
        res.mtrx[i][j] += mtrx[i][k] * m.mtrx[k][j];
      }
    }
  }
  return res;
}

template <typename T, std::size_t N> Matrix<T, N> Matrix<T, N>::operator+(Matrix const& m) const {
  Matrix res;
  for (std::size_t i = 0; i < N; i++)
    for (std::size_t j = 0; j < N; j++)
      res.mtrx[i][j] = mtrx[i][j] + m.mtrx[i][j];
  return res;
}

} // namespace gman

template class GMAN_TEMPLATE_EXPORT gman::Matrix<RtFloat, 3>;
template class GMAN_TEMPLATE_EXPORT gman::Matrix<RtFloat, 4>;
template class GMAN_TEMPLATE_EXPORT gman::Matrix<gman::WideReal, 3>;
template class GMAN_TEMPLATE_EXPORT gman::Matrix<gman::WideReal, 4>;
