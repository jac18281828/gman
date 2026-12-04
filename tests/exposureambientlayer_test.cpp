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
 * A half-opaque matte square in front of an opaque matte wall, lit by an
 * ambientlight alone. The RenderMan Interface's matte shades each layer with
 * Os * Cs * Ka * L and composites them front to back, so a pixel through the
 * square reads Os_f * Cs_f * Ka_f * L + (1 - Os_f) * Cs_w * Ka_w * L: with the
 * square's Os 0.5, Cs 0.5, Ka 1, the wall's Cs 0.8, Ka 0.5 and L 0.8, 0.36.
 * The ray tracer reads 0.36. The path tracer's ambientlight is a dome that
 * only a path escaping after a scattering sees, reflected through each BSDF,
 * so it reads Kd rather than Ka, and each path scatters at the square or at
 * the wall by its coverage draw: its pixels range from 0.2 to 0.6. The scene
 * renders at four paths per sample and at one, where each pixel is a single
 * path's draw, so a per-vertex ambient term that follows that draw cannot pass
 * as the straight-run composite. This test asserts the wanted 0.36 in both and
 * is registered WILL_FAIL until the path tracer adds the ambient composite
 * along the camera ray's straight run.
 */

#include <cmath>
#include <string>
#include <utility>

#include "check.h"
#include "exposurescene.h"

namespace {

constexpr RtFloat kSquareDepth = 6.0f;
constexpr RtFloat kSquareHalfWidth = 2.0f;
constexpr RtFloat kSquareOs = 0.5f;
constexpr RtFloat kSquareKa = 1.0f;
constexpr RtFloat kSquareKd = 1.0f;
constexpr RtFloat kSquareCs = 0.5f;
constexpr RtFloat kWallDepth = 10.0f;
constexpr RtFloat kWallHalfWidth = 20.0f;
constexpr RtFloat kWallKa = 0.5f;
constexpr RtFloat kWallKd = 1.0f;
constexpr RtFloat kWallCs = 0.8f;
constexpr double kSquareMargin = 0.05;

// True when the four corner rays of pixel (px, py) cross the square's plane
// inside the square, clear of its edge by kSquareMargin.
bool throughSquare(gman::VSPerspective& view, int px, int py) {
  for (auto dy = 0; dy <= 1; ++dy) {
    for (auto dx = 0; dx <= 1; ++dx) {
      const auto corner = view.cameraRay(static_cast<RtFloat>(px + dx), static_cast<RtFloat>(py + dy));
      const auto t = (static_cast<double>(kSquareDepth) - corner.getOrigin().getZ()) / corner.getDirection().getZ();
      const auto x = corner.getOrigin().getX() + t * corner.getDirection().getX();
      const auto y = corner.getOrigin().getY() + t * corner.getDirection().getY();
      const auto limit = static_cast<double>(kSquareHalfWidth) - kSquareMargin;
      if (std::fabs(x) > limit || std::fabs(y) > limit) {
        return false;
      }
    }
  }
  return true;
}

void checkLayerScene(GMANWorld const& world, RtInt pathSamples, std::string const& label) {
  const auto options = exposureOptions(kAmbientResolution, 1, pathSamples);
  auto ray = GMANFrameBuffer(kAmbientResolution, kAmbientResolution, options.getBackground());
  auto path = GMANFrameBuffer(kAmbientResolution, kAmbientResolution, options.getBackground());
  renderRayTracer(world, options, ray);
  const auto dropped = renderPathTracer(world, options, path);

  auto view = exposureView(kAmbientResolution);
  const auto readings = collectReadings(ray, path, [&](int x, int y) {
    return throughSquare(view, x, y) && fullyCovered(ray, x, y) && fullyCovered(path, x, y);
  });
  const auto expected = static_cast<double>(
      (kSquareOs * kSquareCs * kSquareKa + (1.0f - kSquareOs) * kWallCs * kWallKa) * kAmbientRadiance);
  checkReadings(readings, expected, dropped, label, "Os_f * Cs_f * Ka_f * L + (1 - Os_f) * Cs_w * Ka_w * L");
}

} // namespace

int main() {
  const auto light = ambientLight(kAmbientRadiance);
  auto square = wallAtDepth(kSquareDepth, kSquareHalfWidth, -kSquareHalfWidth, kSquareHalfWidth);
  square->setAppearance(
      shadedAppearance(loadShader("matte", matteParams(kSquareKa, kSquareKd)), kSquareCs, kSquareOs, {&light}));
  auto wall = wallAtDepth(kWallDepth, kWallHalfWidth, -kWallHalfWidth, kWallHalfWidth);
  wall->setAppearance(matteAppearance(kWallKa, kWallKd, kWallCs, {&light}));
  auto builder = gman::WorldBuilder();
  builder.add(std::move(square));
  builder.add(std::move(wall));
  const auto world = std::move(builder).freeze();

  checkLayerScene(world, 4, "half-opaque square before a wall, ambientlight only");
  checkLayerScene(world, 1, "half-opaque square before a wall, ambientlight only, one path per sample");

  return checkSummary("both renderers read the composite of each layer's ambient term through a half-opaque square");
}
