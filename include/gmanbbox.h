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

#include "gman/export.h"
#include "gmanpoint.h"
#include "ri.h"

/// An axis-aligned bounding box: a value holding its min and max corners, immutable once built.
///
/// The default box is unbounded, -RI_INFINITY to RI_INFINITY on every axis, and marks a primitive with no box of its
/// own. The two-point constructor orders each axis, so min need not sit below max. RtBound enters only through the
/// explicit constructor, which stores its six values as given, unordered and NaN included. A box is replaced whole,
/// never edited; every operation on it returns a new value.
class GMAN_EXPORT GMANBBox {
public:
  GMANBBox();

  /// The box spanning min and max, componentwise.
  GMANBBox(GMANPoint const& min, GMANPoint const& max);

  /// The box of an RtBound's six values, xmin xmax ymin ymax zmin zmax, as given.
  explicit GMANBBox(const RtBound bound);

  GMANPoint getMin() const { return lo; }
  GMANPoint getMax() const { return hi; }

  /// The componentwise min of the mins and max of the maxes.
  GMANBBox unionWith(GMANBBox const& other) const;

  /// Each axis's midpoint, 0 where the midpoint is not finite.
  GMANPoint centroid() const;

  /// 2 * (dx*dy + dz*(dx + dy)).
  RtFloat surfaceArea() const;

  /// True when any of the six coordinates is NaN.
  bool hasNaN() const;

  /// True when every coordinate's magnitude is below RI_INFINITY.
  bool isBounded() const;

  /// The largest absolute coordinate; 0 when any coordinate is at +/-RI_INFINITY, as for the default box. A hit
  /// point's magnitude scale reads it.
  RtFloat magnitude() const;

  /// The box grown on every side by max(scale * largest absolute coordinate, floorPad).
  GMANBBox padded(RtFloat scale, RtFloat floorPad) const;

private:
  GMANPoint lo;
  GMANPoint hi;

  std::array<RtFloat, 6> coordinates() const;
  RtFloat largestAbsolute() const;
};
