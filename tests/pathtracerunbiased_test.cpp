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
 * A slot's mean under a positive PixelVariance matches the fixed-count mean.
 * One matte hairline torus, its tube about a fifth of a slot wide, faces the
 * camera under a distant light over a black background, so radiance and
 * coverage are nonzero only on the paths that hit it, a rare event per path.
 * Rendered in process at one slot per pixel, so a pixel reads its slot
 * bit-equal, with minsamples 4 so a pilot often misses the ring. For the red
 * coverage and each radiance channel the per-slot difference between a
 * stopped render and the fixed-count render has a mean within four standard
 * errors of 0, the paired z of its slots. With minsamples 2 a slot has a
 * depth exactly where its coverage is nonzero, so a pilot that hit the ring
 * leaves no depth behind when the fresh batch missed it.
 */

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <format>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanattributes.h"
#include "gmancolor.h"
#include "gmanframebuffer.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpathtracerenderer.h"
#include "gmanpoint.h"
#include "gmanraytorus.h"
#include "gmanshading.h"
#include "gmantransform.h"
#include "gmanvector.h"
#include "gmanvsperspective.h"
#include "gmanworld.h"
#include "maketransform.h"
#include "pathtracerscene.h"
#include "ri.h"

namespace {

constexpr RtInt kFrameSize = 160;
constexpr RtInt kSamples = 64;
constexpr RtInt kMinSamples = 4;
constexpr RtInt kDepthMinSamples = 2;
constexpr RtFloat kSceneNear = 0.5f;
constexpr RtFloat kSceneFar = 50.0f;
constexpr RtFloat kViewFov = 90.0f;
constexpr RtFloat kFilterWidth = 1.0f;

constexpr RtFloat kRingDepth = 0.8f;
constexpr RtFloat kRingMajorRadius = 0.7f;
constexpr RtFloat kRingMinorRadius = 0.001f;
constexpr RtFloat kFullTurn = 360.0f;
constexpr RtFloat kHalfTurn = 180.0f;
constexpr RtFloat kReflectance = 0.5f;
constexpr RtFloat kLightIntensity = 1.0f;
constexpr RtFloat kLightDirectionX = 0.3f;
constexpr RtFloat kLightDirectionY = -0.4f;
constexpr RtFloat kLightDirectionZ = 1.0f;

constexpr std::size_t kMinimumRingSlots = 300;
constexpr RtFloat kModerateVariance = 0.01f;
constexpr RtFloat kTightVariance = 1.0e-6f;
constexpr double kZBound = 4.0;
constexpr std::size_t kQuantities = 4;

GMANColor const kBlack(0.0f, 0.0f, 0.0f);

struct Frame {
  std::array<std::vector<double>, kQuantities> quantities;
  std::vector<RtFloat> depths;
  std::vector<std::uint32_t> counts;
};

constexpr std::array<char const*, kQuantities> kQuantityNames = {"coverage red", "radiance red", "radiance green",
                                                                 "radiance blue"};

struct HairlineScene {
  GMANLight const distantLight;
  GMANMatrix4 const identity;
  gman::VSPerspective viewingSys;
  GMANPathtraceRenderer renderer;
  GMANWorld world;

  HairlineScene()
      : distantLight(GMAN_LIGHT_DISTANT, GMANColor(kLightIntensity, kLightIntensity, kLightIntensity), GMANPoint(),
                     GMANVector(kLightDirectionX, kLightDirectionY, kLightDirectionZ)),
        viewingSys(kFrameSize, kFrameSize, squareScreenWindow(), identity, kViewFov, kSceneNear, kSceneFar) {
    auto place = GMANMatrix4();
    place = place * gman::trans<RtFloat>(0.0f, 0.0f, kRingDepth);
    auto ring = gman::make<GMANRayTorus>(kRingMajorRadius, kRingMinorRadius, -kHalfTurn, kHalfTurn, kFullTurn,
                                         GMANParameterList(), makeTransform(place));
    auto appearance = gman::Appearance();
    appearance.shader = loadShader("matte", matteParams(1.0f));
    appearance.Cs = GMANColor(kReflectance, kReflectance, kReflectance);
    appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
    appearance.lights = {&distantLight};
    ring->setAppearance(appearance);
    auto builder = gman::WorldBuilder();
    builder.add(std::move(ring));
    world = std::move(builder).freeze();
  }

  Frame render(RtFloat variance, RtInt minsamples = kMinSamples) {
    auto options = GMANOptions();
    options.setFormat(kFrameSize, kFrameSize, 1.0f);
    options.setPathtracerSamples(kSamples);
    options.setBackground(kBlack);
    options.setPixelFilter(RiBoxFilter, kFilterWidth, kFilterWidth);
    options.setPixelSamples(1.0f, 1.0f);
    options.setPixelVariance(variance);
    options.setNamedOption("pathtracer", "minsamples", std::vector<RtInt>{minsamples});

    auto frameBuffer = GMANFrameBuffer(kFrameSize, kFrameSize, kBlack);
    const auto attributes = GMANAttributes();
    renderer.render(world, &frameBuffer, &viewingSys, options, attributes);

    auto frame = Frame();
    frame.counts = renderer.slotPathCounts();
    for (auto y = 0; y < kFrameSize; ++y) {
      for (auto x = 0; x < kFrameSize; ++x) {
        auto const& colour = frameBuffer.getPixel(x, y);
        frame.quantities[0].push_back(frameBuffer.getAlpha(x, y).getRed());
        frame.quantities[1].push_back(colour.getRed());
        frame.quantities[2].push_back(colour.getGreen());
        frame.quantities[3].push_back(colour.getBlue());
        frame.depths.push_back(renderer.getDepth(x, y));
      }
    }
    return frame;
  }
};

double meanOf(std::vector<double> const& values) {
  auto sum = 0.0;
  for (const auto value : values) {
    sum += value;
  }
  return sum / static_cast<double>(values.size());
}

double pairedZ(std::vector<double> const& stopped, std::vector<double> const& fixed) {
  const auto count = static_cast<double>(stopped.size());
  auto mean = 0.0;
  for (std::size_t i = 0; i < stopped.size(); ++i) {
    mean += (stopped[i] - fixed[i]) / count;
  }
  auto sumSquares = 0.0;
  for (std::size_t i = 0; i < stopped.size(); ++i) {
    const auto deviation = stopped[i] - fixed[i] - mean;
    sumSquares += deviation * deviation;
  }
  const auto standardDeviation = std::sqrt(sumSquares / (count - 1.0));
  if (standardDeviation > 0.0) {
    return mean / (standardDeviation / std::sqrt(count));
  }
  return mean == 0.0 ? 0.0 : std::copysign(std::numeric_limits<double>::infinity(), mean);
}

std::size_t slotsWithCoverage(Frame const& frame) {
  auto covered = std::size_t{0};
  for (const auto alpha : frame.quantities[0]) {
    covered += alpha > 0.0 ? 1 : 0;
  }
  return covered;
}

bool someSlotStoppedEarly(Frame const& frame) {
  for (const auto count : frame.counts) {
    if (count < static_cast<std::uint32_t>(kSamples)) {
      return true;
    }
  }
  return false;
}

void checkUnbiased(Frame const& stopped, Frame const& fixed, RtFloat variance) {
  for (std::size_t q = 0; q < kQuantities; ++q) {
    const auto z = pairedZ(stopped.quantities[q], fixed.quantities[q]);
    const auto stoppedMean = meanOf(stopped.quantities[q]);
    const auto fixedMean = meanOf(fixed.quantities[q]);
    std::printf("PixelVariance %g, %s: stopped mean %.6g, fixed mean %.6g, difference %+.6g, z %+.2f\n",
                static_cast<double>(variance), kQuantityNames[q], stoppedMean, fixedMean, stoppedMean - fixedMean, z);
    check(std::fabs(z) <= kZBound, std::format("a stopped slot's {} matches the fixed-count mean within |z| <= 4 at "
                                               "PixelVariance {}",
                                               kQuantityNames[q], variance));
  }
}

void checkDepthFollowsCoverage(HairlineScene& scene) {
  const auto sized = scene.render(kModerateVariance, kDepthMinSamples);
  auto consistent = true;
  for (std::size_t slot = 0; slot < sized.depths.size(); ++slot) {
    const auto hasDepth = sized.depths[slot] != RI_INFINITY;
    const auto hasCoverage = sized.quantities[0][slot] > 0.0;
    consistent = consistent && hasDepth == hasCoverage;
  }
  check(consistent, "a slot has a depth exactly where its fresh batch gives it coverage");
}

int runChecks() {
  auto scene = HairlineScene();
  const auto fixed = scene.render(0.0f);
  const auto covered = slotsWithCoverage(fixed);
  check(covered >= kMinimumRingSlots,
        "setup: the fixed-count render has at least 300 slots with coverage (" + std::to_string(covered) + ")");

  const auto moderate = scene.render(kModerateVariance);
  check(someSlotStoppedEarly(moderate), "setup: some slot stops below the maximum at PixelVariance 0.01");
  const auto tight = scene.render(kTightVariance);

  checkUnbiased(moderate, fixed, kModerateVariance);
  checkUnbiased(tight, fixed, kTightVariance);
  checkDepthFollowsCoverage(scene);
  return checkSummary("a slot stopped under a positive PixelVariance has the fixed-count mean");
}

} // namespace

int main() { return runChecks(); }
