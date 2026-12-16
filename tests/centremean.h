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
 * The mean of a rendered image's centre pixels, per channel in 8-bit
 * steps, and the comparison the translucent render tests hold it to: one
 * 8-bit level.
 */

#pragma once

#include <cmath>
#include <cstdint>
#include <format>
#include <string>

#include "goldenimage.h"

namespace translucenttest {

constexpr std::uint32_t kCentreHalfWidth = 2;
constexpr double kOneLevel = 1.0;
constexpr double kEightBitSteps = 255.0;

struct ChannelMean {
  double red = 0.0;
  double green = 0.0;
  double blue = 0.0;
};

// The mean over the (2 * kCentreHalfWidth + 1) square of pixels about the image's centre.
inline ChannelMean centreMean(GmanImage const& image) {
  const auto centreX = image.width / 2;
  const auto centreY = image.height / 2;
  auto sum = ChannelMean();
  auto count = 0;
  for (auto y = centreY - kCentreHalfWidth; y <= centreY + kCentreHalfWidth; ++y) {
    for (auto x = centreX - kCentreHalfWidth; x <= centreX + kCentreHalfWidth; ++x) {
      const auto pixel = image.at(x, y);
      sum.red += TIFFGetR(pixel);
      sum.green += TIFFGetG(pixel);
      sum.blue += TIFFGetB(pixel);
      ++count;
    }
  }
  return {sum.red / count, sum.green / count, sum.blue / count};
}

inline bool nearTo(double actual, double expected) { return std::fabs(actual - expected) <= kOneLevel; }

inline bool nearTo(ChannelMean const& actual, ChannelMean const& expected) {
  return nearTo(actual.red, expected.red) && nearTo(actual.green, expected.green) && nearTo(actual.blue, expected.blue);
}

inline std::string describe(ChannelMean const& mean) {
  return std::format("{:.2f} / {:.2f} / {:.2f}", mean.red, mean.green, mean.blue);
}

} // namespace translucenttest
