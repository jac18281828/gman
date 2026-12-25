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
 * The path tracer's own shadow walk under a distant light: a two-face
 * glass pane passes (1 - F)^2, a half-opaque matte blocker passes
 * Os * (1 - Os is thin), and an opaque blocker passes nothing. On a floor
 * with vertex normals under a grazing light, the walk starts from the lifted
 * origin of the smooth surface: it clears a low wall that the ray from the
 * facet would strike, and a tall wall still shadows the floor. The
 * composite-layer cap is tests/pathtracershadowcap_test.cpp's own.
 */

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanattributes.h"
#include "gmanframebuffer.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanraypolygon.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "gmanvsperspective.h"
#include "pathtracershadowscene.h"
#include "ri.h"
#include "samplingstats.h"

namespace {

constexpr double kFresnelNormal = 0.04; // exact Fresnel at normal incidence, index 1 -> 1.5

constexpr gman::Real kSplay = 0.2f;
constexpr gman::Real kGrazingSine = 0.05f;
constexpr gman::Real kWallX = 9.0f;
constexpr gman::Real kLowWallHeight = 0.6f;
constexpr gman::Real kTallWallHeight = 3.0f;
constexpr double kLiftedXMin = 1.0;
constexpr double kLiftedXMax = 4.0;
constexpr double kLiftedZMin = 4.5;
constexpr double kLiftedZMax = 9.0;

// Every measured pixel on the far side (x >= 3 on every corner) or near
// side (x <= -3 on every corner): unshadowed, reading the lit value.
bool pixelClearSide(gman::VSPerspective& viewingSys, int px, int py) {
  if (!pixelMeasured(viewingSys, px, py)) {
    return false;
  }
  auto allFar = true;
  auto allNear = true;
  for (auto dy = 0; dy <= 1; ++dy) {
    for (auto dx = 0; dx <= 1; ++dx) {
      const auto corner = viewingSys.cameraRay((RtFloat)(px + dx), (RtFloat)(py + dy));
      auto x = 0.0;
      auto z = 0.0;
      if (!intersectFloorPlane(corner, x, z)) {
        return false;
      }
      if (!(x >= 3.0)) {
        allFar = false;
      }
      if (!(x <= -3.0)) {
        allNear = false;
      }
    }
  }
  return allFar || allNear;
}

// Selects pixels from a rendered scene, appending the finite value at each
// into valuesByChannel and counting how many were selected.
void selectPixels(gman::VSPerspective& viewingSys, GMANFrameBuffer& frameBuffer,
                  bool (*select)(gman::VSPerspective&, int, int), std::vector<double> valuesByChannel[3],
                  std::size_t& selectedCount) {
  selectedCount = 0;
  for (auto py = 0; py < kRes; ++py) {
    for (auto px = 0; px < kRes; ++px) {
      if (!select(viewingSys, px, py)) {
        continue;
      }
      ++selectedCount;
      const auto p = frameBuffer.getPixel(px, py);
      valuesByChannel[0].push_back(p.getRed());
      valuesByChannel[1].push_back(p.getGreen());
      valuesByChannel[2].push_back(p.getBlue());
    }
  }
}

void checkAgainstConstant(std::vector<double> values[3], double expected, double relativeFloor,
                          std::string const& label) {
  char const* const channelName[3] = {"red", "green", "blue"};
  for (auto c = 0; c < 3; ++c) {
    const auto stat = meanStderr(values[c]);
    std::printf("%s %s: mean %.6f, expected %.6f\n", label.c_str(), channelName[c], stat.mean, expected);
    checkNear(stat.mean, expected, stat.stderrOfMean, relativeFloor * expected,
              label + ": the " + channelName[c] + " channel's mean is within 5 sigma of " + std::to_string(expected));
  }
}

// The pane: two opposite-wound glass polygons, Os 1, rendered once; the
// shadowed and clear-side pixel sets both come from that one render.
void testGlassPane() {
  auto glassAppearance = gman::Appearance();
  glassAppearance.shader = loadShader("glass", GMANParameterList());
  glassAppearance.Os = GMANColor(1.0f, 1.0f, 1.0f);

  const auto appearances = std::vector<gman::Appearance>{glassAppearance, glassAppearance};
  const auto verts = std::vector<std::vector<GMANPoint>>{rectAt(kBlockerY, false), rectAt(kBlockerY + 0.02f, true)};

  auto frameBuffer = std::unique_ptr<GMANFrameBuffer>();
  auto viewingSys = std::unique_ptr<gman::VSPerspective>();
  auto dropped = std::size_t{0};
  renderScene(appearances, verts, frameBuffer, viewingSys, dropped);
  check(dropped == 0, "glass pane: droppedPathCount() is 0");

  std::vector<double> shadowed[3];
  auto shadowedCount = std::size_t{0};
  selectPixels(*viewingSys, *frameBuffer, pixelShadowed, shadowed, shadowedCount);
  check(shadowedCount >= kMinShadowedPixels, "glass pane: at least 100 shadowed pixels");

  const auto expected = kExpectedLit * (1.0 - kFresnelNormal) * (1.0 - kFresnelNormal);
  checkAgainstConstant(shadowed, expected, 2e-3, "glass pane, shadowed");

  std::vector<double> clear[3];
  auto clearCount = std::size_t{0};
  selectPixels(*viewingSys, *frameBuffer, pixelClearSide, clear, clearCount);
  check(clearCount >= 1, "glass pane: at least one clear-side pixel measured");
  checkAgainstConstant(clear, kExpectedLit, 2e-3, "glass pane, clear side");
}

// A half-opaque blocker: matte, Cs 0, Os 0.25.
void testHalfOpaqueBlocker() {
  auto appearance = gman::Appearance();
  appearance.shader = loadShader("matte", matteParams(1.0f));
  appearance.Cs = GMANColor(0.0f, 0.0f, 0.0f);
  appearance.Os = GMANColor(0.25f, 0.25f, 0.25f);

  const auto appearances = std::vector<gman::Appearance>{appearance};
  const auto verts = std::vector<std::vector<GMANPoint>>{rectAt(kBlockerY, false)};

  auto frameBuffer = std::unique_ptr<GMANFrameBuffer>();
  auto viewingSys = std::unique_ptr<gman::VSPerspective>();
  auto dropped = std::size_t{0};
  renderScene(appearances, verts, frameBuffer, viewingSys, dropped);
  check(dropped == 0, "half-opaque blocker: droppedPathCount() is 0");

  std::vector<double> shadowed[3];
  auto shadowedCount = std::size_t{0};
  selectPixels(*viewingSys, *frameBuffer, pixelShadowed, shadowed, shadowedCount);
  check(shadowedCount >= kMinShadowedPixels, "half-opaque blocker: at least 100 shadowed pixels");

  const auto expected = kExpectedLit * 0.75;
  checkAgainstConstant(shadowed, expected, 1e-4, "half-opaque blocker");
}

// An opaque blocker: the same at Os 1.
void testOpaqueBlocker() {
  auto appearance = gman::Appearance();
  appearance.shader = loadShader("matte", matteParams(1.0f));
  appearance.Cs = GMANColor(0.0f, 0.0f, 0.0f);
  appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);

  const auto appearances = std::vector<gman::Appearance>{appearance};
  const auto verts = std::vector<std::vector<GMANPoint>>{rectAt(kBlockerY, false)};

  auto frameBuffer = std::unique_ptr<GMANFrameBuffer>();
  auto viewingSys = std::unique_ptr<gman::VSPerspective>();
  auto dropped = std::size_t{0};
  renderScene(appearances, verts, frameBuffer, viewingSys, dropped);
  check(dropped == 0, "opaque blocker: droppedPathCount() is 0");

  std::vector<double> shadowed[3];
  auto shadowedCount = std::size_t{0};
  selectPixels(*viewingSys, *frameBuffer, pixelShadowed, shadowed, shadowedCount);
  check(shadowedCount >= kMinShadowedPixels, "opaque blocker: at least 100 shadowed pixels");

  for (auto c = 0; c < 3; ++c) {
    const auto stat = meanStderr(shadowed[c]);
    std::printf("opaque blocker channel %d: mean %.8f\n", c, stat.mean);
    check(std::fabs(stat.mean) <= 1e-6, "opaque blocker: shadowed pixels read 0 within 1e-6");
  }
}

gman::Owned<GMANRayPolygon> smoothFloor() {
  const auto corners =
      std::vector<GMANPoint>{GMANPoint(kFloorXMin, kFloorY, kFloorZMin), GMANPoint(kFloorXMin, kFloorY, kFloorZMax),
                             GMANPoint(kFloorXMax, kFloorY, kFloorZMax), GMANPoint(kFloorXMax, kFloorY, kFloorZMin)};
  const auto left = gman::normalized(GMANVector(-kSplay, 1.0f, 0.0f)).value_or(GMANVector());
  const auto right = gman::normalized(GMANVector(kSplay, 1.0f, 0.0f)).value_or(GMANVector());
  return gman::make<GMANRayPolygon>(corners, std::vector<std::vector<GMANPoint>>(),
                                    std::vector<std::pair<gman::Real, gman::Real>>(corners.size()),
                                    std::vector<GMANVector>{left, left, right, right});
}

std::vector<GMANPoint> wallOfHeight(gman::Real height) {
  return {GMANPoint(kWallX, kFloorY, kFloorZMin), GMANPoint(kWallX, kFloorY + height, kFloorZMin),
          GMANPoint(kWallX, kFloorY + height, kFloorZMax), GMANPoint(kWallX, kFloorY, kFloorZMax)};
}

double grazingCosine() { return std::sqrt(1.0 - kGrazingSine * kGrazingSine); }

GMANVector grazingLightDirection() {
  return GMANVector(static_cast<gman::Real>(-grazingCosine()), -kGrazingSine, 0.0f);
}

bool pixelLifted(gman::VSPerspective& viewingSys, int px, int py) {
  if (!pixelMeasured(viewingSys, px, py)) {
    return false;
  }
  for (auto dy = 0; dy <= 1; ++dy) {
    for (auto dx = 0; dx <= 1; ++dx) {
      const auto corner = viewingSys.cameraRay((RtFloat)(px + dx), (RtFloat)(py + dy));
      auto x = 0.0;
      auto z = 0.0;
      if (!intersectFloorPlane(corner, x, z) ||
          !withinRect(x, z, kLiftedXMin, kLiftedXMax, kLiftedZMin, kLiftedZMax, 0.0)) {
        return false;
      }
    }
  }
  return true;
}

double litSmoothFloor(double x) {
  const auto slope = kSplay * x / kFloorXMax;
  return kExpectedLit * (slope * grazingCosine() + kGrazingSine) / std::sqrt(1.0 + slope * slope);
}

void renderBehindWall(gman::Real height, std::unique_ptr<GMANFrameBuffer>& frameBuffer,
                      std::unique_ptr<gman::VSPerspective>& viewingSys, std::size_t& dropped) {
  auto appearance = gman::Appearance();
  appearance.shader = loadShader("matte", matteParams(1.0f));
  appearance.Cs = GMANColor(0.0f, 0.0f, 0.0f);
  appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);

  renderScene({appearance}, {wallOfHeight(height)}, frameBuffer, viewingSys, dropped, smoothFloor(),
              grazingLightDirection());
}

void testLowWallClearedFromTheLiftedOrigin() {
  auto frameBuffer = std::unique_ptr<GMANFrameBuffer>();
  auto viewingSys = std::unique_ptr<gman::VSPerspective>();
  auto dropped = std::size_t{0};
  renderBehindWall(kLowWallHeight, frameBuffer, viewingSys, dropped);
  check(dropped == 0, "low wall: droppedPathCount() is 0");

  std::vector<double> residuals[3];
  auto expected = std::vector<double>();
  for (auto py = 0; py < kRes; ++py) {
    for (auto px = 0; px < kRes; ++px) {
      if (!pixelLifted(*viewingSys, px, py)) {
        continue;
      }
      auto x = 0.0;
      auto z = 0.0;
      const auto centre = viewingSys->cameraRay((RtFloat)px + 0.5f, (RtFloat)py + 0.5f);
      if (!intersectFloorPlane(centre, x, z)) {
        continue;
      }
      expected.push_back(litSmoothFloor(x));
      for (auto c = 0; c < 3; ++c) {
        residuals[c].push_back(channel(frameBuffer->getPixel(px, py), c) - expected.back());
      }
    }
  }
  check(expected.size() >= kMinShadowedPixels, "low wall: at least 100 pixels measured");

  const auto floorAbs = 1e-2 * meanStderr(expected).mean;
  for (auto c = 0; c < 3; ++c) {
    const auto stat = meanStderr(residuals[c]);
    std::printf("low wall channel %d: residual mean %.6f, expected mean %.6f\n", c, stat.mean,
                meanStderr(expected).mean);
    checkNear(stat.mean, 0.0, stat.stderrOfMean, floorAbs,
              "low wall: the floor reads lit past a wall that the ray from the facet would strike");
  }
}

void testTallWallShadows() {
  auto frameBuffer = std::unique_ptr<GMANFrameBuffer>();
  auto viewingSys = std::unique_ptr<gman::VSPerspective>();
  auto dropped = std::size_t{0};
  renderBehindWall(kTallWallHeight, frameBuffer, viewingSys, dropped);
  check(dropped == 0, "tall wall: droppedPathCount() is 0");

  std::vector<double> shadowed[3];
  auto shadowedCount = std::size_t{0};
  selectPixels(*viewingSys, *frameBuffer, pixelLifted, shadowed, shadowedCount);
  check(shadowedCount >= kMinShadowedPixels, "tall wall: at least 100 pixels measured");

  for (auto c = 0; c < 3; ++c) {
    const auto stat = meanStderr(shadowed[c]);
    std::printf("tall wall channel %d: mean %.8f\n", c, stat.mean);
    check(std::fabs(stat.mean) <= 1e-6, "tall wall: the floor reads 0 within 1e-6");
  }
}

} // namespace

int main() {
  testGlassPane();
  testHalfOpaqueBlocker();
  testOpaqueBlocker();
  testLowWallClearedFromTheLiftedOrigin();
  testTallWallShadows();

  return checkSummary("the path tracer's own shadow walk: a glass pane passes (1 - F)^2, a half-opaque blocker "
                      "passes Os, an opaque blocker passes nothing, and a smooth floor's shadow ray starts from its "
                      "lifted origin");
}
