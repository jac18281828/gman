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

/*
 * GMANRayTracer::shadeHit on a disk under one point light, with the plastic
 * and metal shaders, against the closed form of their lobes computed here in
 * double. With E = intensity / d^2 * cos(theta_i), F(c) the unpolarized
 * Fresnel reflectance from index 1 into 1.5 at the cosine c, h the half vector
 * of wo and wi and g the f of a GGX lobe of weight 1,
 *   plastic: (1 - Ks * F(cosO)) * Kd * Cs * E + pi * E * Ks * F(wo . h) * g
 *   metal:   pi * E * Ks * Cs * g
 *   g = D * G2 / (4 * cosO * cosI),
 *   D = alpha^2 / (pi * (cosH^2 * (alpha^2 - 1) + 1)^2),
 *   G2 = 1 / (1 + Lambda(cosO) + Lambda(cosI)),
 *   Lambda(c) = (sqrt(1 + alpha^2 * (1 - c^2) / c^2) - 1) / 2,
 *   alpha = sqrt((1 - c) / (sqrt(2) - c)) with c = 4^(-roughness).
 * Every channel is within a relative 1e-4, for a light near the mirror
 * direction, off it and under a view 80 degrees off the normal.
 */

#include <array>
#include <cmath>
#include <format>
#include <memory>
#include <numbers>
#include <string>
#include <utility>

#include "check.h"
#include "gmancolor.h"
#include "gmandictionary.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanray.h"
#include "gmanraybvh.h"
#include "gmanraydisk.h"
#include "gmanrayoccluder.h"
#include "gmanraytracerenderer.h"
#include "gmanshading.h"
#include "gmansurfaceshader.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "maketransform.h"
#include "pathtracerscene.h"
#include "ri.h"

namespace {

constexpr double kKd = 0.6;
constexpr double kKs = 0.8;
constexpr double kRoughness = 0.1;
constexpr double kEta = 1.5;
constexpr double kIntensity = 20.0;
constexpr double kSurfaceColor[3] = {0.8, 0.6, 0.4};
constexpr double kDiskZ = 5.0;
constexpr double kViewDistance = 4.0;
constexpr double kLightDistance = 3.0;
constexpr double kRelative = 1.0e-4;

using Vector = std::array<double, 3>;

double dot(Vector const& a, Vector const& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

Vector unit(Vector const& v) {
  const auto length = std::sqrt(dot(v, v));
  return {v[0] / length, v[1] / length, v[2] / length};
}

// A unit direction off the disk's -z side, theta degrees from the normal at
// azimuth phi degrees from +x.
Vector direction(double theta, double phi) {
  const auto t = theta * std::numbers::pi / 180.0;
  const auto p = phi * std::numbers::pi / 180.0;
  return {std::sin(t) * std::cos(p), std::sin(t) * std::sin(p), -std::cos(t)};
}

struct Geometry {
  std::string name;
  Vector wo;
  Vector wi;
};

struct Terms {
  double cosO;
  double cosI;
  double irradiance;
  double fresnel;
  double halfFresnel;
  double g;
};

double lambda(double alpha, double cosine) {
  return (std::sqrt(1.0 + alpha * alpha * (1.0 - cosine * cosine) / (cosine * cosine)) - 1.0) / 2.0;
}

double fresnelAt(double cosO) {
  const auto cosT = std::sqrt(1.0 - (1.0 - cosO * cosO) / (kEta * kEta));
  const auto s = (cosO - kEta * cosT) / (cosO + kEta * cosT);
  const auto p = (kEta * cosO - cosT) / (kEta * cosO + cosT);
  return (s * s + p * p) / 2.0;
}

Terms termsOf(Vector const& normal, Vector const& wo, Vector const& wi, double distance) {
  const auto c = std::pow(4.0, -kRoughness);
  const auto alpha = std::sqrt((1.0 - c) / (std::numbers::sqrt2 - c));
  const auto cosO = dot(normal, wo);
  const auto cosI = dot(normal, wi);
  const auto h = unit({wo[0] + wi[0], wo[1] + wi[1], wo[2] + wi[2]});
  const auto cosH = dot(normal, h);
  const auto denominator = cosH * cosH * (alpha * alpha - 1.0) + 1.0;
  const auto d = alpha * alpha / (std::numbers::pi * denominator * denominator);
  const auto g2 = 1.0 / (1.0 + lambda(alpha, cosO) + lambda(alpha, cosI));
  return {cosO,
          cosI,
          kIntensity / (distance * distance) * cosI,
          fresnelAt(cosO),
          fresnelAt(dot(wo, h)),
          d * g2 / (4.0 * cosO * cosI)};
}

double plasticChannel(Terms const& t, double surfaceColor) {
  return (1.0 - kKs * t.fresnel) * kKd * surfaceColor * t.irradiance +
         std::numbers::pi * t.irradiance * kKs * t.halfFresnel * t.g;
}

double metalChannel(Terms const& t, double surfaceColor) {
  return std::numbers::pi * t.irradiance * kKs * surfaceColor * t.g;
}

GMANParameterList floatParams(std::vector<std::pair<RtToken, double>> const& values) {
  static GMANDictionary dictionary;
  auto tokens = std::vector<RtToken>();
  auto floats = std::vector<RtFloat>();
  floats.reserve(values.size());
  auto pointers = std::vector<RtPointer>();
  for (auto const& [token, value] : values) {
    tokens.push_back(token);
    floats.push_back(static_cast<RtFloat>(value));
    pointers.push_back(&floats.back());
  }
  return GMANParameterList(dictionary, static_cast<RtInt>(tokens.size()), tokens.data(), pointers.data());
}

GMANPoint toPoint(Vector const& v) {
  return GMANPoint(static_cast<gman::Real>(v[0]), static_cast<gman::Real>(v[1]), static_cast<gman::Real>(v[2]));
}

Vector along(Vector const& from, Vector const& d, double distance) {
  return {from[0] + d[0] * distance, from[1] + d[1] * distance, from[2] + d[2] * distance};
}

void checkHit(std::string const& shaderName, std::shared_ptr<GMANSurfaceShader const> const& shader,
              Geometry const& geometry, double (*expectedChannel)(Terms const&, double)) {
  const auto what = shaderName + ", " + geometry.name;
  const auto target = Vector{0.0, 0.0, kDiskZ};
  const auto light = GMANLight(GMAN_LIGHT_POINT,
                               GMANColor(static_cast<gman::Real>(kIntensity), static_cast<gman::Real>(kIntensity),
                                         static_cast<gman::Real>(kIntensity)),
                               toPoint(along(target, geometry.wi, kLightDistance)), GMANVector());

  auto place = GMANMatrix4();
  place = place * gman::trans<gman::Real>(0.0f, 0.0f, static_cast<gman::Real>(kDiskZ));
  auto disk = gman::make<GMANRayDisk>(0.0f, 2.0f, 360.0f, GMANParameterList(), makeTransform(place));
  auto appearance = gman::Appearance();
  appearance.shader = shader;
  appearance.Cs = GMANColor(static_cast<gman::Real>(kSurfaceColor[0]), static_cast<gman::Real>(kSurfaceColor[1]),
                            static_cast<gman::Real>(kSurfaceColor[2]));
  appearance.Os = gman::kWhite;
  appearance.lights = {&light};
  disk->setAppearance(appearance);
  auto builder = gman::WorldBuilder();
  builder.add(std::move(disk));
  const auto world = std::move(builder).freeze();
  auto bvh = GMANRayBVH();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  const auto cameraToWorld = GMANMatrix4();
  const auto tracer = GMANRayTracer(bvh, occluder, cameraToWorld, gman::kBlack, 0);

  const auto eye = along(target, geometry.wo, kViewDistance);
  const auto into = Vector{-geometry.wo[0], -geometry.wo[1], -geometry.wo[2]};
  const auto ray = GMANRay(
      toPoint(eye),
      GMANVector(static_cast<gman::Real>(into[0]), static_cast<gman::Real>(into[1]), static_cast<gman::Real>(into[2])),
      RI_EPSILON, RI_INFINITY);
  auto hit = GMANHit();
  GMANRayPrimitive const* primitive = nullptr;
  const auto found = bvh.nearestHit(ray, hit, primitive);
  check(found, what + ": the ray hits the disk");
  if (!found) {
    return;
  }

  // The closed form reads the float hit, ray and light the shading reads.
  const auto p = Vector{hit.point.getX(), hit.point.getY(), hit.point.getZ()};
  const auto toLight =
      Vector{light.getPosition().getX() - p[0], light.getPosition().getY() - p[1], light.getPosition().getZ() - p[2]};
  const auto wo = unit({-ray.getDirection().getX(), -ray.getDirection().getY(), -ray.getDirection().getZ()});
  const auto terms = termsOf({0.0, 0.0, -1.0}, wo, unit(toLight), std::sqrt(dot(toLight, toLight)));

  const auto shading = tracer.shadeHit(*primitive, ray, hit);
  for (auto i = 0; i < 3; ++i) {
    const auto expected = expectedChannel(terms, kSurfaceColor[i]);
    const auto actual = channel(shading.Ci, i);
    check(expected > 0.0 && std::fabs(actual - expected) <= kRelative * expected,
          std::format("{}: channel {} is {}, expected {}", what, i, actual, expected));
  }
}

} // namespace

int main() {
  const auto geometries = std::array<Geometry, 3>{
      Geometry{"near the mirror direction", direction(30.0, 0.0), direction(33.0, 180.0)},
      Geometry{"off the mirror direction", direction(30.0, 0.0), direction(55.0, 70.0)},
      Geometry{"a view 80 degrees off the normal", direction(80.0, 0.0), direction(45.0, 150.0)}};

  const auto plastic = loadShader("plastic", floatParams({{RI_KD, kKd}, {RI_KS, kKs}, {RI_ROUGHNESS, kRoughness}}));
  const auto metal = loadShader("metal", floatParams({{RI_KS, kKs}, {RI_ROUGHNESS, kRoughness}}));
  check(plastic != nullptr, "plastic loads");
  check(metal != nullptr, "metal loads");
  if (!plastic || !metal) {
    return checkSummary("");
  }
  for (auto const& geometry : geometries) {
    checkHit("plastic", plastic, geometry, plasticChannel);
    checkHit("metal", metal, geometry, metalChannel);
  }
  return checkSummary("raytracerlobes: the ray tracer lights plastic and metal by the closed form of their lobes");
}
