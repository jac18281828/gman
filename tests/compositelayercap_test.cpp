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
 * R-transparency proof, check 5: a stack of Opacity 0.05 disks along the
 * view axis, one hit each, transparent enough that transmission stays above
 * the composite loop's 1/255 cutoff through 20 layers (0.95^20 is still far
 * above it) -- only the 16-layer cap can end the loop early.
 * Rendering 20 and 16 such disks therefore produces bit-identical images
 * (the loop stops before the 20-stack's 17th disk), while 8 disks --
 * fewer than the cap -- leaves more transmission for the white
 * background, reading visibly brighter.
 *
 * Disks, not spheres: a solid sphere gives a ray two hits of its own (the
 * near and far side), which this design already composites as two
 * layers -- correct once refraction exists, but not what this check
 * means by "one hit each" while pinning the cap alone. A disk's flat
 * cross section gives exactly one. Each disk's radius covers the whole
 * frame at every depth this stack reaches, and the frame buffer's own
 * pixel filter is a 1x1 box, so every sample -- not only the centre --
 * sees the identical stack and the resolved centre pixel is not a blend
 * across samples that saw different depths.
 *
 * Driven through the public render(), as raydepth_test.cpp is:
 * shadeSample and nearestHit are private, and no RIB parse is needed to
 * build the GMANOptions/viewing system/frame buffer a renderer takes.
 *
 * The same stacks pin what the composite leaves the sample besides its
 * colour: the depth stays the first disk's, since the first hit owns the
 * sample's depth however many layers follow, and the alpha is one minus the
 * transmission the composited layers leave, 0.95^8 for eight layers and
 * 0.95^16 for twenty, the cap's.
 */

#include <cmath>
#include <cstdio>

#include "check.h"
#include "gmanattributes.h"
#include "gmanframebuffer.h"
#include "gmanoptions.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanprimitivefactory.h"
#include "gmanraytracerenderer.h"
#include "gmantransform.h"
#include "gmanvector.h"
#include "gmanvsperspective.h"
#include "gmanworld.h"
#include "maketransform.h"
#include "ri.h"

namespace {

constexpr RtInt kRes = 21;
constexpr RtFloat kDiskRadius = 100.0f; // covers the whole frame at every z this stack reaches
constexpr RtFloat kLayerSpacing = 1.0f; // well past the 0.1 composite-gap floor AGENTS.md's own fixtures rely on
constexpr RtFloat kFirstLayerZ = 5.0f;
constexpr RtFloat kLayerOpacity = 0.05f;
constexpr RtFloat kDepthTolerance = 1e-4f;
constexpr RtFloat kAlphaTolerance = 1e-5f;

GMANOptions::ScreenWindowStruct squareScreenWindow() {
  auto sw = GMANOptions::ScreenWindowStruct();
  sw.left = -1.0;
  sw.right = 1.0;
  sw.bottom = -1.0;
  sw.top = 1.0;
  return sw;
}

struct StackRender {
  GMANColor colour;
  RtFloat depth = RI_INFINITY;
  GMANAlpha alpha;
};

// Renders layerCount stacked, camera-facing, Opacity-0.05 disks and
// returns the centre pixel's colour, depth and alpha.
StackRender renderStack(int layerCount) {
  auto options = GMANOptions();
  options.setFormat(kRes, kRes, 1.0);
  options.setPixelSamples(1.0, 1.0);
  // A 1x1 box: the resolved pixel is exactly its own single sample, with no
  // blend from a neighbour whose off-axis ray could clear a farther disk's
  // edge and see fewer layers.
  options.setPixelFilter(RiBoxFilter, 1.0, 1.0);

  const auto identity = GMANMatrix4();
  auto viewingSys = gman::VSPerspective(kRes, kRes, squareScreenWindow(), identity, 90.0, 0.5, 50.0);

  auto renderer = GMANRaytraceRenderer();
  auto builder = gman::WorldBuilder();
  auto attr = GMANAttributes();
  RtColor opacity = {kLayerOpacity, kLayerOpacity, kLayerOpacity};
  attr.setOpacity(opacity);

  for (auto layer = 0; layer < layerCount; ++layer) {
    const auto z = kFirstLayerZ + (RtFloat)layer * kLayerSpacing;
    auto place = GMANMatrix4();
    place = place * gman::trans<RtFloat>(0.0, 0.0, z);
    auto transform = makeTransform(place);
    builder.add(renderer.getPrimitiveFactory()->getRSDisk(0.0, kDiskRadius, 360.0, GMANParameterList(), options, attr,
                                                          transform));
  }

  const auto background = GMANColor(1.0f, 1.0f, 1.0f);
  auto frameBuffer = GMANFrameBuffer(kRes, kRes, background);
  const auto world = std::move(builder).freeze();
  renderer.render(world, &frameBuffer, &viewingSys, options, attr);
  auto result = StackRender();
  result.colour = frameBuffer.getPixel(kRes / 2, kRes / 2);
  result.depth = renderer.getDepth(kRes / 2, kRes / 2);
  result.alpha = frameBuffer.getAlpha(kRes / 2, kRes / 2);
  return result;
}

bool alphaNear(GMANAlpha const& alpha, RtFloat expected, RtFloat tolerance) {
  return std::fabs(alpha.getRed() - expected) <= tolerance && std::fabs(alpha.getGreen() - expected) <= tolerance &&
         std::fabs(alpha.getBlue() - expected) <= tolerance;
}

bool colorsEqual(GMANColor const& a, GMANColor const& b, RtFloat tolerance) {
  return std::fabs(a.getRed() - b.getRed()) <= tolerance && std::fabs(a.getGreen() - b.getGreen()) <= tolerance &&
         std::fabs(a.getBlue() - b.getBlue()) <= tolerance;
}

} // namespace

int main() {
  const auto render8 = renderStack(8);
  const auto render16 = renderStack(16);
  const auto render20 = renderStack(20);
  auto const& stack8 = render8.colour;
  auto const& stack16 = render16.colour;
  auto const& stack20 = render20.colour;

  std::printf("centre pixel: 8 layers (%g,%g,%g), 16 layers (%g,%g,%g), 20 layers (%g,%g,%g)\n", stack8.getRed(),
              stack8.getGreen(), stack8.getBlue(), stack16.getRed(), stack16.getGreen(), stack16.getBlue(),
              stack20.getRed(), stack20.getGreen(), stack20.getBlue());

  // Pins the cap at no more than 16: an intentionally over-deep 20-layer
  // stack still stops after the same 16 layers, so its render is
  // bit-identical to the 16-layer one (the loop stops before the 17th
  // disk).
  check(colorsEqual(stack20, stack16, 1e-6f),
        "cap: a 20-layer stack renders identically to a 16-layer one -- only the first 16 are ever composited");

  // Pins the cap at no less than nine: if the cap were 8 or fewer, an
  // 8-layer stack would already be truncated the same way the 16-layer
  // one is, and the two would match. They read clearly apart instead --
  // more transmission survives to the white background at 8 layers.
  check(!colorsEqual(stack8, stack16, 0.02f),
        "cap: an 8-layer stack (below the cap) renders differently from a 16-layer one");

  // The first hit owns the sample's depth, however many layers follow it.
  check(std::fabs(render8.depth - kFirstLayerZ) <= kDepthTolerance &&
            std::fabs(render20.depth - kFirstLayerZ) <= kDepthTolerance,
        "depth: the centre sample's depth is the first disk's, for the 8-layer and the 20-layer stack");

  // The alpha is one minus the transmission the composited layers leave: eight
  // layers for the short stack, the cap's sixteen for the long one.
  const auto survive = 1.0f - kLayerOpacity;
  check(alphaNear(render8.alpha, 1.0f - std::pow(survive, 8.0f), kAlphaTolerance),
        "alpha: the 8-layer stack's centre alpha is one minus 0.95^8");
  check(alphaNear(render20.alpha, 1.0f - std::pow(survive, 16.0f), kAlphaTolerance),
        "alpha: the 20-layer stack's centre alpha is one minus 0.95^16, the cap's");

  return checkSummary("R-transparency's layer cap: composite stops at 16 layers, not before and not much beyond; "
                      "the first hit owns the depth and the remaining transmission the alpha");
}
