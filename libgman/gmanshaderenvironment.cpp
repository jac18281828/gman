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
#include <format>
#include <numbers>
#include <optional>
#include <string_view>
#include <utility>
#include <variant>

#include "gmancolor.h"
#include "gmancoordinatesystems.h"
#include "gmanerror.h"
#include "gmaninvertiblematrix.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmannoise.h"
#include "gmannormal.h"
#include "gmanpoint.h"
#include "gmanrayoffset.h"
#include "gmanreal.h"
#include "gmansampling.h"
#include "gmanshaderenvironment.h"
#include "gmanshadingnormal.h"
#include "gmantexture.h"
#include "gmantexturearea.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

// Seeds the directions that every dome light estimate draws. Changing it
// changes every image in which a dome light and an occluder both shade.
constexpr std::uint32_t kDomeLightSeed = 0x6e41c7d5u;

enum class Space { camera, world, object, shader };

// The bits of v as a single-precision value: the exact coordinate that keys
// the sample pattern of a dome light estimate.
std::uint32_t coordinateBits(gman::Real v) { return std::bit_cast<std::uint32_t>(static_cast<float>(v)); }

// One generator for every GMANShaderEnv, matching real SL's noise()
// being a pure function of its argument, not of shader instance. A fresh
// instance per shading call would be wasteful: Noise's constructor does
// real work, shuffling the permutation tables and drawing gradient
// vectors, that needs to happen once.
gman::Noise& noiseGenerator() {
  static gman::Noise generator;
  return generator;
}

// A space a shader converts to or from: a built-in space, or a coordinate
// system the scene declared with its matrices.
using ResolvedSpace = std::variant<Space, gman::CoordinateSystem>;

bool isBuiltIn(ResolvedSpace const& resolved, Space space) {
  auto const* builtIn = std::get_if<Space>(&resolved);
  return builtIn != nullptr && *builtIn == space;
}

// The space a shader converts to or from for a built-in space, empty for a
// built-in space with no shader conversion.
std::optional<Space> shaderSpace(gman::BuiltInSpace space) {
  switch (space) {
  case gman::BuiltInSpace::current:
  case gman::BuiltInSpace::camera:
    return Space::camera;
  case gman::BuiltInSpace::world:
    return Space::world;
  case gman::BuiltInSpace::object:
    return Space::object;
  case gman::BuiltInSpace::shader:
    return Space::shader;
  case gman::BuiltInSpace::screen:
  case gman::BuiltInSpace::raster:
  case gman::BuiltInSpace::ndc:
    break;
  }
  return std::nullopt;
}

ResolvedSpace spaceNamed(GMANShaderEnv const& env, std::string_view function, std::string_view name) {
  if (const auto builtIn = gman::builtInSpace(name)) {
    if (const auto space = shaderSpace(*builtIn)) {
      return *space;
    }
  }
  if (env.coordinateSystems != nullptr) {
    if (auto system = env.coordinateSystems->find(name)) {
      return std::move(*system);
    }
  }
  throw GMANError(RIE_BADTOKEN, RIE_ERROR, std::format("{}: unknown space \"{}\"", function, name).c_str());
}

std::optional<GMANMatrix4> matrixToCamera(GMANShaderEnv const& env, ResolvedSpace const& resolved) {
  if (auto const* system = std::get_if<gman::CoordinateSystem>(&resolved)) {
    return system->toCamera;
  }
  switch (std::get<Space>(resolved)) {
  case Space::world:
    return gman::InvertibleMatrix::inverseOf(env.cameraToWorld);
  case Space::object:
    return env.objectToCamera;
  case Space::shader:
    return env.shaderToCamera;
  case Space::camera:
    break;
  }
  return GMANMatrix4();
}

std::optional<GMANMatrix4> matrixFromCamera(GMANShaderEnv const& env, ResolvedSpace const& resolved) {
  if (auto const* system = std::get_if<gman::CoordinateSystem>(&resolved)) {
    return system->fromCamera;
  }
  switch (std::get<Space>(resolved)) {
  case Space::world:
    return env.cameraToWorld;
  case Space::object:
    return env.cameraToObject;
  case Space::shader:
    return env.cameraToShader;
  case Space::camera:
    break;
  }
  return GMANMatrix4();
}

GMANMatrix4 required(std::optional<GMANMatrix4> const& matrix, std::string_view function, std::string_view name) {
  if (!matrix) {
    throw GMANError(RIE_MATH, RIE_ERROR, std::format("{}: the {} space has no inverse", function, name).c_str());
  }
  return *matrix;
}

struct MatrixPair {
  GMANMatrix4 toCamera;
  GMANMatrix4 fromCamera;
};

MatrixPair pairOf(GMANShaderEnv const& env, ResolvedSpace const& space, std::string_view function,
                  std::string_view name) {
  return {required(matrixToCamera(env, space), function, name), required(matrixFromCamera(env, space), function, name)};
}

struct Points {
  using Value = GMANPoint;

  static Value intoCamera(GMANShaderEnv const& env, ResolvedSpace const& space, std::string_view function,
                          std::string_view name, Value const& value) {
    return gman::transformPoint(required(matrixToCamera(env, space), function, name), value);
  }

  static Value outOfCamera(GMANShaderEnv const& env, ResolvedSpace const& space, std::string_view function,
                           std::string_view name, Value const& value) {
    return gman::transformPoint(required(matrixFromCamera(env, space), function, name), value);
  }
};

struct Directions {
  using Value = GMANVector;

  static Value intoCamera(GMANShaderEnv const& env, ResolvedSpace const& space, std::string_view function,
                          std::string_view name, Value const& value) {
    return gman::transformDirection(required(matrixToCamera(env, space), function, name), value);
  }

  static Value outOfCamera(GMANShaderEnv const& env, ResolvedSpace const& space, std::string_view function,
                           std::string_view name, Value const& value) {
    if (isBuiltIn(space, Space::world)) {
      return env.toWorld(value);
    }
    return gman::transformDirection(required(matrixFromCamera(env, space), function, name), value);
  }
};

struct Normals {
  using Value = GMANNormal;

  static Value intoCamera(GMANShaderEnv const& env, ResolvedSpace const& space, std::string_view function,
                          std::string_view name, Value const& value) {
    const auto moved = gman::transformNormalByInverse(pairOf(env, space, function, name).fromCamera, value);
    return GMANNormal(moved.getX(), moved.getY(), moved.getZ());
  }

  static Value outOfCamera(GMANShaderEnv const& env, ResolvedSpace const& space, std::string_view function,
                           std::string_view name, Value const& value) {
    const auto moved = gman::transformNormalByInverse(pairOf(env, space, function, name).toCamera, value);
    return GMANNormal(moved.getX(), moved.getY(), moved.getZ());
  }
};

template <typename Kind>
typename Kind::Value convert(GMANShaderEnv const& env, std::string_view function, std::string_view fromName,
                             std::string_view toName, typename Kind::Value const& value) {
  const auto from = spaceNamed(env, function, fromName);
  const auto to = spaceNamed(env, function, toName);
  auto converted = value;
  if (!isBuiltIn(from, Space::camera)) {
    converted = Kind::intoCamera(env, from, function, fromName, converted);
  }
  if (!isBuiltIn(to, Space::camera)) {
    converted = Kind::outOfCamera(env, to, function, toName, converted);
  }
  return converted;
}

} // namespace

gman::Real GMANShaderEnv::noise(gman::Real v) const { return noiseGenerator().noise(v); }

gman::Real GMANShaderEnv::noise(gman::Real u_, gman::Real v_) const { return noiseGenerator().noise(u_, v_); }

gman::Real GMANShaderEnv::noise(const GMANPoint& p) const { return noiseGenerator().noise(p); }

gman::Real GMANShaderEnv::noise(const GMANPoint& p, gman::Real t_) const { return noiseGenerator().noise(p, t_); }

gman::Real GMANShaderEnv::pnoise(gman::Real v, gman::Real pv) const { return noiseGenerator().periodic(v, pv); }

gman::Real GMANShaderEnv::pnoise(const GMANPoint& p, const GMANPoint& pp) const {
  return noiseGenerator().periodic(p, pp);
}

gman::Real GMANShaderEnv::cellnoise(gman::Real v) const { return noiseGenerator().cellnoise(v); }

gman::Real GMANShaderEnv::cellnoise(const GMANPoint& p) const { return noiseGenerator().cellnoise(p); }

GMANColor GMANShaderEnv::texture(gman::Texture const& map, gman::Real s, gman::Real t) const {
  return map.sample(s, t, map.swrap, map.twrap);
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

  const auto frame = gman::tangentFrame(*nn);
  const auto x = static_cast<int>(coordinateBits(P.getX()));
  const auto y = static_cast<int>(coordinateBits(P.getY()));
  const auto dimension = coordinateBits(P.getZ());
  auto visible = GMANColor();
  for (auto i = std::uint32_t{0}; i < count; ++i) {
    const auto uv = gman::sample2D(kDomeLightSeed, x, y, i, count, dimension);
    const auto towardDome = frame.toWorld(gman::cosineHemisphere(uv.u1, uv.u2));
    const auto transmission = occluder->transmission(dome, P, towardDome, Ng, RI_INFINITY, surfaceMagnitude);
    visible = visible + transmission * gman::bumpShadowing(N, *nn, towardDome);
  }
  return cl * (visible / static_cast<gman::Real>(count));
}

GMANColor GMANSurfaceEnv::trace(GMANVector const& R, GMANColor const& weight) const {
  if (tracer == nullptr) {
    return gman::kBlack;
  }
  const auto start = gman::startNearViewer({P, E, I, Ng, surfaceMagnitude}, P, R);
  return tracer->trace(start, R, Ng, surfaceMagnitude, weight);
}

GMANVector GMANShaderEnv::toWorld(GMANVector const& v) const {
  return GMANVector(v.getX() * cameraToWorld[0][0] + v.getY() * cameraToWorld[1][0] + v.getZ() * cameraToWorld[2][0],
                    v.getX() * cameraToWorld[0][1] + v.getY() * cameraToWorld[1][1] + v.getZ() * cameraToWorld[2][1],
                    v.getX() * cameraToWorld[0][2] + v.getY() * cameraToWorld[1][2] + v.getZ() * cameraToWorld[2][2]);
}

GMANPoint GMANShaderEnv::transform(std::string_view toSpace, GMANPoint const& p) const {
  return transform("current", toSpace, p);
}

GMANPoint GMANShaderEnv::transform(std::string_view fromSpace, std::string_view toSpace, GMANPoint const& p) const {
  return convert<Points>(*this, "transform", fromSpace, toSpace, p);
}

GMANVector GMANShaderEnv::vtransform(std::string_view toSpace, GMANVector const& v) const {
  return vtransform("current", toSpace, v);
}

GMANVector GMANShaderEnv::vtransform(std::string_view fromSpace, std::string_view toSpace, GMANVector const& v) const {
  return convert<Directions>(*this, "vtransform", fromSpace, toSpace, v);
}

GMANNormal GMANShaderEnv::ntransform(std::string_view toSpace, GMANNormal const& n) const {
  return ntransform("current", toSpace, n);
}

GMANNormal GMANShaderEnv::ntransform(std::string_view fromSpace, std::string_view toSpace, GMANNormal const& n) const {
  return convert<Normals>(*this, "ntransform", fromSpace, toSpace, n);
}

// RISpec 3.2 Sec 7.1.2's lat-long picture, inverted: "longitude equal to
// 0 degrees at the left, and 360 degrees at the right. The latitude at the
// bottom is -90 degrees and at the top is 90 degrees," with
// x=cos(lon)cos(lat), y=sin(lon)cos(lat), z=sin(lat). lat = asin(z);
// lon = atan2(y, x) wrapped into [0, 2*pi). s = lon / 2*pi, and
// t = (pi/2 - lat) / pi, since t=0 is the top row of gman::Texture and the
// top of the picture is the north pole. environment() does no space
// conversion: the shader selects the space that R is given in, as in RSL.
// An R with no direction, the zero vector or one with a non-finite
// component, gives black.
GMANColor GMANShaderEnv::environment(gman::Texture const& map, GMANVector const& R) const {
  const auto unit = gman::normalized(R);
  if (!unit) {
    return gman::kBlack;
  }

  auto lat = (gman::Real)std::asin(unit->getZ());
  auto lon = (gman::Real)std::atan2(unit->getY(), unit->getX());
  if (lon < 0) {
    lon += gman::Real(2.0) * std::numbers::pi_v<gman::Real>;
  }
  auto s = lon / (gman::Real(2.0) * std::numbers::pi_v<gman::Real>);
  auto t = (std::numbers::pi_v<gman::Real> / gman::Real(2.0) - lat) / std::numbers::pi_v<gman::Real>;
  const auto unknownArea = gman::TextureAreaScope(nullptr);
  return texture(map, s, t);
}
