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
 * The path tracer's own area-light behaviour: a sphere light over the
 * shared floor scene checked against its closed-form irradiance, and a
 * smoke check that droppedPathCount and alpha still hold on that render.
 */

#include <cmath>
#include <memory>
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

// The floor under one emitting sphere, off to the side at a height and
// distance no floor camera ray can pass within the sphere's own radius of
// (a geometric argument on the sphere's own placement): renders once,
// for both the residual check and the smoke check below to share.
void renderAreaLightFloor(std::unique_ptr<GMANFrameBuffer>& frameBufferOut,
                          std::unique_ptr<gman::VSPerspective>& viewingSysOut, std::size_t& droppedOut) {
  auto options = GMANOptions();
  options.setFormat(kFloorRes, kFloorRes, 1.0f);
  options.setPixelSamples(1.0f, 1.0f);
  options.setPixelFilter(RiBoxFilter, 1.0f, 1.0f);
  options.setPathtracerSamples(kFloorSamples);
  options.setBackground(GMANColor(0.0f, 0.0f, 0.0f));

  const auto identity = GMANMatrix4();
  viewingSysOut.reset(
      new gman::VSPerspective(kFloorRes, kFloorRes, squareScreenWindow(), identity, 90.0f, 0.5f, 50.0f));

  auto renderer = GMANPathtraceRenderer();
  auto builder = gman::WorldBuilder();
  auto floor = buildFloor();
  auto floorAppearance = gman::Appearance();
  floorAppearance.shader = loadShader("matte", matteParams(1.0f));
  floorAppearance.Cs = GMANColor(0.5f, 0.5f, 0.5f);
  floorAppearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  floor->setAppearance(floorAppearance);
  builder.add(std::move(floor));

  const auto areaLight = GMANLight(GMAN_LIGHT_AREA, GMANColor(kAreaLe, kAreaLe, kAreaLe), GMANPoint(), GMANVector());
  addEmittingSphere(builder, areaLight, kSphereRadius, kSphereCentreX, kSphereCentreY, kSphereCentreZ);

  frameBufferOut.reset(new GMANFrameBuffer(kFloorRes, kFloorRes, options.getBackground()));
  const auto attr = GMANAttributes();
  const auto world = std::move(builder).freeze();
  renderer.render(world, frameBufferOut.get(), viewingSysOut.get(), options, attr);
  droppedOut = renderer.droppedPathCount();
}

void testSphereLightOverFloor() {
  auto frameBuffer = std::unique_ptr<GMANFrameBuffer>();
  auto viewingSys = std::unique_ptr<gman::VSPerspective>();
  auto dropped = std::size_t{0};
  renderAreaLightFloor(frameBuffer, viewingSys, dropped);
  check(dropped == 0, "sphere light over floor: droppedPathCount() is 0");

  std::vector<double> residuals[3];
  std::vector<double> expectedByChannel[3];
  auto measuredCount = std::size_t{0};
  std::vector<double> alphaValues[3];
  for (int py = 0; py < kFloorRes; ++py) {
    for (int px = 0; px < kFloorRes; ++px) {
      if (!pixelMeasured(*viewingSys, px, py)) {
        continue;
      }
      ++measuredCount;
      GMANColor const expected = analyticSphereLightExpected(*viewingSys, px, py, kAreaLe, kSphereRadius,
                                                             kSphereCentreX, kSphereCentreY, kSphereCentreZ);
      GMANColor const actual = frameBuffer->getPixel(px, py);
      GMANAlpha const alpha = frameBuffer->getAlpha(px, py);
      for (int c = 0; c < 3; ++c) {
        residuals[c].push_back(channel(actual, c) - channel(expected, c));
        expectedByChannel[c].push_back(channel(expected, c));
        alphaValues[c].push_back(channel(alpha, c));
      }
    }
  }
  check(measuredCount >= kMinMeasuredPixels, "sphere light over floor: at least 400 measured pixels");
  checkResiduals(residuals, expectedByChannel, kResidualFloor, "sphere light over floor");

  // The floor is opaque everywhere a camera ray measures it, so every
  // measured pixel's alpha stays 1, unaffected by the area-light wiring.
  for (int c = 0; c < 3; ++c) {
    GmanMeanStderr const alphaStat = meanStderr(alphaValues[c]);
    check(std::fabs(alphaStat.mean - 1.0) <= 1e-4, "sphere light over floor: alpha stays 1");
  }
}

} // namespace

int main() {
  testSphereLightOverFloor();

  return checkSummary(
      "the path tracer's own sphere light over the floor matches its closed form, and droppedPathCount and alpha "
      "stay unaffected by the area-light wiring");
}
