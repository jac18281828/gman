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

#include <algorithm>
#include <array>
#include <concepts>
#include <functional>
#include <optional>
#include <ranges>
#include <type_traits>

#include "gman/export.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "ri.h"

namespace gman {

/// An axis-aligned bounding box over the real scalar T: a value holding its min and max corners, immutable once
/// built. GMANBBox names the instance for gman::Real.
///
/// The unbounded box, BBox::unbounded(), spans -kRiInfinity<T> to kRiInfinity<T> on every axis and marks a primitive
/// with no box of its own, so it is always intersectable. It is not an empty box and no identity for union: its union
/// with any box stays unbounded. A box has no default constructor, so none starts as an empty seed. The two-point
/// constructor orders each axis, so min need not sit below max. A pointer to six values of any arithmetic type enters
/// through the explicit constructor, which stores them as given, unordered and NaN included, and BBox<U> converts
/// explicitly to BBox<T> without ordering anything. A box is replaced whole, never edited; every operation on it
/// returns a new value.
template <typename T> class GMAN_EXPORT BBox {
public:
  /// The box of no bounds, -kRiInfinity<T> to kRiInfinity<T> on every axis.
  static BBox unbounded();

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

  /// Each axis's midpoint, 0 where the midpoint is not finite.
  Point<T> centroid() const;

  /// 2 * (dx*dy + dz*(dx + dy)).
  T surfaceArea() const;

  /// True when any of the six coordinates is NaN.
  bool hasNaN() const;

  /// True when every coordinate's magnitude is below kRiInfinity<T>.
  bool isBounded() const;

  /// The largest absolute coordinate; 0 when any coordinate is at +/-kRiInfinity<T>, as for the unbounded box. A hit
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

/// The box holding both a and b: the componentwise min of the mins and max of the maxes.
template <typename T> BBox<T> unionOf(BBox<T> const& a, BBox<T> const& b) {
  const auto xmin = std::min(a.getMin().getX(), b.getMin().getX());
  const auto ymin = std::min(a.getMin().getY(), b.getMin().getY());
  const auto zmin = std::min(a.getMin().getZ(), b.getMin().getZ());
  const auto xmax = std::max(a.getMax().getX(), b.getMax().getX());
  const auto ymax = std::max(a.getMax().getY(), b.getMax().getY());
  const auto zmax = std::max(a.getMax().getZ(), b.getMax().getZ());
  return BBox<T>(Point<T>(xmin, ymin, zmin), Point<T>(xmax, ymax, zmax));
}

namespace boxmath {

template <typename> inline constexpr bool kIsBBox = false;
template <typename T> inline constexpr bool kIsBBox<BBox<T>> = true;

template <typename R, typename Proj>
using ProjectedBox = std::remove_cvref_t<std::invoke_result_t<Proj&, std::ranges::range_reference_t<R>>>;

template <typename R, typename Proj>
concept BoxProjection = std::ranges::input_range<R> && std::invocable<Proj&, std::ranges::range_reference_t<R>> &&
                        kIsBBox<ProjectedBox<R, Proj>>;

} // namespace boxmath

/// The exact bounds of a range of boxes: the first element seeds the result and each later element merges through
/// unionOf, so no sentinel enters. proj maps an element to its box, as `&Entry::bbox` does for an element that holds
/// one. An empty range has no bounds and answers std::nullopt.
template <std::ranges::input_range R, typename Proj = std::identity>
  requires boxmath::BoxProjection<R, Proj>
std::optional<boxmath::ProjectedBox<R, Proj>> boundsOf(R&& range, Proj proj = {}) {
  auto next = std::ranges::begin(range);
  const auto last = std::ranges::end(range);
  if (next == last) {
    return std::nullopt;
  }
  auto bounds = std::invoke(proj, *next);
  for (++next; next != last; ++next) {
    bounds = unionOf(bounds, std::invoke(proj, *next));
  }
  return bounds;
}

} // namespace gman

using GMANBBox = gman::BBox<gman::Real>;

extern template class gman::BBox<RtFloat>;
extern template class gman::BBox<gman::WideReal>;

static_assert(std::is_trivially_copyable_v<GMANBBox>);
static_assert(std::is_nothrow_move_constructible_v<GMANBBox>);
static_assert(std::is_trivially_copyable_v<gman::BBox<gman::WideReal>>);
static_assert(std::is_nothrow_move_constructible_v<gman::BBox<gman::WideReal>>);
