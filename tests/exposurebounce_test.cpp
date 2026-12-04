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
 * One scene, two answers. A point light of intensity I at the centre of a
 * closed diffuse sphere of radius R, the camera at the centre with it, matte
 * Kd 1 and Cs rho. Every wall point sees the light head on at distance R, so the ray
 * tracer, which follows no bounce, reads rho * I / R^2 on every pixel. The
 * path tracer follows every bounce, and the geometric series of a closed
 * furnace sums them to rho * I / (R^2 * (1 - rho)): its mean over the ray
 * tracer's is 1 / (1 - rho).
 */

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "exposurescene.h"

namespace {

constexpr RtInt kResolution = 16;
constexpr RtInt kPathSamples = 64;
constexpr RtFloat kRadius = 10.0f;
constexpr RtFloat kIntensity = 100.0f;
constexpr RtFloat kReflectances[] = {0.25f, 0.5f, 0.75f};

void checkBounce(RtFloat rho) {
  const auto label = "furnace, rho " + std::to_string(rho).substr(0, 4);
  const auto light = GMANLight(GMAN_LIGHT_POINT, GMANColor(kIntensity, kIntensity, kIntensity),
                               GMANPoint(0.0f, 0.0f, 0.0f), GMANVector());
  auto sphere = sphereOnAxis(kRadius, 0.0f);
  sphere->setAppearance(matteAppearance(1.0f, 1.0f, rho, {&light}));
  auto builder = gman::WorldBuilder();
  builder.add(std::move(sphere));
  const auto world = std::move(builder).freeze();

  const auto options = exposureOptions(kResolution, 1, kPathSamples);
  auto ray = GMANFrameBuffer(kResolution, kResolution, options.getBackground());
  auto path = GMANFrameBuffer(kResolution, kResolution, options.getBackground());
  renderRayTracer(world, options, ray);
  const auto dropped = renderPathTracer(world, options, path);

  auto covered = true;
  std::vector<double> rayValues[3];
  std::vector<double> pathValues[3];
  for (auto y = 0; y < kResolution; ++y) {
    for (auto x = 0; x < kResolution; ++x) {
      covered = covered && fullyCovered(ray, x, y) && fullyCovered(path, x, y);
      for (auto c = 0; c < 3; ++c) {
        rayValues[c].push_back(channel(ray.getPixel(x, y), c));
        pathValues[c].push_back(channel(path.getPixel(x, y), c));
      }
    }
  }
  check(covered, label + ": every pixel of both renderers has alpha 1 inside the closed shell");
  check(dropped == 0, label + ": the path tracer drops no path");

  const auto rayExpected = static_cast<double>(rho * kIntensity / (kRadius * kRadius));
  const auto gain = 1.0 / (1.0 - static_cast<double>(rho));
  const auto pathExpected = rayExpected * gain;
  for (auto c = 0; c < 3; ++c) {
    const auto rayStat = meanStderr(rayValues[c]);
    const auto pathStat = meanStderr(pathValues[c]);
    const auto rayError = largestRelativeError(rayValues[c], rayExpected);
    const auto ratio = pathStat.mean / rayStat.mean;
    const auto ratioStderr = pathStat.stderrOfMean / rayStat.mean;
    const auto pathBound = std::fmax(5.0 * pathStat.stderrOfMean, kFloatTolerance * pathExpected);
    std::printf("%s %s: ray expected %.6f, mean %.6f, worst pixel error %.3g (bound %.1g); path expected %.6f, mean "
                "%.6f, deviation %.6f, stderr %.6f, bound %.6f; path/ray %.6f, expected %.6f, stderr %.6f\n",
                label.c_str(), channelName(c), rayExpected, rayStat.mean, rayError, kFloatTolerance, pathExpected,
                pathStat.mean, pathStat.mean - pathExpected, pathStat.stderrOfMean, pathBound, ratio, gain,
                ratioStderr);
    check(rayError <= kFloatTolerance,
          label + ": every ray tracer pixel's " + channelName(c) + " channel reads rho * I / R^2");
    checkNear(pathStat.mean, pathExpected, pathStat.stderrOfMean, kFloatTolerance * pathExpected,
              label + ": the path tracer's " + channelName(c) +
                  " mean is within 5 sigma of rho * I / (R^2 * (1 - rho))");
    checkNear(ratio, gain, ratioStderr, kFloatTolerance * gain,
              label + ": the path tracer's " + channelName(c) +
                  " mean over the ray tracer's is within 5 sigma of 1 / (1 - rho)");
  }
}

} // namespace

int main() {
  for (auto const rho : kReflectances) {
    checkBounce(rho);
  }

  return checkSummary(
      "the ray tracer reads rho * I / R^2 and the path tracer 1 / (1 - rho) times that in a closed sphere");
}
