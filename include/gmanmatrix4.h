/* SPDX-License-Identifier: LGPL-2.1-or-later */

/*---------------------------------------------------------
  Copyright (C) Lionel Joseph Lacour 2000, 2001
  November 2000  First release

  April 2002:   JAC - major rewrite of this code.
  ---------------------------------------------------------
  4x4 matrix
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

#pragma once

#include <type_traits>

#include "gman/export.h"
#include "gmanmatrix.h"
#include "gmanreal.h"
#include "ri.h"

namespace gman {

template <typename T> class GMAN_EXPORT Point;
template <typename T> class GMAN_EXPORT Vector;

} // namespace gman

using GMANPoint = gman::Point<RtFloat>;
using GMANVector = gman::Vector<RtFloat>;

namespace gman {

template <typename T> class GMAN_EXPORT Matrix4;

/// A 4x4 matrix over the real scalar T, an immutable value: Matrix's operations return a new
/// matrix, and the in-place mutators are deleted. A 4x4 array of any
/// arithmetic type builds a Matrix4, and Matrix4<U> converts explicitly to Matrix4<T>. A
/// Matrix<T, 4> converts implicitly, so a product rebinds a Matrix4. The builders
/// persp, trans, rot, scale, skew, prjPersp and prjOrtho return the matrix of their transform;
/// a caller composes by value, m = m * gman::trans(dx, dy, dz).
template <typename T> class GMAN_EXPORT Matrix4 : public Matrix<T, 4> {
protected:
  using Matrix<T, 4>::mtrx;

public:
  Matrix4() = default;
  Matrix4(Matrix<T, 4> const& m) : Matrix<T, 4>(m) {}

  template <typename U>
    requires std::is_arithmetic_v<U>
  explicit Matrix4(U const (*m)[4]) : Matrix<T, 4>(m) {}

  template <typename U> explicit Matrix4(Matrix4<U> const& m) : Matrix<T, 4>(static_cast<Matrix<U, 4> const&>(m)) {}

  void identity() = delete;
  void concat(Matrix4 const& m) = delete;
  Matrix4& assign(Matrix4 const& m) = delete;
  void persp(T fov) = delete;
  void trans(T dx, T dy, T dz) = delete;
  void rot(T angle, T dx, T dy, T dz) = delete;
  void scale(T sx, T sy, T sz) = delete;
  void skew(T angle, Vector<T> const& a, Vector<T> const& b) = delete;
  void prjPersp(T fov, T nearOne, T farOne) = delete;
  void prjOrtho(T nearOne, T farOne) = delete;

  template <typename U>
    requires std::is_arithmetic_v<U>
  void setBasis(U const (&b)[4][4]) = delete;

  void p3m(int n, T* src, T* dest) const;
  void p4m(int n, T* src, T* dest) const;
};

template <typename T> [[nodiscard]] GMAN_EXPORT Matrix4<T> persp(T fov);
template <typename T> [[nodiscard]] GMAN_EXPORT Matrix4<T> trans(T dx, T dy, T dz);
/// The matrix of a rotation by angle radians about the axis (dx, dy, dz) through the origin, applied to a row vector
/// as p * M. The axis must have unit length: the matrix of any other axis is not a rotation, and a zero axis gives a
/// matrix of NaN entries. Take a unit axis from gman::normalized, which is empty for a vector with no direction.
template <typename T> [[nodiscard]] GMAN_EXPORT Matrix4<T> rot(T angle, T dx, T dy, T dz);
template <typename T> [[nodiscard]] GMAN_EXPORT Matrix4<T> scale(T sx, T sy, T sz);
/// The matrix of the RenderMan Skew: a shear that turns the axis a toward the axis b by angle degrees and holds b
/// fixed, applied to a row vector as p * M. Both axes must have unit length; take them from gman::normalized, which is
/// empty for a vector with no direction. Throws GMANError with code RIE_MATH when b has no direction, when a has none
/// or when a is parallel or antiparallel to b, since the shear has no plane. Throws GMANError with code
/// RIE_CONSISTENCY when angle turns a onto b or past it.
template <typename T> [[nodiscard]] GMAN_EXPORT Matrix4<T> skew(T angle, Vector<T> const& a, Vector<T> const& b);
template <typename T> [[nodiscard]] GMAN_EXPORT Matrix4<T> prjPersp(T fov, T nearOne, T farOne);
template <typename T> [[nodiscard]] GMAN_EXPORT Matrix4<T> prjOrtho(T nearOne, T farOne);

} // namespace gman

using GMANMatrix4 = gman::Matrix4<RtFloat>;

extern template class gman::Matrix4<RtFloat>;
extern template class gman::Matrix4<gman::PartnerReal>;

namespace gman {

// A ray tracer's own transform of a point or a direction, needed
// wherever a ray moves between camera and object space. m applies as a
// row vector, p * m (AGENTS.md's CTM convention).

// Returns p * m: (x, y, z, 1) * m through Vector4's product, perspective-divided
// when the result's w is neither 0 nor 1.
GMAN_EXPORT GMANPoint transformPoint(GMANMatrix4 const& m, GMANPoint const& p);

// Returns v * m: the 3x3 row product through Vector's operator*. A direction's
// homogeneous w is 0, so the translation row (row 3) is never read and no
// perspective divide applies.
GMAN_EXPORT GMANVector transformDirection(GMANMatrix4 const& m, GMANVector const& v);

} // namespace gman
