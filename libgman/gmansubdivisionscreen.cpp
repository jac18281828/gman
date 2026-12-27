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

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <span>

#include "gmanreal.h"
#include "gmansubdivision.h"
#include "gmansubdivisionscreen.h"
#include "gmanvector.h"
#include "gmanviewingsysteminputs.h"

namespace gman {

namespace {

constexpr auto kRadiansPerDegree = std::numbers::pi_v<Real> / 180;
constexpr auto kHalfPixel = Real{0.5};
// The share of the length on screen that may lie in coarse edges, 1 less the 99% that must not.
constexpr auto kCoarseShare = Real{0.01};
// An edge's error within this many epsilons of Real times its distance is rounding.
constexpr auto kRoundingEpsilons = Real{4};

Real pixelsAcross(int resolution, Real extent) { return static_cast<Real>(resolution) / std::abs(extent); }

bool isCoarse(SubdivisionArc const& arc, Real pixelsPerUnit) {
  auto const chordMiddle = (arc.start + arc.end) * Real{0.5};
  auto const error = magnitude(arc.middle - chordMiddle);
  auto const rounding = kRoundingEpsilons * std::numeric_limits<Real>::epsilon() * magnitude(arc.middle);
  return error * pixelsPerUnit > kHalfPixel && error > rounding;
}

} // namespace

PixelScale::PixelScale(ViewingSystemInputs const& camera) : perspective(camera.projectionName != "orthographic") {
  auto const width = camera.screenWindow.right - camera.screenWindow.left;
  auto const height = camera.screenWindow.top - camera.screenWindow.bottom;
  if (width == 0 || height == 0) {
    return;
  }
  auto const finer = std::max(pixelsAcross(camera.xres, width), pixelsAcross(camera.yres, height));
  auto const halfFov = camera.fov * kRadiansPerDegree / 2;
  atUnitDistance = perspective ? finer / std::abs(std::tan(halfFov)) : finer;
}

Real PixelScale::pixelsPerUnit(Real distance) const { return perspective ? atUnitDistance / distance : atUnitDistance; }

bool isSmoothOnScreen(std::span<SubdivisionArc const> arcs, PixelScale const& scale) {
  auto total = Real{0};
  auto coarse = Real{0};
  for (auto const& arc : arcs) {
    auto const length = magnitude(arc.end - arc.start);
    if (length == 0) {
      continue;
    }
    auto const distance = std::max(magnitude(arc.middle), length);
    auto const pixelsPerUnit = scale.pixelsPerUnit(distance);
    auto const onScreen = length * pixelsPerUnit;
    total += onScreen;
    if (isCoarse(arc, pixelsPerUnit)) {
      coarse += onScreen;
    }
  }
  // A NaN compares false: it reads as smooth, which ends a caller's search.
  return !(coarse > kCoarseShare * total);
}

} // namespace gman
