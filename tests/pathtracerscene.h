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
 * The path tracer's own test floor scene, shared by the integrator tests
 * that render it: a square Polygon at y = kFloorY spanning x in
 * [kFloorXMin, kFloorXMax] and z in [kFloorZMin, kFloorZMax], with a
 * double-precision plane intersection and a measured-pixel test to match.
 * Also the shipped-shader loader every integrator test uses in place of a
 * hand-written closure, and the direct-lighting tests' own render, analytic
 * expectation and residual check against it.
 */

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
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
#include "gmanray.h"
#include "gmanraypolygon.h"
#include "gmansurfaceshader.h"
#include "gmantexture.h"
#include "gmanvector.h"
#include "gmanvsperspective.h"
#include "gmanworld.h"
#include "ri.h"
#include "samplingstats.h"

inline constexpr RtFloat kFloorXMin = -8.0f;
inline constexpr RtFloat kFloorXMax = 8.0f;
inline constexpr RtFloat kFloorY = -4.0f;
inline constexpr RtFloat kFloorZMin = 1.0f;
inline constexpr RtFloat kFloorZMax = 17.0f;

// The ray tracer's own polygon intersection carries its own float
// tolerance, so a corner within kEdgeMargin of the true boundary can miss
// where this test's own double-precision plane intersection says it
// should hit.
inline constexpr double kEdgeMargin = 1.0;

inline constexpr RtInt kDirectResolution = 81;

inline GMANOptions::ScreenWindowStruct squareScreenWindow() {
  auto sw = GMANOptions::ScreenWindowStruct();
  sw.left = -1.0f;
  sw.right = 1.0f;
  sw.bottom = -1.0f;
  sw.top = 1.0f;
  return sw;
}

inline gman::Owned<GMANRayPolygon> buildFloor() {
  const auto verts =
      std::vector<GMANPoint>{GMANPoint(kFloorXMin, kFloorY, kFloorZMin), GMANPoint(kFloorXMin, kFloorY, kFloorZMax),
                             GMANPoint(kFloorXMax, kFloorY, kFloorZMax), GMANPoint(kFloorXMax, kFloorY, kFloorZMin)};
  return gman::make<GMANRayPolygon>(verts, GMANParameterList());
}

// The ray-plane intersection with y = kFloorY, in double; false when the
// ray is parallel to the floor or the plane lies behind its origin.
inline bool intersectFloorPlane(GMANRay const& ray, double& outX, double& outZ) {
  const auto oy = (double)ray.getOrigin().getY();
  const auto dy = (double)ray.getDirection().getY();
  if (dy == 0.0) {
    return false;
  }
  const auto t = ((double)kFloorY - oy) / dy;
  if (!(t > 0.0)) {
    return false;
  }
  outX = (double)ray.getOrigin().getX() + t * (double)ray.getDirection().getX();
  outZ = (double)ray.getOrigin().getZ() + t * (double)ray.getDirection().getZ();
  return true;
}

inline bool withinFloor(double x, double z, double margin) {
  return x >= (double)kFloorXMin + margin && x <= (double)kFloorXMax - margin && z >= (double)kFloorZMin + margin &&
         z <= (double)kFloorZMax - margin;
}

// A pixel is measured when its cell's four corner rays all hit the floor,
// clear of its edge by kEdgeMargin.
inline bool pixelMeasured(gman::VSPerspective& viewingSys, int px, int py) {
  for (auto dy = 0; dy <= 1; ++dy) {
    for (auto dx = 0; dx <= 1; ++dx) {
      const auto corner = viewingSys.cameraRay((RtFloat)(px + dx), (RtFloat)(py + dy));
      double x, z;
      if (!intersectFloorPlane(corner, x, z) || !withinFloor(x, z, kEdgeMargin)) {
        return false;
      }
    }
  }
  return true;
}

inline double channel(GMANColor const& c, int i) {
  if (i == 0) {
    return c.getRed();
  }
  return i == 1 ? c.getGreen() : c.getBlue();
}

inline double channel(GMANAlpha const& a, int i) {
  if (i == 0) {
    return a.getRed();
  }
  return i == 1 ? a.getGreen() : a.getBlue();
}

// Loads a shipped shader plugin by its RIB token, as Surface "name" would;
// the returned shader outlives the GMANAttributes that loaded it, since
// getSurface's shared_ptr aliases the plugin module itself.
inline std::shared_ptr<GMANSurfaceShader const> loadShader(std::string const& name, GMANParameterList const& params) {
  auto attributes = GMANAttributes();
  auto textures = gman::TextureRegistry();
  attributes.setSurface(name, params, textures);
  return attributes.getSurface(0.0);
}

// Surface "matte" "float Kd" [kd]'s own parameter list.
inline GMANParameterList matteParams(RtFloat kd) {
  static GMANDictionary dictionary;
  RtToken tokens[1] = {RI_KD};
  RtPointer parms[1] = {&kd};
  return GMANParameterList(dictionary, 1, tokens, parms);
}

// The mean, over a 16 x 16 midpoint grid of pixel (px, py)'s cell, of the
// analytic radiance summed over lights: rho * Cl(p) * |N . L|, Cl and L
// from GMANLight::sample, N = (0, 1, 0), rho = 0.5 (Kd 1, Cs 0.5).
inline GMANColor analyticExpected(gman::VSPerspective& viewingSys, int px, int py,
                                  std::vector<GMANLight const*> const& lights) {
  constexpr int kMidGrid = 16;
  constexpr RtFloat kReflectance = 0.5f;
  double sum[3] = {0.0, 0.0, 0.0};
  for (auto sy = 0; sy < kMidGrid; ++sy) {
    for (auto sx = 0; sx < kMidGrid; ++sx) {
      const auto rx = (RtFloat)px + ((RtFloat)sx + 0.5f) / (RtFloat)kMidGrid;
      const auto ry = (RtFloat)py + ((RtFloat)sy + 0.5f) / (RtFloat)kMidGrid;
      const auto ray = viewingSys.cameraRay(rx, ry);
      double x, z;
      if (!intersectFloorPlane(ray, x, z)) {
        continue;
      }
      const auto p = GMANPoint((RtFloat)x, kFloorY, (RtFloat)z);
      for (GMANLight const* light : lights) {
        auto l = GMANVector();
        auto cl = GMANColor();
        light->sample(p, l, cl);
        l = gman::normalized(l).value_or(l);
        const auto cosTheta = std::fabs((double)l.getY());
        sum[0] += (double)kReflectance * (double)cl.getRed() * cosTheta;
        sum[1] += (double)kReflectance * (double)cl.getGreen() * cosTheta;
        sum[2] += (double)kReflectance * (double)cl.getBlue() * cosTheta;
      }
    }
  }
  const auto n = (double)(kMidGrid * kMidGrid);
  return GMANColor((RtFloat)(sum[0] / n), (RtFloat)(sum[1] / n), (RtFloat)(sum[2] / n));
}

// Renders the floor, Kd 1 and Cs 0.5 so rho = 0.5, lit by lights, at
// resolution x resolution and N = 64, and reports each measured pixel's
// residual (pixel - expected) per channel, plus the count measured.
inline void renderAndCollectResiduals(std::vector<GMANLight const*> const& lights, RtInt resolution,
                                      std::vector<double> residuals[3], std::vector<double> expectedByChannel[3],
                                      std::size_t& measuredCount, std::size_t& droppedCount) {
  constexpr RtFloat kReflectance = 0.5f;
  constexpr RtInt kSamples = 64;

  auto options = GMANOptions();
  options.setFormat(resolution, resolution, 1.0f);
  options.setPixelSamples(1.0f, 1.0f);
  options.setPixelFilter(RiBoxFilter, 1.0f, 1.0f);
  options.setPathtracerSamples(kSamples);

  const auto identity = GMANMatrix4();
  auto viewingSys = gman::VSPerspective(resolution, resolution, squareScreenWindow(), identity, 90.0f, 0.5f, 50.0f);

  auto renderer = GMANPathtraceRenderer();
  auto builder = gman::WorldBuilder();
  auto floor = buildFloor();
  auto appearance = gman::Appearance();
  appearance.shader = loadShader("matte", matteParams(1.0f));
  appearance.Cs = GMANColor(kReflectance, kReflectance, kReflectance);
  appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  appearance.lights = lights;
  floor->setAppearance(appearance);
  builder.add(std::move(floor));

  auto frameBuffer = GMANFrameBuffer(resolution, resolution, options.getBackground());
  const auto attr = GMANAttributes();
  const auto world = std::move(builder).freeze();
  renderer.render(world, &frameBuffer, &viewingSys, options, attr);
  droppedCount = renderer.droppedPathCount();

  measuredCount = 0;
  for (auto py = 0; py < resolution; ++py) {
    for (auto px = 0; px < resolution; ++px) {
      if (!pixelMeasured(viewingSys, px, py)) {
        continue;
      }
      ++measuredCount;
      const auto expected = analyticExpected(viewingSys, px, py, lights);
      const auto actual = frameBuffer.getPixel(px, py);
      for (auto c = 0; c < 3; ++c) {
        residuals[c].push_back(channel(actual, c) - channel(expected, c));
        expectedByChannel[c].push_back(channel(expected, c));
      }
    }
  }
}

// Prints and asserts each channel's residual mean against relativeFloor
// times the expected mean's own magnitude, within 5 sigma of 0.
inline void checkResiduals(std::vector<double> residuals[3], std::vector<double> expectedByChannel[3],
                           double relativeFloor, std::string const& label) {
  char const* const channelName[3] = {"red", "green", "blue"};
  for (auto c = 0; c < 3; ++c) {
    const auto residualStat = meanStderr(residuals[c]);
    const auto expectedStat = meanStderr(expectedByChannel[c]);
    const auto floorAbs = relativeFloor * std::fabs(expectedStat.mean);
    std::printf("%s %s: residual mean %.6f (%.3f sigma), expected mean %.6f\n", label.c_str(), channelName[c],
                residualStat.mean,
                residualStat.stderrOfMean > 0.0 ? residualStat.mean / residualStat.stderrOfMean : 0.0,
                expectedStat.mean);
    checkNear(residualStat.mean, 0.0, residualStat.stderrOfMean, floorAbs,
              label + ": the " + channelName[c] + " channel's residual mean is within 5 sigma of 0");
  }
}
