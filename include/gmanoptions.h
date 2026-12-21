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

#pragma once

#include <map>
#include <memory>
#include <string>
#include <variant>
#include <vector>

#include <math.h>

#include "gman/export.h"
#include "gmancolor.h"
#include "gmancolorsamples.h"
#include "gmancoordinatesystems.h"
#include "gmanimagershader.h"
#include "gmanloadableshader.h"
#include "gmanmatrix4.h"
#include "gmanparameterlist.h"
#include "gmanquantize.h"
#include "gmantexture.h"
#include "ri.h"

/*
 * RenderMan API camera, display and additional options.
 *
 */

class GMAN_EXPORT GMANOptions {
public:
  // public types

  struct FormatStruct {
    RtInt xres;
    RtInt yres;
    RtFloat pixelAspectRatio;
  };

  struct ScreenWindowStruct {
    RtFloat left;
    RtFloat right;
    RtFloat bottom;
    RtFloat top;
  };

  struct CropWindowStruct {
    RtFloat xmin;
    RtFloat xmax;
    RtFloat ymin;
    RtFloat ymax;
  };

  struct ProjectionStruct {
    std::string name;
    GMANParameterList pl;
  };

  struct ClippingStruct {
    RtFloat nearDist;
    RtFloat farDist;
  };

  struct DepthOfFieldStruct {
    RtFloat fstop;
    RtFloat focallength;
    RtFloat focaldistance;
  };

  struct ShutterStruct {
    RtFloat min;
    RtFloat max;
  };

  struct PixelSamplesStruct {
    RtFloat xsamples;
    RtFloat ysamples;
  };

  struct PixelFilterStruct {
    RtFilterFunc filterfunc;
    RtFloat xwidth;
    RtFloat ywidth;
  };

  struct ExposureStruct {
    RtFloat gain;
    RtFloat gamma;
  };

  using QuantizeStruct = GMANQuantize;

  struct DisplayStruct {
    std::string name;
    std::string type;
    std::string mode;
    GMANParameterList pl;
  };

  struct HiderStruct {
    std::string type;
    GMANParameterList pl;
  };

  struct RasterInfo {
    RtInt xres;
    RtInt yres;
    RtInt rxmin, rxmax;
    RtInt rymin, rymax;
  };

  struct OutputDefaults {
    RtInt xres;
    RtInt yres;
    RtFloat par;
  };

  // The value of one Option parameter: floats for float, point, vector,
  // normal, color, matrix and hpoint tokens, ints for integer tokens, strings
  // for string tokens. The vector holds the token's declared length.
  using NamedOptionValue = std::variant<std::vector<RtFloat>, std::vector<RtInt>, std::vector<std::string>>;

private:
  /******* CAMERA OPTIONS *******/
  FormatStruct format;
  RtFloat frameAspectRatio;
  ScreenWindowStruct screenWindow;
  CropWindowStruct cropWindow;
  ProjectionStruct projection;
  ClippingStruct clipping;
  DepthOfFieldStruct depthOfField;
  ShutterStruct shutter;

  // World-to-camera's inverse, recorded once at RiWorldBegin (see
  // AGENTS.md, "Handedness and matrix convention"): the shading path's
  // only route to world space. Identity until RiWorldBegin sets it.
  GMANMatrix4 cameraToWorld;

  /******* DISPLAY OPTIONS *******/
  RtFloat pixelVariance = 0;
  PixelSamplesStruct pixelSamples;
  PixelFilterStruct pixelFilter;
  ExposureStruct exposure;
  std::shared_ptr<GMANLoadableShader> imagerModule;
  GMANImagerShader* imager;
  QuantizeStruct colorQuantize;
  QuantizeStruct depthQuantize;
  DisplayStruct display;

  /******* ADDITIONAL OPTIONS *******/
  HiderStruct hider;
  GMANColorSamples colorSamples;
  RtFloat relativeDetail;

  // the background color
  GMANColor background;
  bool screenWindowSet;

  // The pass Option "render" "string indirect" named, appended last so
  // every member above keeps its offset. Empty when unset.
  std::string indirectPass;

  // Option "radiosity" "float elementsize" ["<size>"]'s camera-space
  // length, appended after indirectPass so every member above keeps its
  // offset. 0 when unset.
  RtFloat radiosityElementSize = 0;

  // Option "pathtracer" "integer samples" ["<n>"]'s path count per slot,
  // appended after radiosityElementSize so every member above keeps its
  // offset. The default 2x2 PixelSamples grid then traces 16 paths a
  // pixel.
  RtInt pathtracerSamples = 4;

  std::map<std::string, std::map<std::string, NamedOptionValue>> namedOptions;

  // Whether Quantize "rgba" has run, appended after namedOptions so every
  // member above keeps its offset. False until setColorQuantize runs.
  bool colorQuantizeSet = false;

  std::shared_ptr<gman::CoordinateSystems const> coordinateSystems;

  /* default static data */
  static OutputDefaults outputDefaults;

public:
  GMANOptions();  // default constructor
  ~GMANOptions(); // default destructor

  /******* CAMERA OPTIONS *******/
  RtVoid setFormat(RtInt xres, RtInt yres, RtFloat aspect);
  const FormatStruct getFormat() const;

  RtVoid setFrameAspectRatio(RtFloat ar);
  RtFloat getFrameAspectRatio() const;

  RtVoid setScreenWindow(RtFloat left, RtFloat right, RtFloat bottom, RtFloat top);

  const ScreenWindowStruct getScreenWindow() const;

  // The frame's raster size and crop rectangle. A size or bound the frame
  // aspect ratio, pixel aspect ratio or crop window takes beyond RtInt's
  // range saturates at its end, and a NaN reads as 0.
  const RasterInfo getRasterInfo() const;

  RtVoid setCropWindow(RtFloat xmin, RtFloat xmax, RtFloat ymin, RtFloat ymax);

  const CropWindowStruct& getCropWindow() const { return cropWindow; };

  RtVoid setProjection(std::string n, GMANParameterList& p);

  const ProjectionStruct& getProjection(RtFloat /*time*/ = 0.0) const { return projection; };

  RtVoid setClipping(RtFloat nearDist, RtFloat farDist);

  const ClippingStruct& getClipping() const { return clipping; };

  RtVoid setDepthOfField(RtFloat fstop, RtFloat flength, RtFloat fdistance);

  DepthOfFieldStruct const getDepthOfField() const { return depthOfField; };

  RtVoid setShutter(RtFloat mn, RtFloat mx);

  const ShutterStruct& getShutter() const { return shutter; };

  RtVoid setCameraToWorld(GMANMatrix4 const& m);
  GMANMatrix4 const& getCameraToWorld() const;

  // The coordinate systems RiCoordinateSystem has named, null when none has.
  // The table is shared and immutable: a declaration replaces this pointer with
  // a new table, so a primitive that kept the pointer keeps the names declared
  // when its request was made. Options are copied at RiFrameBegin and dropped at
  // RiFrameEnd, which drops with them the names declared in the frame.
  void setCoordinateSystems(std::shared_ptr<gman::CoordinateSystems const> systems);
  std::shared_ptr<gman::CoordinateSystems const> const& getCoordinateSystems() const;

  /******* DISPLAY OPTIONS *******/
  RtVoid setPixelVariance(RtFloat var);
  // The allowed error of a pixel's estimate, absolute and in linear output;
  // 0 until RiPixelVariance sets it, which asks for no early stop.
  RtFloat getPixelVariance() const { return pixelVariance; };

  // Stores each count rounded to the nearest integer and held in [1, 16]; a NaN
  // stores 1.
  RtVoid setPixelSamples(RtFloat xsamples, RtFloat ysamples);
  const PixelSamplesStruct& getPixelSamples() const { return pixelSamples; };

  RtVoid setPixelFilter(RtFilterFunc ff, RtFloat xw, RtFloat yw);
  const PixelFilterStruct& getPixelFilter() const { return pixelFilter; };

  RtVoid setExposure(RtFloat gn, RtFloat gmm);
  const ExposureStruct& getExposure() const { return exposure; };

  void setImager(std::string nm, GMANParameterList const& p, gman::TextureRegistry& textures);
  const GMANImagerShader* getImager() const { return imager; };

  RtVoid setColorQuantize(RtInt one, RtInt min, RtInt max, RtFloat da);

  const QuantizeStruct& getColorQuantize() const { return colorQuantize; };

  // Whether Quantize "rgba" set the request getColorQuantize returns, as
  // opposed to its defaults. Quantize "z" leaves it unchanged. A copy of
  // this GMANOptions carries it.
  bool isColorQuantizeSet() const { return colorQuantizeSet; };

  RtVoid setDepthQuantize(RtInt one, RtInt min, RtInt max, RtFloat da);

  const QuantizeStruct& getDepthQuantize() const { return depthQuantize; };

  RtVoid setDisplay(std::string nm, std::string tp, std::string md, GMANParameterList& p);

  const DisplayStruct& getDisplay() const { return display; };

  /******* ADDITIONAL OPTIONS *******/
  RtVoid setHider(std::string nm, GMANParameterList& p);
  const HiderStruct& getHider() const { return hider; };

  RtVoid setColorSamples(RtInt nb, RtFloat* nr, RtFloat* rn);
  const GMANColorSamples& getColorSamples() const { return colorSamples; };

  RtVoid setRelativeDetail(RtFloat rd);
  RtFloat getRelativeDetail() const { return relativeDetail; };

  RtVoid setBackground(const GMANColor& bgcolor) { background = bgcolor; }

  const GMANColor& getBackground() const { return background; }

  RtVoid setIndirectPass(std::string const& name);
  std::string const& getIndirectPass() const { return indirectPass; };

  // The camera-space length Option "radiosity" "float elementsize" set,
  // or 0 when no such Option has run yet.
  RtVoid setRadiosityElementSize(RtFloat size);
  RtFloat getRadiosityElementSize() const { return radiosityElementSize; };

  // Paths per slot for the path tracer, Option "pathtracer" "integer samples"
  // ["<n>"]; 4 until such an Option sets it.
  RtVoid setPathtracerSamples(RtInt samples);
  RtInt getPathtracerSamples() const { return pathtracerSamples; };

  // Stores one Option parameter under the Option's name and the parameter's
  // identifier: the token without class, type or quantity, so "integer
  // finalgather" and "float finalgather" share the key "finalgather". The
  // value is owned. A later call for the same option and parameter replaces
  // the earlier value; a different parameter under the same option
  // accumulates beside it. RiOptionV feeds this with every pair except the
  // ones the typed accessors above read: "indirect" under "render",
  // "elementsize" under "radiosity" and "samples" under "pathtracer".
  RtVoid setNamedOption(std::string const& option, std::string const& parameter, NamedOptionValue value);

  // The value stored for the option and parameter, or null when either is
  // absent. The pointer stays valid until the next setNamedOption for the
  // same option and parameter or the destruction of this GMANOptions. The
  // parameters the typed accessors above read are absent here.
  NamedOptionValue const* getNamedOption(std::string const& option, std::string const& parameter) const;

  const OutputDefaults& getOutputDefaults() const;
};
