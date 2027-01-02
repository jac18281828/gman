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

// Make this file self-contained - asandro
#include <cmath>
#include <numbers>

#include <math.h>

#include "gmanreal.h"

// GMan constants
inline constexpr double kDegToRad = std::numbers::pi / 180.0;

// Trigonometric functions - asandro
constexpr gman::Real GMANRadians(gman::Real degrees) { return (gman::Real)(degrees * kDegToRad); }

inline gman::Real GMANAtan(gman::Real y, gman::Real x) { return (gman::Real)atan2(y, x); }

// Module functions - asandro
inline gman::Real GMANMod(gman::Real a, gman::Real b) {
  if (a < 0)
    return b - (gman::Real)fmod(-a, b);
  else
    return (gman::Real)fmod(a, b);
}

// Rounding - asandro
inline gman::Real GMANRound(gman::Real x) { return (gman::Real)floor(x + .5); }
