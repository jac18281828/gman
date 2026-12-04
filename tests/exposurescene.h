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
 * options for both renderers, and a render of one frozen world by each. A
 * test builds its world once and hands it to both, so the two renderers see
 * the same primitives, shader and lights.
 */

#include <vector>

#include "gmanattributes.h"
#include "gmancolor.h"
#include "gmandictionary.h"
#include "gmanframebuffer.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanparameterlist.h"
#include "gmanraytracerenderer.h"
#include "gmanvsperspective.h"
#include "gmanworld.h"
#include "pathtracerscene.h"
#include "ri.h"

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

inline void renderRayTracer(GMANWorld const& world, GMANOptions const& options, GMANFrameBuffer& frameBuffer) {
  auto view = exposureView(frameBuffer.getWidth());
  auto renderer = GMANRaytraceRenderer();
  const auto attributes = GMANAttributes();
  renderer.render(world, &frameBuffer, &view, options, attributes);
}

inline char const* channelName(int c) {
  char const* const names[3] = {"red", "green", "blue"};
  return names[c];
}
