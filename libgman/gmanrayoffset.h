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

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>

#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanvector.h"

namespace gman {

// Half a Real ulp at 1.0, the unit of kSelfShadowOffsetScale.
inline constexpr Real kUnitRoundoff = std::numeric_limits<Real>::epsilon() / (Real)2.0;

// The scale of every ray offset, in units of kUnitRoundoff: an offset is this
// scale times the largest absolute coordinate magnitude at the point it
// displaces. 16 is 4x the smallest scale at which a self-shadow sweep over the
// power-of-two grid {1, 2, 4, 8, ...} finds no self-hit: a build without fused
// multiply-add still self-hits at 2 but clears every quadric and the torus, at
// x1 and x1000, at 4.
inline constexpr Real kSelfShadowOffsetScale = (Real)16.0 * kUnitRoundoff;

// Caps selfShadowOffset at this scale times max|P|, so a large receiver near
// the camera, whose own magnitude would otherwise widen the offset, keeps its
// contact shadows.
inline constexpr Real kSelfShadowOffsetCeiling = (Real)3.0e-5;

// Keeps the offset positive at a point at or near the origin, where the scaled
// term vanishes.
inline constexpr Real kSelfShadowOffsetFloor = (Real)1.0e-9;

// The least cosine between a viewing ray and a normal that lengthens a slide,
// so a ray start moves at most 1 / kLeastSlideCosine offsets.
inline constexpr auto kLeastSlideCosine = Real{0.125};

// The distance beyond the rounding error of a ray walk whose largest absolute
// coordinate is magnitude: kSelfShadowOffsetScale times magnitude. The
// distance gman::offsetOrigin displaces a ray origin, without that offset's
// ceiling or floor.
constexpr Real offsetDistance(Real magnitude) { return kSelfShadowOffsetScale * magnitude; }

// The distance a ray leaving a surface at hitPoint displaces its own origin
// along the surface's geometric normal, keyed on the larger of the point's own
// coordinate magnitude and the surface's camera-space extent,
// surfaceMagnitude: a large surface near the camera needs an offset
// proportional to itself, not to |P|. surfaceMagnitude is 0 for a free point,
// no surface known.
inline Real selfShadowOffset(GMANPoint const& hitPoint, Real surfaceMagnitude) {
  const auto maxP = std::max({std::fabs(hitPoint.getX()), std::fabs(hitPoint.getY()), std::fabs(hitPoint.getZ())});
  const auto scaled = std::min(kSelfShadowOffsetCeiling * maxP, offsetDistance(std::max(maxP, surfaceMagnitude)));
  return std::max(kSelfShadowOffsetFloor, scaled);
}

// value + step as a Real, no nearer value than the exact sum: rounding never
// gives back what the step gained.
inline Real stepped(Real value, WideReal step) {
  const auto exact = value + step;
  const auto nearest = static_cast<Real>(exact);
  if (step > 0 && nearest < exact) {
    return std::nextafter(nearest, std::numeric_limits<Real>::infinity());
  }
  if (step < 0 && nearest > exact) {
    return std::nextafter(nearest, -std::numeric_limits<Real>::infinity());
  }
  return nearest;
}

// A surface at P with geometric normal Ng and camera-space extent
// surfaceMagnitude, seen from E along the unit direction I.
struct SeenSurface {
  GMANPoint const& P;
  GMANPoint const& E;
  GMANVector const& I;
  GMANVector const& Ng;
  Real surfaceMagnitude;
};

// Where a ray toward w starts when it leaves the surface from start, which is P
// or a point lifted off it. A P on the edge where two surfaces meet rounds onto
// or past the neighbour, and a ray from there never meets the neighbour. The
// viewing ray crossed no other surface, so its side is clear: a w on that side
// starts from start slid along the surface toward E until the origin that
// offsetOrigin raises lies on the viewing ray. A slide stops at
// 1 / kLeastSlideCosine offsets, and half way to E, since a second hit can lie
// nearer its E than the slide is long. The viewing ray proves nothing of the
// other side, so a w that crosses to it starts from start itself.
inline GMANPoint rayStart(SeenSurface const& seen, GMANPoint const& start, GMANVector const& w) {
  auto const& I = seen.I;
  auto const& Ng = seen.Ng;
  if (!(I.dot(Ng) * w.dot(Ng) < Real{0})) {
    return start;
  }
  const auto along = WideReal{I[0]} * Ng[0] + WideReal{I[1]} * Ng[1] + WideReal{I[2]} * Ng[2];
  const auto cosine = std::max(std::fabs(along), WideReal{kLeastSlideCosine});
  const auto halfWay = WideReal{gman::magnitude(GMANVector(seen.E, seen.P))} / 2;
  const auto distance = std::min(selfShadowOffset(seen.P, seen.surfaceMagnitude) / cosine, halfWay);
  const auto slid = [&](std::size_t axis) { return stepped(start[axis], distance * (along * Ng[axis] - I[axis])); };
  return GMANPoint(slid(0), slid(1), slid(2));
}

} // namespace gman
