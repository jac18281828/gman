/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026 John Cairns <john@2ad.com>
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

#include <limits>

#include "ri.h"

namespace gman {

// Half an RtFloat ulp at 1.0, the unit of kSelfShadowOffsetScale.
inline constexpr RtFloat kUnitRoundoff = std::numeric_limits<RtFloat>::epsilon() / (RtFloat)2.0;

// The scale of every ray offset, in units of kUnitRoundoff: an offset is this
// scale times the largest absolute coordinate magnitude at the point it
// displaces. 16 is 4x the smallest scale at which a self-shadow sweep over the
// power-of-two grid {1, 2, 4, 8, ...} finds no self-hit: a build without fused
// multiply-add still self-hits at 2 but clears every quadric and the torus, at
// x1 and x1000, at 4.
inline constexpr RtFloat kSelfShadowOffsetScale = (RtFloat)16.0 * kUnitRoundoff;

// The distance beyond the rounding error of a ray walk whose largest absolute
// coordinate is magnitude: kSelfShadowOffsetScale times magnitude. The
// distance gman::offsetOrigin displaces a ray origin, without that offset's
// ceiling or floor.
constexpr RtFloat offsetDistance(RtFloat magnitude) { return kSelfShadowOffsetScale * magnitude; }

} // namespace gman
