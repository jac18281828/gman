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

#pragma once

/*
 * The shadow-walk tests' own scene, shared by pathtracershadow_test.cpp and
 * pathtracershadowcap_test.cpp: the floor scene under one distant light,
 * a rectangular blocker above it, and the shadowed-pixel test that finds
 * the blocker's own shadow on the floor.
 */

#include <algorithm>
#include <cstddef>
#include <memory>
#include <utility>
#include <vector>

#include "gmanattributes.h"
#include "gmanframebuffer.h"
#include "gmanlightsourcemgr.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpathtracerenderer.h"
#include "gmanpoint.h"
#include "gmanraypolygon.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "gmanvsperspective.h"
#include "gmanworld.h"
#include "pathtracerscene.h"
#include "ri.h"

inline constexpr int kRes = 61;
inline constexpr RtFloat kReflectance = 0.5f; // Kd = 1, Cs = 0.5
inline constexpr int kSamples = 4;

inline constexpr RtFloat kLightIntensity = 0.8f;
inline constexpr double kExpectedLit = 0.4; // rho * I, cos(theta) = 1

inline constexpr RtFloat kBlockerY = 12.0f;
inline constexpr RtFloat kBlockerXMin = -2.0f;
inline constexpr RtFloat kBlockerXMax = 2.0f;
inline constexpr RtFloat kBlockerZMin = 5.0f;
inline constexpr RtFloat kBlockerZMax = 9.0f;

inline constexpr RtFloat kShadowedXMin = -1.8f;
inline constexpr RtFloat kShadowedXMax = 1.8f;
inline constexpr RtFloat kShadowedZMin = 5.2f;
inline constexpr RtFloat kShadowedZMax = 8.8f;
inline constexpr std::size_t kMinShadowedPixels = 100;

inline bool withinRect(double x, double z, double xmin, double xmax, double zmin, double zmax, double margin) {
  return x >= xmin + margin && x <= xmax - margin && z >= zmin + margin && z <= zmax - margin;
}

inline bool pixelWithin(gman::VSPerspective& viewingSys, int px, int py, double xmin, double xmax, double zmin,
                        double zmax, double margin) {
  if (!pixelMeasured(viewingSys, px, py)) {
    return false;
  }
  for (auto dy = 0; dy <= 1; ++dy) {
    for (auto dx = 0; dx <= 1; ++dx) {
      const auto corner = viewingSys.cameraRay(static_cast<gman::Real>(px + dx), static_cast<gman::Real>(py + dy));
      auto x = 0.0;
      auto z = 0.0;
      if (!intersectFloorPlane(corner, x, z) || !withinRect(x, z, xmin, xmax, zmin, zmax, margin)) {
        return false;
      }
    }
  }
  return true;
}

// A shadowed pixel: measured, and its four corner hits lie within the
// shadowed rectangle, clear of its own edge.
inline bool pixelShadowed(gman::VSPerspective& viewingSys, int px, int py) {
  return pixelWithin(viewingSys, px, py, kShadowedXMin, kShadowedXMax, kShadowedZMin, kShadowedZMax, 0.05);
}

// The blocker rectangle at height y, reversed winding for the pane's far
// face.
inline std::vector<GMANPoint> rectAt(RtFloat y, bool reversedWinding = false) {
  auto verts =
      std::vector<GMANPoint>{GMANPoint(kBlockerXMin, y, kBlockerZMin), GMANPoint(kBlockerXMin, y, kBlockerZMax),
                             GMANPoint(kBlockerXMax, y, kBlockerZMax), GMANPoint(kBlockerXMax, y, kBlockerZMin)};
  if (reversedWinding) {
    std::reverse(verts.begin(), verts.end());
  }
  return verts;
}

// Renders the floor under one distant light, with blockerAppearances added
// above it at blockerVerts, once; the caller selects whichever pixel sets
// it needs from the result.
inline void renderScene(std::vector<gman::Appearance> const& blockerAppearances,
                        std::vector<std::vector<GMANPoint>> const& blockerVerts,
                        std::unique_ptr<GMANFrameBuffer>& frameBufferOut,
                        std::unique_ptr<gman::VSPerspective>& viewingSysOut, std::size_t& droppedOut,
                        gman::Owned<GMANRayPolygon> floor = buildFloor(),
                        GMANVector const& lightDirection = GMANVector(0.0f, -1.0f, 0.0f)) {
  auto options = GMANOptions();
  options.setFormat(kRes, kRes, 1.0f);
  options.setPixelSamples(1.0f, 1.0f);
  options.setPixelFilter(RiBoxFilter, 1.0f, 1.0f);
  options.setPathtracerSamples(kSamples);

  const auto identity = GMANMatrix4();
  viewingSysOut.reset(new gman::VSPerspective(kRes, kRes, squareScreenWindow(), identity, 90.0f, 0.5f, 50.0f));

  const auto light = GMANLight(GMAN_LIGHT_DISTANT, GMANColor(kLightIntensity, kLightIntensity, kLightIntensity),
                               GMANPoint(), lightDirection);

  auto renderer = GMANPathtraceRenderer();
  auto builder = gman::WorldBuilder();
  auto floorAppearance = gman::Appearance();
  floorAppearance.shader = loadShader("matte", matteParams(1.0f));
  floorAppearance.Cs = GMANColor(kReflectance, kReflectance, kReflectance);
  floorAppearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  floorAppearance.lights = {&light};
  floor->setAppearance(floorAppearance);
  builder.add(std::move(floor));

  for (auto i = std::size_t{0}; i < blockerVerts.size(); ++i) {
    auto blocker = gman::make<GMANRayPolygon>(blockerVerts[i], GMANParameterList());
    auto appearance = blockerAppearances[i];
    appearance.lights = {&light};
    blocker->setAppearance(appearance);
    builder.add(std::move(blocker));
  }

  frameBufferOut.reset(new GMANFrameBuffer(kRes, kRes, options.getBackground()));
  const auto attr = GMANAttributes();
  const auto world = std::move(builder).freeze();
  renderer.render(world, frameBufferOut.get(), viewingSysOut.get(), options, attr);
  droppedOut = renderer.droppedPathCount();
}
