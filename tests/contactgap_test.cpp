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
 * The contact gap. A small receiver (M ~ max|P|) shadows at a gap the
 * old, unkeyed 3e-5*max|P| offset hid; a large receiver (M >> max|P|, a
 * sphere of kLargeReceiverRadius) keeps its own contact shadow, since
 * kSelfShadowOffsetCeiling caps the magnitude-keyed offset at what the
 * old constant already gave. Both fixtures use an open, single-sided
 * polygon blocker: a closed solid would put even the old offset's origin
 * inside it, where the exit wall still blocks, hiding the defect this
 * file exists to catch.
 *
 * kUnitRoundoff/kDerivedC/kCeiling below mirror gmanrayoccluder.cpp's own
 * kSelfShadowOffsetScale/kSelfShadowOffsetCeiling literally, not read back
 * from that file-local anonymous namespace: this file's own choice of g
 * depends on their value, stated here as the fixtures' own literal
 * expectation, the way raybbox_test.cpp's own literal expected pads do.
 */

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanrayoccluder.h"
#include "gmanraypolygon.h"
#include "gmanraysphere.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "maketransform.h"
#include "ri.h"

namespace {

constexpr RtFloat kUnitRoundoff = std::numeric_limits<RtFloat>::epsilon() / (RtFloat)2.0;
constexpr RtFloat kDerivedC = (RtFloat)16.0;
constexpr RtFloat kScale = kDerivedC * kUnitRoundoff;
constexpr RtFloat kCeiling = (RtFloat)3.0e-5;
constexpr RtFloat kLargeReceiverRadius =
    RtFloat(1000.0) * RtFloat(std::numeric_limits<float>::epsilon() / std::numeric_limits<RtFloat>::epsilon());

// A radius-scale sphere centred at (0, 0, centreZ), opaque white --
// rayoccluder_test.cpp's own sphereAt convention.
gman::Owned<GMANRaySphere> sphereAt(RtFloat radius, RtFloat centreZ) {
  auto place = GMANMatrix4();
  place = place * gman::trans<RtFloat>(0.0, 0.0, (double)centreZ);
  auto sphere = gman::make<GMANRaySphere>(radius, -radius, radius, 360.0f, GMANParameterList(), makeTransform(place));
  auto opaque = gman::Appearance();
  opaque.Os = GMANColor(1.0f, 1.0f, 1.0f);
  sphere->setAppearance(opaque);
  return sphere;
}

// An open, single-sided square facing -z, centred at (0, 0, z) -- a flat
// sheet contributes exactly one hit per crossing, unlike a closed solid's
// two, so an offset that carries an origin past its own thin gap finds no
// second wall to still catch it.
gman::Owned<GMANRayPolygon> squareAt(RtFloat z, RtFloat halfWidth) {
  const auto verts = std::vector<GMANPoint>{
      GMANPoint(-halfWidth, -halfWidth, z),
      GMANPoint(-halfWidth, halfWidth, z),
      GMANPoint(halfWidth, halfWidth, z),
      GMANPoint(halfWidth, -halfWidth, z),
  };
  auto polygon = gman::make<GMANRayPolygon>(verts, GMANParameterList());
  auto opaque = gman::Appearance();
  opaque.Os = GMANColor(1.0f, 1.0f, 1.0f);
  polygon->setAppearance(opaque);
  return polygon;
}

bool isWhite(GMANColor const& c) { return c.getRed() > 0.99f && c.getGreen() > 0.99f && c.getBlue() > 0.99f; }
bool isBlack(GMANColor const& c) { return c.getRed() < 0.01f && c.getGreen() < 0.01f && c.getBlue() < 0.01f; }

// The small receiver: M ~ max|P|, a sphere of radius 5 hit at its near
// pole (0,0,5) -- max|P| == 5 exactly, M measured off the sphere's own
// bbox, close to 5. Ng.L == 1 (near-normal), so the fixture's own
// Ng.L > g / (kCeiling * max|P|) condition holds however g is chosen
// inside the window.
void checkSmallReceiver() {
  const auto maxP = 5.0f;
  const auto hitPoint = GMANPoint(0.0f, 0.0f, maxP);
  const auto Ng = GMANVector(0.0f, 0.0f, 1.0f);
  const auto towardLight = GMANVector(0.0f, 0.0f, 1.0f);
  const auto light =
      GMANLight(GMAN_LIGHT_DISTANT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(), GMANVector(0.0f, 0.0f, -1.0f));

  auto receiver = sphereAt(maxP, 0.0f);
  const auto M = receiver->getBBox().getMax().getZ();
  const auto magnitude = std::max(maxP, M);

  // Window: 4*c*u*max(max|P|,M) <= g <= 0.5*kCeiling*max|P|.
  const auto windowLow = 4.0f * kDerivedC * kUnitRoundoff * magnitude;
  const auto windowHigh = 0.5f * kCeiling * maxP;
  const auto g = 4.0e-5f;
  check(g >= windowLow && g <= windowHigh, "small receiver setup: g lies inside the contact-gap window");

  const auto oldOffset = kCeiling * maxP;
  check(g < oldOffset, "small receiver setup: g is a gap the unkeyed old offset would have carried past");

  const auto newOffset = std::min(kCeiling * maxP, kScale * magnitude);
  std::printf("small receiver: max|P|=%.6g M=%.6g g=%.6g old-offset=%.6g new-offset=%.6g Ng.L=%.6g\n", (double)maxP,
              (double)M, (double)g, (double)oldOffset, (double)newOffset, (double)Ng.dot(towardLight));

  {
    auto builder = gman::WorldBuilder();
    builder.add(std::move(receiver));
    builder.add(squareAt(maxP + g, 1.0f));
    auto bvh = GMANRayBVH();
    const auto world = std::move(builder).freeze();
    bvh.build(world);
    const auto occluder = GMANRayOccluder(bvh);
    const auto result = occluder.transmission(light, hitPoint, towardLight, Ng, RI_INFINITY, magnitude);
    check(isBlack(result), "small receiver: transmission returns black at the contact gap");
  }
  {
    auto alone = sphereAt(maxP, 0.0f);
    auto builder = gman::WorldBuilder();
    builder.add(std::move(alone));
    auto bvh = GMANRayBVH();
    const auto world = std::move(builder).freeze();
    bvh.build(world);
    const auto occluder = GMANRayOccluder(bvh);
    const auto result = occluder.transmission(light, hitPoint, towardLight, Ng, RI_INFINITY, magnitude);
    check(isWhite(result), "small receiver: with no blocker, the same point returns white");
  }
  {
    auto alone = sphereAt(maxP, 0.0f);
    auto builder = gman::WorldBuilder();
    builder.add(std::move(alone));
    builder.add(squareAt(maxP + 4.0f * kCeiling * maxP, 1.0f));
    auto bvh = GMANRayBVH();
    const auto world = std::move(builder).freeze();
    bvh.build(world);
    const auto occluder = GMANRayOccluder(bvh);
    const auto result = occluder.transmission(light, hitPoint, towardLight, Ng, RI_INFINITY, magnitude);
    check(isBlack(result), "small receiver: a blocker at 4*kCeiling*max|P| still transmits black");
  }
}

// The large receiver: M >> max|P|, a sphere of kLargeReceiverRadius placed
// so its own near pole sits at max|P| == 5 (centre (0,0,radius + 5)), M ~
// 2*radius. The radius is 1000 where RtFloat is float and scales with
// 1/epsilon, so kScale*M keeps exceeding g at any width. g ==
// 4*kCeiling*max|P|, the same gap the small receiver's own third check
// uses; Ng.L == 1 comfortably clears Ng.L > g / (kScale*M).
void checkLargeReceiver() {
  const auto radius = kLargeReceiverRadius;
  const auto maxP = 5.0f;
  const auto centreZ = radius + maxP;
  const auto hitPoint = GMANPoint(0.0f, 0.0f, maxP);
  const auto Ng = GMANVector(0.0f, 0.0f, -1.0f); // outward normal at the near pole, facing the camera
  const auto towardLight = GMANVector(0.0f, 0.0f, -1.0f);
  const auto light =
      GMANLight(GMAN_LIGHT_DISTANT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(), GMANVector(0.0f, 0.0f, 1.0f));

  auto receiver = sphereAt(radius, centreZ);
  const auto M = receiver->getBBox().getMax().getZ(); // ~ centreZ + radius, ~2005
  const auto magnitude = std::max(maxP, M);

  const auto g = 4.0f * kCeiling * maxP;
  const auto oldOffset = kCeiling * maxP;
  const auto uncappedOffset = kScale * magnitude;
  const auto newOffset = std::min(oldOffset, uncappedOffset);
  check(uncappedOffset > g, "large receiver setup: without the ceiling, kScale*M would exceed g");
  check(newOffset < g, "large receiver setup: the ceiling keeps the offset under g");

  std::printf("large receiver: max|P|=%.6g M=%.6g g=%.6g offset-without-ceiling=%.6g offset-with-ceiling=%.6g "
              "Ng.L=%.6g\n",
              (double)maxP, (double)M, (double)g, (double)uncappedOffset, (double)newOffset,
              (double)Ng.dot(towardLight));

  auto builder = gman::WorldBuilder();
  builder.add(std::move(receiver));
  builder.add(squareAt(maxP - g, 1.0f));
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  const auto result = occluder.transmission(light, hitPoint, towardLight, Ng, RI_INFINITY, magnitude);
  check(isBlack(result), "large receiver: transmission returns black -- the ceiling keeps its own contact");
}

} // namespace

int main() {
  checkSmallReceiver();
  checkLargeReceiver();

  return checkSummary("the contact gap: a small receiver shadows at a gap the old offset hid, and a large "
                      "receiver's ceiling keeps its own contact");
}
