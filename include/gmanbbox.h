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

#include <array>
#include <type_traits>

#include "gman/export.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "ri.h"

namespace gman {

/// An axis-aligned bounding box over the real scalar T: a value holding its min and max corners, immutable once
/// built. GMANBBox names the instance for the RenderMan scalar.
///
/// The default box is unbounded, -kRiInfinity<T> to kRiInfinity<T> on every axis, and marks a primitive with no box of
/// its own. The two-point constructor orders each axis, so min need not sit below max. A pointer to six values of any
/// arithmetic type enters through the explicit constructor, which stores them as given, unordered and NaN included,
/// and BBox<U> converts explicitly to BBox<T> without ordering anything. A box is replaced whole, never edited; every
/// operation on it returns a new value.
template <typename T> class GMAN_EXPORT BBox {
public:
  BBox();

  /// The box spanning min and max, componentwise.
  BBox(Point<T> const& min, Point<T> const& max);

  /// The box of six values, xmin xmax ymin ymax zmin zmax, as given.
  template <typename U>
    requires std::is_arithmetic_v<U>
  explicit BBox(U const* six)
      : lo(static_cast<T>(six[0]), static_cast<T>(six[2]), static_cast<T>(six[4])),
        hi(static_cast<T>(six[1]), static_cast<T>(six[3]), static_cast<T>(six[5])) {}

  /// The box of another scalar's box, corner by corner.
  template <typename U> explicit BBox(BBox<U> const& other) : lo(other.getMin()), hi(other.getMax()) {}

  Point<T> getMin() const { return lo; }
  Point<T> getMax() const { return hi; }

  /// The componentwise min of the mins and max of the maxes.
  BBox unionWith(BBox const& other) const;

  /// Each axis's midpoint, 0 where the midpoint is not finite.
  Point<T> centroid() const;

  /// 2 * (dx*dy + dz*(dx + dy)).
  T surfaceArea() const;

  /// True when any of the six coordinates is NaN.
  bool hasNaN() const;

  /// True when every coordinate's magnitude is below kRiInfinity<T>.
  bool isBounded() const;

  /// The largest absolute coordinate; 0 when any coordinate is at +/-kRiInfinity<T>, as for the default box. A hit
  /// point's magnitude scale reads it.
  T magnitude() const;

  /// The box grown on every side by max(scale * largest absolute coordinate, floorPad).
  BBox padded(T scale, T floorPad) const;

private:
  Point<T> lo;
  Point<T> hi;

  std::array<T, 6> coordinates() const;
  T largestAbsolute() const;
};

} // namespace gman

using GMANBBox = gman::BBox<RtFloat>;

extern template class gman::BBox<RtFloat>;
extern template class gman::BBox<gman::PartnerReal>;

static_assert(std::is_trivially_copyable_v<GMANBBox>);
static_assert(std::is_nothrow_move_constructible_v<GMANBBox>);
static_assert(std::is_trivially_copyable_v<gman::BBox<gman::PartnerReal>>);
static_assert(std::is_nothrow_move_constructible_v<gman::BBox<gman::PartnerReal>>);
