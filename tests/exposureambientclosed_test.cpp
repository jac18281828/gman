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
 * A closed room lit by an ambientlight alone. The RenderMan Interface's
 * matte, Ci = Os * Cs * (Ka * ambient() + Kd * diffuse(Nf)), reads Ka * Cs * L
 * on every pixel, ambient light having no direction for geometry to block:
 * with Ka 0.5, Kd 1, Cs 0.5 and L 0.8, 0.2. The ray tracer reads 0.2. The
 * path tracer turns the ambient light into a dome that only a path escaping
 * after a scattering sees, and no path escapes the closed sphere, so it reads
 * 0. This test asserts the wanted 0.2 and is registered WILL_FAIL until the
 * path tracer adds the shader's own ambient term where the eye sees a
 * surface.
 */

#include <utility>

#include "check.h"
#include "exposurescene.h"

namespace {

constexpr RtInt kResolution = 32;
constexpr RtFloat kRadius = 10.0f;
constexpr RtFloat kRadiance = 0.8f;
constexpr RtFloat kKa = 0.5f;
constexpr RtFloat kKd = 1.0f;
constexpr RtFloat kReflectance = 0.5f;

} // namespace

int main() {
  const auto light = ambientLight(kRadiance);
  auto sphere = sphereOnAxis(kRadius, 0.0f);
  sphere->setAppearance(matteAppearance(kKa, kKd, kReflectance, {&light}));
  auto builder = gman::WorldBuilder();
  builder.add(std::move(sphere));
  const auto world = std::move(builder).freeze();

  const auto options = exposureOptions(kResolution, 1, 4);
  auto ray = GMANFrameBuffer(kResolution, kResolution, options.getBackground());
  auto path = GMANFrameBuffer(kResolution, kResolution, options.getBackground());
  renderRayTracer(world, options, ray);
  const auto dropped = renderPathTracer(world, options, path);

  const auto readings =
      collectReadings(ray, path, [&](int x, int y) { return fullyCovered(ray, x, y) && fullyCovered(path, x, y); });
  const auto expected = static_cast<double>(kKa * kReflectance * kRadiance);
  checkReadings(readings, expected, dropped, "closed sphere, ambientlight only", "Ka * Cs * L");

  return checkSummary("both renderers read Ka * Cs * L on every pixel of a closed sphere lit by an ambientlight");
}
