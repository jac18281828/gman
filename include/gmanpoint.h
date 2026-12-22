/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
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

#include <cstddef>
#include <type_traits>

#include "gman/export.h"
#include "gmanmatrix4.h"
#include "gmanreal.h"
#include "ri.h"

namespace gman {

template <typename T> class GMAN_EXPORT HPoint;

} // namespace gman

using GMANHPoint = gman::HPoint<gman::Real>;

namespace gman {

/// A point in space over the real scalar T; GMANPoint names the instance for the RenderMan scalar. A pointer to any
/// arithmetic type builds a Point, and Point<U> converts explicitly to Point<T>.
///
/// A Point is a value: built while the scene is built and frozen at RiWorldEnd, so threads share it without locks.
/// withX, withY and withZ return a copy with one component replaced.

template <typename T> class GMAN_EXPORT Point {
public:
  // public type
  typedef enum { X = 0, Y = 1, Z = 2, NCOORDS } CoordType;

protected:
  // point spatial coordinates
  T x, y, z;

public:
  //! Constructor
  Point() : x(0.0), y(0.0), z(0.0) {}

  Point(T xv, T yv, T zv) : x(xv), y(yv), z(zv) {}

  template <typename U>
    requires std::is_arithmetic_v<U>
  explicit Point(U const* f) : x(static_cast<T>(f[X])), y(static_cast<T>(f[Y])), z(static_cast<T>(f[Z])) {}

  template <typename U>
  explicit Point(Point<U> const& p)
      : x(static_cast<T>(p.getX())), y(static_cast<T>(p.getY())), z(static_cast<T>(p.getZ())) {}

  /// The point an HPoint names: its x, y and z divided by its w. The HPoint is unchanged.
  Point(HPoint<T> const& p);

  // X
  T getX() const { return x; };

  // Y
  T getY() const { return y; };

  // Z
  T getZ() const { return z; };

  Point withX(T xv) const { return Point(xv, y, z); }
  Point withY(T yv) const { return Point(x, yv, z); }
  Point withZ(T zv) const { return Point(x, y, zv); }

  T const& operator[](std::size_t i) const {
    if (i == X) {
      return x;
    }
    if (i == Y) {
      return y;
    }
    return z;
  }

  bool operator==(Point const& v) const;
  bool operator!=(Point const& v) const;

  // geometric addition of two points
  Point operator+(Point const& p) const { return Point(x + p.x, y + p.y, z + p.z); }

  // scale point by a constant
  Point operator*(T f) const { return Point(x * f, y * f, z * f); }

  /// The point transformed by m as a row vector: (x, y, z, 1) * m, so translation comes from row 3. x, y and z are
  /// divided by the product's w when it is neither 0 nor 1.
  Point operator*(Matrix4<T> const& m) const;
};

} // namespace gman

using GMANPoint = gman::Point<gman::Real>;

extern template class gman::Point<RtFloat>;
extern template class gman::Point<gman::PartnerReal>;

static_assert(std::is_trivially_copyable_v<GMANPoint>);
static_assert(std::is_nothrow_move_constructible_v<GMANPoint>);
static_assert(std::is_trivially_copyable_v<gman::Point<gman::PartnerReal>>);
static_assert(std::is_nothrow_move_constructible_v<gman::Point<gman::PartnerReal>>);
