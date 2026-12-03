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
 * More transparent layers than gman::kMaxCompositeLayers, spaced widely
 * enough (1 world unit, far past
 * the offset's own hop size at this magnitude) that the walk must find
 * each one in its own iteration rather than clearing several in a single
 * hop. gman::offsetOrigin orients every hop toward the light regardless
 * of which surface's own normal produced it (see gmanrayoccluder.cpp's
 * own comment), so it always advances and two exactly coincident surfaces
 * clear together in one hop instead of re-finding the same point, so they
 * cannot exercise the cap. Twenty separated layers, each
 * attenuating by a fixed factor, forces exactly what the cap is for:
 * bounding a walk's own depth against a pathological stack, not
 * preventing infinite recursion that this offset design does not
 * produce.
 *
 * RI_INFINITY carries the walk past every layer with no interval of its
 * own to run out first, so only the cap can end it early. The capped
 * result must match kMaxCompositeLayers layers' own attenuation, not all
 * twenty's -- the two are far enough apart that either observed value
 * settles which the walk actually crossed.
 */

#include <cmath>
#include <cstdio>
#include <vector>

#include "check.h"
#include "gmanlightsourcemgr.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanrayoccluder.h"
#include "gmanraypolygon.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "ri.h"

namespace {

constexpr int kLayerCount = 20;         // more than gman::kMaxCompositeLayers (16)
constexpr RtFloat kLayerSpacing = 1.0f; // world units; far past the offset's own hop size at this magnitude
constexpr RtFloat kFirstLayerZ = 5.0f;
constexpr RtFloat kOpacity = 0.1f; // low enough that 20 layers still clear kTransmissionCutoff

gman::Owned<GMANRayPolygon> squareAt(RtFloat z) {
  const auto verts = std::vector<GMANPoint>{
      GMANPoint(-10.0f, -10.0f, z),
      GMANPoint(-10.0f, 10.0f, z),
      GMANPoint(10.0f, 10.0f, z),
      GMANPoint(10.0f, -10.0f, z),
  };
  auto polygon = gman::make<GMANRayPolygon>(verts, GMANParameterList());
  auto transparent = gman::Appearance();
  transparent.Os = GMANColor(kOpacity, kOpacity, kOpacity);
  polygon->setAppearance(transparent);
  return polygon;
}

} // namespace

int main() {
  auto builder = gman::WorldBuilder();
  // GMANWorld owns what it holds and deletes it on
  // destruction, so every square is heap-allocated rather than a stack
  // object.
  for (int i = 0; i < kLayerCount; ++i) {
    builder.add(squareAt(kFirstLayerZ + (RtFloat)i * kLayerSpacing));
  }
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);

  auto towardLight = GMANVector(0.0f, 0.0f, 1.0f);
  const auto light =
      GMANLight(GMAN_LIGHT_DISTANT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(), GMANVector(0.0f, 0.0f, -1.0f));

  const auto P = GMANPoint(0.0f, 0.0f, 0.0f);
  const auto Ng = GMANVector(0.0f, 0.0f, -1.0f); // facing the shaded point away from the stack, toward the light
  // P is a free-space point, not on any primitive: surfaceMagnitude 0.0,
  // the header's own contract for that case.
  const auto result = occluder.transmission(light, P, towardLight, Ng, RI_INFINITY, 0.0f);

  const auto cappedPrediction = std::pow(1.0f - kOpacity, (RtFloat)gman::kMaxCompositeLayers);
  const auto allLayersPrediction = std::pow(1.0f - kOpacity, (RtFloat)kLayerCount);
  std::printf("check 7: result=%.6f capped(%d)=%.6f all(%d)=%.6f\n", result.getRed(), gman::kMaxCompositeLayers,
              cappedPrediction, kLayerCount, allLayersPrediction);

  check(std::fabs(result.getRed() - cappedPrediction) <= 1e-4f,
        "check 7: the walk stops at kMaxCompositeLayers, not the stack's own depth");
  check(std::fabs(result.getRed() - allLayersPrediction) > 1e-3f,
        "check 7: the result is not what an uncapped walk through all twenty layers would read");

  return checkSummary("R7's shadow walk: a stack deeper than kMaxCompositeLayers stops at the cap");
}
