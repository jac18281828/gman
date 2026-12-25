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
 * tests/rib/coatlimb.rib lights a plastic sphere of radius 1 and Kd 0 by one
 * point light of intensity I, so each pixel is the coat alone,
 *   pi * I / r^2 * cos(theta_i) * tint * F(wo . h) * g,
 * r the distance to the light, F the unpolarized Fresnel reflectance from index
 * 1 into 1.5, h the half vector of wo and wi and g the f of a GGX lobe of weight
 * 1. It is computed here in double.
 *
 * Under gmanraytracer, which samples each pixel at its centre, every pixel with
 * wo . n above 0.02 and wi . n above 0 at its centre is within 1e-5 of the
 * closed form's peak of its closed form there. Under gmanpathtracer, which
 * samples the whole of each pixel, the mean over the lit pixels with wo . n from
 * 0.02 to 0.3 at their centres, the limb, is within 5% of the mean of the closed
 * form over the area of those pixels.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <format>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

#include "check.h"
#include "floattiff.h"
#include "rungman.h"

namespace {

using Vector = std::array<double, 3>;

constexpr int kSize = 64;
constexpr int kColorChannels = 3;
constexpr double kFovDegrees = 30.0;
constexpr double kRoughness = 0.05;
constexpr double kEta = 1.5;
constexpr double kIntensity = 40.0;
// The sphere's centre and the light, in camera space.
constexpr auto kCentre = Vector{0.0, 0.0, 5.0};
constexpr auto kLight = Vector{-4.0, 3.0, 2.0};
constexpr double kMinCosView = 0.02;
constexpr double kLimbCosView = 0.3;
constexpr double kPixelTolerance = 1.0e-5;
constexpr double kMeanTolerance = 0.05;
// The side of the grid of points that averages the closed form over a pixel.
constexpr int kAreaPoints = 16;

double dot(Vector const& a, Vector const& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

Vector sum(Vector const& a, Vector const& b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }

Vector scaled(Vector const& v, double factor) { return {v[0] * factor, v[1] * factor, v[2] * factor}; }

Vector difference(Vector const& a, Vector const& b) { return sum(a, scaled(b, -1.0)); }

Vector unit(Vector const& v) { return scaled(v, 1.0 / std::sqrt(dot(v, v))); }

double lambda(double alpha, double cosine) {
  return (std::sqrt(1.0 + alpha * alpha * (1.0 - cosine * cosine) / (cosine * cosine)) - 1.0) / 2.0;
}

double fresnelAt(double cosine) {
  const auto cosT = std::sqrt(1.0 - (1.0 - cosine * cosine) / (kEta * kEta));
  const auto s = (cosine - kEta * cosT) / (cosine + kEta * cosT);
  const auto p = (kEta * cosine - cosT) / (kEta * cosine + cosT);
  return (s * s + p * p) / 2.0;
}

struct Point {
  double cosView;
  double radiance;
};

// The closed form where the ray through the raster point (x, y) meets the sphere on its lit side; nothing where the ray
// misses it or where the view or the light is not above the surface.
std::optional<Point> closedForm(double x, double y) {
  const auto halfWidth = std::tan(kFovDegrees * std::numbers::pi / 360.0);
  const auto direction = unit({(2.0 * x / kSize - 1.0) * halfWidth, (1.0 - 2.0 * y / kSize) * halfWidth, 1.0});
  const auto along = dot(direction, kCentre);
  const auto discriminant = along * along - dot(kCentre, kCentre) + 1.0;
  if (discriminant < 0.0) {
    return std::nullopt;
  }
  const auto point = scaled(direction, along - std::sqrt(discriminant));
  const auto n = difference(point, kCentre);
  const auto wo = scaled(direction, -1.0);
  const auto toLight = difference(kLight, point);
  const auto wi = unit(toLight);
  const auto cosO = dot(n, wo);
  const auto cosI = dot(n, wi);
  if (!(cosO > 0.0) || !(cosI > 0.0)) {
    return std::nullopt;
  }
  const auto c = std::pow(4.0, -kRoughness);
  const auto alpha = std::sqrt((1.0 - c) / (std::numbers::sqrt2 - c));
  const auto h = unit(sum(wo, wi));
  const auto cosH = dot(n, h);
  const auto denominator = cosH * cosH * (alpha * alpha - 1.0) + 1.0;
  const auto d = alpha * alpha / (std::numbers::pi * denominator * denominator);
  const auto g2 = 1.0 / (1.0 + lambda(alpha, cosO) + lambda(alpha, cosI));
  const auto g = d * g2 / (4.0 * cosO * cosI);
  const auto irradiance = kIntensity / dot(toLight, toLight) * cosI;
  return Point{cosO, std::numbers::pi * irradiance * fresnelAt(dot(wo, h)) * g};
}

// A lit pixel: the closed form at its centre.
struct Pixel {
  int x;
  int y;
  Point centre;
};

std::vector<Pixel> litPixels() {
  auto pixels = std::vector<Pixel>();
  for (auto y = 0; y < kSize; ++y) {
    for (auto x = 0; x < kSize; ++x) {
      const auto centre = closedForm(x + 0.5, y + 0.5);
      if (centre && centre->cosView > kMinCosView) {
        pixels.push_back({x, y, *centre});
      }
    }
  }
  return pixels;
}

// The mean of the closed form over pixel (x, y), 0 where there is none.
double areaMean(int x, int y) {
  auto total = 0.0;
  for (auto j = 0; j < kAreaPoints; ++j) {
    for (auto i = 0; i < kAreaPoints; ++i) {
      if (const auto point = closedForm(x + (i + 0.5) / kAreaPoints, y + (j + 0.5) / kAreaPoints)) {
        total += point->radiance;
      }
    }
  }
  return total / (kAreaPoints * kAreaPoints);
}

void checkEveryPixel(FloatImage const& image, std::vector<Pixel> const& pixels) {
  auto peak = 0.0;
  for (auto const& pixel : pixels) {
    peak = std::max(peak, pixel.centre.radiance);
  }
  auto worst = 0.0;
  for (auto const& pixel : pixels) {
    for (auto c = 0; c < kColorChannels; ++c) {
      worst = std::max(worst, std::fabs(image.at(pixel.x, pixel.y, c) - pixel.centre.radiance));
    }
  }
  check(peak > 0.0 && worst <= kPixelTolerance * peak,
        std::format("each of {} lit pixels is within {:.3g} of the peak {:.4f} of its closed form, the worst at {:.3g}",
                    pixels.size(), kPixelTolerance, peak, worst / peak));
}

void checkLimbMean(FloatImage const& image, std::vector<Pixel> const& pixels) {
  auto rendered = 0.0;
  auto expected = 0.0;
  auto count = 0;
  for (auto const& pixel : pixels) {
    if (pixel.centre.cosView > kLimbCosView) {
      continue;
    }
    rendered += image.at(pixel.x, pixel.y, 0);
    expected += areaMean(pixel.x, pixel.y);
    ++count;
  }
  check(count > 0 && std::fabs(rendered - expected) <= kMeanTolerance * expected,
        std::format("the mean of {} lit limb pixels is {:.5f}, within 5% of the closed form's {:.5f}", count,
                    rendered / count, expected / count));
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 4) {
    std::fprintf(stderr, "usage: %s <gman-binary> <renderer> <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto renderer = std::string(argv[2]);
  const auto rib = std::string(argv[3]) + "/coatlimb.rib";
  const auto summary = "a plastic limb reads the coat's closed form under " + renderer;

  std::remove("coatlimb.tif");
  const auto run = runGman(gman, {"-r", renderer, rib});
  check(run.exitStatus == 0, std::format("coatlimb.rib renders under {} (exit {})", renderer, run.exitStatus));
  const auto image = readTIFFFloat("coatlimb.tif");
  check(image.ok && image.width == kSize && image.height == kSize && image.samplesPerPixel >= kColorChannels,
        "coatlimb.tif is a readable float image");
  if (!image.ok || image.width != kSize || image.height != kSize || image.samplesPerPixel < kColorChannels) {
    return checkSummary(summary.c_str());
  }
  const auto pixels = litPixels();
  if (renderer == "gmanraytracer") {
    checkEveryPixel(image, pixels);
  } else {
    checkLimbMean(image, pixels);
  }
  return checkSummary(summary.c_str());
}
