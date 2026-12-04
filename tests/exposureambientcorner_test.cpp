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
 * A floor and a back wall meeting at a corner, with a plastic sphere on the
 * floor, lit by a distantlight and an ambientlight. Floor, wall and sphere
 * share Cs * Ka = 0.35, so the RenderMan Interface's ambient term, Os * Cs *
 * Ka * L, adds 0.35 * L at every pixel whichever surface it meets: rendering
 * with the ambientlight and without it, each renderer's difference is 0.28
 * for L 0.8. The ray tracer's is 0.28. The path tracer's ambientlight is a
 * dome that geometry occludes, that bounces, and that reflects through the
 * BSDF, so it reads Kd rather than Ka; its difference is the dome's occluded,
 * bounced, Kd-weighted light instead, and varies by pixel. This test asserts
 * the wanted 0.28 and is registered WILL_FAIL until the path tracer adds the
 * shader's own ambient term where the eye sees a surface.
 */

#include <cstddef>
#include <utility>
#include <vector>

#include "check.h"
#include "exposurescene.h"

namespace {

constexpr RtInt kResolution = 96;
constexpr RtFloat kDistantRadiance = 1.0f;
constexpr RtFloat kSurfaceKa = 0.7f;
constexpr RtFloat kSurfaceKd = 0.8f;
constexpr RtFloat kSurfaceCs = 0.5f;
constexpr RtFloat kSphereKa = 0.5f;
constexpr RtFloat kSphereKd = 0.8f;
constexpr RtFloat kSphereKs = 0.1f;
constexpr RtFloat kSphereCs = 0.7f;
constexpr RtFloat kSphereRadius = 1.5f;
constexpr RtFloat kSphereDepth = 9.0f;
constexpr RtFloat kWallHalfWidth = 8.0f;
constexpr RtFloat kWallTop = 12.0f;

GMANParameterList plasticParams(RtFloat ka, RtFloat kd, RtFloat ks) {
  static GMANDictionary dictionary;
  RtToken tokens[3] = {RI_KA, RI_KD, RI_KS};
  RtPointer parms[3] = {&ka, &kd, &ks};
  return GMANParameterList(dictionary, 3, tokens, parms);
}

struct Frames {
  GMANFrameBuffer ray;
  GMANFrameBuffer path;
  std::size_t dropped;
};

Frames emptyFrames() {
  const auto options = exposureOptions(kResolution, 1, 4);
  return Frames{GMANFrameBuffer(kResolution, kResolution, options.getBackground()),
                GMANFrameBuffer(kResolution, kResolution, options.getBackground()), 0};
}

void renderCorner(std::vector<GMANLight const*> const& lights, Frames& frames) {
  auto floor = buildFloor();
  floor->setAppearance(matteAppearance(kSurfaceKa, kSurfaceKd, kSurfaceCs, lights));
  auto wall = wallAtDepth(kFloorZMax, kWallHalfWidth, kFloorY, kWallTop);
  wall->setAppearance(matteAppearance(kSurfaceKa, kSurfaceKd, kSurfaceCs, lights));
  const auto place = makeTransform(gman::trans<RtFloat>(0.0f, kFloorY + kSphereRadius, kSphereDepth));
  auto sphere =
      gman::make<GMANRaySphere>(kSphereRadius, -kSphereRadius, kSphereRadius, 360.0f, GMANParameterList(), place);
  sphere->setAppearance(
      shadedAppearance(loadShader("plastic", plasticParams(kSphereKa, kSphereKd, kSphereKs)), kSphereCs, 1.0f, lights));
  auto builder = gman::WorldBuilder();
  builder.add(std::move(floor));
  builder.add(std::move(wall));
  builder.add(std::move(sphere));
  const auto world = std::move(builder).freeze();

  const auto options = exposureOptions(kResolution, 1, 4);
  renderRayTracer(world, options, frames.ray);
  frames.dropped = renderPathTracer(world, options, frames.path);
}

} // namespace

int main() {
  const auto distant = GMANLight(GMAN_LIGHT_DISTANT, GMANColor(kDistantRadiance, kDistantRadiance, kDistantRadiance),
                                 GMANPoint(), GMANVector(0.36f, -0.48f, 0.8f));
  const auto ambient = ambientLight(kAmbientRadiance);
  auto without = emptyFrames();
  renderCorner({&distant}, without);
  auto with = emptyFrames();
  renderCorner({&distant, &ambient}, with);

  const auto measured = [&](int x, int y) {
    return fullyCovered(with.ray, x, y) && fullyCovered(with.path, x, y) && fullyCovered(without.ray, x, y) &&
           fullyCovered(without.path, x, y);
  };
  auto readings = collectReadings(with.ray, with.path, measured);
  const auto base = collectReadings(without.ray, without.path, measured);
  for (auto c = 0; c < 3; ++c) {
    for (auto i = std::size_t{0}; i < readings.ray[c].size(); ++i) {
      readings.ray[c][i] -= base.ray[c][i];
      readings.path[c][i] -= base.path[c][i];
    }
  }

  const auto expected = static_cast<double>(kSurfaceKa * kSurfaceCs * kAmbientRadiance);
  checkReadings(readings, expected, with.dropped + without.dropped, "corner, with minus without the ambientlight",
                "Ka * Cs * L");

  return checkSummary("both renderers add Ka * Cs * L at every pixel of a corner and a sphere under an ambientlight");
}
