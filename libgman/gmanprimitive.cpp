/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
 *
 */
/*---------------------------------------------------------
  Copyright (C) Lionel Joseph Lacour 2000, 2001
  December 2000  First release
  ---------------------------------------------------------
  Primitives datas storage.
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

#include <cmath>
#include <limits>

#include "gmanbbox.h"
#include "gmanpoint.h"
#include "gmanprimitive.h"
#include "gmanreal.h"

/*
 * RenderMan API GMANPrimitive
 *
 */
///////////////////////////////////////////////////////////////////////////////////////////////
////  GMAN_PRIMITIVE.CPP
///////////////////////////////////////////////////////////////////////////////////////////////

namespace {

gman::Real stepDown(gman::Real value) { return std::nextafter(value, -std::numeric_limits<gman::Real>::infinity()); }

gman::Real stepUp(gman::Real value) { return std::nextafter(value, std::numeric_limits<gman::Real>::infinity()); }

GMANBBox roundedOutward(GMANBBox const& exactBound) {
  if (!exactBound.isBounded())
    return exactBound;

  const auto low = exactBound.getMin();
  const auto high = exactBound.getMax();
  return GMANBBox(GMANPoint(stepDown(low.getX()), stepDown(low.getY()), stepDown(low.getZ())),
                  GMANPoint(stepUp(high.getX()), stepUp(high.getY()), stepUp(high.getZ())));
}

} // namespace

// default constructor
GMANPrimitive::GMANPrimitive() : bbox(GMANBBox::unbounded()), magnitude(0) {};

// bounded constructor
GMANPrimitive::GMANPrimitive(GMANBBox const& exactBound)
    : bbox(roundedOutward(exactBound)), magnitude(exactBound.magnitude()) {};

// default destructor
GMANPrimitive::~GMANPrimitive() = default;

const GMANBBox& GMANPrimitive::getBBox() const { return bbox; };

gman::Real GMANPrimitive::getMagnitude() const { return magnitude; };
