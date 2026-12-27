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

#include <cmath>
#include <numbers>
#include <optional>

#include "gmanreal.h"
#include "gmanvector.h"

namespace gman {

// Where a quadric's sweep about +z reaches a point: theta, the signed angle
// turned from the sweep's start, and u = theta / sweep, in [0, 1].
template <class Angle> struct SweepPosition {
  Angle theta;
  Angle u;
};

// The position, in a sweep of sweep radians, of a point azimuth radians from the
// sweep's start. A positive sweep turns from +x toward +y and a negative one
// toward -y, each through its magnitude, and u divides by the whole of it. Empty
// for a point beyond the end and for a sweep of zero or NaN.
template <class Angle> std::optional<SweepPosition<Angle>> sweepPosition(Angle azimuth, Angle sweep) {
  constexpr auto kFullTurn = Angle{2} * std::numbers::pi_v<Angle>;
  const auto direction = sweep < Angle{0} ? Angle{-1} : Angle{1};
  const auto along = direction * azimuth;
  const auto turn = along < Angle{0} ? kFullTurn - std::fmod(-along, kFullTurn) : std::fmod(along, kFullTurn);
  const auto reach = std::fabs(sweep);
  if (!(reach > Angle{0} && turn <= reach)) {
    return std::nullopt;
  }
  return SweepPosition<Angle>{direction * turn, turn / reach};
}

// outward, the normal of a positive sweep, turned over for a negative one, which
// reverses dP/du and so turns a quadric inside out.
inline GMANVector sweptNormal(GMANVector const& outward, Real sweep) {
  if (sweep < Real{0}) {
    return -outward;
  }
  return outward;
}

} // namespace gman
