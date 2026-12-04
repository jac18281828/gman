/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2001, 2000, 1999  John Cairns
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

#include <algorithm>
#include <array>
#include <cmath>

#include "gmanbbox.h"
#include "gmanmath.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "ri.h"

namespace {

template <typename T> T centroidAxis(T lo, T hi) {
  constexpr T kHalf = static_cast<T>(0.5);
  const auto mid = (lo + hi) * kHalf;
  if (!std::isfinite(mid)) {
    return 0;
  }
  return mid;
}

} // namespace

namespace gman {

template <typename T>
BBox<T>::BBox()
    : lo(-kRiInfinity<T>, -kRiInfinity<T>, -kRiInfinity<T>), hi(kRiInfinity<T>, kRiInfinity<T>, kRiInfinity<T>) {}

template <typename T>
BBox<T>::BBox(Point<T> const& min, Point<T> const& max)
    : lo(GMANMin(min.getX(), max.getX()), GMANMin(min.getY(), max.getY()), GMANMin(min.getZ(), max.getZ())),
      hi(GMANMax(min.getX(), max.getX()), GMANMax(min.getY(), max.getY()), GMANMax(min.getZ(), max.getZ())) {}

template <typename T> std::array<T, 6> BBox<T>::coordinates() const {
  return {lo.getX(), lo.getY(), lo.getZ(), hi.getX(), hi.getY(), hi.getZ()};
}

template <typename T> BBox<T> BBox<T>::unionWith(BBox const& other) const {
  return BBox(Point<T>(GMANMin(lo.getX(), other.lo.getX()), GMANMin(lo.getY(), other.lo.getY()),
                       GMANMin(lo.getZ(), other.lo.getZ())),
              Point<T>(GMANMax(hi.getX(), other.hi.getX()), GMANMax(hi.getY(), other.hi.getY()),
                       GMANMax(hi.getZ(), other.hi.getZ())));
}

template <typename T> Point<T> BBox<T>::centroid() const {
  return Point<T>(centroidAxis(lo.getX(), hi.getX()), centroidAxis(lo.getY(), hi.getY()),
                  centroidAxis(lo.getZ(), hi.getZ()));
}

template <typename T> T BBox<T>::surfaceArea() const {
  constexpr T kTwo = 2;
  const auto dx = hi.getX() - lo.getX();
  const auto dy = hi.getY() - lo.getY();
  const auto dz = hi.getZ() - lo.getZ();
  return kTwo * (dx * dy + dz * (dx + dy));
}

template <typename T> bool BBox<T>::hasNaN() const {
  const auto values = coordinates();
  return std::ranges::any_of(values, [](T value) { return std::isnan(value); });
}

template <typename T> bool BBox<T>::isBounded() const {
  const auto values = coordinates();
  return std::ranges::all_of(values, [](T value) { return std::fabs(value) < kRiInfinity<T>; });
}

template <typename T> T BBox<T>::magnitude() const {
  auto largest = T{0};
  for (const auto value : coordinates()) {
    if (std::fabs(value) >= kRiInfinity<T>) {
      return 0;
    }
    largest = GMANMax(largest, static_cast<T>(std::fabs(value)));
  }
  return largest;
}

template <typename T> T BBox<T>::largestAbsolute() const {
  auto largest = T{0};
  for (const auto value : coordinates()) {
    largest = GMANMax(largest, static_cast<T>(std::fabs(value)));
  }
  return largest;
}

template <typename T> BBox<T> BBox<T>::padded(T scale, T floorPad) const {
  const auto pad = GMANMax(scale * largestAbsolute(), floorPad);
  return BBox(Point<T>(lo.getX() - pad, lo.getY() - pad, lo.getZ() - pad),
              Point<T>(hi.getX() + pad, hi.getY() + pad, hi.getZ() + pad));
}

} // namespace gman

template class gman::BBox<RtFloat>;
template class gman::BBox<gman::PartnerReal>;
