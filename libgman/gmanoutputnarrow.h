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
#include <cstdint>

#include "gmancolor.h"
#include "gmanquantize.h"
#include "gmanreal.h"

namespace gman {

// The bits per sample that a Quantize request with the given max writes: 16
// when max exceeds 255, else 8. Every file driver that sizes a sample from
// the request calls this function.
constexpr int quantizedBitsPerSample(int max) { return max > 255 ? 16 : 8; }

// RISpec 3.2's own rule: round(one * v + ditheramplitude * xi) then clamp
// into [min, max], round as floor(x + 0.5). Runs in double: for 0 <= a <=
// 0.5, an integer one * v inside [min, max] writes that integer at every
// pixel, which double arithmetic guarantees and float does not. A NaN v
// quantizes as 0 does; positive infinity clamps to max and negative
// infinity to min, both falling out of the clamp once floor(x + 0.5) has
// carried the infinity through. quantize.one is above 0 and the dither
// amplitude finite: save, this function's only caller, refuses other requests
// through checkQuantize and writes one 0 as float.
inline std::uint16_t quantizedSample(GMANColor::ColorSampleType v, GMANQuantize const& quantize, Real xi) {
  static_assert(GMANColor::kHasFloatingPointSamples, "quantizing designed for normalized floating point math");

  const auto value = std::isnan(v) ? 0.0 : static_cast<double>(v);
  const auto rounded = std::floor(static_cast<double>(quantize.one) * value + 0.5 +
                                  static_cast<double>(quantize.ditheramplitude) * static_cast<double>(xi));
  const auto clamped = std::clamp(rounded, static_cast<double>(quantize.min), static_cast<double>(quantize.max));
  return static_cast<std::uint16_t>(clamped);
}

} // namespace gman
