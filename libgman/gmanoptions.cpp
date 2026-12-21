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

RtInt toRtInt(RtFloat value) {
  constexpr RtFloat kLargest = 0x1.fffffep30f;
  constexpr RtFloat kSmallest = -0x1p31f;
  if (std::isnan(value)) {
    return 0;
  }
  return static_cast<RtInt>(GMANClamp<RtFloat>(value, kSmallest, kLargest));
}

RtInt toRoundedRtInt(RtFloat value) { return toRtInt(std::round(value)); }

} // namespace

GMANOptions::OutputDefaults GMANOptions::outputDefaults = {GMANDisplayXRES, GMANDisplayYRES, GMANDisplayPAR};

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

  setCropWindow(DefaultCropWindowXMIN, DefaultCropWindowXMAX, DefaultCropWindowYMIN, DefaultCropWindowYMAX);

  projection.name = RI_ORTHOGRAPHIC;

  clipping.nearDist = DefaultClippingNear;
  clipping.farDist = DefaultClippingFar;

  depthOfField.fstop = DefaultFStop;

  shutter.min = DefaultShutterOpen;
  shutter.max = DefaultShutterClose;

  // **** DISPLAY OPTIONS ****
  pixelSamples.xsamples = DefaultPixelSamplesX;
  pixelSamples.ysamples = DefaultPixelSamplesY;

  pixelFilter.filterfunc = DefaultFilterFunc;
  pixelFilter.xwidth = DefaultFilterXWidth;
  pixelFilter.ywidth = DefaultFilterYWidth;

  exposure.gain = DefaultGain;
  exposure.gamma = DefaultGamma;

  colorQuantize.one = DefaultColorQuantizerOne;
  colorQuantize.min = DefaultColorQuantizerMin;
  colorQuantize.max = DefaultColorQuantizerMax;
  colorQuantize.ditheramplitude = DefaultColorQuantizerDA;

  depthQuantize.one = DefaultDepthQuantizerOne;

  // **** ADDITIONAL OPTIONS ****
  hider.type = RI_HIDDEN;
  relativeDetail = DefaultRelativeDetail;

  background = DefaultBGColor;
  screenWindowSet = false;
};

// imagerModule is a shared_ptr: it releases its own reference when this
// GMANOptions is destroyed, deleting the underlying GMANLoadableShader
// only when no other owner remains.
GMANOptions::~GMANOptions() = default;

// ******* ******* CAMERA OPTIONS ******* *******
RtVoid GMANOptions::setFormat(RtInt xres, RtInt yres, RtFloat aspect) {
  format.xres = xres;
  format.yres = yres;
  format.pixelAspectRatio = aspect;
}
const GMANOptions::FormatStruct GMANOptions::getFormat() const {
  if (format.xres > 0 && format.pixelAspectRatio > 0)
    return format;

  auto f = format;
  auto const& d = getOutputDefaults();

  if (format.xres <= 0) {
    f.xres = d.xres;
    f.yres = d.yres;
  }
  if (format.pixelAspectRatio <= 0) {
    f.pixelAspectRatio = d.par;
  }
  return f;
}

RtVoid GMANOptions::setFrameAspectRatio(RtFloat ar) { frameAspectRatio = ar; }

RtFloat GMANOptions::getFrameAspectRatio() const {
  if (frameAspectRatio == -1) {
    auto f = getFormat();
    return f.xres * f.pixelAspectRatio / f.yres;
  } else {
    return frameAspectRatio;
  }
}

RtVoid GMANOptions::setScreenWindow(RtFloat left, RtFloat right, RtFloat bottom, RtFloat top) {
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

const GMANOptions::RasterInfo GMANOptions::getRasterInfo() const {
  RasterInfo ri;
  const auto f = getFormat();
  const auto farDist = getFrameAspectRatio();
  if (frameAspectRatio == -1 && !std::isnan(f.pixelAspectRatio)) {
    ri.xres = f.xres;
    ri.yres = f.yres;
  } else if (farDist >= 1) {
    ri.xres = toRoundedRtInt(f.yres * farDist / f.pixelAspectRatio);
    ri.yres = f.yres;
  } else {
    ri.xres = f.xres;
    ri.yres = toRoundedRtInt(f.xres * f.pixelAspectRatio / farDist);
  }
  ri.rxmin = toRtInt(ceil(f.xres * cropWindow.xmin));
  ri.rxmax = toRtInt(ceil(f.xres * cropWindow.xmax - 1));
  ri.rymin = toRtInt(ceil(f.yres * cropWindow.ymin));
  ri.rymax = toRtInt(ceil(f.yres * cropWindow.ymax - 1));
  return ri;
}

RtVoid GMANOptions::setCropWindow(RtFloat xmin, RtFloat xmax, RtFloat ymin, RtFloat ymax) {
  cropWindow.xmin = GMANClamp<RtFloat>(xmin, 0.0, 1.0);
  cropWindow.xmax = GMANClamp<RtFloat>(xmax, 0.0, 1.0);
  cropWindow.ymin = GMANClamp<RtFloat>(ymin, 0.0, 1.0);
  cropWindow.ymax = GMANClamp<RtFloat>(ymax, 0.0, 1.0);
}

RtVoid GMANOptions::setProjection(std::string n, GMANParameterList& p) {
  projection.name = n;
  projection.pl = p;
}

RtVoid GMANOptions::setClipping(RtFloat n, RtFloat f) {
  clipping.nearDist = n;
  clipping.farDist = f;
}

RtVoid GMANOptions::setDepthOfField(RtFloat fs, RtFloat flength, RtFloat fdistance) {
  depthOfField.fstop = fs;
  depthOfField.focallength = flength;
  depthOfField.focaldistance = fdistance;
}

RtVoid GMANOptions::setShutter(RtFloat mn, RtFloat mx) {
  shutter.min = mn;
  shutter.max = mx;
}

RtVoid GMANOptions::setCameraToWorld(GMANMatrix4 const& m) { cameraToWorld = m; }

GMANMatrix4 const& GMANOptions::getCameraToWorld() const { return cameraToWorld; }

void GMANOptions::setCoordinateSystems(std::shared_ptr<gman::CoordinateSystems const> systems) {
  coordinateSystems = std::move(systems);
}

std::shared_ptr<gman::CoordinateSystems const> const& GMANOptions::getCoordinateSystems() const {
  return coordinateSystems;
}

// ******* ******* DISPLAY OPTIONS ******* *******
RtVoid GMANOptions::setPixelVariance(RtFloat var) { pixelVariance = var; }

RtVoid GMANOptions::setPixelSamples(RtFloat xsamples, RtFloat ysamples) {
  pixelSamples.xsamples = GMANClamp<RtFloat>(GMANRound(xsamples), 1.0, gman::kMaxPixelSamples);
  pixelSamples.ysamples = GMANClamp<RtFloat>(GMANRound(ysamples), 1.0, gman::kMaxPixelSamples);
}

RtVoid GMANOptions::setPixelFilter(RtFilterFunc ff, RtFloat xw, RtFloat yw) {
  pixelFilter.filterfunc = ff;
  pixelFilter.xwidth = xw;
  pixelFilter.ywidth = yw;
}

RtVoid GMANOptions::setExposure(RtFloat gn, RtFloat gmm) {
  exposure.gain = gn;
  exposure.gamma = gmm;
}

void GMANOptions::setImager(std::string name, GMANParameterList const& pl, gman::TextureRegistry& textures) {
  bindLoadableShader(imagerModule, imager, "Imager", name, pl, textures, GMANShader::IMAGER,
                     &GMANLoadableShader::getImager);
}

RtVoid GMANOptions::setColorQuantize(RtInt o, RtInt mn, RtInt mx, RtFloat da) {
  colorQuantize.one = o;
  colorQuantize.min = mn;
  colorQuantize.max = mx;
  colorQuantize.ditheramplitude = da;
  colorQuantizeSet = true;
}

RtVoid GMANOptions::setDepthQuantize(RtInt o, RtInt mn, RtInt mx, RtFloat da) {
  depthQuantize.one = o;
  depthQuantize.min = mn;
  depthQuantize.max = mx;
  depthQuantize.ditheramplitude = da;
}

RtVoid GMANOptions::setDisplay(std::string nm, std::string tp, std::string md, GMANParameterList& p) {
  display.name = nm;
  display.type = tp;
  display.mode = md;
  display.pl = p;
}

// ******* ******* ADDITIONAL OPTIONS ******* *******
RtVoid GMANOptions::setHider(std::string nm, GMANParameterList& p) {
  hider.type = nm;
  hider.pl = p;
}

RtVoid GMANOptions::setColorSamples(RtInt nb, RtFloat* nr, RtFloat* rn) {
  auto cs = GMANColorSamples(nb, nr, rn);
  colorSamples = cs;
}

RtVoid GMANOptions::setRelativeDetail(RtFloat rd) { relativeDetail = rd; }

RtVoid GMANOptions::setIndirectPass(std::string const& name) { indirectPass = name; }

RtVoid GMANOptions::setRadiosityElementSize(RtFloat size) { radiosityElementSize = size; }

RtVoid GMANOptions::setPathtracerSamples(RtInt samples) { pathtracerSamples = samples; }

RtVoid GMANOptions::setNamedOption(std::string const& option, std::string const& parameter, NamedOptionValue value) {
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
