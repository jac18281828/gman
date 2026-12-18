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
 * tests/rib/coatcard.rib renders a Kd 0 plastic sphere of roughness 0 and eta 1.5 in a dome light of radiance 1 under
 * gmanpathtracer. With no base lobe, the sphere returns F times the dome light, F being the exact dielectric Fresnel
 * reflectance at the angle between the view direction and the sphere's normal. Exposure 1 2.2 turns a pixel of linear
 * value v into 255 * v^(1/2.2). Each pixel's view angle follows from the camera geometry, and F is averaged over the
 * pixel's box. In every channel, the mean of each three-column patch of the render's strip is within one 8-bit level of
 * the mean of its pixels' targets.
 */

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <format>
#include <numbers>
#include <string>

#include "centremean.h"
#include "check.h"

namespace {

constexpr double kDomeRadiance = 1.0;
constexpr double kEta = 1.5;
constexpr double kGamma = 2.2;
constexpr double kFieldOfViewDegrees = 30.0;
constexpr double kCameraDistance = 5.0;
constexpr double kSphereRadius = 1.0;
constexpr double kHalfCircleDegrees = 180.0;
constexpr std::uint32_t kImageSize = 512;
constexpr std::uint32_t kStripFirstColumn = kImageSize / 2;
constexpr std::uint32_t kStripColumns = kImageSize / 2;
constexpr std::uint32_t kStripRows = 8;
constexpr std::uint32_t kStripFirstRow = kImageSize / 2 - kStripRows / 2;
constexpr std::uint32_t kPatchColumns = 3;
constexpr std::uint32_t kSubpixelsPerSide = 8;
constexpr double kReadDegrees[] = {0.0, 45.0, 60.0, 75.0, 80.0};
const std::string kRenderer = "gmanpathtracer";
const std::string kFixture = "coatcard";
constexpr char const* kSummary = "a smooth coat of a Kd 0 sphere returns the exact dielectric Fresnel reflectance";

double degreesToRadians(double degrees) { return degrees * std::numbers::pi / kHalfCircleDegrees; }

double halfExtent() { return std::tan(degreesToRadians(kFieldOfViewDegrees / 2.0)); }

// The unpolarized reflectance of an interface from index 1 into kEta: Snell's law and the mean of the s and p
// equations.
double fresnelReflectance(double cosTheta) {
  const auto sinThetaT = std::sqrt(1.0 - cosTheta * cosTheta) / kEta;
  const auto cosThetaT = std::sqrt(1.0 - sinThetaT * sinThetaT);
  const auto rs = (cosTheta - kEta * cosThetaT) / (cosTheta + kEta * cosThetaT);
  const auto rp = (kEta * cosTheta - cosThetaT) / (kEta * cosTheta + cosThetaT);
  return 0.5 * (rs * rs + rp * rp);
}

// The angle between the normal of the sphere and the direction to the camera, where the ray through raster position
// (x, y) meets the sphere. The ray passes the sphere's centre at distance kCameraDistance * sin(alpha), alpha being the
// angle between the ray and the optical axis, and that distance is kSphereRadius * sin(theta). A ray that misses the
// sphere yields NaN.
double viewAngle(double x, double y) {
  const auto screenX = halfExtent() * (2.0 * x / kImageSize - 1.0);
  const auto screenY = halfExtent() * (2.0 * y / kImageSize - 1.0);
  const auto tanAlpha = std::hypot(screenX, screenY);
  const auto sinAlpha = tanAlpha / std::hypot(1.0, tanAlpha);
  return std::asin(kCameraDistance * sinAlpha / kSphereRadius);
}

// The 8-bit level of the pixel at raster column and row: F averaged over a kSubpixelsPerSide square of the pixel's
// box, times the dome radiance, through the gamma.
double pixelTarget(std::uint32_t column, std::uint32_t row) {
  auto sum = 0.0;
  for (auto i = std::uint32_t{0}; i < kSubpixelsPerSide; ++i) {
    for (auto j = std::uint32_t{0}; j < kSubpixelsPerSide; ++j) {
      const auto x = column + (i + 0.5) / kSubpixelsPerSide;
      const auto y = row + (j + 0.5) / kSubpixelsPerSide;
      sum += fresnelReflectance(std::cos(viewAngle(x, y)));
    }
  }
  const auto linear = kDomeRadiance * sum / (kSubpixelsPerSide * kSubpixelsPerSide);
  return translucenttest::kEightBitSteps * std::pow(linear, 1.0 / kGamma);
}

// The strip column at which the ray along the strip's centre line meets the sphere at theta degrees, less one, so that
// a patch of three columns brackets it.
std::uint32_t patchFirstColumn(double thetaDegrees) {
  const auto sinAlpha = kSphereRadius * std::sin(degreesToRadians(thetaDegrees)) / kCameraDistance;
  const auto tanAlpha = sinAlpha / std::sqrt(1.0 - sinAlpha * sinAlpha);
  const auto offset = std::floor(tanAlpha / halfExtent() * kImageSize / 2.0);
  return static_cast<std::uint32_t>(std::max(offset - 1.0, 0.0));
}

struct Patch {
  translucenttest::ChannelMean measured;
  double target = 0.0;
  double firstDegrees = 0.0;
  double lastDegrees = 0.0;
};

Patch readPatch(GmanImage const& image, std::uint32_t firstColumn) {
  auto patch = Patch();
  auto targetSum = 0.0;
  auto count = 0;
  for (auto row = std::uint32_t{0}; row < kStripRows; ++row) {
    for (auto column = firstColumn; column < firstColumn + kPatchColumns; ++column) {
      const auto pixel = image.at(column, row);
      patch.measured.red += TIFFGetR(pixel);
      patch.measured.green += TIFFGetG(pixel);
      patch.measured.blue += TIFFGetB(pixel);
      targetSum += pixelTarget(kStripFirstColumn + column, kStripFirstRow + row);
      ++count;
    }
  }
  patch.measured = {patch.measured.red / count, patch.measured.green / count, patch.measured.blue / count};
  patch.target = targetSum / count;
  const auto centreRow = kStripFirstRow + kStripRows / 2.0;
  patch.firstDegrees =
      viewAngle(kStripFirstColumn + firstColumn + 0.5, centreRow) * kHalfCircleDegrees / std::numbers::pi;
  patch.lastDegrees = viewAngle(kStripFirstColumn + firstColumn + kPatchColumns - 0.5, centreRow) * kHalfCircleDegrees /
                      std::numbers::pi;
  return patch;
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);

  const auto card = translucenttest::renderFixture(gman, kRenderer, ribDir, kFixture);
  if (!card.image.ok) {
    return checkSummary(kSummary);
  }
  const auto sized = card.image.width == kStripColumns && card.image.height == kStripRows;
  check(sized, "the cropped strip is " + std::to_string(card.image.width) + " x " + std::to_string(card.image.height) +
                   ", " + std::to_string(kStripColumns) + " x " + std::to_string(kStripRows) + " expected");
  if (!sized) {
    return checkSummary(kSummary);
  }

  for (auto const degrees : kReadDegrees) {
    const auto patch = readPatch(card.image, patchFirstColumn(degrees));
    const auto expected = translucenttest::ChannelMean{patch.target, patch.target, patch.target};
    std::printf("coat card at %.0f degrees (view angles %.2f to %.2f): target %.2f, reading %s\n", degrees,
                patch.firstDegrees, patch.lastDegrees, patch.target, translucenttest::describe(patch.measured).c_str());
    check(translucenttest::nearTo(patch.measured, expected),
          std::format("the patch at {:.0f} degrees has mean {}, within one level of {:.2f}", degrees,
                      translucenttest::describe(patch.measured), patch.target));
  }

  return checkSummary(kSummary);
}
