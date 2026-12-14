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

#include <bit>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <string>

#include "gmancolor.h"
#include "gmanlightsourcemgr.h"
#include "gmannoise.h"
#include "gmanpoint.h"
#include "gmansampling.h"
#include "gmanshaderenvironment.h"
#include "gmanshadingnormal.h"
#include "gmantexture.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

// Pins the directions every dome estimate draws; changing it moves every
// image in which a dome light and an occluder both shade.
constexpr std::uint32_t kDomeLightSeed = 0x6e41c7d5u;

// The bits of v as a single-precision value: the exact coordinate a dome
// estimate's pattern is keyed on.
std::uint32_t coordinateBits(RtFloat v) { return std::bit_cast<std::uint32_t>(static_cast<float>(v)); }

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

GMANColor GMANSurfaceEnv::domeContribution(GMANLight const& dome, GMANVector const& n, GMANColor const& cl) const {
  if (occluder == nullptr) {
    return cl;
  }
  const auto count = occluder->domeLightSamples();
  const auto nn = gman::normalized(n);
  if (count == 0 || !nn) {
    return cl;
  }
  const auto baseNormal = N.dot(*nn) < 0.0f ? -N : N;

  const auto frame = gman::tangentFrame(*nn);
  const auto x = static_cast<RtInt>(coordinateBits(P.getX()));
  const auto y = static_cast<RtInt>(coordinateBits(P.getY()));
  const auto dimension = coordinateBits(P.getZ());
  auto visible = GMANColor();
  for (auto i = std::uint32_t{0}; i < count; ++i) {
    const auto uv = gman::sample2D(kDomeLightSeed, x, y, i, count, dimension);
    const auto towardDome = frame.toWorld(gman::cosineHemisphere(uv.u1, uv.u2));
    const auto transmission = occluder->transmission(dome, P, towardDome, Ng, RI_INFINITY, surfaceMagnitude);
    visible = visible + transmission * gman::bumpShadowing(baseNormal, *nn, towardDome);
  }
  return cl * (visible / static_cast<RtFloat>(count));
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
