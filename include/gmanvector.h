/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2001, 2000, 1999 John Cairns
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

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <type_traits>

#include "gman/export.h"
#include "gmanmatrix4.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "ri.h"

namespace gman {

template <typename T> class GMAN_EXPORT Normal;
template <typename T> class GMAN_EXPORT Vector4;

struct VectorScaling;

/// A physical simulation vector, i.e., magnitude and direction, not to be confused with the stl "vector" template. It
/// is a template over the real scalar T; GMANVector names the instance for the RenderMan scalar. A pointer to any
/// arithmetic type builds a Vector, and Vector<U> converts explicitly to Vector<T>.
///
/// A Vector is a value: built while the scene is built and frozen at RiWorldEnd, so threads share it without locks.
/// withX, withY and withZ return a copy with one component replaced.

template <typename T> class GMAN_EXPORT Vector {
public:
  // public type
  typedef enum { X = 0, Y = 1, Z = 2, NCOORDS } CoordType;

  friend struct VectorScaling;

protected:
  // point spatial coordinates
  T x, y, z;

  /* The largest component magnitude of parts when every component is finite,
   * else NaN. */
  template <std::size_t N> static T finitePeak(std::array<T, N> const& parts) {
    auto peak = T{0};
    for (const auto part : parts) {
      if (!std::isfinite(part)) {
        return std::numeric_limits<T>::quiet_NaN();
      }
      peak = std::max(peak, std::abs(part));
    }
    return peak;
  }

  /* The length of parts, whose squared sum is squaredSum, scaled by the largest
   * component so that neither the squares underflow nor the sum overflow. The
   * zero vector and a vector with a non-finite component take the root of
   * squaredSum. */
  template <std::size_t N> static T scaledLength(std::array<T, N> const& parts, T squaredSum) {
    const auto peak = finitePeak(parts);
    if (!(peak > 0)) {
      return std::sqrt(squaredSum);
    }
    auto scaledSum = T{0};
    for (const auto part : parts) {
      const auto ratio = part / peak;
      scaledSum += ratio * ratio;
    }
    return peak * std::sqrt(scaledSum);
  }

public:
  Vector() : x(0.0), y(0.0), z(0.0) {}

  Vector(T xv, T yv, T zv) : x(xv), y(yv), z(zv) {}

  template <typename U>
    requires std::is_arithmetic_v<U>
  explicit Vector(U const* pts) : x(static_cast<T>(pts[X])), y(static_cast<T>(pts[Y])), z(static_cast<T>(pts[Z])) {}

  template <typename U>
  explicit Vector(Vector<U> const& v)
      : x(static_cast<T>(v.getX())), y(static_cast<T>(v.getY())), z(static_cast<T>(v.getZ())) {}

  Vector(Point<T> const& p) { *this = p; }

  /* construct a vector from two points V = b - a */
  Vector(Point<T> const& a, Point<T> const& b)
      : x(b.getX() - a.getX()), y(b.getY() - a.getY()), z(b.getZ() - a.getZ()) {}

  // dtor
  ~Vector() {}

  /* The user-declared destructor above deprecates the implicit copy
   * constructor (C++11 [depr.impldec]); gcc rejects it under
   * -Werror=deprecated-copy. It is memberwise on the plain coordinates, which is
   * what the implicit one already did, so default it explicitly. Copy
   * assignment is user-provided further down. */
  Vector(Vector const&) = default;

  T getX() const { return x; }

  T getY() const { return y; }

  T getZ() const { return z; }

  Vector withX(T xv) const { return Vector(xv, y, z); }
  Vector withY(T yv) const { return Vector(x, yv, z); }
  Vector withZ(T zv) const { return Vector(x, y, zv); }

  T const& operator[](std::size_t i) const {
    if (i == X) {
      return x;
    }
    if (i == Y) {
      return y;
    }
    return z;
  }

  operator Point<T>() {
    auto res = Point<T>(getX(), getY(), getZ());

    return res;
  }

  Vector& operator=(Point<T> const& p) {
    x = p.getX();
    y = p.getY();
    z = p.getZ();

    return *this;
  }

  /* The Euclidean length, within 4 ulps for a finite vector at any scale: zero
   * only for the zero vector and infinite only when the true length exceeds
   * the largest finite value. A vector with a non-finite component has the
   * root of its squared sum: infinity for an infinite component and NaN when
   * any component is NaN. */
  T magnitude() {
    const auto squaredSum = x * x + y * y + z * z;
    if (std::isnormal(squaredSum)) {
      return std::sqrt(squaredSum);
    }
    return scaledLength(std::array<T, 3>{x, y, z}, squaredSum);
  }

  /* Scales this to unit length and returns it. The zero vector and a vector
   * with a non-finite component stay as they are, so no NaN forms. Every other
   * vector becomes a unit vector, however short or long, a length that
   * overflows included. */
  Vector& normalize() {
    const auto length = magnitude();
    if (std::isnormal(length)) {
      *this = *this / length;
      return *this;
    }
    const auto peak = finitePeak(std::array<T, 3>{x, y, z});
    if (!(peak > 0)) {
      return *this;
    }
    *this = *this / peak;
    *this = *this / magnitude();
    return *this;
  }

  T dot(Vector const& v) const {
    auto rc = T{0.0};
    rc += x * v.x;
    rc += y * v.y;
    rc += z * v.z;
    return rc;
  }

  Vector cross(Vector const& v) const {
    auto result = Vector(y * v.z - z * v.y, z * v.x - x * v.z, x * v.y - y * v.x);
    return result;
  }

  /* operators */
  Vector operator+(Vector const& v) const { return Vector(x + v.x, y + v.y, z + v.z); }

  Vector operator-(Vector const& v) const { return Vector(x - v.x, y - v.y, z - v.z); }

  Vector operator-() const { return Vector(-x, -y, -z); }

  Vector operator+(T f) const { return Vector(x + f, y + f, z + f); }
  Vector operator-(T f) const { return Vector(x - f, y - f, z - f); }
  Vector operator*(T f) const { return Vector(x * f, y * f, z * f); }
  Vector operator/(T f) const { return Vector(x / f, y / f, z / f); }

  // assign a Vector
  Vector& operator=(Vector const& v) {
    x = v.getX();
    y = v.getY();
    z = v.getZ();

    return *this;
  }

  /// The vector transformed by m: the matrix times the column (x, y, z, 1), translation from column 3.
  Vector operator*(Matrix4<T> const& m) const;
};

/// The component type and component count of each vector type that has a length: Vector, Normal and Vector4.
template <typename V> struct VectorTraits {};

template <typename T> struct VectorTraits<Vector<T>> {
  using Scalar = T;
  static constexpr std::size_t components = 3;
};

template <typename T> struct VectorTraits<Normal<T>> {
  using Scalar = T;
  static constexpr std::size_t components = 3;
};

template <typename T> struct VectorTraits<Vector4<T>> {
  using Scalar = T;
  static constexpr std::size_t components = 4;
};

template <typename V>
concept LengthVector = requires { typename VectorTraits<V>::Scalar; };

template <LengthVector V> using VectorScalar = typename VectorTraits<V>::Scalar;

struct VectorScaling {
  template <LengthVector V> static std::array<VectorScalar<V>, VectorTraits<V>::components> parts(V const& v) {
    if constexpr (VectorTraits<V>::components == 4) {
      return {v.getX(), v.getY(), v.getZ(), v.getW()};
    } else {
      return {v.getX(), v.getY(), v.getZ()};
    }
  }

  template <LengthVector V> static VectorScalar<V> squaredSum(V const& v) {
    const auto x = v.getX();
    const auto y = v.getY();
    const auto z = v.getZ();
    if constexpr (VectorTraits<V>::components == 4) {
      const auto w = v.getW();
      return x * x + y * y + z * z + w * w;
    } else {
      return x * x + y * y + z * z;
    }
  }

  template <LengthVector V> static V divided(V const& v, VectorScalar<V> divisor) {
    if constexpr (VectorTraits<V>::components == 4) {
      return V(v.getX() / divisor, v.getY() / divisor, v.getZ() / divisor, v.getW() / divisor);
    } else {
      return V(v.getX() / divisor, v.getY() / divisor, v.getZ() / divisor);
    }
  }

  template <typename T, std::size_t N> static T finitePeak(std::array<T, N> const& parts) {
    return Vector<T>::finitePeak(parts);
  }

  template <typename T, std::size_t N> static T scaledLength(std::array<T, N> const& parts, T squaredSum) {
    return Vector<T>::scaledLength(parts, squaredSum);
  }
};

/// The Euclidean length of v, within 4 ulps for a finite vector at any scale: zero only for the zero vector and
/// infinite only when the true length exceeds the largest finite value. A vector with a non-finite component has the
/// root of its squared sum: infinity for an infinite component and NaN when any component is NaN. Defined for Vector,
/// Normal and Vector4, which counts its fourth component.
template <LengthVector V> VectorScalar<V> magnitude(V const& v) {
  const auto squaredSum = VectorScaling::squaredSum(v);
  if (std::isnormal(squaredSum)) {
    return std::sqrt(squaredSum);
  }
  return VectorScaling::scaledLength(VectorScaling::parts(v), squaredSum);
}

/// v scaled to unit length, of v's own type, or empty when v has no direction: the zero vector or a vector with a
/// non-finite component, so no NaN forms. Every other vector becomes a unit vector, however short or long, a length
/// that overflows included. Defined for Vector, Normal and Vector4, which scales its fourth component too.
template <LengthVector V> std::optional<V> normalized(V const& v) {
  const auto length = magnitude(v);
  if (std::isnormal(length)) {
    return VectorScaling::divided(v, length);
  }
  const auto peak = VectorScaling::finitePeak(VectorScaling::parts(v));
  if (!(peak > 0)) {
    return std::nullopt;
  }
  const auto reduced = VectorScaling::divided(v, peak);
  return VectorScaling::divided(reduced, magnitude(reduced));
}

} // namespace gman

using GMANVector = gman::Vector<RtFloat>;

extern template class gman::Vector<RtFloat>;
extern template class gman::Vector<gman::PartnerReal>;
