/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
 *
 * Author: John Cairns <john@2ad.com>
 */

/* Added display and additional options LJL (2000/07/28) */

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
#include <memory>
#include <string>
#include <utility>

#include "gmancolorsamples.h"
#include "gmancoordinatesystems.h"
#include "gmandefaults.h"
#include "gmanloadableshader.h"
#include "gmanmath.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanparameterlist.h"
#include "gmanpixelsamples.h"
#include "gmanreal.h"
#include "gmanshader.h"
#include "gmantexture.h"
#include "ri.h"

namespace {

// Binds a resolved module and its already-checked typed accessor together:
// on success module owns the loaded shader and typed points into it; on any
// failure both reset to null, so a kind carries a matched pair or none.
template <typename Typed>
void bindLoadableShader(std::shared_ptr<GMANLoadableShader>& module, Typed*& typed, std::string const& requestName,
                        std::string const& name, GMANParameterList const& pl, gman::TextureRegistry& textures,
                        GMANShader::ShaderType expected, Typed* (GMANLoadableShader::*getter)()) {
  auto resolved = gman::resolveLoadableShader(requestName, name, pl, textures, expected);
  if (!resolved) {
    module.reset();
    typed = nullptr;
    return;
  }
  module = std::shared_ptr<GMANLoadableShader>(std::move(resolved));
  typed = (module.get()->*getter)();
}

int toRtInt(gman::Real value) {
  constexpr gman::Real kLargest = 0x1.fffffep30f;
  constexpr gman::Real kSmallest = -0x1p31f;
  if (std::isnan(value)) {
    return 0;
  }
  return static_cast<int>(std::clamp<gman::Real>(value, kSmallest, kLargest));
}

// The raster side that a frame aspect ratio sets, to the nearest pixel: at least one, so an extreme ratio still has an
// image, or 0 for a NaN.
int toFittedSide(gman::Real value) { return toRtInt(std::round(value < 1.0f ? 1.0f : value)); }

gman::Real storedSampleCount(gman::Real requested) {
  if (std::isnan(requested)) {
    return 1.0;
  }
  return std::clamp<gman::Real>(GMANRound(requested), 1.0, gman::kMaxPixelSamples);
}

gman::Real storedCropFraction(gman::Real requested) {
  if (std::isnan(requested)) {
    return 0.0;
  }
  return std::clamp<gman::Real>(requested, 0.0, 1.0);
}

} // namespace

GMANOptions::OutputDefaults GMANOptions::outputDefaults = {kDisplayXRes, kDisplayYRes, kDisplayPar};

/*
 * RenderMan API camera, display and additional options.
 *
 */

GMANOptions::GMANOptions() : imager(nullptr) {
  // **** CAMERA OPTIONS ****
  format.xres = 640;
  format.yres = 480;
  format.pixelAspectRatio = -1;

  frameAspectRatio = -1;

  setCropWindow(kDefaultCropWindowXMin, kDefaultCropWindowXMax, kDefaultCropWindowYMin, kDefaultCropWindowYMax);

  projection.name = RI_ORTHOGRAPHIC;

  clipping.nearDist = kDefaultClippingNear;
  clipping.farDist = kDefaultClippingFar;

  depthOfField.fstop = kDefaultFStop;

  shutter.min = kDefaultShutterOpen;
  shutter.max = kDefaultShutterClose;

  // **** DISPLAY OPTIONS ****
  pixelSamples.xsamples = kDefaultPixelSamplesX;
  pixelSamples.ysamples = kDefaultPixelSamplesY;

  pixelFilter.filterfunc = kDefaultFilterFunc;
  pixelFilter.xwidth = kDefaultFilterXWidth;
  pixelFilter.ywidth = kDefaultFilterYWidth;

  exposure.gain = kDefaultGain;
  exposure.gamma = kDefaultGamma;

  colorQuantize.one = kDefaultColorQuantizerOne;
  colorQuantize.min = kDefaultColorQuantizerMin;
  colorQuantize.max = kDefaultColorQuantizerMax;
  colorQuantize.ditheramplitude = kDefaultColorQuantizerDA;

  depthQuantize.one = kDefaultDepthQuantizerOne;

  // **** ADDITIONAL OPTIONS ****
  hider.type = RI_HIDDEN;
  relativeDetail = kDefaultRelativeDetail;

  background = kDefaultBGColor;
  screenWindowSet = false;
};

// imagerModule is a shared_ptr: it releases its own reference when this
// GMANOptions is destroyed, deleting the underlying GMANLoadableShader
// only when no other owner remains.
GMANOptions::~GMANOptions() = default;

// ******* ******* CAMERA OPTIONS ******* *******
void GMANOptions::setFormat(int xres, int yres, gman::Real aspect) {
  format.xres = xres;
  format.yres = yres;
  format.pixelAspectRatio = aspect;
}
// The Format as set, each nonpositive value replaced by its own default.
const GMANOptions::FormatStruct GMANOptions::getFormat() const {
  const auto& defaults = getOutputDefaults();
  auto f = format;
  if (f.xres <= 0) {
    f.xres = defaults.xres;
  }
  if (f.yres <= 0) {
    f.yres = defaults.yres;
  }
  if (f.pixelAspectRatio <= 0) {
    f.pixelAspectRatio = defaults.par;
  }
  return f;
}

void GMANOptions::setFrameAspectRatio(gman::Real ar) { frameAspectRatio = ar; }

gman::Real GMANOptions::getFrameAspectRatio() const {
  if (frameAspectRatio == -1) {
    auto f = getFormat();
    return f.xres * f.pixelAspectRatio / f.yres;
  } else {
    return frameAspectRatio;
  }
}

void GMANOptions::setScreenWindow(gman::Real left, gman::Real right, gman::Real bottom, gman::Real top) {
  screenWindowSet = true;
  screenWindow.left = left;
  screenWindow.right = right;
  screenWindow.bottom = bottom;
  screenWindow.top = top;
}
const GMANOptions::ScreenWindowStruct GMANOptions::getScreenWindow() const {
  if (screenWindowSet == true) {
    return screenWindow;
  }
  ScreenWindowStruct sw;
  auto farDist = getFrameAspectRatio();
  if (farDist >= 1.0) {
    sw.left = -farDist;
    sw.right = farDist;
    sw.bottom = -1.0;
    sw.top = 1.0;
  } else {
    sw.left = -1.0;
    sw.right = 1.0;
    sw.bottom = -1.0 / farDist;
    sw.top = 1.0 / farDist;
  }
  return sw;
}

// The largest frame of the frame aspect ratio that fits inside the Format, and the crop window's bounds within that
// frame.
const GMANOptions::RasterInfo GMANOptions::getRasterInfo() const {
  RasterInfo ri;
  const auto f = getFormat();
  const auto farDist = getFrameAspectRatio();
  if (frameAspectRatio == -1 && !std::isnan(f.pixelAspectRatio)) {
    ri.xres = f.xres;
    ri.yres = f.yres;
  } else if (farDist < f.xres * f.pixelAspectRatio / f.yres) {
    ri.xres = toFittedSide(f.yres * farDist / f.pixelAspectRatio);
    ri.yres = f.yres;
  } else {
    ri.xres = f.xres;
    ri.yres = toFittedSide(f.xres * f.pixelAspectRatio / farDist);
  }
  ri.rxmin = toRtInt(ceil(ri.xres * cropWindow.xmin));
  ri.rxmax = toRtInt(ceil(ri.xres * cropWindow.xmax - 1));
  ri.rymin = toRtInt(ceil(ri.yres * cropWindow.ymin));
  ri.rymax = toRtInt(ceil(ri.yres * cropWindow.ymax - 1));
  return ri;
}

void GMANOptions::setCropWindow(gman::Real xmin, gman::Real xmax, gman::Real ymin, gman::Real ymax) {
  cropWindow.xmin = storedCropFraction(xmin);
  cropWindow.xmax = storedCropFraction(xmax);
  cropWindow.ymin = storedCropFraction(ymin);
  cropWindow.ymax = storedCropFraction(ymax);
}

void GMANOptions::setProjection(std::string n, GMANParameterList& p) {
  projection.name = n;
  projection.pl = p;
}

void GMANOptions::setClipping(gman::Real n, gman::Real f) {
  clipping.nearDist = n;
  clipping.farDist = f;
}

void GMANOptions::setDepthOfField(gman::Real fs, gman::Real flength, gman::Real fdistance) {
  depthOfField.fstop = fs;
  depthOfField.focallength = flength;
  depthOfField.focaldistance = fdistance;
}

void GMANOptions::setShutter(gman::Real mn, gman::Real mx) {
  shutter.min = mn;
  shutter.max = mx;
}

void GMANOptions::setCameraToWorld(GMANMatrix4 const& m) { cameraToWorld = m; }

GMANMatrix4 const& GMANOptions::getCameraToWorld() const { return cameraToWorld; }

void GMANOptions::setCoordinateSystems(std::shared_ptr<gman::CoordinateSystems const> systems) {
  coordinateSystems = std::move(systems);
}

std::shared_ptr<gman::CoordinateSystems const> const& GMANOptions::getCoordinateSystems() const {
  return coordinateSystems;
}

// ******* ******* DISPLAY OPTIONS ******* *******
void GMANOptions::setPixelVariance(gman::Real var) { pixelVariance = var; }

void GMANOptions::setPixelSamples(gman::Real xsamples, gman::Real ysamples) {
  pixelSamples.xsamples = storedSampleCount(xsamples);
  pixelSamples.ysamples = storedSampleCount(ysamples);
}

void GMANOptions::setPixelFilter(RtFilterFunc ff, gman::Real xw, gman::Real yw) {
  pixelFilter.filterfunc = ff;
  pixelFilter.xwidth = xw;
  pixelFilter.ywidth = yw;
}

void GMANOptions::setExposure(gman::Real gn, gman::Real gmm) {
  exposure.gain = gn;
  exposure.gamma = gmm;
}

void GMANOptions::setImager(std::string name, GMANParameterList const& pl, gman::TextureRegistry& textures) {
  bindLoadableShader(imagerModule, imager, "Imager", name, pl, textures, GMANShader::IMAGER,
                     &GMANLoadableShader::getImager);
}

void GMANOptions::setColorQuantize(int o, int mn, int mx, gman::Real da) {
  colorQuantize.one = o;
  colorQuantize.min = mn;
  colorQuantize.max = mx;
  colorQuantize.ditheramplitude = da;
  colorQuantizeSet = true;
}

void GMANOptions::setDepthQuantize(int o, int mn, int mx, gman::Real da) {
  depthQuantize.one = o;
  depthQuantize.min = mn;
  depthQuantize.max = mx;
  depthQuantize.ditheramplitude = da;
}

void GMANOptions::setDisplay(std::string nm, std::string tp, std::string md, GMANParameterList& p) {
  display.name = nm;
  display.type = tp;
  display.mode = md;
  display.pl = p;
}

// ******* ******* ADDITIONAL OPTIONS ******* *******
void GMANOptions::setHider(std::string nm, GMANParameterList& p) {
  hider.type = nm;
  hider.pl = p;
}

void GMANOptions::setColorSamples(int nb, RtFloat* nr, RtFloat* rn) {
  auto cs = GMANColorSamples(nb, nr, rn);
  colorSamples = cs;
}

void GMANOptions::setRelativeDetail(gman::Real rd) { relativeDetail = rd; }

void GMANOptions::setIndirectPass(std::string const& name) { indirectPass = name; }

void GMANOptions::setRadiosityElementSize(gman::Real size) { radiosityElementSize = size; }

void GMANOptions::setPathtracerSamples(int samples) { pathtracerSamples = samples; }

void GMANOptions::setNamedOption(std::string const& option, std::string const& parameter, NamedOptionValue value) {
  namedOptions[option].insert_or_assign(parameter, std::move(value));
}

GMANOptions::NamedOptionValue const* GMANOptions::getNamedOption(std::string const& option,
                                                                 std::string const& parameter) const {
  const auto byOption = namedOptions.find(option);
  if (byOption == namedOptions.end()) {
    return nullptr;
  }
  const auto byParameter = byOption->second.find(parameter);
  if (byParameter == byOption->second.end()) {
    return nullptr;
  }
  return &byParameter->second;
}

const GMANOptions::OutputDefaults& GMANOptions::getOutputDefaults() const { return outputDefaults; }
