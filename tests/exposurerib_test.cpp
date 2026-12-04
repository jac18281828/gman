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
 * Exposure reads the same through both renderers, end to end. The fixture
 * tests/rib/exposure_direct.rib is the floor of pathtracerscene.h under one
 * point light with Exposure 1.5 2.2, rendered by the gman binary under
 * gmanraytracer and under gmanpathtracer into 8-bit TIFFs. Both renderers
 * hand the shared output step the same radiance on the floor, so over the
 * floor pixels the two images' mean values agree within one 8-bit level per
 * channel.
 */

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <string>

#include "check.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr std::uint32_t kResolution = 64;
constexpr double kFloorY = -4.0;
constexpr double kFloorNearZ = 2.0;
constexpr double kFloorFarZ = 16.0;
constexpr double kFloorHalfWidth = 7.0;
constexpr double kLevelBound = 1.0;
constexpr std::uint32_t kMinFloorPixels = 400;

struct ChannelMeans {
  double mean[3] = {0.0, 0.0, 0.0};
  std::uint32_t count = 0;
};

// A raster corner (x, y) of the 64-pixel image, under a 90 degree
// perspective camera at the origin, whose ray lands on the floor plane
// inside [kFloorNearZ, kFloorFarZ] in depth and kFloorHalfWidth to either
// side.
bool cornerOnFloor(std::uint32_t x, std::uint32_t y) {
  const auto dx = 2.0 * static_cast<double>(x) / kResolution - 1.0;
  const auto dy = 1.0 - 2.0 * static_cast<double>(y) / kResolution;
  if (dy >= 0.0) {
    return false;
  }
  const auto z = kFloorY / dy;
  return z >= kFloorNearZ && z <= kFloorFarZ && std::fabs(dx * z) <= kFloorHalfWidth;
}

bool pixelOnFloor(std::uint32_t x, std::uint32_t y) {
  return cornerOnFloor(x, y) && cornerOnFloor(x + 1, y) && cornerOnFloor(x, y + 1) && cornerOnFloor(x + 1, y + 1);
}

bool renderFloor(std::string const& gman, std::string const& rendererFlag, std::string const& rib, GmanImage& image) {
  const auto tifPath = std::string("exposure_direct.tif");
  std::remove(tifPath.c_str());
  const auto run = runGman(gman, {"-r", rendererFlag, rib});
  check(run.exitStatus == 0, rib + " renders under " + rendererFlag + " (exit " + std::to_string(run.exitStatus) + ")");
  image = readGmanTIFF(tifPath);
  const auto written = image.ok && image.width == kResolution && image.height == kResolution;
  check(written, rendererFlag + ": exposure_direct.tif is written at 64 x 64");
  return written;
}

ChannelMeans floorMeans(GmanImage const& image) {
  auto means = ChannelMeans();
  for (std::uint32_t y = 0; y < kResolution; ++y) {
    for (std::uint32_t x = 0; x < kResolution; ++x) {
      if (!pixelOnFloor(x, y)) {
        continue;
      }
      const auto pixel = image.at(x, y);
      means.mean[0] += TIFFGetR(pixel);
      means.mean[1] += TIFFGetG(pixel);
      means.mean[2] += TIFFGetB(pixel);
      ++means.count;
    }
  }
  for (auto& mean : means.mean) {
    mean /= static_cast<double>(means.count);
  }
  return means;
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);
  const auto rib = ribDir + "/exposure_direct.rib";

  auto rayImage = GmanImage();
  auto pathImage = GmanImage();
  if (!renderFloor(gman, "gmanraytracer", rib, rayImage) || !renderFloor(gman, "gmanpathtracer", rib, pathImage)) {
    return checkSummary("");
  }

  const auto ray = floorMeans(rayImage);
  const auto path = floorMeans(pathImage);
  check(ray.count >= kMinFloorPixels, std::format("at least {} pixels lie squarely on the floor", kMinFloorPixels));
  char const* const channelName[3] = {"red", "green", "blue"};
  for (auto c = 0; c < 3; ++c) {
    const auto difference = std::fabs(ray.mean[c] - path.mean[c]);
    std::printf("exposure_direct %s: ray mean %.4f, path mean %.4f over %u pixels, difference %.4f (bound %.1f)\n",
                channelName[c], ray.mean[c], path.mean[c], ray.count, difference, kLevelBound);
    check(difference <= kLevelBound, std::string("the two images' mean ") + channelName[c] +
                                         " levels over the floor agree within one 8-bit level");
  }

  return checkSummary("the ray tracer and the path tracer agree on the floor's mean level through Exposure");
}
