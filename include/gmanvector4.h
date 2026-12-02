/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2001, 2000, 1999 by John Cairns
 *
 * Author: John Cairns <john@2ad.com>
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
#include "gmanhpoint.h"
#include "gmanmatrix4.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "ri.h"

/* forward declaration of the viewing system */
class GMANViewingSystem;

namespace gman {

/// A four-component vector over the real scalar T; GMANVector4 names the instance for the RenderMan scalar. A pointer
/// to any arithmetic type builds a Vector4, and a 4x4 array of any arithmetic type projects a point or a vector into
/// one.
///
/// A Vector4 is a value: built while the scene is built and frozen at RiWorldEnd, so threads share it without locks.
/// withX, withY, withZ and withW return a Vector4 with one component replaced.

template <typename T> class GMAN_EXPORT Vector4 : public Vector<T> {
private:
  T w; // the w-axis coord

public:
  Vector4(); // default constructor

  Vector4(T xval, T yval, T zval, T wval) : Vector<T>(xval, yval, zval), w(wval) {};

  template <typename U>
    requires std::is_arithmetic_v<U>
  explicit Vector4(U const* pts) : Vector<T>(pts), w(static_cast<T>(pts[3])) {}

  Vector4(HPoint<T> const& p) : Vector<T>(p), w(p.getW()) {}

  template <typename U> explicit Vector4(Vector4<U> const& v) : Vector<T>(v), w(static_cast<T>(v.getW())) {}

  ~Vector4(); // default destructor

  /* Same as Vector: the destructor above deprecates the implicit copy
   * constructor, which gcc rejects under -Werror=deprecated-copy. Copy
   * assignment is user-provided below. */
  Vector4(Vector4 const&) = default;

  // get w
  T getW() const { return w; };

  Vector4 withX(T xv) const { return Vector4(xv, this->y, this->z, w); }
  Vector4 withY(T yv) const { return Vector4(this->x, yv, this->z, w); }
  Vector4 withZ(T zv) const { return Vector4(this->x, this->y, zv, w); }
  Vector4 withW(T wv) const { return Vector4(this->x, this->y, this->z, wv); }

  // add this vector and another
  Vector4 operator+(Vector4 const& v) const {
    auto res = Vector4(this->x + v.x, this->y + v.y, this->z + v.z, w + v.w);

    return res;
  };

  // sub this vector and another
  Vector4 operator-(Vector4 const& v) const {
    auto res = Vector4(this->x - v.x, this->y - v.y, this->z - v.z, w - v.w);

    return res;
  };

  Vector4& operator=(Vector<T> const& v) {
    this->x = v.getX();
    this->y = v.getY();
    this->z = v.getZ();
    w = 1.0;
    return *this;
  }

  Vector4& operator=(Vector4 const& v) {
    this->x = v.getX();
    this->y = v.getY();
    this->z = v.getZ();
    w = v.w;
    return *this;
  }

  // multiply by a scaler
  Vector4 operator*(const T s) const { return Vector4(this->x * s, this->y * s, this->z * s, w * s); }

  // divide by a scaler
  Vector4 operator/(const T s) const { return Vector4(this->x / s, this->y / s, this->z / s, w / s); }

  /// The row-vector product (x, y, z, w) * m over all four components.
  Vector4 operator*(Matrix4<T> const& m) const;

  operator HPoint<T>() {
    auto res = HPoint<T>(this->getX(), this->getY(), this->getZ(), getW());

    return res;
  }

  // compute the dot product of this vector with another
  T dot(Vector4 const& vec) {
    const auto sDot = Vector<T>(*this).dot(Vector<T>(vec));
    return sDot + w * vec.w;
  }

  // premultiply point by projective matrix
  template <typename U>
    requires std::is_arithmetic_v<U>
  void projTransform(Point<T> const& p, U const (&ptm)[4][4]) {
    auto v = Vector<T>(p);

    projTransform(v, ptm);
  }

  // premultiply vector by projective matrix
  template <typename U>
    requires std::is_arithmetic_v<U>
  void projTransform(Vector<T> const& p, U const (&ptm)[4][4]) {
    this->x = static_cast<T>(ptm[0][0] * p.getX() + ptm[0][1] * p.getY() + ptm[0][2] * p.getZ() + ptm[0][3]);

    this->y = static_cast<T>(ptm[1][0] * p.getX() + ptm[1][1] * p.getY() + ptm[1][2] * p.getZ() + ptm[1][3]);

    this->z = static_cast<T>(ptm[2][0] * p.getX() + ptm[2][1] * p.getY() + ptm[2][2] * p.getZ() + ptm[2][3]);

    w = static_cast<T>(ptm[3][0] * p.getX() + ptm[3][1] * p.getY() + ptm[3][2] * p.getZ() + ptm[3][3]);
  }

  // perform perspective division on point
  void perspective(Point<T>& p) { p = Point<T>(this->x / w, this->y / w, this->z / w); }

  // perform perspective division on vector
  void perspective(Vector<T>& v) const { v = Vector<T>(this->x / w, this->y / w, this->z / w); }
};

} // namespace gman

using GMANVector4 = gman::Vector4<RtFloat>;

extern template class gman::Vector4<RtFloat>;
extern template class gman::Vector4<gman::PartnerReal>;
