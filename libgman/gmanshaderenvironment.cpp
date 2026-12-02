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

#include <cmath>
#include <numbers>
#include <string>

#include "gmancolor.h"
#include "gmannoise.h"
#include "gmanpoint.h"
#include "gmanshaderenvironment.h"
#include "gmantexture.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

// One generator for every GMANSurfaceEnv, matching real SL's noise()
// being a pure function of its argument, not of shader instance. A fresh
// instance per shading call would be wasteful: Noise's constructor does
// real work -- shuffling the permutation tables, drawing gradient
// vectors -- that only needs to happen once.
gman::Noise& noiseGenerator() {
  static gman::Noise generator;
  return generator;
}

} // namespace

RtFloat GMANSurfaceEnv::noise(RtFloat v) const { return noiseGenerator().noise(v); }

RtFloat GMANSurfaceEnv::noise(RtFloat u_, RtFloat v_) const { return noiseGenerator().noise(u_, v_); }

RtFloat GMANSurfaceEnv::noise(const GMANPoint& p) const { return noiseGenerator().noise(p); }

RtFloat GMANSurfaceEnv::noise(const GMANPoint& p, RtFloat t_) const { return noiseGenerator().noise(p, t_); }

RtFloat GMANSurfaceEnv::pnoise(RtFloat v, RtFloat pv) const { return noiseGenerator().periodic(v, pv); }

RtFloat GMANSurfaceEnv::pnoise(const GMANPoint& p, const GMANPoint& pp) const {
  return noiseGenerator().periodic(p, pp);
}

RtFloat GMANSurfaceEnv::cellnoise(RtFloat v) const { return noiseGenerator().cellnoise(v); }

RtFloat GMANSurfaceEnv::cellnoise(const GMANPoint& p) const { return noiseGenerator().cellnoise(p); }

GMANColor GMANSurfaceEnv::texture(const std::string& name, RtFloat s, RtFloat t) const {
  return (textureCache ? *textureCache : gman::textureCache()).sample(name, s, t);
}

GMANColor GMANSurfaceEnv::trace(GMANVector const& R) const {
  return tracer ? tracer->trace(P, R, Ng, surfaceMagnitude) : GMANColor(0.0f, 0.0f, 0.0f);
}

GMANVector GMANSurfaceEnv::toWorld(GMANVector const& v) const {
  return GMANVector(v.getX() * cameraToWorld[0][0] + v.getY() * cameraToWorld[1][0] + v.getZ() * cameraToWorld[2][0],
                    v.getX() * cameraToWorld[0][1] + v.getY() * cameraToWorld[1][1] + v.getZ() * cameraToWorld[2][1],
                    v.getX() * cameraToWorld[0][2] + v.getY() * cameraToWorld[1][2] + v.getZ() * cameraToWorld[2][2]);
}

// RISpec 3.2 Sec 7.1.2's lat-long picture, inverted: "longitude equal to
// 0 degrees at the left, and 360 degrees at the right. The latitude at the
// bottom is -90 degrees and at the top is 90 degrees," with
// x=cos(lon)cos(lat), y=sin(lon)cos(lat), z=sin(lat). lat = asin(z);
// lon = atan2(y, x) wrapped into [0, 2*pi). s = lon / 2*pi, and
// t = (pi/2 - lat) / pi, since t=0 is gman::Texture's own top row and the
// top of the picture is the north pole. environment() does no space
// conversion; the shader picks the space R is given in, as RSL's does.
// An R with no direction, the zero vector or one with a non-finite
// component, looks up black.
GMANColor GMANSurfaceEnv::environment(std::string const& name, GMANVector const& R) const {
  const auto unit = gman::normalized(R);
  if (!unit) {
    return GMANColor((RtFloat)0.0, (RtFloat)0.0, (RtFloat)0.0);
  }

  auto lat = (RtFloat)std::asin(unit->getZ());
  auto lon = (RtFloat)std::atan2(unit->getY(), unit->getX());
  if (lon < 0) {
    lon += RtFloat(2.0) * std::numbers::pi_v<RtFloat>;
  }
  auto s = lon / (RtFloat(2.0) * std::numbers::pi_v<RtFloat>);
  auto t = (std::numbers::pi_v<RtFloat> / RtFloat(2.0) - lat) / std::numbers::pi_v<RtFloat>;
  return (textureCache ? *textureCache : gman::textureCache()).sample(name, s, t);
}
