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
 * The path tracer draws a vertex's direct light only from the emitters its
 * own light list leaves on, and weighs both its techniques by that one
 * choice. Two scenes, rendered in process:
 *
 * - A light scoped away changes nothing. The floor of pathtracerscene.h, its
 *   light list empty, under the emitting sphere of pathtracerarealightscene.h,
 *   whose own list holds a point light that would take nearly all the light
 *   choice at the floor were it on. The floor reads the sphere's closed form
 *   with multiple importance sampling on and off, and with it on every pixel
 *   equals a render whose sphere holds no light at all.
 * - The bounce survives. A floor whose list is empty still receives the light
 *   a lit wall reflects onto it.
 */

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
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
#include "gmanpathtracerenderer.h"
#include "gmanpathtracerweights.h"
#include "gmanpoint.h"
#include "gmanraypolygon.h"
#include "gmanraysphere.h"
#include "gmanvector.h"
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
constexpr RtFloat kPointLightIntensity = 100.0f;
constexpr RtFloat kPointLightY = 0.0f;
constexpr RtFloat kPointLightZ = 9.0f;
constexpr RtFloat kAllOnChoiceShare = 0.9f;
constexpr RtFloat kChoiceProbeZ = 9.0f;
constexpr RtFloat kFloorReflectance = 0.5f;
constexpr RtInt kFloorRes = 81;
constexpr RtInt kFloorSamples = 64;
constexpr std::size_t kMinMeasuredPixels = 400;
constexpr double kResidualFloor = 1e-4;
constexpr RtFloat kWallHeight = 3.0f;
constexpr RtFloat kWallReflectance = 0.8f;
constexpr RtFloat kDistantRadiance = 1.0f;

gman::Appearance floorAppearance() {
  return shadedAppearance(loadShader("matte", matteParams(1.0f)), kFloorReflectance, 1.0f, {});
}

// The floor under the emitting sphere, whose own light list is sphereLights
// and whose Cs is black, so a vertex on it reflects nothing. Answers the
// floor, which holds no light.
GMANRayPolygon* addFloorUnderSphereLight(gman::WorldBuilder& builder, GMANLight const& areaLight,
                                         std::vector<GMANLight const*> const& sphereLights) {
  auto floor = buildFloor();
  floor->setAppearance(floorAppearance());
  auto* const floorPrimitive = floor.get();
  builder.add(std::move(floor));

  auto* const sphere =
      addEmittingSphere(builder, areaLight, kSphereRadius, kSphereCentreX, kSphereCentreY, kSphereCentreZ);
  auto appearance = sphere->getAppearance();
  appearance.Cs = GMANColor(0.0f, 0.0f, 0.0f);
  appearance.lights = sphereLights;
  sphere->setAppearance(appearance);
  return floorPrimitive;
}

void checkPointLightTakesAllOnChoice(GMANLight const& areaLight, GMANLight const& pointLight) {
  auto builder = gman::WorldBuilder();
  auto const* const floor = addFloorUnderSphereLight(builder, areaLight, {&pointLight});
  const auto world = std::move(builder).freeze();
  const auto emitters = gman::emitters(world);
  check(emitters.size() == 2, "light scoped away: the world enumerates the point light and the sphere");
  if (emitters.size() != 2) {
    return;
  }

  auto pointIndex = std::size_t{0};
  for (auto j = std::size_t{0}; j < emitters.size(); ++j) {
    if (emitters[j].shape == nullptr) {
      pointIndex = j;
    }
  }
  const auto allOn = gman::emitterScope(emitters, {&pointLight});
  auto lightWeight = std::vector<RtFloat>(emitters.size());
  const auto probe = GMANPoint(0.0f, kFloorY, kChoiceProbeZ);
  const auto share = gman::lightChoiceProbability(emitters, allOn, probe, floor, pointIndex, lightWeight);
  std::printf("light scoped away: under a scope that leaves both on the point light's light choice at the floor is "
              "%.6f, at least %.1f\n",
              static_cast<double>(share), static_cast<double>(kAllOnChoiceShare));
  check(share >= kAllOnChoiceShare, "light scoped away: with both on the point light takes at least 0.9 of the light "
                                    "choice at the floor");
}

// Renders the floor under the emitting sphere, whose list is sphereLights,
// with multiple importance sampling on or off. Answers the dropped-path
// count.
std::size_t renderFloorUnderSphereLight(GMANLight const& areaLight, std::vector<GMANLight const*> const& sphereLights,
                                        bool misEnabled, GMANFrameBuffer& frameBuffer) {
  auto builder = gman::WorldBuilder();
  addFloorUnderSphereLight(builder, areaLight, sphereLights);
  const auto world = std::move(builder).freeze();

  auto options = exposureOptions(kFloorRes, 1, kFloorSamples);
  options.setBackground(GMANColor(0.0f, 0.0f, 0.0f));
  auto view = exposureView(kFloorRes);
  auto renderer = GMANPathtraceRenderer();
  renderer.setMultipleImportanceSampling(misEnabled);
  const auto attributes = GMANAttributes();
  renderer.render(world, &frameBuffer, &view, options, attributes);
  return renderer.droppedPathCount();
}

void checkAgainstClosedForm(GMANFrameBuffer const& frameBuffer, std::string const& label) {
  auto view = exposureView(kFloorRes);
  std::vector<double> residuals[3];
  std::vector<double> expectedByChannel[3];
  auto measured = std::size_t{0};
  for (auto py = 0; py < kFloorRes; ++py) {
    for (auto px = 0; px < kFloorRes; ++px) {
      if (!pixelMeasured(view, px, py)) {
        continue;
      }
      ++measured;
      const auto expected = analyticSphereLightExpected(view, px, py, kAreaLe, kSphereRadius, kSphereCentreX,
                                                        kSphereCentreY, kSphereCentreZ);
      for (auto c = 0; c < 3; ++c) {
        residuals[c].push_back(channel(frameBuffer.getPixel(px, py), c) - channel(expected, c));
        expectedByChannel[c].push_back(channel(expected, c));
      }
    }
  }
  check(measured >= kMinMeasuredPixels, label + ": at least 400 measured pixels");
  checkResiduals(residuals, expectedByChannel, kResidualFloor, label);
}

void checkEqualsReference(GMANFrameBuffer const& frameBuffer, GMANFrameBuffer const& reference) {
  auto view = exposureView(kFloorRes);
  auto worstRatio = 0.0;
  auto measured = std::size_t{0};
  for (auto py = 0; py < kFloorRes; ++py) {
    for (auto px = 0; px < kFloorRes; ++px) {
      if (!pixelMeasured(view, px, py)) {
        continue;
      }
      ++measured;
      for (auto c = 0; c < 3; ++c) {
        const auto wanted = channel(reference.getPixel(px, py), c);
        const auto bound = std::fmax(kFloatTolerance * std::fabs(wanted), kFloatTolerance);
        worstRatio = std::fmax(worstRatio, std::fabs(channel(frameBuffer.getPixel(px, py), c) - wanted) / bound);
      }
    }
  }
  std::printf("light scoped away: over %zu pixels the worst difference from the empty-list render is %.4g of its "
              "bound, expected at most 1\n",
              measured, worstRatio);
  check(worstRatio <= 1.0, "light scoped away: every measured pixel equals the render whose sphere holds no light, "
                           "within the float tolerance");
}

void testLightScopedAwayChangesNothing() {
  const auto areaLight = GMANLight(GMAN_LIGHT_AREA, GMANColor(kAreaLe, kAreaLe, kAreaLe), GMANPoint(), GMANVector());
  const auto pointLight =
      GMANLight(GMAN_LIGHT_POINT, GMANColor(kPointLightIntensity, kPointLightIntensity, kPointLightIntensity),
                GMANPoint(0.0f, kPointLightY, kPointLightZ), GMANVector());
  checkPointLightTakesAllOnChoice(areaLight, pointLight);

  const auto background = GMANColor(0.0f, 0.0f, 0.0f);
  auto misOn = GMANFrameBuffer(kFloorRes, kFloorRes, background);
  auto misOff = GMANFrameBuffer(kFloorRes, kFloorRes, background);
  auto reference = GMANFrameBuffer(kFloorRes, kFloorRes, background);
  check(renderFloorUnderSphereLight(areaLight, {&pointLight}, true, misOn) == 0,
        "light scoped away: the path tracer drops no path with multiple importance sampling on");
  check(renderFloorUnderSphereLight(areaLight, {&pointLight}, false, misOff) == 0,
        "light scoped away: the path tracer drops no path with multiple importance sampling off");
  check(renderFloorUnderSphereLight(areaLight, {}, true, reference) == 0,
        "light scoped away: the path tracer drops no path in the empty-list reference");

  checkAgainstClosedForm(misOn, "light scoped away, MIS on");
  checkAgainstClosedForm(misOff, "light scoped away, MIS off");
  checkEqualsReference(misOn, reference);
}

// Renders the floor, its light list empty, behind which a wall of the given
// Kd stands at the floor's far edge, lit on its camera-facing side by a
// distant light that only the wall holds. Fills readings with the measured
// floor pixels' channels and answers the dropped-path count.
std::size_t renderFloorBesideLitWall(RtFloat wallKd, std::vector<double> (&readings)[3]) {
  const auto distant = GMANLight(GMAN_LIGHT_DISTANT, GMANColor(kDistantRadiance, kDistantRadiance, kDistantRadiance),
                                 GMANPoint(), GMANVector(0.0f, 0.0f, 1.0f));
  auto builder = gman::WorldBuilder();
  auto floor = buildFloor();
  floor->setAppearance(floorAppearance());
  builder.add(std::move(floor));
  auto wall = wallAtDepth(kFloorZMax, kFloorXMax, kFloorY, kFloorY + kWallHeight);
  wall->setAppearance(matteAppearance(0.0f, wallKd, kWallReflectance, {&distant}));
  builder.add(std::move(wall));
  const auto world = std::move(builder).freeze();

  const auto options = exposureOptions(kFloorRes, 1, kFloorSamples);
  auto frameBuffer = GMANFrameBuffer(kFloorRes, kFloorRes, options.getBackground());
  const auto dropped = renderPathTracer(world, options, frameBuffer);

  auto view = exposureView(kFloorRes);
  for (auto py = 0; py < kFloorRes; ++py) {
    for (auto px = 0; px < kFloorRes; ++px) {
      if (!pixelMeasured(view, px, py)) {
        continue;
      }
      for (auto c = 0; c < 3; ++c) {
        readings[c].push_back(channel(frameBuffer.getPixel(px, py), c));
      }
    }
  }
  return dropped;
}

void testBounceSurvives() {
  std::vector<double> lit[3];
  check(renderFloorBesideLitWall(1.0f, lit) == 0, "bounce: the path tracer drops no path beside a Kd 1 wall");
  check(lit[0].size() >= kMinMeasuredPixels, "bounce: at least 400 measured floor pixels");
  if (lit[0].size() < kMinMeasuredPixels) {
    return;
  }
  for (auto c = 0; c < 3; ++c) {
    const auto stat = meanStderr(lit[c]);
    std::printf("bounce, Kd 1 wall %s: floor mean %.6f, stderr %.6f, expected more than 5 stderr\n", channelName(c),
                stat.mean, stat.stderrOfMean);
    check(stat.mean > 5.0 * stat.stderrOfMean,
          std::string("bounce: the floor's ") + channelName(c) +
              " mean beside a Kd 1 wall exceeds 5 standard errors, though no light is on for the floor");
  }

  std::vector<double> dark[3];
  check(renderFloorBesideLitWall(0.0f, dark) == 0, "bounce: the path tracer drops no path beside a Kd 0 wall");
  for (auto c = 0; c < 3; ++c) {
    const auto brightest = *std::max_element(dark[c].begin(), dark[c].end());
    const auto dimmest = *std::min_element(dark[c].begin(), dark[c].end());
    std::printf("bounce, Kd 0 wall %s: floor pixels range %.6f to %.6f, expected exactly 0\n", channelName(c), dimmest,
                brightest);
    check(brightest == 0.0 && dimmest == 0.0,
          std::string("bounce: every measured floor pixel's ") + channelName(c) +
              " channel reads exactly 0 beside a Kd 0 wall, since no light is on for the floor");
  }
}

} // namespace

int main() {
  testLightScopedAwayChangesNothing();
  testBounceSurvives();

  return checkSummary("the path tracer draws and weighs each vertex's direct light by its own light list, and the "
                      "bounce off a lit surface still reaches a surface the light leaves out");
}
