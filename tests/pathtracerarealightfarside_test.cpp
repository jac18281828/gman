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
 * The path tracer's own area-light behaviour on the far side of the
 * sphere's own fixed preview point: an emitting sphere placed so a
 * light-choice weight tied to one fixed object-space point would zero out
 * over most of the floor still matches the closed-form irradiance there.
 */

#include <cmath>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanattributes.h"
#include "gmanframebuffer.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpathtracerenderer.h"
#include "gmanpoint.h"
#include "gmanray.h"
#include "gmanraypolygon.h"
#include "gmanraysphere.h"
#include "gmantransform.h"
#include "gmanvector.h"
#include "gmanvsperspective.h"
#include "gmanworld.h"
#include "pathtracerarealightscene.h"
#include "pathtracerscene.h"
#include "ri.h"
#include "samplingstats.h"

namespace {

constexpr RtInt kFloorRes = 81;
constexpr RtInt kFloorSamples = 64;
constexpr double kResidualFloor = 1e-4;

// Placed behind the camera's own near plane, at the same height above the
// floor as the sphere light over the floor: chooseLight's old, removed
// weight read a fixed preview point at this sphere's own object-space
// (-radius, 0, 0), whose outward normal, unrotated by this pure
// translation, stays (-1, 0, 0) in camera space -- facing away from every
// floor point whose x exceeds centreX - radius, the greater part of the
// floor's own width.
constexpr RtFloat kFarSideLe = 10.0f;
constexpr RtFloat kFarSideRadius = 1.0f;
constexpr RtFloat kFarSideCentreX = 0.0f;
constexpr RtFloat kFarSideCentreY = -2.0f;
constexpr RtFloat kFarSideCentreZ = -1.0f;
constexpr RtFloat kFarSideHeight = kFarSideCentreY - kFloorY;
constexpr RtFloat kFarSideMeasuredXMin = 2.0f;
constexpr std::size_t kMinFarSideMeasuredPixels = 100;

GMANColor analyticFarSideExpected(gman::VSPerspective& viewingSys, int px, int py) {
  constexpr int kMidGrid = 16;
  constexpr RtFloat kReflectance = 0.5f;
  auto sum = 0.0;
  for (auto sy = 0; sy < kMidGrid; ++sy) {
    for (auto sx = 0; sx < kMidGrid; ++sx) {
      const auto rx = (RtFloat)px + ((RtFloat)sx + 0.5f) / (RtFloat)kMidGrid;
      const auto ry = (RtFloat)py + ((RtFloat)sy + 0.5f) / (RtFloat)kMidGrid;
      const auto ray = viewingSys.cameraRay(rx, ry);
      double x, z;
      if (!intersectFloorPlane(ray, x, z)) {
        continue;
      }
      const auto dx = x - (double)kFarSideCentreX;
      const auto dy = (double)kFloorY - (double)kFarSideCentreY;
      const auto dz = z - (double)kFarSideCentreZ;
      const auto dist2 = dx * dx + dy * dy + dz * dz;
      const auto dist = std::sqrt(dist2);
      sum += (double)kReflectance * (double)kFarSideLe * (double)kFarSideRadius * (double)kFarSideRadius *
             (double)kFarSideHeight / (dist2 * dist);
    }
  }
  const auto value = (RtFloat)(sum / (double)(kMidGrid * kMidGrid));
  return GMANColor(value, value, value);
}

void testFarSideOfPreviewPoint() {
  auto options = GMANOptions();
  options.setFormat(kFloorRes, kFloorRes, 1.0f);
  options.setPixelSamples(1.0f, 1.0f);
  options.setPixelFilter(RiBoxFilter, 1.0f, 1.0f);
  options.setPathtracerSamples(kFloorSamples);
  options.setBackground(GMANColor(0.0f, 0.0f, 0.0f));

  const auto identity = GMANMatrix4();
  auto viewingSys = gman::VSPerspective(kFloorRes, kFloorRes, squareScreenWindow(), identity, 90.0f, 0.5f, 50.0f);

  auto renderer = GMANPathtraceRenderer();
  auto builder = gman::WorldBuilder();
  auto floor = buildFloor();
  auto floorAppearance = gman::Appearance();
  floorAppearance.shader = loadShader("matte", matteParams(1.0f));
  floorAppearance.Cs = GMANColor(0.5f, 0.5f, 0.5f);
  floorAppearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  floor->setAppearance(floorAppearance);
  builder.add(std::move(floor));

  auto place = GMANMatrix4();
  place = place * gman::trans<RtFloat>(kFarSideCentreX, kFarSideCentreY, kFarSideCentreZ);
  const auto transform = makeTransform(place);
  auto sphere = gman::make<GMANRaySphere>(kFarSideRadius, -kFarSideRadius, kFarSideRadius, 360.0f, GMANParameterList(),
                                          transform);
  const auto areaLight =
      GMANLight(GMAN_LIGHT_AREA, GMANColor(kFarSideLe, kFarSideLe, kFarSideLe), GMANPoint(), GMANVector());
  auto sphereAppearance = gman::Appearance();
  sphereAppearance.areaLight = &areaLight;
  sphereAppearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  sphere->setAppearance(sphereAppearance);
  builder.add(std::move(sphere));

  auto frameBuffer = GMANFrameBuffer(kFloorRes, kFloorRes, options.getBackground());
  const auto attr = GMANAttributes();
  const auto world = std::move(builder).freeze();
  renderer.render(world, &frameBuffer, &viewingSys, options, attr);
  check(renderer.droppedPathCount() == 0, "far side of the preview point: droppedPathCount() is 0");

  std::vector<double> residuals[3];
  std::vector<double> expectedByChannel[3];
  auto measuredCount = std::size_t{0};
  for (auto py = 0; py < kFloorRes; ++py) {
    for (auto px = 0; px < kFloorRes; ++px) {
      if (!pixelMeasured(viewingSys, px, py)) {
        continue;
      }
      double x, z;
      const auto centreRay = viewingSys.cameraRay((RtFloat)px + 0.5f, (RtFloat)py + 0.5f);
      if (!intersectFloorPlane(centreRay, x, z) || x < (double)kFarSideMeasuredXMin) {
        continue;
      }
      ++measuredCount;
      const auto expected = analyticFarSideExpected(viewingSys, px, py);
      const auto actual = frameBuffer.getPixel(px, py);
      for (auto c = 0; c < 3; ++c) {
        residuals[c].push_back(channel(actual, c) - channel(expected, c));
        expectedByChannel[c].push_back(channel(expected, c));
      }
    }
  }
  check(measuredCount >= kMinFarSideMeasuredPixels, "far side of the preview point: enough pixels measured");
  checkResiduals(residuals, expectedByChannel, kResidualFloor, "far side of the preview point");
}

} // namespace

int main() {
  testFarSideOfPreviewPoint();

  return checkSummary("the path tracer's own sphere light over the floor matches its closed form on the far side of "
                      "its own fixed preview point");
}
