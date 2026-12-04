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
 * The helpers the exposure tests share, which hold the ray tracer and the
 * path tracer to one radiance: a matte shader with Ka and Kd, one set of
 * options for both renderers, and a render of one frozen world by each. The
 * ambient and bounce tests hand one frozen world to both renderers, so they
 * see the same primitives, shader and lights; the direct test's path tracer
 * renders the floor of pathtracerscene.h instead.
 *
 * Also the ambient sphere both ambient tests read: a sphere of reflectance
 * 0.5 seen from outside, lit by one ambientlight of radiance 0.8.
 */

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <format>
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
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpathtracerenderer.h"
#include "gmanpoint.h"
#include "gmanraysphere.h"
#include "gmanraytracerenderer.h"
#include "gmansurfaceshader.h"
#include "gmantransform.h"
#include "gmanvector.h"
#include "gmanvsperspective.h"
#include "gmanworld.h"
#include "maketransform.h"
#include "pathtracerscene.h"
#include "ri.h"
#include "samplingstats.h"

inline constexpr RtFloat kExposureFov = 90.0f;
inline constexpr RtFloat kExposureNear = 0.5f;
inline constexpr RtFloat kExposureFar = 50.0f;
inline constexpr double kFloatTolerance = 1e-5;

// Surface "matte" "float Ka" [ka] "float Kd" [kd]'s own parameter list.
inline GMANParameterList matteParams(RtFloat ka, RtFloat kd) {
  static GMANDictionary dictionary;
  RtToken tokens[2] = {RI_KA, RI_KD};
  RtPointer parms[2] = {&ka, &kd};
  return GMANParameterList(dictionary, 2, tokens, parms);
}

// A frame of resolution x resolution pixels, axisSamples x axisSamples
// samples each under the 1 x 1 box filter, so every sample falls in exactly
// one pixel and a pixel is the plain mean of its own samples. pathSamples is
// the path tracer's paths per sample.
inline GMANOptions exposureOptions(RtInt resolution, RtInt axisSamples, RtInt pathSamples) {
  auto options = GMANOptions();
  options.setFormat(resolution, resolution, 1.0f);
  options.setPixelSamples(static_cast<RtFloat>(axisSamples), static_cast<RtFloat>(axisSamples));
  options.setPixelFilter(RiBoxFilter, 1.0f, 1.0f);
  options.setPathtracerSamples(pathSamples);
  return options;
}

inline gman::VSPerspective exposureView(RtInt resolution) {
  const auto identity = GMANMatrix4();
  return gman::VSPerspective(resolution, resolution, squareScreenWindow(), identity, kExposureFov, kExposureNear,
                             kExposureFar);
}

// A fully opaque matte appearance of reflectance cs, lit by lights.
inline gman::Appearance matteAppearance(RtFloat ka, RtFloat kd, RtFloat cs,
                                        std::vector<GMANLight const*> const& lights) {
  auto appearance = gman::Appearance();
  appearance.shader = loadShader("matte", matteParams(ka, kd));
  appearance.Cs = GMANColor(cs, cs, cs);
  appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  appearance.lights = lights;
  return appearance;
}

// A sphere of the given radius centred on the view axis at depth z.
inline gman::Owned<GMANRaySphere> sphereOnAxis(RtFloat radius, RtFloat z) {
  auto place = GMANMatrix4();
  place = place * gman::trans<RtFloat>(0.0f, 0.0f, z);
  const auto transform = makeTransform(place);
  return gman::make<GMANRaySphere>(radius, -radius, radius, 360.0f, GMANParameterList(), transform);
}

inline void renderRayTracer(GMANWorld const& world, GMANOptions const& options, GMANFrameBuffer& frameBuffer) {
  auto view = exposureView(frameBuffer.getWidth());
  auto renderer = GMANRaytraceRenderer();
  const auto attributes = GMANAttributes();
  renderer.render(world, &frameBuffer, &view, options, attributes);
}

inline std::size_t renderPathTracer(GMANWorld const& world, GMANOptions const& options, GMANFrameBuffer& frameBuffer) {
  auto view = exposureView(frameBuffer.getWidth());
  auto renderer = GMANPathtraceRenderer();
  const auto attributes = GMANAttributes();
  renderer.render(world, &frameBuffer, &view, options, attributes);
  return renderer.droppedPathCount();
}

inline bool fullyCovered(GMANFrameBuffer const& frameBuffer, int x, int y) {
  const auto alpha = frameBuffer.getAlpha(x, y);
  return alpha.getRed() == 1.0f && alpha.getGreen() == 1.0f && alpha.getBlue() == 1.0f;
}

inline char const* channelName(int c) {
  char const* const names[3] = {"red", "green", "blue"};
  return names[c];
}

// The largest |v - expected| / |expected| over values.
inline double largestRelativeError(std::vector<double> const& values, double expected) {
  auto largest = 0.0;
  for (auto const value : values) {
    largest = std::fmax(largest, std::fabs(value - expected) / std::fabs(expected));
  }
  return largest;
}

inline constexpr RtInt kAmbientResolution = 96;
inline constexpr RtFloat kAmbientSphereRadius = 2.0f;
inline constexpr RtFloat kAmbientSphereDepth = 5.0f;
inline constexpr RtFloat kAmbientReflectance = 0.5f;
inline constexpr RtFloat kAmbientRadiance = 0.8f;
inline constexpr std::size_t kMinCoveredPixels = 400;

// The ambient sphere under a matte of Ka ka, Kd 1: both renderers read
// Ka * Cs * L on every pixel the sphere covers entirely, the one RenderMan
// Interface answer. Rendering a convex sphere from outside, every ray the
// path tracer scatters escapes to its dome, so its estimate has no variance
// and meets the ray tracer's within float tolerance.
inline void checkAmbientSphere(RtFloat ka, double expected, std::string const& label) {
  const auto light = GMANLight(GMAN_LIGHT_AMBIENT, GMANColor(kAmbientRadiance, kAmbientRadiance, kAmbientRadiance),
                               GMANPoint(), GMANVector());
  auto sphere = sphereOnAxis(kAmbientSphereRadius, kAmbientSphereDepth);
  sphere->setAppearance(matteAppearance(ka, 1.0f, kAmbientReflectance, {&light}));
  auto builder = gman::WorldBuilder();
  builder.add(std::move(sphere));
  const auto world = std::move(builder).freeze();

  const auto options = exposureOptions(kAmbientResolution, 1, 4);
  auto ray = GMANFrameBuffer(kAmbientResolution, kAmbientResolution, options.getBackground());
  auto path = GMANFrameBuffer(kAmbientResolution, kAmbientResolution, options.getBackground());
  renderRayTracer(world, options, ray);
  const auto dropped = renderPathTracer(world, options, path);

  std::vector<double> rayValues[3];
  std::vector<double> pathValues[3];
  for (auto y = 0; y < kAmbientResolution; ++y) {
    for (auto x = 0; x < kAmbientResolution; ++x) {
      if (!fullyCovered(ray, x, y) || !fullyCovered(path, x, y)) {
        continue;
      }
      for (auto c = 0; c < 3; ++c) {
        rayValues[c].push_back(channel(ray.getPixel(x, y), c));
        pathValues[c].push_back(channel(path.getPixel(x, y), c));
      }
    }
  }

  check(dropped == 0, label + ": the path tracer drops no path");
  check(rayValues[0].size() >= kMinCoveredPixels,
        std::format("{}: at least {} pixels are fully covered in both renderers", label, kMinCoveredPixels));
  for (auto c = 0; c < 3; ++c) {
    const auto rayStat = meanStderr(rayValues[c]);
    const auto pathStat = meanStderr(pathValues[c]);
    const auto rayError = largestRelativeError(rayValues[c], expected);
    const auto pathError = largestRelativeError(pathValues[c], expected);
    std::printf("%s %s: expected %.6f; ray mean %.6f (worst pixel error %.3g); path mean %.6f (worst pixel error "
                "%.3g); path/ray %.6f over %zu pixels; bound %.1g\n",
                label.c_str(), channelName(c), expected, rayStat.mean, rayError, pathStat.mean, pathError,
                pathStat.mean / rayStat.mean, rayValues[c].size(), kFloatTolerance);
    check(rayError <= kFloatTolerance,
          label + ": every ray tracer pixel's " + channelName(c) + " channel reads Ka * Cs * L");
    check(pathError <= kFloatTolerance,
          label + ": every path tracer pixel's " + channelName(c) + " channel reads Ka * Cs * L");
  }
}

// A rectangle in the plane z = depth, x in [-halfWidth, halfWidth] and y in
// [yMin, yMax].
inline gman::Owned<GMANRayPolygon> wallAtDepth(RtFloat depth, RtFloat halfWidth, RtFloat yMin, RtFloat yMax) {
  const auto verts = std::vector<GMANPoint>{GMANPoint(-halfWidth, yMin, depth), GMANPoint(-halfWidth, yMax, depth),
                                            GMANPoint(halfWidth, yMax, depth), GMANPoint(halfWidth, yMin, depth)};
  return gman::make<GMANRayPolygon>(verts, GMANParameterList());
}

// An ambientlight of radiance radiance in every channel.
inline GMANLight ambientLight(RtFloat radiance) {
  return GMANLight(GMAN_LIGHT_AMBIENT, GMANColor(radiance, radiance, radiance), GMANPoint(), GMANVector());
}

// A shaded appearance of reflectance cs and opacity os in every channel, lit by lights.
inline gman::Appearance shadedAppearance(std::shared_ptr<GMANSurfaceShader const> const& shader, RtFloat cs, RtFloat os,
                                         std::vector<GMANLight const*> const& lights) {
  auto appearance = gman::Appearance();
  appearance.shader = shader;
  appearance.Cs = GMANColor(cs, cs, cs);
  appearance.Os = GMANColor(os, os, os);
  appearance.lights = lights;
  return appearance;
}

// What the two renderers read at the measured pixels, one vector per channel
// each.
struct Readings {
  std::vector<double> ray[3];
  std::vector<double> path[3];
};

// The pixels of both frame buffers for which measured(x, y) holds.
template <typename Measured>
inline Readings collectReadings(GMANFrameBuffer const& ray, GMANFrameBuffer const& path, Measured const& measured) {
  auto readings = Readings();
  for (auto y = 0; y < ray.getHeight(); ++y) {
    for (auto x = 0; x < ray.getWidth(); ++x) {
      if (!measured(x, y)) {
        continue;
      }
      for (auto c = 0; c < 3; ++c) {
        readings.ray[c].push_back(channel(ray.getPixel(x, y), c));
        readings.path[c].push_back(channel(path.getPixel(x, y), c));
      }
    }
  }
  return readings;
}

// Prints, per channel, the wanted value, each renderer's mean and worst pixel
// error against it, the path tracer's range and its mean over the wanted value; then
// asserts that every pixel of both renderers is within kFloatTolerance of the
// wanted value, which reads `what`.
inline void checkReadings(Readings const& readings, double expected, std::size_t dropped, std::string const& label,
                          std::string const& what) {
  check(dropped == 0, label + ": the path tracer drops no path");
  const auto measured = readings.ray[0].size() >= kMinCoveredPixels;
  check(measured, std::format("{}: at least {} pixels are measured in both renderers", label, kMinCoveredPixels));
  if (!measured) {
    return;
  }
  for (auto c = 0; c < 3; ++c) {
    const auto rayStat = meanStderr(readings.ray[c]);
    const auto pathStat = meanStderr(readings.path[c]);
    const auto rayError = largestRelativeError(readings.ray[c], expected);
    const auto pathError = largestRelativeError(readings.path[c], expected);
    const auto [pathLow, pathHigh] = std::minmax_element(readings.path[c].begin(), readings.path[c].end());
    std::printf("%s %s: wanted %.6f; ray mean %.6f (worst pixel error %.3g); path mean %.6f (worst pixel error "
                "%.3g, range %.6f to %.6f); path/wanted %.6f over %zu pixels; bound %.1g\n",
                label.c_str(), channelName(c), expected, rayStat.mean, rayError, pathStat.mean, pathError, *pathLow,
                *pathHigh, pathStat.mean / expected, readings.ray[c].size(), kFloatTolerance);
    check(rayError <= kFloatTolerance,
          std::format("{}: every ray tracer pixel's {} channel reads {}", label, channelName(c), what));
    check(pathError <= kFloatTolerance,
          std::format("{}: every path tracer pixel's {} channel reads {}", label, channelName(c), what));
  }
}
