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
 * A mirror floor facing a matte wall, lit by an ambientlight alone. The
 * RenderMan Interface's mirror shows trace(), the colour the reflected ray
 * finds, and the matte wall there is Os * Cs * Ka * L: with Ka 0.5, Cs 0.5 and
 * L 0.8, every mirror pixel reads 0.2. The ray tracer reads 0.2. The path
 * tracer's ambientlight is a dome that only a path escaping after a scattering
 * sees, reflected through the wall's BSDF, so it reads Kd rather than Ka: with
 * Kd 1, the mirror shows the wall at 0.4, twice the wanted value. This test
 * asserts the wanted 0.2 and is registered WILL_FAIL until the path tracer
 * adds the shader's own ambient term at each hit a mirror chain reaches.
 */

#include <utility>

#include "check.h"
#include "exposurescene.h"

namespace {

constexpr RtFloat kWallKa = 0.5f;
constexpr RtFloat kWallKd = 1.0f;
constexpr RtFloat kWallCs = 0.5f;
constexpr RtFloat kWallHalfWidth = 40.0f;
constexpr RtFloat kWallTop = 40.0f;

} // namespace

int main() {
  const auto light = ambientLight(kAmbientRadiance);
  auto mirror = buildFloor();
  mirror->setAppearance(shadedAppearance(loadShader("mirror", GMANParameterList()), 1.0f, 1.0f, {&light}));
  auto wall = wallAtDepth(kFloorZMax, kWallHalfWidth, kFloorY, kWallTop);
  wall->setAppearance(matteAppearance(kWallKa, kWallKd, kWallCs, {&light}));
  auto builder = gman::WorldBuilder();
  builder.add(std::move(mirror));
  builder.add(std::move(wall));
  const auto world = std::move(builder).freeze();

  const auto options = exposureOptions(kAmbientResolution, 1, 4);
  auto ray = GMANFrameBuffer(kAmbientResolution, kAmbientResolution, options.getBackground());
  auto path = GMANFrameBuffer(kAmbientResolution, kAmbientResolution, options.getBackground());
  renderRayTracer(world, options, ray);
  const auto dropped = renderPathTracer(world, options, path);

  auto view = exposureView(kAmbientResolution);
  const auto readings = collectReadings(ray, path, [&](int x, int y) {
    return pixelMeasured(view, x, y) && fullyCovered(ray, x, y) && fullyCovered(path, x, y);
  });
  const auto expected = static_cast<double>(kWallKa * kWallCs * kAmbientRadiance);
  checkReadings(readings, expected, dropped, "mirror floor showing a wall, ambientlight only", "Ka * Cs * L");

  return checkSummary("both renderers read the wall's Ka * Cs * L in a mirror lit by an ambientlight");
}
