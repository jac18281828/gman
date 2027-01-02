/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
 *
 * Author: John Cairns <john@2ad.com>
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

#include <numbers>

#include <math.h>

#include "gmanreal.h"
#include "ri.h"

/*
 * RenderMan C API Filter functions
 *
 * Standard pixel-reconstruction filters, per the RISpec. Tested
 * (tests/filters_test.cpp) and called through GMANSampleBuffer::resolve,
 * which dereferences whichever one GMANOptions::getPixelFilter holds as
 * its filterfunc. GMANOptions defaults that pointer to RiGaussianFilter
 * (gmandefaults.cpp's kDefaultFilterFunc); RiPixelFilter can replace it
 * with any of these, RiBoxFilter included. gmanascii.cpp separately
 * compares filter function pointers by address in roughly two dozen
 * places to pick a RIB keyword to echo -- a comparison, not a call.
 *
 * RiTriangleFilter returns zero outside its support; RiGaussianFilter's
 * argument is rescaled by 2/width before squaring, matching the RISpec
 * reference.
 */

extern "C" RtFloat RiGaussianFilter(RtFloat x, RtFloat y, RtFloat xwidth, RtFloat ywidth) {
  // RISpec reference scales the argument by 2/width before squaring.
  RtFloat dx = 2.0 * x / xwidth;
  RtFloat dy = 2.0 * y / ywidth;
  return exp(-2.0 * (dx * dx + dy * dy));
};

extern "C" RtFloat RiBoxFilter(RtFloat /*x*/, RtFloat /*y*/, RtFloat /*xwidth*/, RtFloat /*ywidth*/) { return 1.0; };

extern "C" RtFloat RiTriangleFilter(RtFloat x, RtFloat y, RtFloat xwidth, RtFloat ywidth) {
  if (fabs(x) > xwidth / 2.0 || fabs(y) > ywidth / 2.0) {
    return 0.0;
  }
  return (1.0 - fabs(x) / (xwidth / 2.0)) * (1.0 - fabs(y) / (ywidth / 2.0));
};

static gman::Real catmullRom1D(gman::Real x) {
  // Catmull-Rom cubic convolution kernel, a = -0.5 (the RISpec's choice).
  gman::Real ax = fabs(x);
  if (ax < 1.0) {
    return (3.0 * ax * ax * ax - 5.0 * ax * ax + 2.0) / 2.0;
  }
  if (ax < 2.0) {
    return (-ax * ax * ax + 5.0 * ax * ax - 8.0 * ax + 4.0) / 2.0;
  }
  return 0.0;
}

extern "C" RtFloat RiCatmullRomFilter(RtFloat x, RtFloat y, RtFloat /*xwidth*/, RtFloat /*ywidth*/) {
  return catmullRom1D(x) * catmullRom1D(y);
};

static gman::Real sinc1D(gman::Real x) {
  if (fabs(x) < RI_EPSILON) {
    return 1.0;
  }
  gman::Real px = std::numbers::pi_v<gman::Real> * x;
  return sin(px) / px;
}

extern "C" RtFloat RiSincFilter(RtFloat x, RtFloat y, RtFloat /*xwidth*/, RtFloat /*ywidth*/) {
  return sinc1D(x) * sinc1D(y);
};
