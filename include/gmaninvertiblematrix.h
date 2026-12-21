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

#include <cmath>
#include <optional>

#include "gmanmatrix.h"
#include "gmanmatrix4.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "ri.h"

namespace gman {

// A placement and its inverse, computed once and carried together, each with
// its determinant in WideReal. backward() is forward()'s inverse; of returns
// empty for a matrix with no inverse, so a held pair is always usable. A
// matrix applies as a row vector, p * m (AGENTS.md's CTM convention).
class InvertibleMatrix {
public:
  // The identity, its own inverse, with determinant 1.
  InvertibleMatrix() = default;

  // Inverts forward once and takes both determinants once. Empty when
  // Matrix4::inverted is empty, or when the determinant of forward or of
  // backward is exactly 0 or non-finite in RtFloat or in WideReal. Throws
  // nothing.
  static std::optional<InvertibleMatrix> of(GMANMatrix4 const& forward) {
    const auto backward = forward.inverted();
    if (!backward) {
      return std::nullopt;
    }
    if (!isUsable(forward.determinant()) || !isUsable(backward->determinant())) {
      return std::nullopt;
    }
    const auto forwardWide = Matrix<WideReal, 4>(forward).determinant();
    const auto backwardWide = Matrix<WideReal, 4>(*backward).determinant();
    if (!isUsable(forwardWide) || !isUsable(backwardWide)) {
      return std::nullopt;
    }
    return InvertibleMatrix(forward, *backward, forwardWide, backwardWide);
  }

  // forward's inverse exactly as of() computes it; empty wherever of() is empty.
  static std::optional<GMANMatrix4> inverseOf(GMANMatrix4 const& forward) {
    const auto pair = of(forward);
    if (!pair) {
      return std::nullopt;
    }
    return pair->backward();
  }

  GMANMatrix4 const& forward() const { return forwardMatrix; }
  GMANMatrix4 const& backward() const { return backwardMatrix; }

  // forward()'s determinant, taken in WideReal when the pair was built.
  WideReal determinant() const { return forwardDeterminant; }

  // The same pair with its halves swapped: no arithmetic.
  InvertibleMatrix inverse() const {
    return InvertibleMatrix(backwardMatrix, forwardMatrix, backwardDeterminant, forwardDeterminant);
  }

private:
  static bool isUsable(WideReal determinant) { return determinant != 0 && std::isfinite(determinant); }

  InvertibleMatrix(GMANMatrix4 const& forwardHalf, GMANMatrix4 const& backwardHalf, WideReal forwardHalfDeterminant,
                   WideReal backwardHalfDeterminant)
      : forwardMatrix(forwardHalf), backwardMatrix(backwardHalf), forwardDeterminant(forwardHalfDeterminant),
        backwardDeterminant(backwardHalfDeterminant) {}

  GMANMatrix4 forwardMatrix;
  GMANMatrix4 backwardMatrix;
  WideReal forwardDeterminant = 1;
  WideReal backwardDeterminant = 1;
};

// m.forward() applied to a point. A point moving the other way passes
// m.backward() to the GMANMatrix4 form of transformPoint.
inline GMANPoint transformPoint(InvertibleMatrix const& m, GMANPoint const& p) {
  return transformPoint(m.forward(), p);
}

// m.forward() applied to a direction. A direction moving the other way
// passes m.backward() to the GMANMatrix4 form of transformDirection.
inline GMANVector transformDirection(InvertibleMatrix const& m, GMANVector const& v) {
  return transformDirection(m.forward(), v);
}

// A normal transforms by the inverse transpose of the point transform. This is
// n by the transpose of inverse, the inverse of the matrix that moves a point.
inline GMANVector transformNormalByInverse(GMANMatrix4 const& inverse, GMANVector const& n) {
  RtFloat const x = n.getX(), y = n.getY(), z = n.getZ();
  return GMANVector(inverse[0][0] * x + inverse[0][1] * y + inverse[0][2] * z,
                    inverse[1][0] * x + inverse[1][1] * y + inverse[1][2] * z,
                    inverse[2][0] * x + inverse[2][1] * y + inverse[2][2] * z);
}

// A normal transforms by the inverse transpose of the point transform:
// n by m.forward()'s inverse transpose, which is m.backward()'s transpose.
// A normal moving the other way passes m.inverse().
inline GMANVector transformNormal(InvertibleMatrix const& m, GMANVector const& n) {
  return transformNormalByInverse(m.backward(), n);
}

} // namespace gman
