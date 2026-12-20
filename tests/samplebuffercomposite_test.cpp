/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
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
 * GMANSampleBuffer::addFragment keeps a partly opaque fragment in front of
 * the sample's opaque depth, and resolve folds each sample's fragments front
 * to back, then the stored sample as the last layer: the colour is
 * Ci + (1 - Os) * what lies behind and the alpha is 1 - transmission, in any
 * arrival order. A sample with no kept fragment resolves as stored.
 *
 * resolve writes every row of the frame, whichever thread takes it, and calls
 * a filter that is not one of the five built-in kernels on the calling thread
 * alone.
 *
 * addFragment accepts calls on distinct sample rows from distinct threads: a
 * buffer whose rows are fed through gman::parallelFor resolves as a buffer fed
 * the same calls in row order on one thread.
 *
 * Revert check: resolve one row fewer and the every-row assertions go red;
 * resolve a custom filter's rows in parallel and the thread assertion goes
 * red; keep every row's fragments in one shared store and the concurrent-rows
 * assertion goes red or the test crashes.
 */

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <thread>
#include <vector>

#include "check.h"
#include "gmancolor.h"
#include "gmancomposite.h"
#include "gmanframebuffer.h"
#include "gmanparallel.h"
#include "gmansamplebuffer.h"
#include "ri.h"

namespace {

constexpr RtFloat kNaN = std::numeric_limits<RtFloat>::quiet_NaN();
constexpr RtFloat kInfinity = std::numeric_limits<RtFloat>::infinity();
constexpr RtFloat kTolerance = 1e-6f;

GMANColor const kBlack(0.0f, 0.0f, 0.0f);
GMANColor const kRed(1.0f, 0.0f, 0.0f);
GMANColor const kGreen(0.0f, 1.0f, 0.0f);
GMANAlpha const kOpaque(1.0f, 1.0f, 1.0f);

struct Fragment {
  RtFloat depth;
  GMANColor colour;
  GMANAlpha alpha;
};

struct Resolved {
  GMANColor colour;
  GMANAlpha alpha;
  RtFloat depth;
};

template <class Channels> std::string describe(Channels const& c) {
  return "(" + std::to_string(c.getRed()) + ", " + std::to_string(c.getGreen()) + ", " + std::to_string(c.getBlue()) +
         ")";
}

template <class Channels> bool near(Channels const& c, RtFloat red, RtFloat green, RtFloat blue) {
  return std::fabs(c.getRed() - red) <= kTolerance && std::fabs(c.getGreen() - green) <= kTolerance &&
         std::fabs(c.getBlue() - blue) <= kTolerance;
}

template <class Channels> bool identical(Channels const& a, Channels const& b) {
  return a.getRed() == b.getRed() && a.getGreen() == b.getGreen() && a.getBlue() == b.getBlue();
}

void checkNear(Resolved const& pixel, GMANColor const& colour, RtFloat alpha, std::string const& label) {
  check(near(pixel.colour, colour.getRed(), colour.getGreen(), colour.getBlue()),
        label + ": colour " + describe(pixel.colour) + " is " + describe(colour));
  check(near(pixel.alpha, alpha, alpha, alpha),
        label + ": alpha " + describe(pixel.alpha) + " is " + std::to_string(alpha) + " in every channel");
}

Resolved resolveOnePixel(GMANSampleBuffer& buffer, GMANColor const& background) {
  auto frame = GMANFrameBuffer(1, 1, background);
  buffer.resolve(&frame, RiBoxFilter, 1.0f, 1.0f);
  return {frame.getPixel(0, 0), frame.getAlpha(0, 0), buffer.getResolvedDepth(0, 0)};
}

Resolved resolveFragments(std::vector<Fragment> const& fragments, GMANColor const& background = kBlack) {
  auto buffer = GMANSampleBuffer(1, 1, 1, 1, background);
  for (auto const& fragment : fragments) {
    buffer.addFragment(0, 0, fragment.depth, fragment.colour, fragment.alpha);
  }
  return resolveOnePixel(buffer, background);
}

Fragment surface(RtFloat depth, GMANColor const& base, GMANAlpha const& os) {
  return {depth, GMANColor(base.getRed() * os.getRed(), base.getGreen() * os.getGreen(), base.getBlue() * os.getBlue()),
          os};
}

Fragment const kRedBehind{10.0f, kRed, kOpaque};

Fragment const kNearLayer{2.0f, GMANColor(0.2f, 0.1f, 0.0f), GMANAlpha(0.25f, 0.5f, 0.75f)};
Fragment const kFarLayer{4.0f, GMANColor(0.0f, 0.3f, 0.2f), GMANAlpha(0.5f, 0.2f, 0.4f)};

void testReproInEveryOrder() {
  struct Case {
    std::string name;
    GMANAlpha os;
  };
  const auto cases = std::vector<Case>{{"Os 0", GMANAlpha(0.0f, 0.0f, 0.0f)},
                                       {"Os 0.5", GMANAlpha(0.5f, 0.5f, 0.5f)},
                                       {"Os 1", GMANAlpha(1.0f, 1.0f, 1.0f)},
                                       {"Os (0.2, 0.5, 0.8)", GMANAlpha(0.2f, 0.5f, 0.8f)},
                                       {"Os (1, 1, 0.5)", GMANAlpha(1.0f, 1.0f, 0.5f)}};
  for (auto const& c : cases) {
    const auto green = surface(5.0f, kGreen, c.os);
    const auto expected =
        GMANColor(green.colour.getRed() + (1.0f - c.os.getRed()), green.colour.getGreen(), green.colour.getBlue());
    checkNear(resolveFragments({kRedBehind, green}), expected, 1.0f, c.name + ", opaque red first");
    checkNear(resolveFragments({green, kRedBehind}), expected, 1.0f, c.name + ", green first");
  }
}

void testThreeLayersInEveryOrder() {
  const auto layers = std::array<Fragment, 3>{kNearLayer, kFarLayer, kRedBehind};
  auto order = std::array<std::size_t, 3>{0, 1, 2};
  auto arrival = 0;
  do {
    auto sequence = std::vector<Fragment>();
    for (auto const index : order) {
      sequence.push_back(layers[index]);
    }
    checkNear(resolveFragments(sequence), GMANColor(0.575f, 0.25f, 0.05f), 1.0f,
              "three layers, arrival order " + std::to_string(arrival++));
  } while (std::next_permutation(order.begin(), order.end()));
  check(arrival == 6, "three layers: all six arrival orders ran");
}

void testNoOpaqueFragment() {
  const auto background = GMANColor(0.3f, 0.2f, 0.1f);
  const auto pixel = resolveFragments({kFarLayer, kNearLayer}, background);
  check(near(pixel.colour, 0.3125f, 0.33f, 0.065f),
        "no opaque fragment: colour is the layers' Ci plus transmission * background, got " + describe(pixel.colour));
  check(near(pixel.alpha, 0.625f, 0.6f, 0.85f),
        "no opaque fragment: alpha is 1 - transmission, got " + describe(pixel.alpha));
}

void testBehindTheOpaqueDepth() {
  auto buffer = GMANSampleBuffer(1, 1, 1, 1, kBlack);
  buffer.addFragment(0, 0, 3.0f, kRed, kOpaque);
  const auto kept = buffer.addFragment(0, 0, 5.0f, GMANColor(0.0f, 0.5f, 0.0f), GMANAlpha(0.5f, 0.5f, 0.5f));
  const auto pixel = resolveOnePixel(buffer, kBlack);
  check(!kept, "a partly opaque fragment behind the opaque depth is dropped");
  check(identical(pixel.colour, kRed) && near(pixel.alpha, 1.0f, 1.0f, 1.0f),
        "behind the opaque depth: the pixel is the opaque sample, got " + describe(pixel.colour));
}

void testPruning() {
  const auto transparent = Fragment{5.0f, GMANColor(0.0f, 0.5f, 0.0f), GMANAlpha(0.5f, 0.5f, 0.5f)};
  const auto alone = resolveFragments({{3.0f, kRed, kOpaque}});
  const auto nearer = resolveFragments({transparent, {3.0f, kRed, kOpaque}});
  check(identical(nearer.colour, alone.colour) && identical(nearer.alpha, alone.alpha),
        "an opaque fragment in front removes the fragment behind it");
  const auto sameDepthAfter = resolveFragments({transparent, {5.0f, kRed, kOpaque}});
  const auto sameDepthBefore = resolveFragments({{5.0f, kRed, kOpaque}, transparent});
  const auto opaqueAtFive = resolveFragments({{5.0f, kRed, kOpaque}});
  check(identical(sameDepthAfter.colour, opaqueAtFive.colour) && identical(sameDepthAfter.alpha, opaqueAtFive.alpha),
        "an opaque fragment at a fragment's depth removes it");
  check(identical(sameDepthBefore.colour, opaqueAtFive.colour) && identical(sameDepthBefore.alpha, opaqueAtFive.alpha),
        "a fragment at the opaque depth is dropped, as the opposite order");
}

void testTiesFoldInArrivalOrder() {
  const auto first = Fragment{4.0f, GMANColor(0.5f, 0.0f, 0.0f), GMANAlpha(0.5f, 0.5f, 0.5f)};
  const auto second = Fragment{4.0f, GMANColor(0.0f, 0.4f, 0.0f), GMANAlpha(0.4f, 0.4f, 0.4f)};
  const auto firstThenSecond = resolveFragments({first, second});
  const auto secondThenFirst = resolveFragments({second, first});
  check(near(firstThenSecond.colour, 0.5f, 0.2f, 0.0f),
        "equal depths fold in arrival order, first then second, got " + describe(firstThenSecond.colour));
  check(near(secondThenFirst.colour, 0.3f, 0.4f, 0.0f),
        "equal depths fold in arrival order, second then first, got " + describe(secondThenFirst.colour));
}

void testTheStop() {
  const auto nearlyOpaque = surface(5.0f, kGreen, GMANAlpha(0.999f, 0.999f, 0.999f));
  const auto pixel = resolveFragments({nearlyOpaque, kRedBehind});
  checkNear(pixel, GMANColor(0.0f, 0.999f, 0.0f), 0.999f, "a transmission under 1/255 stops the fold");
}

void testDepth() {
  const auto all = resolveFragments({kRedBehind, kFarLayer, kNearLayer});
  check(all.depth == 2.0f, "the resolved depth is the nearest kept fragment, got " + std::to_string(all.depth));
  const auto opaqueNearest = resolveFragments({{1.0f, kRed, kOpaque}, kFarLayer});
  check(opaqueNearest.depth == 1.0f,
        "the resolved depth is the opaque depth when it is nearest, got " + std::to_string(opaqueNearest.depth));
  const auto layersAlone = resolveFragments({kFarLayer, kNearLayer});
  check(layersAlone.depth == 2.0f,
        "the resolved depth is the nearest fragment with no opaque sample, got " + std::to_string(layersAlone.depth));
  const auto uncovered = resolveFragments({});
  check(uncovered.depth == RI_INFINITY, "an uncovered pixel resolves to an infinite depth");
}

void testAlphaReading() {
  const auto green = GMANColor(0.0f, 1.0f, 0.0f);
  const auto nan = resolveFragments({{5.0f, green, GMANAlpha(kNaN, kNaN, kNaN)}, kRedBehind});
  check(near(nan.colour, 0.0f, 1.0f, 0.0f), "a NaN alpha is opaque, got " + describe(nan.colour));
  const auto above = resolveFragments({{5.0f, green, GMANAlpha(2.0f, 2.0f, 2.0f)}, kRedBehind});
  check(near(above.colour, 0.0f, 1.0f, 0.0f), "an alpha above 1 is opaque, got " + describe(above.colour));
  const auto mixed = resolveFragments({{5.0f, GMANColor(0.0f, 0.5f, 0.0f), GMANAlpha(kNaN, 0.5f, 0.5f)}, kRedBehind});
  check(near(mixed.colour, 0.0f, 0.5f, 0.0f),
        "a NaN channel beside a partial one reads 1 in that channel, got " + describe(mixed.colour));
  const auto negative =
      resolveFragments({{5.0f, GMANColor(0.1f, 0.2f, 0.3f), GMANAlpha(-0.5f, -0.5f, -0.5f)}, kRedBehind});
  check(near(negative.colour, 1.1f, 0.2f, 0.3f),
        "a negative alpha reads as 0 and leaves the transmission, got " + describe(negative.colour));
}

void testNonFiniteColour() {
  const auto half = GMANAlpha(0.5f, 0.5f, 0.5f);
  const auto nan = resolveFragments({{5.0f, GMANColor(kNaN, 0.25f, 0.5f), half}});
  check(near(nan.colour, 0.0f, 0.25f, 0.5f),
        "a NaN colour channel of a kept fragment reads 0, got " + describe(nan.colour));
  const auto infinite = resolveFragments({{5.0f, GMANColor(kInfinity, 0.25f, -kInfinity), half}});
  check(near(infinite.colour, 0.0f, 0.25f, 0.0f),
        "an infinite colour channel of a kept fragment reads 0, got " + describe(infinite.colour));
}

void testParityWithZTestAndSet() {
  const auto withNaN = GMANColor(kNaN, 0.25f, 0.5f);
  const auto finite = GMANColor(0.3f, 0.6f, 0.9f);
  auto viaFragment = GMANSampleBuffer(2, 2, 1, 1, kBlack);
  auto viaZTest = GMANSampleBuffer(2, 2, 1, 1, kBlack);
  viaFragment.addFragment(0, 0, 4.0f, withNaN, kOpaque);
  viaZTest.zTestAndSet(0, 0, 4.0f, withNaN, kOpaque);
  viaFragment.addFragment(1, 0, kNaN, finite, kOpaque);
  viaZTest.zTestAndSet(1, 0, kNaN, finite, kOpaque);
  viaFragment.addFragment(0, 1, 3.0f, kRed, kOpaque);
  viaZTest.zTestAndSet(0, 1, 3.0f, kRed, kOpaque);
  viaFragment.addFragment(0, 1, 2.0f, kGreen, kOpaque);
  viaZTest.zTestAndSet(0, 1, 2.0f, kGreen, kOpaque);
  viaFragment.addFragment(1, 1, 5.0f, finite, kOpaque);
  viaZTest.zTestAndSet(1, 1, 5.0f, finite, kOpaque);

  auto fragmentFrame = GMANFrameBuffer(2, 2, kBlack);
  auto zTestFrame = GMANFrameBuffer(2, 2, kBlack);
  viaFragment.resolve(&fragmentFrame, RiBoxFilter, 1.0f, 1.0f);
  viaZTest.resolve(&zTestFrame, RiBoxFilter, 1.0f, 1.0f);
  for (auto y = 0; y < 2; ++y) {
    for (auto x = 0; x < 2; ++x) {
      const auto where = "(" + std::to_string(x) + ", " + std::to_string(y) + ")";
      check(identical(fragmentFrame.getPixel(x, y), zTestFrame.getPixel(x, y)) &&
                identical(fragmentFrame.getAlpha(x, y), zTestFrame.getAlpha(x, y)) &&
                viaFragment.getResolvedDepth(x, y) == viaZTest.getResolvedDepth(x, y),
            "an all-opaque buffer matches zTestAndSet at " + where);
    }
  }
}

void testUntouchedSamples() {
  const auto finite = GMANColor(0.3f, 0.6f, 0.9f);
  const auto withNaN = GMANColor(kNaN, 0.25f, 0.5f);
  auto mixed = GMANSampleBuffer(2, 2, 1, 1, kBlack);
  auto twin = GMANSampleBuffer(2, 2, 1, 1, kBlack);
  mixed.addFragment(0, 0, 2.0f, GMANColor(0.0f, 0.4f, 0.0f), GMANAlpha(0.4f, 0.4f, 0.4f));
  mixed.addFragment(0, 0, 6.0f, kRed, kOpaque);
  mixed.addFragment(1, 0, 4.0f, finite, kOpaque);
  twin.zTestAndSet(1, 0, 4.0f, finite, kOpaque);
  mixed.addFragment(0, 1, 4.0f, withNaN, kOpaque);
  twin.zTestAndSet(0, 1, 4.0f, withNaN, kOpaque);

  auto mixedFrame = GMANFrameBuffer(2, 2, kBlack);
  auto twinFrame = GMANFrameBuffer(2, 2, kBlack);
  mixed.resolve(&mixedFrame, RiBoxFilter, 1.0f, 1.0f);
  twin.resolve(&twinFrame, RiBoxFilter, 1.0f, 1.0f);
  check(!identical(mixedFrame.getPixel(0, 0), twinFrame.getPixel(0, 0)), "the sample with fragments composites");
  auto const untouched = std::array<std::array<int, 2>, 3>{{{1, 0}, {0, 1}, {1, 1}}};
  for (auto const& at : untouched) {
    const auto where = "(" + std::to_string(at[0]) + ", " + std::to_string(at[1]) + ")";
    check(identical(mixedFrame.getPixel(at[0], at[1]), twinFrame.getPixel(at[0], at[1])) &&
              identical(mixedFrame.getAlpha(at[0], at[1]), twinFrame.getAlpha(at[0], at[1])),
          "a sample with no kept fragment resolves as stored at " + where);
  }

  constexpr RtFloat k = 0.1;
  auto stored = GMANSampleBuffer(1, 1, 1, 1, kBlack);
  stored.zTestAndSet(0, 0, 1.0f, kGreen, GMANAlpha(k, k, k));
  const auto pixel = resolveOnePixel(stored, kBlack);
  check(pixel.alpha.getRed() == k && pixel.alpha.getGreen() == k && pixel.alpha.getBlue() == k,
        "a stored alpha of 0.1 resolves to exactly 0.1, got " + std::to_string(pixel.alpha.getRed()));
}

void testResolveRepeats() {
  auto buffer = GMANSampleBuffer(1, 1, 1, 1, kBlack);
  buffer.addFragment(0, 0, 2.0f, kNearLayer.colour, kNearLayer.alpha);
  buffer.addFragment(0, 0, 4.0f, kFarLayer.colour, kFarLayer.alpha);
  buffer.addFragment(0, 0, 10.0f, kRed, kOpaque);
  const auto first = resolveOnePixel(buffer, kBlack);
  const auto second = resolveOnePixel(buffer, kBlack);
  check(identical(first.colour, second.colour) && identical(first.alpha, second.alpha) && first.depth == second.depth,
        "two resolves write the same pixel");
}

void testComposeBehind() {
  const auto fresh = gman::Composite{};
  check(identical(fresh.colour, kBlack) && identical(fresh.transmission, GMANColor(1.0f, 1.0f, 1.0f)),
        "a fresh composite is black with full transmission");
  const auto nearOpacity =
      GMANColor(kNearLayer.alpha.getRed(), kNearLayer.alpha.getGreen(), kNearLayer.alpha.getBlue());
  const auto farOpacity = GMANColor(kFarLayer.alpha.getRed(), kFarLayer.alpha.getGreen(), kFarLayer.alpha.getBlue());
  const auto once = gman::composeBehind(fresh, kNearLayer.colour, nearOpacity);
  check(identical(fresh.colour, kBlack) && identical(fresh.transmission, GMANColor(1.0f, 1.0f, 1.0f)),
        "composeBehind leaves its argument unchanged");
  check(near(once.colour, 0.2f, 0.1f, 0.0f) && near(once.transmission, 0.75f, 0.5f, 0.25f),
        "one layer adds its Ci and shrinks the transmission by its opacity");
  const auto twice = gman::composeBehind(once, kFarLayer.colour, farOpacity);
  check(near(twice.colour, 0.2f, 0.25f, 0.05f) && near(twice.transmission, 0.375f, 0.4f, 0.15f),
        "a second layer lies behind the first, got " + describe(twice.colour) + " and " + describe(twice.transmission));
  check(near(once.colour, 0.2f, 0.1f, 0.0f), "composeBehind leaves the running composite unchanged");
}

constexpr int kRowsWidth = 3;
constexpr int kRowsHeight = 16;
constexpr int kCompositedColumn = 1;
constexpr RtFloat kCompositedDepth = 0.5f;
constexpr RtFloat kCompositedAlpha = 0.5f;

GMANColor uniqueColour(int x, int y) {
  return GMANColor(static_cast<RtFloat>(x + 1) / 4.0f, static_cast<RtFloat>(y + 1) / 32.0f, 0.5f);
}

RtFloat uniqueDepth(int x, int y) { return 1.0f + static_cast<RtFloat>(y * kRowsWidth + x); }

bool isCompositedPixel(int x, int y) { return x == kCompositedColumn && (y == 0 || y == kRowsHeight - 1); }

void testEveryRowResolves() {
  auto buffer = GMANSampleBuffer(kRowsWidth, kRowsHeight, 1, 1, kBlack);
  const auto partlyOpaque = GMANAlpha(kCompositedAlpha, kCompositedAlpha, kCompositedAlpha);
  const auto partlyOpaqueColour = GMANColor(0.0f, 0.25f, 0.0f);
  for (auto y = 0; y < kRowsHeight; ++y) {
    for (auto x = 0; x < kRowsWidth; ++x) {
      buffer.addFragment(x, y, uniqueDepth(x, y), uniqueColour(x, y), kOpaque);
      if (isCompositedPixel(x, y)) {
        buffer.addFragment(x, y, kCompositedDepth, partlyOpaqueColour, partlyOpaque);
      }
    }
  }

  auto frame = GMANFrameBuffer(kRowsWidth, kRowsHeight, kBlack);
  buffer.resolve(&frame, RiBoxFilter, 1.0f, 1.0f);

  for (auto y = 0; y < kRowsHeight; ++y) {
    for (auto x = 0; x < kRowsWidth; ++x) {
      const auto where = "(" + std::to_string(x) + ", " + std::to_string(y) + ")";
      if (isCompositedPixel(x, y)) {
        const auto behind = uniqueColour(x, y);
        const auto expected = GMANColor(partlyOpaqueColour.getRed() + (1.0f - kCompositedAlpha) * behind.getRed(),
                                        partlyOpaqueColour.getGreen() + (1.0f - kCompositedAlpha) * behind.getGreen(),
                                        partlyOpaqueColour.getBlue() + (1.0f - kCompositedAlpha) * behind.getBlue());
        check(near(frame.getPixel(x, y), expected.getRed(), expected.getGreen(), expected.getBlue()) &&
                  near(frame.getAlpha(x, y), 1.0f, 1.0f, 1.0f) && buffer.getResolvedDepth(x, y) == kCompositedDepth,
              "a composited pixel resolves at its closed form at " + where);
        continue;
      }
      check(identical(frame.getPixel(x, y), uniqueColour(x, y)) && identical(frame.getAlpha(x, y), kOpaque) &&
                buffer.getResolvedDepth(x, y) == uniqueDepth(x, y),
            "a pixel resolves to its own colour, alpha and depth at " + where);
    }
  }
}

constexpr int kFilterFrameWidth = 24;
constexpr int kFilterFrameHeight = 48;
constexpr RtFloat kFilterSupport = 49.0f;

std::thread::id gResolveCaller;
std::atomic<bool> gFilterRanOffCaller{false};

RtFloat boxOnCallerThread(RtFloat x, RtFloat y, RtFloat xwidth, RtFloat ywidth) {
  if (std::this_thread::get_id() != gResolveCaller) {
    gFilterRanOffCaller = true;
  }
  return RiBoxFilter(x, y, xwidth, ywidth);
}

void feedFilterFrame(GMANSampleBuffer& buffer) {
  for (auto y = 0; y < kFilterFrameHeight; ++y) {
    for (auto x = 0; x < kFilterFrameWidth; ++x) {
      buffer.addFragment(x, y, 1.0f + static_cast<RtFloat>((x * 7 + y * 3) % 11), uniqueColour(x % 5, y % 7), kOpaque);
      if ((x + y) % 4 == 0) {
        buffer.addFragment(x, y, 0.25f, kNearLayer.colour, kNearLayer.alpha);
      }
    }
  }
}

void testCustomFilterResolvesSerially() {
  auto buffer = GMANSampleBuffer(kFilterFrameWidth, kFilterFrameHeight, 1, 1, kBlack);
  feedFilterFrame(buffer);

  auto builtIn = GMANFrameBuffer(kFilterFrameWidth, kFilterFrameHeight, kBlack);
  buffer.resolve(&builtIn, RiBoxFilter, kFilterSupport, kFilterSupport);
  const auto builtInDepths = [&] {
    auto depths = std::vector<RtFloat>();
    for (auto y = 0; y < kFilterFrameHeight; ++y) {
      for (auto x = 0; x < kFilterFrameWidth; ++x) {
        depths.push_back(buffer.getResolvedDepth(x, y));
      }
    }
    return depths;
  }();

  gResolveCaller = std::this_thread::get_id();
  gFilterRanOffCaller = false;
  auto custom = GMANFrameBuffer(kFilterFrameWidth, kFilterFrameHeight, kBlack);
  buffer.resolve(&custom, boxOnCallerThread, kFilterSupport, kFilterSupport);

  auto mismatches = 0;
  for (auto y = 0; y < kFilterFrameHeight; ++y) {
    for (auto x = 0; x < kFilterFrameWidth; ++x) {
      const auto same =
          identical(custom.getPixel(x, y), builtIn.getPixel(x, y)) &&
          identical(custom.getAlpha(x, y), builtIn.getAlpha(x, y)) &&
          buffer.getResolvedDepth(x, y) == builtInDepths[static_cast<std::size_t>(y * kFilterFrameWidth + x)];
      mismatches += same ? 0 : 1;
    }
  }
  check(mismatches == 0, "a custom filter resolves every pixel as the box filter does, " + std::to_string(mismatches) +
                             " pixels differ");
  check(!gFilterRanOffCaller, "a custom filter runs on the thread that called resolve");
}

constexpr int kConcurrentWidth = 32;
constexpr int kConcurrentRows = 512;

void feedConcurrentSample(GMANSampleBuffer& buffer, int x, int y) {
  const auto colour = uniqueColour(x % 5, y % 7);
  const auto layer = GMANAlpha(0.5f, 0.25f + static_cast<RtFloat>(y % 4) / 8.0f, 0.4f);
  buffer.addFragment(x, y, 6.0f, colour, layer);
  buffer.addFragment(x, y, 6.0f, kNearLayer.colour, kNearLayer.alpha);
  buffer.addFragment(x, y, 2.0f, kFarLayer.colour, kFarLayer.alpha);
  if ((x + y) % 2 == 0) {
    buffer.addFragment(x, y, 4.0f, colour, kOpaque);
  }
  buffer.addFragment(x, y, 5.0f, kFarLayer.colour, layer);
  if ((x + y) % 3 == 0) {
    buffer.addFragment(x, y, 1.0f, kRed, kOpaque);
  }
}

void feedConcurrentRow(GMANSampleBuffer& buffer, int y) {
  for (auto x = 0; x < kConcurrentWidth; ++x) {
    feedConcurrentSample(buffer, x, y);
  }
}

void testRowsFedFromSeveralThreads() {
  auto inOrder = GMANSampleBuffer(kConcurrentWidth, kConcurrentRows, 1, 1, kBlack);
  auto fromThreads = GMANSampleBuffer(kConcurrentWidth, kConcurrentRows, 1, 1, kBlack);
  for (auto y = 0; y < kConcurrentRows; ++y) {
    feedConcurrentRow(inOrder, y);
  }
  gman::parallelFor(kConcurrentRows, [&](RtInt y, RtInt) { feedConcurrentRow(fromThreads, y); });

  auto inOrderFrame = GMANFrameBuffer(kConcurrentWidth, kConcurrentRows, kBlack);
  auto fromThreadsFrame = GMANFrameBuffer(kConcurrentWidth, kConcurrentRows, kBlack);
  inOrder.resolve(&inOrderFrame, RiBoxFilter, 1.0f, 1.0f);
  fromThreads.resolve(&fromThreadsFrame, RiBoxFilter, 1.0f, 1.0f);

  auto mismatches = 0;
  for (auto y = 0; y < kConcurrentRows; ++y) {
    for (auto x = 0; x < kConcurrentWidth; ++x) {
      const auto same = identical(fromThreadsFrame.getPixel(x, y), inOrderFrame.getPixel(x, y)) &&
                        identical(fromThreadsFrame.getAlpha(x, y), inOrderFrame.getAlpha(x, y)) &&
                        fromThreads.getResolvedDepth(x, y) == inOrder.getResolvedDepth(x, y);
      mismatches += same ? 0 : 1;
    }
  }
  check(mismatches == 0,
        "rows fed from several threads resolve as rows fed in order, " + std::to_string(mismatches) + " pixels differ");
}

} // namespace

int main() {
  testReproInEveryOrder();
  testThreeLayersInEveryOrder();
  testNoOpaqueFragment();
  testBehindTheOpaqueDepth();
  testPruning();
  testTiesFoldInArrivalOrder();
  testTheStop();
  testDepth();
  testAlphaReading();
  testNonFiniteColour();
  testParityWithZTestAndSet();
  testUntouchedSamples();
  testResolveRepeats();
  testComposeBehind();
  testEveryRowResolves();
  testCustomFilterResolvesSerially();
  testRowsFedFromSeveralThreads();
  return checkSummary("a partly opaque fragment composites over the surface behind it");
}
