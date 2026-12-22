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

#include <type_traits>

#include "gman/export.h"
#include "gmanmatrix4.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "ri.h"

namespace gman {

/// A surface normal over the real scalar T; GMANNormal names the instance for the RenderMan scalar.
///
/// A Normal is a value: built while the scene is built and frozen at RiWorldEnd, so threads share it without locks.
/// withX, withY and withZ return a Normal with one component replaced.
template <typename T> class GMAN_EXPORT Normal : public Vector<T> {
public:
  Normal();
  Normal(T x, T y, T z);
  Normal(Point<T> const& p);

  /* construct a normal from two points N = b - a */
  Normal(Point<T> const& a, Point<T> const& b) : Vector<T>(a, b) {}

  template <typename U> explicit Normal(Normal<U> const& n) : Vector<T>(n) {}

  using Vector<T>::operator*;

  /// A normal transforms by the inverse transpose of the matrix that moves a point; a matrix product would skip it.
  Normal operator*(Matrix4<T> const& m) const = delete;

  /// The normal with each component divided by f; unlike the inherited Vector::operator/, it stays a Normal.
  Normal operator/(T f) const { return Normal(this->x / f, this->y / f, this->z / f); }

  Normal withX(T xv) const { return Normal(xv, this->y, this->z); }
  Normal withY(T yv) const { return Normal(this->x, yv, this->z); }
  Normal withZ(T zv) const { return Normal(this->x, this->y, zv); }
};

} // namespace gman

using GMANNormal = gman::Normal<gman::Real>;

extern template class gman::Normal<RtFloat>;
extern template class gman::Normal<gman::PartnerReal>;

static_assert(std::is_trivially_copyable_v<GMANNormal>);
static_assert(std::is_nothrow_move_constructible_v<GMANNormal>);
static_assert(std::is_trivially_copyable_v<gman::Normal<gman::PartnerReal>>);
static_assert(std::is_nothrow_move_constructible_v<gman::Normal<gman::PartnerReal>>);
