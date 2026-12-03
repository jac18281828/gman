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
#include "ri.h"

namespace {

RtFloat centroidAxis(RtFloat lo, RtFloat hi) {
  constexpr RtFloat kHalf = (RtFloat)0.5;
  const auto mid = (lo + hi) * kHalf;
  if (!std::isfinite(mid)) {
    return 0;
  }
  return mid;
}

} // namespace

GMANBBox::GMANBBox() : lo(-RI_INFINITY, -RI_INFINITY, -RI_INFINITY), hi(RI_INFINITY, RI_INFINITY, RI_INFINITY) {}

GMANBBox::GMANBBox(GMANPoint const& min, GMANPoint const& max)
    : lo(GMANMin(min.getX(), max.getX()), GMANMin(min.getY(), max.getY()), GMANMin(min.getZ(), max.getZ())),
      hi(GMANMax(min.getX(), max.getX()), GMANMax(min.getY(), max.getY()), GMANMax(min.getZ(), max.getZ())) {}

GMANBBox::GMANBBox(const RtBound bound) : lo(bound[0], bound[2], bound[4]), hi(bound[1], bound[3], bound[5]) {}

std::array<RtFloat, 6> GMANBBox::coordinates() const {
  return {lo.getX(), lo.getY(), lo.getZ(), hi.getX(), hi.getY(), hi.getZ()};
}

GMANBBox GMANBBox::unionWith(GMANBBox const& other) const {
  return GMANBBox(GMANPoint(GMANMin(lo.getX(), other.lo.getX()), GMANMin(lo.getY(), other.lo.getY()),
                            GMANMin(lo.getZ(), other.lo.getZ())),
                  GMANPoint(GMANMax(hi.getX(), other.hi.getX()), GMANMax(hi.getY(), other.hi.getY()),
                            GMANMax(hi.getZ(), other.hi.getZ())));
}

GMANPoint GMANBBox::centroid() const {
  return GMANPoint(centroidAxis(lo.getX(), hi.getX()), centroidAxis(lo.getY(), hi.getY()),
                   centroidAxis(lo.getZ(), hi.getZ()));
}

RtFloat GMANBBox::surfaceArea() const {
  constexpr RtFloat kTwo = 2;
  const auto dx = hi.getX() - lo.getX();
  const auto dy = hi.getY() - lo.getY();
  const auto dz = hi.getZ() - lo.getZ();
  return kTwo * (dx * dy + dz * (dx + dy));
}

bool GMANBBox::hasNaN() const {
  const auto values = coordinates();
  return std::ranges::any_of(values, [](RtFloat value) { return std::isnan(value); });
}

bool GMANBBox::isBounded() const {
  const auto values = coordinates();
  return std::ranges::all_of(values, [](RtFloat value) { return std::fabs(value) < RI_INFINITY; });
}

RtFloat GMANBBox::magnitude() const {
  auto largest = RtFloat{0};
  for (const auto value : coordinates()) {
    if (std::fabs(value) >= RI_INFINITY) {
      return 0;
    }
    largest = GMANMax(largest, (RtFloat)std::fabs(value));
  }
  return largest;
}

RtFloat GMANBBox::largestAbsolute() const {
  auto largest = RtFloat{0};
  for (const auto value : coordinates()) {
    largest = GMANMax(largest, (RtFloat)std::fabs(value));
  }
  return largest;
}

GMANBBox GMANBBox::padded(RtFloat scale, RtFloat floorPad) const {
  const auto pad = GMANMax(scale * largestAbsolute(), floorPad);
  return GMANBBox(GMANPoint(lo.getX() - pad, lo.getY() - pad, lo.getZ() - pad),
                  GMANPoint(hi.getX() + pad, hi.getY() + pad, hi.getZ() + pad));
}
