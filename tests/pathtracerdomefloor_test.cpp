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
 * Path-traced radiance at a floor of reflectance 0.5 under a dome light, with
 * multiple importance sampling on and off, in three scenes.
 *
 * Scene 1: the light list of the floor includes the dome light and a distant
 * light of equal radiance, and the list of a clear card includes a pointlight.
 * The mean radiance is rho * L from the dome light plus the term of the distant
 * light, because the scope of the floor excludes the pointlight, so its
 * probability in the light choice at the floor is 0.
 *
 * Scene 2: the light list of the floor includes the distant light alone, and
 * the list of the card includes the dome light. The mean radiance is the
 * distant term alone, because the scope of the floor excludes the dome light.
 *
 * Scene 3: the light list of the floor includes the dome light, and a black
 * wall stands beside the floor. The mean radiance is rho * L * V, with V the
 * visible fraction of the cosine-weighted sky of the dome light, in closed form.
 */

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <format>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "exposurescene.h"
#include "gmanattributes.h"
#include "gmancolor.h"
#include "gmanemitter.h"
#include "gmanframebuffer.h"
#include "gmanlightsourcemgr.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanpathtracerenderer.h"
#include "gmanpathtracerweights.h"
#include "gmanpoint.h"
#include "gmanraypolygon.h"
#include "gmanvector.h"
#include "gmanvsperspective.h"
#include "gmanworld.h"
#include "pathtracerscene.h"
#include "ri.h"
#include "samplingstats.h"

namespace {

constexpr RtFloat kDomeRadiance = 0.4f;
constexpr RtFloat kFloorReflectance = 0.5f;
constexpr RtFloat kPointIntensity = 600.0f;
constexpr RtFloat kPointX = 0.0f;
constexpr RtFloat kPointY = -1.0f;
constexpr RtFloat kPointZ = 8.0f;
constexpr RtFloat kPointShareAtLeast = 0.8f;
constexpr RtFloat kCardDepth = 3.0f;
constexpr RtFloat kCardHalfWidth = 10.0f;
constexpr RtFloat kWallHeight = 3.0f;
constexpr RtInt kFloorResolution = 81;
constexpr RtInt kFloorPathSamples = 32;
constexpr std::size_t kMinMeasuredPixels = 400;
constexpr int kMidGrid = 16;
constexpr double kClosedFormTolerance = 1e-4;

GMANLight domeLight() {
  return GMANLight(GMAN_LIGHT_DOME, GMANColor(kDomeRadiance, kDomeRadiance, kDomeRadiance), GMANPoint(), GMANVector());
}

GMANLight distantLight() {
  const auto direction = GMANVector(0.3f, -1.0f, 0.2f);
  return GMANLight(GMAN_LIGHT_DISTANT, GMANColor(kDomeRadiance, kDomeRadiance, kDomeRadiance), GMANPoint(),
                   gman::normalized(direction).value_or(direction));
}

GMANLight pointLight() {
  return GMANLight(GMAN_LIGHT_POINT, GMANColor(kPointIntensity, kPointIntensity, kPointIntensity),
                   GMANPoint(kPointX, kPointY, kPointZ), GMANVector());
}

gman::Owned<GMANRayPolygon> floorUnder(std::vector<GMANLight const*> const& lights) {
  auto floor = buildFloor();
  floor->setAppearance(matteAppearance(0.0f, 1.0f, kFloorReflectance, lights));
  return floor;
}

// A polygon of opacity 0 in front of the camera. No path scatters at it, and
// every shadow walk passes through it. The lights in its list therefore join
// the emitter set and contribute no radiance.
gman::Owned<GMANRayPolygon> clearCard(std::vector<GMANLight const*> const& lights) {
  auto card = wallAtDepth(kCardDepth, kCardHalfWidth, -kCardHalfWidth, kCardHalfWidth);
  card->setAppearance(shadedAppearance(loadShader("matte", matteParams(0.0f, 1.0f)), kFloorReflectance, 0.0f, lights));
  return card;
}

GMANOptions floorOptions() { return exposureOptions(kFloorResolution, 1, kFloorPathSamples); }

std::size_t renderFloor(GMANWorld const& world, GMANOptions const& options, bool misEnabled,
                        GMANFrameBuffer& frameBuffer) {
  auto view = exposureView(kFloorResolution);
  auto renderer = GMANPathtraceRenderer();
  renderer.setMultipleImportanceSampling(misEnabled);
  const auto attributes = GMANAttributes();
  renderer.render(world, &frameBuffer, &view, options, attributes);
  return renderer.droppedPathCount();
}

double lateralFactor(double a, double d, double h) {
  const auto s = std::sqrt(d * d + h * h);
  return (std::atan(a / d) - (d / s) * std::atan(a / s)) / (2.0 * std::numbers::pi);
}

// The visible fraction of a floor point's cosine-weighted sky, with a wall of
// height h and half-width halfWidth standing on the floor at distance d and the
// point at lateral offset x.
double openSky(double d, double h, double halfWidth, double x) {
  return 1.0 - (lateralFactor(halfWidth - x, d, h) + lateralFactor(halfWidth + x, d, h));
}

void checkClosedForm() {
  const auto first = openSky(1.0, 1.0, 4.0, 0.0);
  const auto second = openSky(1.0, 2.0, 4.0, 3.5);
  std::printf("closed form: V(d 1, h 1, W 4, x 0) %.5f, expected 0.85504; V(d 1, h 2, W 4, x 3.5) %.5f, expected "
              "0.80414\n",
              first, second);
  check(std::fabs(first - 0.85504) <= kClosedFormTolerance, "closed form: V at d 1, h 1, W 4, x 0 is 0.85504");
  check(std::fabs(second - 0.80414) <= kClosedFormTolerance, "closed form: V at d 1, h 2, W 4, x 3.5 is 0.80414");
}

// The mean, over a 16 x 16 midpoint grid of pixel (px, py)'s cell, of rho * L *
// V at the floor point each grid ray meets.
double wallExpected(gman::VSPerspective& view, int px, int py) {
  auto sum = 0.0;
  for (auto sy = 0; sy < kMidGrid; ++sy) {
    for (auto sx = 0; sx < kMidGrid; ++sx) {
      const auto rx = static_cast<RtFloat>(px) + (static_cast<RtFloat>(sx) + 0.5f) / static_cast<RtFloat>(kMidGrid);
      const auto ry = static_cast<RtFloat>(py) + (static_cast<RtFloat>(sy) + 0.5f) / static_cast<RtFloat>(kMidGrid);
      double x = 0.0;
      double z = 0.0;
      if (!intersectFloorPlane(view.cameraRay(rx, ry), x, z)) {
        continue;
      }
      sum += openSky(static_cast<double>(kFloorZMax) - z, static_cast<double>(kWallHeight),
                     static_cast<double>(kFloorXMax), x);
    }
  }
  const auto rhoL = static_cast<double>(kFloorReflectance) * static_cast<double>(kDomeRadiance);
  return rhoL * sum / static_cast<double>(kMidGrid * kMidGrid);
}

struct Residuals {
  std::vector<double> residual[3];
  std::vector<double> expected[3];
};

// expected(px, py) is a colour. The residual of each measured pixel is taken
// against it, per channel.
template <typename Expected> Residuals residualsAgainst(GMANFrameBuffer const& frameBuffer, Expected const& expected) {
  auto view = exposureView(kFloorResolution);
  auto result = Residuals();
  for (auto py = 0; py < kFloorResolution; ++py) {
    for (auto px = 0; px < kFloorResolution; ++px) {
      if (!pixelMeasured(view, px, py)) {
        continue;
      }
      const auto wanted = expected(view, px, py);
      for (auto c = 0; c < 3; ++c) {
        result.residual[c].push_back(channel(frameBuffer.getPixel(px, py), c) - channel(wanted, c));
        result.expected[c].push_back(channel(wanted, c));
      }
    }
  }
  return result;
}

void checkResidualMeans(Residuals const& residuals, std::string const& label) {
  check(residuals.residual[0].size() >= kMinMeasuredPixels,
        std::format("{}: at least {} pixels are measured", label, kMinMeasuredPixels));
  if (residuals.residual[0].size() < 2) {
    return;
  }
  for (auto c = 0; c < 3; ++c) {
    const auto residual = meanStderr(residuals.residual[c]);
    const auto expected = meanStderr(residuals.expected[c]);
    std::printf("%s, %s: residual mean %.6f, standard error %.6f, expected %.6f, over %zu pixels\n", label.c_str(),
                channelName(c), residual.mean, residual.stderrOfMean, expected.mean, residuals.residual[c].size());
    checkNear(residual.mean, 0.0, residual.stderrOfMean, kFloatTolerance * std::fabs(expected.mean),
              std::format("{}: the {} channel's residual mean is within 5 sigma of 0", label, channelName(c)));
  }
}

GMANColor grey(double value) {
  const auto v = static_cast<RtFloat>(value);
  return GMANColor(v, v, v);
}

void testDomeAndDistantBesideAPointlightOffTheFloor(bool misEnabled) {
  const auto label = std::format("floor under a dome light and a distant light, MIS {}", misEnabled ? "on" : "off");
  const auto dome = domeLight();
  const auto distant = distantLight();
  const auto point = pointLight();
  auto builder = gman::WorldBuilder();
  builder.add(floorUnder({&dome, &distant}));
  builder.add(clearCard({&point}));
  const auto world = std::move(builder).freeze();

  const auto options = floorOptions();
  auto frameBuffer = GMANFrameBuffer(kFloorResolution, kFloorResolution, options.getBackground());
  const auto dropped = renderFloor(world, options, misEnabled, frameBuffer);
  check(dropped == 0, label + ": no path is dropped");

  const auto rhoL = static_cast<double>(kFloorReflectance) * static_cast<double>(kDomeRadiance);
  const auto residuals = residualsAgainst(frameBuffer, [&](gman::VSPerspective& view, int px, int py) {
    const auto distantTerm = analyticExpected(view, px, py, {&distant});
    return GMANColor(static_cast<RtFloat>(rhoL) + distantTerm.getRed(),
                     static_cast<RtFloat>(rhoL) + distantTerm.getGreen(),
                     static_cast<RtFloat>(rhoL) + distantTerm.getBlue());
  });
  checkResidualMeans(residuals, label);
}

void checkPointlightWouldTakeMostOfTheChoice() {
  const auto dome = domeLight();
  const auto distant = distantLight();
  const auto point = pointLight();
  auto floor = floorUnder({&dome, &distant});
  auto const* const floorPrimitive = floor.get();
  auto builder = gman::WorldBuilder();
  builder.add(std::move(floor));
  builder.add(clearCard({&point}));
  const auto world = std::move(builder).freeze();

  const auto emitters = gman::emitters(world);
  check(emitters.size() == 3,
        "pointlight on the card: gman::emitters returns the dome light, the distant light and the pointlight");
  if (emitters.size() != 3) {
    return;
  }
  auto pointIndex = std::size_t{0};
  for (auto j = std::size_t{0}; j < emitters.size(); ++j) {
    if (emitters[j].light == &point) {
      pointIndex = j;
    }
  }
  const auto allOn = gman::emitterScope(emitters, {&dome, &distant, &point});
  const auto atFloor = gman::emitterScope(emitters, {&dome, &distant});
  auto lightWeight = std::vector<RtFloat>(emitters.size());
  const auto farCorner = GMANPoint(kFloorXMax, kFloorY, kFloorZMax);
  const auto share = gman::lightChoiceProbability(emitters, allOn, farCorner, floorPrimitive, pointIndex, lightWeight);
  const auto shareAtFloor =
      gman::lightChoiceProbability(emitters, atFloor, farCorner, floorPrimitive, pointIndex, lightWeight);
  std::printf(
      "pointlight on the card: probability of choosing it at the far corner of the floor %.6f under a scope that "
      "includes it, at least %.1f; %.6f under the scope of the floor\n",
      static_cast<double>(share), static_cast<double>(kPointShareAtLeast), static_cast<double>(shareAtFloor));
  check(share >= kPointShareAtLeast,
        "pointlight on the card: under a scope that includes it, the probability of choosing it is at least 0.8");
  check(shareAtFloor == 0.0f,
        "pointlight on the card: the scope of the floor excludes it, so the probability of choosing it is 0");
}

void testDistantAloneBesideADomeOffTheFloor(bool misEnabled) {
  const auto label =
      std::format("floor under a distant light, the dome light on the card, MIS {}", misEnabled ? "on" : "off");
  const auto dome = domeLight();
  const auto distant = distantLight();
  auto builder = gman::WorldBuilder();
  builder.add(floorUnder({&distant}));
  builder.add(clearCard({&dome}));
  const auto world = std::move(builder).freeze();

  const auto options = floorOptions();
  auto frameBuffer = GMANFrameBuffer(kFloorResolution, kFloorResolution, options.getBackground());
  const auto dropped = renderFloor(world, options, misEnabled, frameBuffer);
  check(dropped == 0, label + ": no path is dropped");

  const auto residuals = residualsAgainst(frameBuffer, [&](gman::VSPerspective& view, int px, int py) {
    return analyticExpected(view, px, py, {&distant});
  });
  checkResidualMeans(residuals, label);
}

void testDomeBesideABlackWall(bool misEnabled) {
  const auto label = std::format("floor under a dome light beside a black wall, MIS {}", misEnabled ? "on" : "off");
  const auto dome = domeLight();
  auto builder = gman::WorldBuilder();
  builder.add(floorUnder({&dome}));
  auto wall = wallAtDepth(kFloorZMax, kFloorXMax, kFloorY, kFloorY + kWallHeight);
  wall->setAppearance(matteAppearance(0.0f, 0.0f, kFloorReflectance, {&dome}));
  builder.add(std::move(wall));
  const auto world = std::move(builder).freeze();

  const auto options = floorOptions();
  auto frameBuffer = GMANFrameBuffer(kFloorResolution, kFloorResolution, options.getBackground());
  const auto dropped = renderFloor(world, options, misEnabled, frameBuffer);
  check(dropped == 0, label + ": no path is dropped");

  const auto residuals = residualsAgainst(
      frameBuffer, [](gman::VSPerspective& view, int px, int py) { return grey(wallExpected(view, px, py)); });
  checkResidualMeans(residuals, label);
}

} // namespace

int main() {
  checkClosedForm();
  checkPointlightWouldTakeMostOfTheChoice();
  for (auto const misEnabled : {true, false}) {
    testDomeAndDistantBesideAPointlightOffTheFloor(misEnabled);
    testDistantAloneBesideADomeOffTheFloor(misEnabled);
    testDomeBesideABlackWall(misEnabled);
  }

  return checkSummary("dome light radiance enters each floor estimate once, whatever the light lists and the occluder");
}
