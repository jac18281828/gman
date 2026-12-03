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
 * The sphere-over-floor scene, every length scaled by 1000 about the eye,
 * with an opaque shell just larger than the emitter enclosing it: every
 * segment from the emitter's own surface to the floor crosses that shell,
 * so the floor must read exactly black wherever it is measured. A margin
 * that outgrows the scene's own scale reads the emitter as unblocked
 * instead.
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

constexpr RtFloat kScale = 1000.0f;
constexpr RtFloat kSphereRadius = 1.0f;
constexpr RtFloat kSphereCentreX = 10.0f;
constexpr RtFloat kSphereCentreY = -2.0f;
constexpr RtFloat kSphereCentreZ = 9.0f;
// The occluder's own radius, just larger than the emitter's: comfortably
// under the margin (at least 2, at scale 1) every camera ray toward the
// floor already keeps from the emitter's own centre, so it stays clear of
// every camera ray to a measured pixel.
constexpr RtFloat kOccluderRadius = kSphereRadius * 1.2f;
constexpr RtInt kFloorRes = 81;
constexpr RtInt kFloorSamples = 64;
constexpr std::size_t kMinMeasuredPixels = 400;
constexpr RtFloat kNear = 0.5f;
constexpr RtFloat kFar = 50.0f;

gman::Owned<GMANRayPolygon> buildScaledFloor(RtFloat scale) {
  const auto verts = std::vector<GMANPoint>{GMANPoint(kFloorXMin * scale, kFloorY * scale, kFloorZMin * scale),
                                            GMANPoint(kFloorXMin * scale, kFloorY * scale, kFloorZMax * scale),
                                            GMANPoint(kFloorXMax * scale, kFloorY * scale, kFloorZMax * scale),
                                            GMANPoint(kFloorXMax * scale, kFloorY * scale, kFloorZMin * scale)};
  return gman::make<GMANRayPolygon>(verts, GMANParameterList());
}

// A measured pixel whose own camera-ray corners also clear the occluder's
// own bounding region, at the same margin tests/pathtracerarealighthit_test.cpp's
// own selection queries use: a boundary pixel is excluded rather than
// contaminating the measured set with a partial value.
bool cornersClearOccluder(gman::VSPerspective& viewingSys, int px, int py, RtFloat cx, RtFloat cy, RtFloat cz,
                          RtFloat radius) {
  for (auto dy = 0; dy <= 1; ++dy) {
    for (auto dx = 0; dx <= 1; ++dx) {
      const auto corner = viewingSys.cameraRay((RtFloat)(px + dx), (RtFloat)(py + dy));
      const auto d = corner.getDirection();
      const auto ocx = -(double)cx;
      const auto ocy = -(double)cy;
      const auto ocz = -(double)cz;
      const auto dx3 = (double)d.getX();
      const auto dy3 = (double)d.getY();
      const auto dz3 = (double)d.getZ();
      const auto b = 2.0 * (dx3 * ocx + dy3 * ocy + dz3 * ocz);
      const auto c = ocx * ocx + ocy * ocy + ocz * ocz - (double)radius * (double)radius;
      const auto disc = b * b - 4.0 * c;
      if (disc >= 0.0) {
        const auto sq = std::sqrt(disc);
        const auto t0 = (-b - sq) / 2.0;
        const auto t1 = (-b + sq) / 2.0;
        if (t0 > 1e-6 || t1 > 1e-6) {
          return false;
        }
      }
    }
  }
  return true;
}

void testScaledLargeOccludedFloor() {
  auto options = GMANOptions();
  options.setFormat(kFloorRes, kFloorRes, 1.0f);
  options.setPixelSamples(1.0f, 1.0f);
  options.setPixelFilter(RiBoxFilter, 1.0f, 1.0f);
  options.setPathtracerSamples(kFloorSamples);
  options.setBackground(GMANColor(0.0f, 0.0f, 0.0f));

  const auto identity = GMANMatrix4();
  auto viewingSys =
      gman::VSPerspective(kFloorRes, kFloorRes, squareScreenWindow(), identity, 90.0f, kNear * kScale, kFar * kScale);

  auto renderer = GMANPathtraceRenderer();
  auto builder = gman::WorldBuilder();
  auto floor = buildScaledFloor(kScale);
  auto floorAppearance = gman::Appearance();
  floorAppearance.shader = loadShader("matte", matteParams(1.0f));
  floorAppearance.Cs = GMANColor(0.5f, 0.5f, 0.5f);
  floorAppearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  floor->setAppearance(floorAppearance);
  builder.add(std::move(floor));

  auto place = GMANMatrix4();
  place = place * gman::trans<RtFloat>(kSphereCentreX * kScale, kSphereCentreY * kScale, kSphereCentreZ * kScale);
  const auto transform = makeTransform(place);
  const auto scaledRadius = kSphereRadius * kScale;
  auto sphere =
      gman::make<GMANRaySphere>(scaledRadius, -scaledRadius, scaledRadius, 360.0f, GMANParameterList(), transform);
  const auto areaLight = GMANLight(GMAN_LIGHT_AREA, GMANColor(kAreaLe, kAreaLe, kAreaLe), GMANPoint(), GMANVector());
  auto sphereAppearance = gman::Appearance();
  sphereAppearance.areaLight = &areaLight;
  sphereAppearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  sphere->setAppearance(sphereAppearance);
  builder.add(std::move(sphere));

  // Concentric with the emitter and just larger: every segment from the
  // emitter's own surface to any point outside this shell crosses it.
  const auto occluderRadius = kOccluderRadius * kScale;
  auto occluder = gman::make<GMANRaySphere>(occluderRadius, -occluderRadius, occluderRadius, 360.0f,
                                            GMANParameterList(), transform);
  auto occluderAppearance = gman::Appearance();
  occluderAppearance.Cs = GMANColor(0.0f, 0.0f, 0.0f);
  occluderAppearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  occluder->setAppearance(occluderAppearance);
  builder.add(std::move(occluder));

  auto frameBuffer = GMANFrameBuffer(kFloorRes, kFloorRes, options.getBackground());
  const auto attr = GMANAttributes();
  const auto world = std::move(builder).freeze();
  renderer.render(world, &frameBuffer, &viewingSys, options, attr);
  check(renderer.droppedPathCount() == 0, "scaled large occluded floor: droppedPathCount() is 0");

  auto measuredCount = std::size_t{0};
  auto allBlack = true;
  for (auto py = 0; py < kFloorRes; ++py) {
    for (auto px = 0; px < kFloorRes; ++px) {
      if (!pixelMeasured(viewingSys, px, py) ||
          !cornersClearOccluder(viewingSys, px, py, kSphereCentreX, kSphereCentreY, kSphereCentreZ, kOccluderRadius)) {
        continue;
      }
      ++measuredCount;
      const auto actual = frameBuffer.getPixel(px, py);
      if (actual.getRed() != 0.0f || actual.getGreen() != 0.0f || actual.getBlue() != 0.0f) {
        allBlack = false;
      }
    }
  }
  check(measuredCount >= kMinMeasuredPixels, "scaled large occluded floor: at least 400 measured pixels");
  check(allBlack, "scaled large occluded floor: every measured pixel reads exactly black");
}

} // namespace

int main() {
  testScaledLargeOccludedFloor();

  return checkSummary("a sphere light over the floor, every length scaled by 1000 about the eye and shelled just "
                      "outside the emitter, reads exactly black on the floor");
}
