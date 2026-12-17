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
#include <algorithm>
#include <cmath>
#include <concepts>
#include <numbers>

#include <math.h>

#include "ri.h"

// GMan constants
inline constexpr double DEGTORAD = std::numbers::pi / 180.0;

// Trigonometric functions - asandro
constexpr RtFloat GMANRadians(RtFloat degrees) { return (RtFloat)(degrees * DEGTORAD); }

constexpr RtFloat GMANDegrees(RtFloat radians) { return (RtFloat)(radians / DEGTORAD); }

inline RtFloat GMANAtan(RtFloat y, RtFloat x) { return (RtFloat)atan2(y, x); }

// Square root & logarithmic - asandro
inline RtFloat GMANInversesqrt(RtFloat x) {
  const auto y = (RtFloat)sqrt(x);
  // avoid division by zero
  if (y - RI_EPSILON > 0.0) {
    return (RtFloat)(1.0 / y);
  } else {
    return (RtFloat)RI_INFINITY;
  }
}

inline RtFloat GMANLogFn(RtFloat x, RtFloat base) { return (RtFloat)(log(x) / log(base)); }

// Module functions - asandro
inline RtFloat GMANMod(RtFloat a, RtFloat b) {
  if (a < 0)
    return b - (RtFloat)fmod(-a, b);
  else
    return (RtFloat)fmod(a, b);
}

constexpr RtFloat GMANSign(RtFloat x) { return (RtFloat)(x < 0.0 ? -1.0 : x > 0.0 ? 1.0 : 0.0); }

// Comparison functions - asandro

namespace gman::detail {

// pick(a, b) with a NaN operand dropped: b when a is NaN, a when b is NaN and
// NaN when both are. The test is x != x, a constant expression in C++20 on every
// compiler. A type that is not floating point goes straight to pick.
template <class Operand, class Pick> constexpr Operand dropNaN(Operand a, Operand b, Pick pick) {
  if constexpr (std::floating_point<Operand>) {
    if (a != a) {
      return b;
    }
    if (b != b) {
      return a;
    }
  }
  return pick(a, b);
}

} // namespace gman::detail

// GMANMin and GMANMax take two or more operands of one type and return the least
// or greatest number among them. For a floating type a NaN operand is ignored,
// as in IEEE 754-2008 minNum and maxNum, and the result is NaN only when every
// operand is NaN. Three or more operands fold left to right through the
// two-operand form. Which of -0 and +0 returns is unspecified. Both require
// std::totally_ordered<T>, as std::ranges::min and std::ranges::max do. A type
// with only operator< does not satisfy it, and a defaulted operator<=> supplies it.
// GMANClamp(v, lo, hi) is GMANMin(GMANMax(v, lo), hi) for a floating type and
// std::clamp otherwise. GMANClamp of a NaN v is lo, and a NaN bound is ignored.
// All three are constexpr.
template <class T> constexpr T GMANMin(T a, T b) { return gman::detail::dropNaN(a, b, std::ranges::min); }

template <class T> constexpr T GMANMax(T a, T b) { return gman::detail::dropNaN(a, b, std::ranges::max); }

template <class T, std::same_as<T>... Rest> constexpr T GMANMin(T a, T b, T c, Rest... rest) {
  const auto folded = GMANMin(a, b);
  return GMANMin(folded, c, rest...);
}

template <class T, std::same_as<T>... Rest> constexpr T GMANMax(T a, T b, T c, Rest... rest) {
  const auto folded = GMANMax(a, b);
  return GMANMax(folded, c, rest...);
}

template <class T> constexpr T GMANClamp(T a, T min, T max) {
  if constexpr (std::floating_point<T>) {
    return GMANMin(GMANMax(a, min), max);
  } else {
    return std::clamp(a, min, max);
  }
}

// Mixing values - asandro
template <class T> constexpr T GMANMix(T a, T b, RtFloat alpha) { return a * (1 - alpha) + b * alpha; }

// Rounding - asandro
inline RtFloat GMANRound(RtFloat x) { return (RtFloat)floor(x + .5); }
