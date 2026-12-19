/* SPDX-License-Identifier: LGPL-2.1-or-later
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

/*
 * What the curved-terminator tests share: the 96 x 288 frame of the terminator
 * band, a pixel read as the largest of its R, G and B in 8-bit levels and the
 * nearest-rank percentile over the sorted row values.
 */

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <vector>

#include "check.h"
#include "goldenimage.h"

namespace terminatorband {

constexpr std::uint32_t kFrameWidth = 96;
constexpr std::uint32_t kFrameHeight = 288;
constexpr std::size_t kPercentOfRows = 90;
constexpr std::size_t kMedianPercent = 50;
constexpr std::size_t kPercentDivisor = 100;

inline int level(std::uint32_t pixel) {
  return std::max(
      {static_cast<int>(TIFFGetR(pixel)), static_cast<int>(TIFFGetG(pixel)), static_cast<int>(TIFFGetB(pixel))});
}

// The value at nearest rank percent of the ascending values.
inline int nearestRank(std::vector<int> const& sorted, std::size_t percent) {
  const auto rank = (percent * sorted.size() + kPercentDivisor - 1) / kPercentDivisor;
  return sorted[rank - 1];
}

// Records whether image is kFrameWidth x kFrameHeight as a check.
inline bool framed(GmanImage const& image, std::string const& fixture) {
  const auto ok = image.width == kFrameWidth && image.height == kFrameHeight;
  check(ok, std::format("{}.tif reads back at {} x {} (got {} x {})", fixture, kFrameWidth, kFrameHeight, image.width,
                        image.height));
  return ok;
}

} // namespace terminatorband
