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
 * The path tracer's eta scale: four glass panes of index 1.5, each entered
 * from its front, in front of a matte card lit by an ambientlight alone. A
 * transmission through a pane multiplies the throughput by 1 / 2.25 and the
 * eta scale by 2.25, so after four panes their product is 1 and Russian
 * roulette, which weighs the throughput by the eta scale, keeps a path with
 * probability equal to the cap, 0.95. Without the eta scale that probability
 * is 2.25^-4, about 0.039. The card's ambient term takes the same eta scale
 * as its radiance scale, so a surviving path reads
 * Ka * Cs * L / 0.95 = 0.5 * 0.8 / 0.95.
 * Kr 0 ends a reflected path, so no path returns.
 *
 * Each pixel takes one path: a pixel is lit, at 0.421053, when its path
 * transmits through every pane and survives the roulette, and black when it
 * does not. A pane transmits with probability 1 - F = 0.96, F the Fresnel
 * reflectance at normal incidence, so the share of lit pixels is
 * 0.96^4 * 0.95.
 */

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <format>
#include <utility>
#include <vector>

#include "check.h"
#include "exposurescene.h"

namespace {

constexpr int kResolution = 64;
constexpr RtFloat kFieldOfViewDegrees = 10.0f;
constexpr RtFloat kPaneHalfWidth = 2.0f;
constexpr RtFloat kFirstPaneDepth = 1.0f;
constexpr RtFloat kPaneSpacing = 1.0f;
constexpr int kPaneCount = 4;
constexpr RtFloat kCardDepth = 5.0f;

constexpr RtFloat kCardKa = 1.0f;
constexpr RtFloat kCardKd = 0.0f;
constexpr RtFloat kCardCs = 0.5f;

constexpr double kRouletteCap = 0.95;
constexpr double kCardAmbient = 0.5 * 0.8;
constexpr double kLitValue = kCardAmbient / kRouletteCap;
constexpr double kPaneTransmission = 0.96;
constexpr double kLitShare =
    kPaneTransmission * kPaneTransmission * kPaneTransmission * kPaneTransmission * kRouletteCap;
constexpr double kShareSigmas = 5.0;

// Surface "glass" "Kr" [0]'s own parameter list: a pane that transmits and
// never reflects.
GMANParameterList nonReflectingGlassParams() {
  static GMANDictionary dictionary;
  auto kr = RtFloat{0};
  RtToken tokens[1] = {RI_KR};
  RtPointer parms[1] = {&kr};
  return GMANParameterList(dictionary, 1, tokens, parms);
}

bool lit(GMANColor const& pixel) { return pixel.getRed() > 0.0f || pixel.getGreen() > 0.0f || pixel.getBlue() > 0.0f; }

// The four panes in front of the card, the card lit by light alone.
GMANWorld buildPanesInFrontOfCard(GMANLight const& light) {
  const auto glass = loadShader("glass", nonReflectingGlassParams());
  auto builder = gman::WorldBuilder();
  for (auto pane = 0; pane < kPaneCount; ++pane) {
    const auto depth = kFirstPaneDepth + kPaneSpacing * static_cast<RtFloat>(pane);
    auto wall = wallAtDepth(depth, kPaneHalfWidth, -kPaneHalfWidth, kPaneHalfWidth);
    wall->setAppearance(shadedAppearance(glass, 1.0f, 1.0f, {}));
    builder.add(std::move(wall));
  }
  auto card = wallAtDepth(kCardDepth, kPaneHalfWidth, -kPaneHalfWidth, kPaneHalfWidth);
  card->setAppearance(matteAppearance(kCardKa, kCardKd, kCardCs, {&light}));
  builder.add(std::move(card));
  return std::move(builder).freeze();
}

// The pixels of frameBuffer with any channel above 0, and each one's channels.
struct LitPixels {
  std::size_t count = 0;
  std::vector<double> values[3];
};

LitPixels collectLitPixels(GMANFrameBuffer const& frameBuffer) {
  auto collected = LitPixels();
  for (auto y = 0; y < frameBuffer.getHeight(); ++y) {
    for (auto x = 0; x < frameBuffer.getWidth(); ++x) {
      const auto pixel = frameBuffer.getPixel(x, y);
      if (!lit(pixel)) {
        continue;
      }
      ++collected.count;
      for (auto c = 0; c < 3; ++c) {
        collected.values[c].push_back(channel(pixel, c));
      }
    }
  }
  return collected;
}

} // namespace

int main() {
  const auto light = ambientLight(kAmbientRadiance);
  const auto world = buildPanesInFrontOfCard(light);

  const auto options = exposureOptions(kResolution, 1, 1);
  auto frameBuffer = GMANFrameBuffer(kResolution, kResolution, options.getBackground());
  auto view = gman::VSPerspective(kResolution, kResolution, squareScreenWindow(), GMANMatrix4(), kFieldOfViewDegrees,
                                  kExposureNear, kExposureFar);
  auto renderer = GMANPathtraceRenderer();
  const auto attributes = GMANAttributes();
  renderer.render(world, &frameBuffer, &view, options, attributes);
  const auto dropped = renderer.droppedPathCount();

  const auto litPixels = collectLitPixels(frameBuffer);

  const auto draws = static_cast<double>(kResolution * kResolution);
  const auto share = static_cast<double>(litPixels.count) / draws;
  const auto sigma = std::sqrt(kLitShare * (1.0 - kLitShare) / draws);
  std::printf("info: %zu of %.0f pixels lit, share %.5f against %.5f, sigma %.5f\n", litPixels.count, draws, share,
              kLitShare, sigma);

  check(dropped == 0, "the path tracer drops no path");
  check(std::fabs(share - kLitShare) <= kShareSigmas * sigma,
        std::format("the share of lit pixels is within 5 sigma of 0.96^4 * 0.95 = {:.5f}", kLitShare));
  for (auto c = 0; c < 3; ++c) {
    const auto error = largestRelativeError(litPixels.values[c], kLitValue);
    std::printf("info: %s: wanted %.6f, worst lit pixel error %.3g over %zu pixels\n", channelName(c), kLitValue, error,
                litPixels.values[c].size());
    check(!litPixels.values[c].empty() && error <= kFloatTolerance,
          std::format("every lit pixel's {} channel reads Ka * Cs * L / 0.95 = 0.421053", channelName(c)));
  }

  return checkSummary("four glass panes leave the survival probability of a path at the roulette cap, and its "
                      "ambient radiance at Ka * Cs * L over the cap");
}
