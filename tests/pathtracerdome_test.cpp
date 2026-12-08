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
 * Path-traced pixel values under a dome light of radiance L. A matte sphere of
 * reflectance rho under the open dome light has mean pixel value rho * L, with
 * multiple importance sampling on and off. A mirror sphere has pixel value
 * Kr * Cs * L when its light list includes the dome light and 0 when its light
 * list excludes it. A camera ray that reflects off two mirror spheres has pixel
 * value (Kr * Cs)^2 * L when the light list of the last mirror includes the
 * dome light and 0 when it excludes it, whatever the list of the first mirror
 * includes. With a clear card filling the view, every pixel is the background
 * with alpha 0. Inside a closed matte shell around the camera, every pixel is
 * 0.
 */

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <format>
#include <limits>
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
#include "gmanworld.h"
#include "maketransform.h"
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
constexpr RtFloat kPairRadius = 1.0f;
constexpr RtFloat kPairCentreX = 1.1f;
constexpr RtFloat kPairDepth = 3.2f;
constexpr RtInt kPairPathSamples = 4;
constexpr int kChainGrid = 5;
constexpr int kMaxReflections = 3;
constexpr std::size_t kMinChainPixels = 8;
constexpr int kRightMirror = 1;

GMANParameterList mirrorParams(RtFloat kr) {
  static GMANDictionary dictionary;
  RtToken tokens[1] = {RI_KR};
  RtPointer parms[1] = {&kr};
  return GMANParameterList(dictionary, 1, tokens, parms);
}

GMANLight domeLight() {
  return GMANLight(GMAN_LIGHT_DOME, GMANColor(kDomeRadiance, kDomeRadiance, kDomeRadiance), GMANPoint(), GMANVector());
}

// A polygon of opacity 0 in front of the camera. No path scatters at it, and
// every shadow walk passes through it. The lights in its list therefore join
// the emitter set and contribute no radiance.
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
  const auto label = std::format("matte sphere under the dome light, MIS {}", misEnabled ? "on" : "off");
  const auto dome = domeLight();
  auto sphere = sphereOnAxis(kAmbientSphereRadius, kAmbientSphereDepth);
  sphere->setAppearance(matteAppearance(0.0f, 1.0f, kDomeReflectance, {&dome}));
  auto builder = gman::WorldBuilder();
  builder.add(std::move(sphere));
  const auto world = std::move(builder).freeze();

  const auto options = exposureOptions(kAmbientResolution, 1, kSpherePathSamples);
  auto frameBuffer = GMANFrameBuffer(kAmbientResolution, kAmbientResolution, options.getBackground());
  const auto dropped = renderPath(world, options, misEnabled, frameBuffer);

  check(dropped == 0, label + ": no path is dropped");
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
  const auto label =
      std::format("mirror sphere whose light list {} the dome light", listHoldsDome ? "includes" : "excludes");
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

  check(dropped == 0, label + ": no path is dropped");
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
    check(worst <= bound, std::format("{}: every fully covered pixel's {} channel is {}", label, channelName(c),
                                      listHoldsDome ? "Kr * Cs * L" : "black"));
  }
}

using Vec3 = std::array<double, 3>;
using Chain = std::vector<int>;
using Pixel = std::pair<int, int>;

double dot(Vec3 const& a, Vec3 const& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// The x coordinate of each mirror sphere's centre, left then right.
std::array<double, 2> mirrorCentresX() {
  return {-static_cast<double>(kPairCentreX), static_cast<double>(kPairCentreX)};
}

// The sequence of mirrors cameraRay reflects off, in order, until it leaves
// both. Tracing stops after kMaxReflections reflections, so a longer chain has
// that many entries.
Chain reflectionChain(GMANRay const& cameraRay) {
  const auto centresX = mirrorCentresX();
  const auto radius = static_cast<double>(kPairRadius);
  auto origin = Vec3{cameraRay.getOrigin().getX(), cameraRay.getOrigin().getY(), cameraRay.getOrigin().getZ()};
  auto direction =
      Vec3{cameraRay.getDirection().getX(), cameraRay.getDirection().getY(), cameraRay.getDirection().getZ()};
  const auto length = std::sqrt(dot(direction, direction));
  for (auto& component : direction) {
    component /= length;
  }

  auto chain = Chain();
  auto last = -1;
  while (static_cast<int>(chain.size()) < kMaxReflections) {
    auto nearest = std::numeric_limits<double>::infinity();
    auto hit = -1;
    for (auto i = 0; i < 2; ++i) {
      if (i == last) {
        continue;
      }
      const auto toCentre = Vec3{origin[0] - centresX[static_cast<std::size_t>(i)], origin[1],
                                 origin[2] - static_cast<double>(kPairDepth)};
      const auto b = dot(toCentre, direction);
      const auto discriminant = b * b - (dot(toCentre, toCentre) - radius * radius);
      if (discriminant < 0.0) {
        continue;
      }
      const auto t = -b - std::sqrt(discriminant);
      if (t > 0.0 && t < nearest) {
        nearest = t;
        hit = i;
      }
    }
    if (hit < 0) {
      return chain;
    }
    for (auto k = 0; k < 3; ++k) {
      origin[static_cast<std::size_t>(k)] += nearest * direction[static_cast<std::size_t>(k)];
    }
    const auto normal = Vec3{(origin[0] - centresX[static_cast<std::size_t>(hit)]) / radius, origin[1] / radius,
                             (origin[2] - static_cast<double>(kPairDepth)) / radius};
    const auto along = dot(direction, normal);
    for (auto k = 0; k < 3; ++k) {
      direction[static_cast<std::size_t>(k)] -= 2.0 * along * normal[static_cast<std::size_t>(k)];
    }
    chain.push_back(hit);
    last = hit;
  }
  return chain;
}

// The pixels all of whose grid rays reflect off both mirrors in one order and
// then escape, grouped by the mirror where the chain ends. Every path through
// such a pixel is deterministic.
struct TwoMirrorPixels {
  std::vector<Pixel> endsAtLeft;
  std::vector<Pixel> endsAtRight;
};

TwoMirrorPixels pixelsReflectingOffBothMirrors() {
  auto view = exposureView(kAmbientResolution);
  auto pixels = TwoMirrorPixels();
  for (auto py = 0; py < kAmbientResolution; ++py) {
    for (auto px = 0; px < kAmbientResolution; ++px) {
      const auto first = reflectionChain(view.cameraRay(static_cast<RtFloat>(px), static_cast<RtFloat>(py)));
      auto steady = first.size() == 2;
      for (auto gy = 0; gy < kChainGrid && steady; ++gy) {
        for (auto gx = 0; gx < kChainGrid && steady; ++gx) {
          const auto rx = static_cast<RtFloat>(px) + static_cast<RtFloat>(gx) / static_cast<RtFloat>(kChainGrid - 1);
          const auto ry = static_cast<RtFloat>(py) + static_cast<RtFloat>(gy) / static_cast<RtFloat>(kChainGrid - 1);
          steady = reflectionChain(view.cameraRay(rx, ry)) == first;
        }
      }
      if (!steady) {
        continue;
      }
      if (first.back() == kRightMirror) {
        pixels.endsAtRight.emplace_back(px, py);
      } else {
        pixels.endsAtLeft.emplace_back(px, py);
      }
    }
  }
  return pixels;
}

gman::Owned<GMANRaySphere> mirrorSphereAt(RtFloat x, std::vector<GMANLight const*> const& lights) {
  auto place = GMANMatrix4();
  place = place * gman::trans<RtFloat>(x, 0.0f, kPairDepth);
  const auto transform = makeTransform(place);
  auto sphere =
      gman::make<GMANRaySphere>(kPairRadius, -kPairRadius, kPairRadius, 360.0f, GMANParameterList(), transform);
  sphere->setAppearance(shadedAppearance(loadShader("mirror", mirrorParams(kMirrorKr)), kMirrorCs, 1.0f, lights));
  return sphere;
}

void checkChainsEndingAt(GMANFrameBuffer const& frameBuffer, std::vector<Pixel> const& pixels, double expected,
                         std::string const& label) {
  check(pixels.size() >= kMinChainPixels, std::format("{}: at least {} pixels have a two-mirror chain (found {})",
                                                      label, kMinChainPixels, pixels.size()));
  auto covered = true;
  for (auto const& [x, y] : pixels) {
    covered = covered && fullyCovered(frameBuffer, x, y);
  }
  check(covered, label + ": every such pixel is fully covered");
  for (auto c = 0; c < 3; ++c) {
    auto worst = 0.0;
    for (auto const& [x, y] : pixels) {
      worst = std::fmax(worst, std::fabs(channel(frameBuffer.getPixel(x, y), c) - expected));
    }
    const auto bound = kFloatTolerance * expected;
    std::printf("%s, %s: expected %.6f, worst pixel error %.3g over %zu pixels, bound %.1g\n", label.c_str(),
                channelName(c), expected, worst, pixels.size(), bound);
    check(worst <= bound, std::format("{}: every such pixel's {} channel is within tolerance of the expected value",
                                      label, channelName(c)));
  }
}

// Two mirror spheres side by side. The light list of one includes the dome light
// and the light list of the other excludes it, and the dome light is also in the
// list of a clear card. A camera ray that reflects off both mirrors and escapes
// has pixel value (Kr * Cs)^2 * L when the list of the last mirror includes the
// dome light and 0 when it excludes it, whichever mirror comes first.
void testTwoMirrors(bool rightHoldsDome, TwoMirrorPixels const& pixels) {
  const auto label =
      std::format("two mirror spheres, the dome light in the {} one's list", rightHoldsDome ? "right" : "left");
  const auto dome = domeLight();
  auto leftLights = std::vector<GMANLight const*>();
  auto rightLights = std::vector<GMANLight const*>();
  if (rightHoldsDome) {
    rightLights.push_back(&dome);
  } else {
    leftLights.push_back(&dome);
  }
  auto builder = gman::WorldBuilder();
  builder.add(mirrorSphereAt(-kPairCentreX, leftLights));
  builder.add(mirrorSphereAt(kPairCentreX, rightLights));
  builder.add(clearCard({&dome}));
  const auto world = std::move(builder).freeze();

  const auto options = exposureOptions(kAmbientResolution, 1, kPairPathSamples);
  auto frameBuffer = GMANFrameBuffer(kAmbientResolution, kAmbientResolution, options.getBackground());
  const auto dropped = renderPath(world, options, true, frameBuffer);
  check(dropped == 0, label + ": no path is dropped");

  const auto reflected = static_cast<double>(kMirrorKr * kMirrorCs);
  const auto both = reflected * reflected * static_cast<double>(kDomeRadiance);
  checkChainsEndingAt(frameBuffer, pixels.endsAtRight, rightHoldsDome ? both : 0.0,
                      label + ", chains ending at the right mirror");
  checkChainsEndingAt(frameBuffer, pixels.endsAtLeft, rightHoldsDome ? 0.0 : both,
                      label + ", chains ending at the left mirror");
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
  check(dropped == 0, "clear card: no path is dropped");
  check(worstColor <= kFloatTolerance, "clear card: every pixel equals the background, with no dome light term");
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
  check(dropped == 0, label + ": no path is dropped");
  check(largest == 0.0, label + ": every pixel is exactly 0");
}

} // namespace

int main() {
  testOpenDome(true);
  testOpenDome(false);
  testMirror(true);
  testMirror(false);
  const auto pairPixels = pixelsReflectingOffBothMirrors();
  testTwoMirrors(true, pairPixels);
  testTwoMirrors(false, pairPixels);
  testClearCard();
  testClosedShell(true);
  testClosedShell(false);

  return checkSummary("dome light radiance enters each estimate once, and a camera ray that escapes without a bounce "
                      "returns the background");
}
