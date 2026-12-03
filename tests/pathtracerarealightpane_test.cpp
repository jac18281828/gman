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
 * The unscaled sphere-over-floor scene with a flat, partly opaque pane
 * between the sphere and the floor: a large blocker's own offset must not
 * carry the shadow walk past the emitter's own small target.
 */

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
#include "gmanraybbox.h"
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

constexpr RtFloat kSphereRadius = 1.0f;
constexpr RtFloat kSphereCentreX = 10.0f;
constexpr RtFloat kSphereCentreY = -2.0f;
constexpr RtFloat kSphereCentreZ = 9.0f;
constexpr RtInt kFloorRes = 81;
constexpr RtInt kFloorSamples = 64;
constexpr std::size_t kMinMeasuredPixels = 400;
constexpr double kResidualFloor = 1e-4;
// The pane's own transmittance: opaque enough to measure, transparent
// enough that some light still crosses it.
constexpr RtFloat kPaneOs = 0.5f;
// Strictly between the floor's own x extent (at most kFloorXMax) and the
// emitter's own nearest surface point (kSphereCentreX - kSphereRadius): every
// segment from any point on the emitter's own surface to any floor point
// crosses this plane exactly once.
constexpr RtFloat kPaneX = 8.9f;
constexpr RtFloat kPaneHalfExtent = 50.0f;

gman::Owned<GMANRayPolygon> buildPane() {
  std::vector<GMANPoint> const verts = {
      GMANPoint(kPaneX, -kPaneHalfExtent, -kPaneHalfExtent), GMANPoint(kPaneX, -kPaneHalfExtent, kPaneHalfExtent),
      GMANPoint(kPaneX, kPaneHalfExtent, kPaneHalfExtent), GMANPoint(kPaneX, kPaneHalfExtent, -kPaneHalfExtent)};
  return gman::make<GMANRayPolygon>(verts, GMANParameterList());
}

void testPaneBetweenSphereAndFloor() {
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
  place = place * gman::trans<RtFloat>(kSphereCentreX, kSphereCentreY, kSphereCentreZ);
  const auto transform = makeTransform(place);
  auto sphereOwner =
      gman::make<GMANRaySphere>(kSphereRadius, -kSphereRadius, kSphereRadius, 360.0f, GMANParameterList(), transform);
  auto* const sphere = sphereOwner.get();
  const auto areaLight = GMANLight(GMAN_LIGHT_AREA, GMANColor(kAreaLe, kAreaLe, kAreaLe), GMANPoint(), GMANVector());
  auto sphereAppearance = gman::Appearance();
  sphereAppearance.areaLight = &areaLight;
  sphereAppearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  sphere->setAppearance(sphereAppearance);
  builder.add(std::move(sphereOwner));

  auto paneOwner = buildPane();
  auto* const pane = paneOwner.get();
  auto paneAppearance = gman::Appearance();
  paneAppearance.Cs = GMANColor(0.0f, 0.0f, 0.0f);
  paneAppearance.Os = GMANColor(kPaneOs, kPaneOs, kPaneOs);
  pane->setAppearance(paneAppearance);
  builder.add(std::move(paneOwner));

  check(gman::primitiveMagnitude(pane->getBBox()) >= 4.0f * gman::primitiveMagnitude(sphere->getBBox()),
        "pane: primitiveMagnitude of its own bbox is at least 4x the emitter's");

  auto frameBuffer = GMANFrameBuffer(kFloorRes, kFloorRes, options.getBackground());
  const auto attr = GMANAttributes();
  const auto world = std::move(builder).freeze();
  renderer.render(world, &frameBuffer, &viewingSys, options, attr);
  check(renderer.droppedPathCount() == 0, "pane between sphere and floor: droppedPathCount() is 0");

  std::vector<double> residuals[3];
  std::vector<double> expectedByChannel[3];
  auto measuredCount = std::size_t{0};
  for (auto py = 0; py < kFloorRes; ++py) {
    for (auto px = 0; px < kFloorRes; ++px) {
      if (!pixelMeasured(viewingSys, px, py)) {
        continue;
      }
      ++measuredCount;
      const auto unblocked = analyticSphereLightExpected(viewingSys, px, py, kAreaLe, kSphereRadius, kSphereCentreX,
                                                         kSphereCentreY, kSphereCentreZ);
      GMANColor const expected(unblocked.getRed() * kPaneOs, unblocked.getGreen() * kPaneOs,
                               unblocked.getBlue() * kPaneOs);
      const auto actual = frameBuffer.getPixel(px, py);
      for (auto c = 0; c < 3; ++c) {
        residuals[c].push_back(channel(actual, c) - channel(expected, c));
        expectedByChannel[c].push_back(channel(expected, c));
      }
    }
  }
  check(measuredCount >= kMinMeasuredPixels, "pane between sphere and floor: at least 400 measured pixels");
  checkResiduals(residuals, expectedByChannel, kResidualFloor, "pane between sphere and floor");
}

} // namespace

int main() {
  testPaneBetweenSphereAndFloor();

  return checkSummary("a partly opaque pane between the sphere and the floor attenuates the floor's own irradiance "
                      "by exactly its own transmittance");
}
