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
 * Direct light reads the same in both renderers. On the floor of
 * pathtracerscene.h, matte with Kd 1 and Cs 0.5, a measured pixel reads
 * Kd * Cs * Cl * N.L under a point light and under a distant light, as
 * analyticExpected computes: the mean over a 16 x 16 midpoint grid of the
 * pixel. The ray tracer's diffuse() sums Cl * N.L with no 1 / pi, and the
 * path tracer's Lambert lobe Kd * Cs / pi meets the emitter's Cl scaled by
 * pi, so the two agree. The ray tracer shades at sample centres: at
 * PixelSamples 16 16 under the 1 x 1 box filter they fall on the grid, so
 * each pixel meets the value within float tolerance. The path tracer jitters
 * its camera rays across the pixel and estimates the same mean, which it
 * meets within 5 standard errors.
 */

#include <cstddef>
#include <cstdio>
#include <format>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "exposurescene.h"

namespace {

constexpr RtInt kResolution = 36;
constexpr RtInt kRaySamples = 16;
constexpr RtInt kPathSamples = 64;
constexpr RtFloat kReflectance = 0.5f;
constexpr std::size_t kMinMeasuredPixels = 400;

struct RayResiduals {
  std::vector<double> relativeError[3];
  std::vector<double> values[3];
  std::size_t measured = 0;
};

RayResiduals renderRayResiduals(GMANLight const& light) {
  auto floor = buildFloor();
  floor->setAppearance(matteAppearance(1.0f, 1.0f, kReflectance, {&light}));
  auto builder = gman::WorldBuilder();
  builder.add(std::move(floor));
  const auto world = std::move(builder).freeze();

  const auto options = exposureOptions(kResolution, kRaySamples, kPathSamples);
  auto frameBuffer = GMANFrameBuffer(kResolution, kResolution, options.getBackground());
  renderRayTracer(world, options, frameBuffer);

  auto view = exposureView(kResolution);
  auto residuals = RayResiduals();
  for (auto py = 0; py < kResolution; ++py) {
    for (auto px = 0; px < kResolution; ++px) {
      if (!pixelMeasured(view, px, py)) {
        continue;
      }
      ++residuals.measured;
      const auto expected = analyticExpected(view, px, py, {&light});
      const auto actual = frameBuffer.getPixel(px, py);
      for (auto c = 0; c < 3; ++c) {
        residuals.relativeError[c].push_back(std::fabs(channel(actual, c) - channel(expected, c)) /
                                             channel(expected, c));
        residuals.values[c].push_back(channel(actual, c));
      }
    }
  }
  return residuals;
}

void checkLight(std::string const& name, GMANLight const& light) {
  const auto label = "direct, " + name;
  const auto ray = renderRayResiduals(light);
  check(ray.measured >= kMinMeasuredPixels, std::format("{}: at least {} pixels measured", label, kMinMeasuredPixels));

  std::vector<double> pathResiduals[3];
  std::vector<double> pathExpected[3];
  auto measured = std::size_t{0};
  auto dropped = std::size_t{0};
  renderAndCollectResiduals({&light}, kResolution, pathResiduals, pathExpected, measured, dropped);
  check(dropped == 0, label + ": the path tracer drops no path");
  check(measured == ray.measured, label + ": both renderers measure the same pixels");

  for (auto c = 0; c < 3; ++c) {
    auto worst = 0.0;
    for (auto const error : ray.relativeError[c]) {
      worst = std::fmax(worst, error);
    }
    const auto rayMean = meanStderr(ray.values[c]).mean;
    const auto expectedMean = meanStderr(pathExpected[c]).mean;
    const auto residual = meanStderr(pathResiduals[c]);
    const auto pathBound = std::fmax(5.0 * residual.stderrOfMean, kFloatTolerance * expectedMean);
    std::printf("%s %s: ray worst pixel error %.3g (bound %.1g), ray mean %.9f, expected mean %.9f, path mean %.9f, "
                "path residual %.3e (stderr %.3e, bound %.3e), path/ray %.6f over %zu pixels\n",
                label.c_str(), channelName(c), worst, kFloatTolerance, rayMean, expectedMean,
                expectedMean + residual.mean, residual.mean, residual.stderrOfMean, pathBound,
                (expectedMean + residual.mean) / rayMean, ray.measured);
    check(worst <= kFloatTolerance,
          label + ": every ray tracer pixel's " + channelName(c) + " channel reads Kd * Cs * Cl * N.L");
  }
  checkResiduals(pathResiduals, pathExpected, kFloatTolerance, label + ", path tracer");
}

} // namespace

int main() {
  const auto point =
      GMANLight(GMAN_LIGHT_POINT, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(0.0f, -2.0f, 8.0f), GMANVector());
  const auto distant =
      GMANLight(GMAN_LIGHT_DISTANT, GMANColor(0.8f, 0.8f, 0.8f), GMANPoint(), GMANVector(0.0f, -1.0f, 0.0f));
  checkLight("point light", point);
  checkLight("distant light", distant);

  return checkSummary("both renderers read Kd * Cs * Cl * N.L on the floor under a point light and a distant light");
}
