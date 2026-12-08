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
 * The path tracer lights with a dome light of radiance L: a matte sphere of
 * reflectance rho under the open dome reads rho * L with multiple importance
 * sampling on and off, a mirror sphere whose light list holds the dome reads
 * Kr * Cs * L and reads black when its list leaves the dome off, a clear card
 * filling the view shows the background and never the dome, and a closed matte
 * shell around the camera reads 0.
 */

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <format>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "exposurescene.h"
#include "gmanattributes.h"
#include "gmancolor.h"
#include "gmandictionary.h"
#include "gmanframebuffer.h"
#include "gmanlightsourcemgr.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpathtracerenderer.h"
#include "gmanpoint.h"
#include "gmanraypolygon.h"
#include "gmanraysphere.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "ri.h"
#include "samplingstats.h"

namespace {

constexpr RtFloat kDomeRadiance = 0.8f;
constexpr RtFloat kDomeReflectance = 0.5f;
constexpr RtInt kSpherePathSamples = 16;
constexpr RtInt kSmallResolution = 16;
constexpr RtInt kSmallPathSamples = 8;
constexpr RtFloat kMirrorKr = 0.8f;
constexpr RtFloat kMirrorCs = 0.6f;
constexpr RtFloat kCardDepth = 2.0f;
constexpr RtFloat kCardHalfWidth = 10.0f;
constexpr RtFloat kShellRadius = 10.0f;

GMANParameterList mirrorParams(RtFloat kr) {
  static GMANDictionary dictionary;
  RtToken tokens[1] = {RI_KR};
  RtPointer parms[1] = {&kr};
  return GMANParameterList(dictionary, 1, tokens, parms);
}

GMANLight domeLight() {
  return GMANLight(GMAN_LIGHT_DOME, GMANColor(kDomeRadiance, kDomeRadiance, kDomeRadiance), GMANPoint(), GMANVector());
}

// A polygon of opacity 0 in front of the camera: no path scatters there and
// every shadow walk passes it, so the lights on its list join the emitter set
// and light nothing.
gman::Owned<GMANRayPolygon> clearCard(std::vector<GMANLight const*> const& lights) {
  auto card = wallAtDepth(kCardDepth, kCardHalfWidth, -kCardHalfWidth, kCardHalfWidth);
  card->setAppearance(shadedAppearance(loadShader("matte", matteParams(0.0f, 1.0f)), kDomeReflectance, 0.0f, lights));
  return card;
}

std::size_t renderPath(GMANWorld const& world, GMANOptions const& options, bool misEnabled,
                       GMANFrameBuffer& frameBuffer) {
  auto view = exposureView(frameBuffer.getWidth());
  auto renderer = GMANPathtraceRenderer();
  renderer.setMultipleImportanceSampling(misEnabled);
  const auto attributes = GMANAttributes();
  renderer.render(world, &frameBuffer, &view, options, attributes);
  return renderer.droppedPathCount();
}

std::vector<double> coveredChannel(GMANFrameBuffer const& frameBuffer, int c) {
  auto values = std::vector<double>();
  for (auto y = 0; y < frameBuffer.getHeight(); ++y) {
    for (auto x = 0; x < frameBuffer.getWidth(); ++x) {
      if (fullyCovered(frameBuffer, x, y)) {
        values.push_back(channel(frameBuffer.getPixel(x, y), c));
      }
    }
  }
  return values;
}

void checkMean(std::vector<double> const& values, double expected, std::string const& label) {
  const auto stat = meanStderr(values);
  std::printf("%s: mean %.6f, standard error %.6f, expected %.6f, over %zu pixels\n", label.c_str(), stat.mean,
              stat.stderrOfMean, expected, values.size());
  checkNear(stat.mean, expected, stat.stderrOfMean, kFloatTolerance * std::fabs(expected),
            label + ": the mean is within 5 sigma of the expected value");
}

void testOpenDome(bool misEnabled) {
  const auto label = std::format("matte sphere under the dome, MIS {}", misEnabled ? "on" : "off");
  const auto dome = domeLight();
  auto sphere = sphereOnAxis(kAmbientSphereRadius, kAmbientSphereDepth);
  sphere->setAppearance(matteAppearance(0.0f, 1.0f, kDomeReflectance, {&dome}));
  auto builder = gman::WorldBuilder();
  builder.add(std::move(sphere));
  const auto world = std::move(builder).freeze();

  const auto options = exposureOptions(kAmbientResolution, 1, kSpherePathSamples);
  auto frameBuffer = GMANFrameBuffer(kAmbientResolution, kAmbientResolution, options.getBackground());
  const auto dropped = renderPath(world, options, misEnabled, frameBuffer);

  check(dropped == 0, label + ": the path tracer drops no path");
  const auto covered = coveredChannel(frameBuffer, 0).size();
  check(covered >= kMinCoveredPixels,
        std::format("{}: at least {} pixels are fully covered", label, kMinCoveredPixels));
  if (covered < kMinCoveredPixels) {
    return;
  }
  for (auto c = 0; c < 3; ++c) {
    checkMean(coveredChannel(frameBuffer, c), static_cast<double>(kDomeReflectance * kDomeRadiance),
              label + ", " + channelName(c));
  }
}

void testMirror(bool listHoldsDome) {
  const auto label = std::format("mirror sphere whose list {} the dome", listHoldsDome ? "holds" : "leaves off");
  const auto dome = domeLight();
  auto sphere = sphereOnAxis(kAmbientSphereRadius, kAmbientSphereDepth);
  auto mirrorLights = std::vector<GMANLight const*>();
  auto cardLights = std::vector<GMANLight const*>();
  auto expected = 0.0;
  if (listHoldsDome) {
    mirrorLights.push_back(&dome);
    expected = static_cast<double>(kMirrorKr * kMirrorCs * kDomeRadiance);
  } else {
    cardLights.push_back(&dome);
  }
  sphere->setAppearance(shadedAppearance(loadShader("mirror", mirrorParams(kMirrorKr)), kMirrorCs, 1.0f, mirrorLights));
  auto builder = gman::WorldBuilder();
  builder.add(std::move(sphere));
  builder.add(clearCard(cardLights));
  const auto world = std::move(builder).freeze();

  const auto options = exposureOptions(kAmbientResolution, 1, kSpherePathSamples);
  auto frameBuffer = GMANFrameBuffer(kAmbientResolution, kAmbientResolution, options.getBackground());
  const auto dropped = renderPath(world, options, true, frameBuffer);

  check(dropped == 0, label + ": the path tracer drops no path");
  const auto covered = coveredChannel(frameBuffer, 0).size();
  check(covered >= kMinCoveredPixels,
        std::format("{}: at least {} pixels are fully covered", label, kMinCoveredPixels));
  for (auto c = 0; c < 3; ++c) {
    const auto values = coveredChannel(frameBuffer, c);
    auto worst = 0.0;
    for (auto const value : values) {
      worst = std::fmax(worst, std::fabs(value - expected));
    }
    const auto bound = kFloatTolerance * expected;
    std::printf("%s, %s: expected %.6f, worst pixel error %.3g over %zu pixels, bound %.1g\n", label.c_str(),
                channelName(c), expected, worst, values.size(), bound);
    check(worst <= bound, std::format("{}: every fully covered pixel's {} channel reads {}", label, channelName(c),
                                      listHoldsDome ? "Kr * Cs * L" : "black"));
  }
}

void testClearCard() {
  const auto dome = domeLight();
  auto builder = gman::WorldBuilder();
  builder.add(clearCard({&dome}));
  const auto world = std::move(builder).freeze();

  auto options = exposureOptions(kSmallResolution, 1, kSmallPathSamples);
  const auto background = GMANColor(0.1f, 0.2f, 0.3f);
  options.setBackground(background);
  auto frameBuffer = GMANFrameBuffer(kSmallResolution, kSmallResolution, options.getBackground());
  const auto dropped = renderPath(world, options, true, frameBuffer);

  auto worstColor = 0.0;
  auto worstAlpha = 0.0;
  for (auto y = 0; y < kSmallResolution; ++y) {
    for (auto x = 0; x < kSmallResolution; ++x) {
      for (auto c = 0; c < 3; ++c) {
        const auto expected = channel(background, c);
        worstColor = std::fmax(worstColor, std::fabs(channel(frameBuffer.getPixel(x, y), c) - expected) / expected);
        worstAlpha = std::fmax(worstAlpha, std::fabs(channel(frameBuffer.getAlpha(x, y), c)));
      }
    }
  }
  std::printf("clear card: worst colour error against the background %.3g, worst alpha %.3g\n", worstColor, worstAlpha);
  check(dropped == 0, "clear card: the path tracer drops no path");
  check(worstColor <= kFloatTolerance, "clear card: every pixel reads the background, the dome never seen");
  check(worstAlpha == 0.0, "clear card: every pixel's alpha is 0");
}

void testClosedShell(bool misEnabled) {
  const auto label = std::format("closed matte shell, MIS {}", misEnabled ? "on" : "off");
  const auto dome = domeLight();
  auto shell = gman::make<GMANRaySphere>(kShellRadius, -kShellRadius, kShellRadius, 360.0f, GMANParameterList());
  shell->setAppearance(matteAppearance(0.0f, 1.0f, kDomeReflectance, {&dome}));
  auto builder = gman::WorldBuilder();
  builder.add(std::move(shell));
  const auto world = std::move(builder).freeze();

  const auto options = exposureOptions(kSmallResolution, 1, kSmallPathSamples);
  auto frameBuffer = GMANFrameBuffer(kSmallResolution, kSmallResolution, options.getBackground());
  const auto dropped = renderPath(world, options, misEnabled, frameBuffer);

  auto largest = 0.0;
  for (auto y = 0; y < kSmallResolution; ++y) {
    for (auto x = 0; x < kSmallResolution; ++x) {
      for (auto c = 0; c < 3; ++c) {
        largest = std::fmax(largest, std::fabs(channel(frameBuffer.getPixel(x, y), c)));
      }
    }
  }
  std::printf("%s: largest channel reading %.3g, expected 0\n", label.c_str(), largest);
  check(dropped == 0, label + ": the path tracer drops no path");
  check(largest == 0.0, label + ": every pixel reads exactly 0");
}

} // namespace

int main() {
  testOpenDome(true);
  testOpenDome(false);
  testMirror(true);
  testMirror(false);
  testClearCard();
  testClosedShell(true);
  testClosedShell(false);

  return checkSummary("the path tracer lights with a dome light, counts it once and never shows it to the camera");
}
