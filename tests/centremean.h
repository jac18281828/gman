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
 * What the translucent render tests share: a fixture rendered through the
 * gman binary, the mean of the rendered image's centre pixels per channel in
 * 8-bit steps, and the one-level comparison applied to it.
 */

#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <format>
#include <string>
#include <vector>

#include "check.h"
#include "goldenimage.h"
#include "rungman.h"

namespace translucenttest {

constexpr std::uint32_t kCentreHalfWidth = 2;
constexpr double kOneLevel = 1.0;
constexpr double kEightBitSteps = 255.0;
constexpr double kLitReading = 50.0;
constexpr double kSheetKt = 0.5;
constexpr double kSheetLightIntensity = 0.8;
constexpr double kSheetHalfWidth = 200.0;
constexpr double kSheetDistance = 5.5;
constexpr double kBacklitCosTheta = 0.8;
constexpr double kBacklitLightIntensity = 1.0;
constexpr double kBacklitSurfaceColor[3] = {0.8, 0.6, 0.4};

struct Render {
  GMANRunResult run;
  GmanImage image;
};

// name.rib of ribDir under rendererFlag, with extraArgs before the file, and the
// name.tif it writes in the working directory. Records the exit status and the
// readback as checks.
inline Render renderFixture(std::string const& gman, std::string const& rendererFlag, std::string const& ribDir,
                            std::string const& name, std::vector<std::string> const& extraArgs = {}) {
  const auto tifPath = name + ".tif";
  std::remove(tifPath.c_str());
  auto args = std::vector<std::string>{"-r", rendererFlag};
  args.insert(args.end(), extraArgs.begin(), extraArgs.end());
  args.push_back(ribDir + "/" + name + ".rib");
  auto render = Render();
  render.run = runGman(gman, args);
  check(render.run.exitStatus == 0,
        name + ".rib renders under " + rendererFlag + " (exit " + std::to_string(render.run.exitStatus) + ")");
  render.image = readGmanTIFF(tifPath);
  check(render.image.ok, tifPath + " is readable");
  return render;
}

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

// The fraction of a receiver's hemisphere that a sheet of half width kSheetHalfWidth covers at kSheetDistance.
inline double coveredFraction() {
  const auto halfWidthSquared = kSheetHalfWidth * kSheetHalfWidth;
  return halfWidthSquared / (halfWidthSquared + kSheetDistance * kSheetDistance);
}

// The centre of the backlit square when its coefficient is Kd or Kt: coefficient * Cs * Cl * cos, in 8-bit steps.
inline ChannelMean backlitMean(double coefficient) {
  const auto scale = coefficient * kBacklitCosTheta * kBacklitLightIntensity * kEightBitSteps;
  return {scale * kBacklitSurfaceColor[0], scale * kBacklitSurfaceColor[1], scale * kBacklitSurfaceColor[2]};
}

inline bool nearTo(double actual, double expected) { return std::fabs(actual - expected) <= kOneLevel; }

inline bool nearTo(ChannelMean const& actual, ChannelMean const& expected) {
  return nearTo(actual.red, expected.red) && nearTo(actual.green, expected.green) && nearTo(actual.blue, expected.blue);
}

inline std::string describe(ChannelMean const& mean) {
  return std::format("{:.2f} / {:.2f} / {:.2f}", mean.red, mean.green, mean.blue);
}

} // namespace translucenttest
