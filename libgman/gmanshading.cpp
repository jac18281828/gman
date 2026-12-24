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

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <list>
#include <memory>
#include <optional>
#include <utility>

#include "gmanattributes.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmancoordinatesystems.h"
#include "gmanfinitecolor.h"
#include "gmaninvertiblematrix.h"
#include "gmanlightsourcemgr.h"
#include "gmanloadable.h"
#include "gmanloadableshader.h"
#include "gmanmath.h"
#include "gmanmatrix4.h"
#include "gmanocclude.h"
#include "gmanprimitive.h"
#include "gmanray.h"
#include "gmanreal.h"
#include "gmanshaderenvironment.h"
#include "gmanshading.h"
#include "gmanshadingnormal.h"
#include "gmansurfaceshader.h"
#include "gmantexture.h"
#include "gmantrace.h"
#include "gmantransform.h"

namespace gman {

// Out-of-line so this translation unit, not every one that includes
// gmanocclude.h, emits Occluder's vtable and typeinfo.
Occluder::~Occluder() = default;

GMANColor Occluder::transmissionFromTerminator(GMANLight const& light, GMANPoint const& P,
                                               GMANVector const& towardLight, GMANVector const& Ng, Real distance,
                                               Real surfaceMagnitude, GMANPrimitive const& /*origin*/) const {
  return transmission(light, P, towardLight, Ng, distance, surfaceMagnitude);
}

std::uint32_t Occluder::domeLightSamples() const { return 0; }

// Out-of-line beside Occluder's, for the same reason: gmantrace.h is
// included by gmanshaderenvironment.h, which every shading translation
// unit pulls in.
Tracer::~Tracer() = default;

namespace {

// The default of the RISpec: a scene with no RiSurface call still
// shades, as matte. One instance for the process, built from an empty
// parameter list and a registry of its own, since matte names no texture,
// and shared by every Appearance that needs it. The
// function-local statics hold the module and the aliasing shared_ptr for
// the life of the process.
std::shared_ptr<GMANSurfaceShader const> defaultSurfaceShader() {
  static const auto module = [] {
    auto textures = TextureRegistry();
    return std::make_shared<GMANLoadableShader>(pluginFileName("matte").c_str(), GMANParameterList(), textures);
  }();
  static auto const shader = std::shared_ptr<GMANSurfaceShader const>(module, module->getSurface());
  return shader;
}

} // namespace

Appearance appearanceOf(GMANAttributes const& attributes) {
  auto appearance = Appearance();

  auto shader = attributes.getSurface(0.0);
  appearance.shader = shader ? shader : defaultSurfaceShader();

  auto const& handles = attributes.getLightList().getHandles();
  for (const auto handle : handles) {
    auto const* light = gmanLightSourceMgr().get(handle);
    // An area light is held in appearance.areaLight, below. This list
    // holds positioned lights only, since the ambient(), diffuse() and
    // specular() loops of a shader do not handle the shape of an area
    // light.
    if (light && light->getType() != GMAN_LIGHT_AREA) {
      appearance.lights.push_back(light);
    }
  }

  // The light list above applies the same rule, that the light is on when
  // the primitive is declared: a pending area light is used only when it
  // is also currently illuminated.
  const auto pendingAreaLight = attributes.getAreaLight();
  if (pendingAreaLight != 0 && std::find(handles.begin(), handles.end(), pendingAreaLight) != handles.end()) {
    appearance.areaLight = gmanLightSourceMgr().get(pendingAreaLight);
  }

  appearance.Cs = attributes.getColor();
  appearance.Os = attributes.getOpacity();
  return appearance;
}

Appearance appearanceOf(GMANAttributes const& attributes, GMANTransform const& objectToCamera,
                        std::shared_ptr<CoordinateSystems const> coordinateSystems) {
  auto appearance = appearanceOf(attributes);
  auto spaces = std::make_shared<ShadingSpaces>();
  spaces->objectToCamera = objectToCamera.interpolate(0.0);
  spaces->cameraToObject = InvertibleMatrix::inverseOf(spaces->objectToCamera);
  spaces->shaderToCamera = attributes.getShaderToCamera();
  spaces->cameraToShader = attributes.getCameraToShader();
  spaces->coordinateSystems = std::move(coordinateSystems);
  appearance.spaces = std::move(spaces);
  return appearance;
}

SurfacePoint hitSurfacePoint(GMANRay const& ray, GMANHit const& hit) {
  auto point = SurfacePoint();
  point.P = hit.point;
  const auto shading = hit.shadingNormal.value_or(hit.normal);
  const auto geometric = hit.shadingNormal && hit.normal.dot(shading) < (Real)0.0 ? -hit.normal : hit.normal;
  point.N = GMANNormal(shading.getX(), shading.getY(), shading.getZ());
  point.Ng = GMANNormal(geometric.getX(), geometric.getY(), geometric.getZ());
  point.I = ray.getDirection();
  point.E = ray.getOrigin();
  point.u = hit.u;
  point.v = hit.v;
  point.s = hit.u;
  point.t = hit.v;
  point.dPdu = hit.dPdu;
  point.dPdv = hit.dPdv;
  point.surfaceMagnitude = hit.primitive->getMagnitude();
  point.shadowOrigin = hit.shadowOrigin;
  point.primitive = hit.primitive;
  point.Cs = hit.Cs;
  point.Os = hit.Os;
  return point;
}

namespace {

void fillSpaces(GMANSurfaceEnv& env, ShadingSpaces const& spaces) {
  env.objectToCamera = spaces.objectToCamera;
  env.cameraToObject = spaces.cameraToObject;
  env.shaderToCamera = spaces.shaderToCamera;
  env.cameraToShader = spaces.cameraToShader;
  env.coordinateSystems = spaces.coordinateSystems.get();
}

// The fill that every entry point shares, so they agree: every field but the
// lights and occluder, tracer and indirect, which each caller binds for itself.
GMANSurfaceEnv fillEnvWithoutLights(Appearance const& appearance, SurfacePoint const& point,
                                    GMANMatrix4 const& cameraToWorld) {
  auto env = GMANSurfaceEnv();
  env.Cs = point.Cs.value_or(appearance.Cs);
  env.Os = point.Os.value_or(appearance.Os);
  env.P = point.P;
  env.N = point.N;
  env.Ng = point.Ng;
  env.I = point.I;
  env.E = point.E;
  env.u = point.u;
  env.v = point.v;
  env.s = point.s;
  env.t = point.t;
  env.dPdu = point.dPdu;
  env.dPdv = point.dPdv;
  env.surfaceMagnitude = point.surfaceMagnitude;
  env.cameraToWorld = cameraToWorld;
  if (appearance.spaces) {
    fillSpaces(env, *appearance.spaces);
  }
  return env;
}

GMANSurfaceEnv fillEnv(Appearance const& appearance, SurfacePoint const& point, GMANMatrix4 const& cameraToWorld) {
  auto env = fillEnvWithoutLights(appearance, point, cameraToWorld);
  env.lights = appearance.lights;
  return env;
}

// The start of a shadow ray toward towardLight from P: the one rule behind
// shadowStart and ShadowOriginOccluder. N is the shading normal and Ng the
// geometric normal that the rule reads.
ShadowStart startFrom(GMANPoint const& P, GMANPoint const& shadowOrigin, GMANNormal const& N, GMANVector const& Ng,
                      GMANPrimitive const* primitive, GMANVector const& towardLight) {
  if (!(towardLight.dot(N) > Real{0})) {
    return {P};
  }
  const auto origin = smoothShadowOrigin(P, shadowOrigin, Ng, towardLight);
  if (towardLight.dot(Ng) < Real{0}) {
    return {origin, primitive};
  }
  return {origin};
}

// occluder's answer for the ray that start starts.
GMANColor transmissionFrom(ShadowStart const& start, Occluder const& occluder, GMANLight const& light,
                           GMANVector const& towardLight, GMANVector const& Ng, Real distance, Real surfaceMagnitude) {
  if (start.terminatorOrigin != nullptr) {
    return occluder.transmissionFromTerminator(light, start.origin, towardLight, Ng, distance, surfaceMagnitude,
                                               *start.terminatorOrigin);
  }
  return occluder.transmission(light, start.origin, towardLight, Ng, distance, surfaceMagnitude);
}

class ShadowOriginOccluder : public Occluder {
public:
  ShadowOriginOccluder(Occluder const* answering, GMANPoint const& shadowOrigin, GMANNormal const& N,
                       GMANPrimitive const* primitive)
      : answering(answering), shadowOrigin(shadowOrigin), N(N), primitive(primitive) {}

  GMANColor transmission(GMANLight const& light, GMANPoint const& P, GMANVector const& towardLight,
                         GMANVector const& Ng, Real distance, Real surfaceMagnitude) const override {
    const auto start = startFrom(P, shadowOrigin, N, Ng, primitive, towardLight);
    return transmissionFrom(start, *answering, light, towardLight, Ng, distance, surfaceMagnitude);
  }

  std::uint32_t domeLightSamples() const override { return answering->domeLightSamples(); }

private:
  Occluder const* answering;
  GMANPoint shadowOrigin;
  GMANNormal N;
  GMANPrimitive const* primitive;
};

// Binds the rays of a shading call to env: the occluder, behind a
// ShadowOriginOccluder held in holder where the point carries a shadowOrigin,
// the tracer and the indirect light. holder outlives env's use.
void bindRays(GMANSurfaceEnv& env, std::optional<ShadowOriginOccluder>& holder, SurfacePoint const& point,
              Occluder const* occluder, Tracer const* tracer, GMANColor const* indirect) {
  env.occluder = occluder;
  if (occluder != nullptr && point.shadowOrigin) {
    holder.emplace(occluder, *point.shadowOrigin, point.N, point.primitive);
    env.occluder = &*holder;
  }
  env.tracer = tracer;
  env.indirect = indirect;
}

} // namespace

ShadowStart shadowStart(SurfacePoint const& point, GMANVector const& towardLight) {
  if (!point.shadowOrigin) {
    return {point.P};
  }
  return startFrom(point.P, *point.shadowOrigin, point.N, point.Ng, point.primitive, towardLight);
}

GMANColor shadowTransmission(Occluder const& occluder, GMANLight const& light, SurfacePoint const& point,
                             GMANVector const& towardLight, Real distance) {
  return transmissionFrom(shadowStart(point, towardLight), occluder, light, towardLight, point.Ng, distance,
                          point.surfaceMagnitude);
}

Shading shade(Appearance const& appearance, SurfacePoint const& point, GMANMatrix4 const& cameraToWorld,
              Occluder const* occluder, Tracer const* tracer, GMANColor const* indirect) {
  auto env = fillEnv(appearance, point, cameraToWorld);
  auto shadowOriginOccluder = std::optional<ShadowOriginOccluder>();
  bindRays(env, shadowOriginOccluder, point, occluder, tracer, indirect);

  auto shading = Shading();
  shading.Ci = finiteChannels(appearance.shader->computeCi(env));
  shading.Oi = appearance.shader->computeOi(env);
  return shading;
}

std::optional<BSDFShading> shadeWithBSDF(Appearance const& appearance, SurfacePoint const& point,
                                         GMANMatrix4 const& cameraToWorld, Occluder const* occluder,
                                         Tracer const* tracer, GMANColor const* indirect) {
  if (!appearance.shader || !appearance.shader->definesBSDF()) {
    return std::nullopt;
  }
  auto env = fillEnvWithoutLights(appearance, point, cameraToWorld);
  std::ranges::copy_if(appearance.lights, std::back_inserter(env.lights),
                       [](GMANLight const* light) { return !light->hasDirection(); });
  auto shadowOriginOccluder = std::optional<ShadowOriginOccluder>();
  bindRays(env, shadowOriginOccluder, point, occluder, tracer, indirect);

  const auto Ci = finiteChannels(appearance.shader->computeCi(env));
  const auto Oi = appearance.shader->computeOi(env);
  env.occluder = nullptr;
  env.tracer = nullptr;
  env.indirect = nullptr;
  return BSDFShading{Ci, Oi, appearance.shader->bsdf(env).withBaseNormal(point.N)};
}

GMANColor albedo(Appearance const& appearance, SurfacePoint const& point, GMANMatrix4 const& cameraToWorld) {
  if (!appearance.shader) {
    const auto Cs = point.Cs.value_or(appearance.Cs);
    return GMANColor(GMANClamp(Cs.getRed(), Real(0.0), Real(1.0)), GMANClamp(Cs.getGreen(), Real(0.0), Real(1.0)),
                     GMANClamp(Cs.getBlue(), Real(0.0), Real(1.0)));
  }
  const auto env = fillEnv(appearance, point, cameraToWorld);
  return finiteChannels(appearance.shader->albedo(env));
}

BSDF bsdf(Appearance const& appearance, SurfacePoint const& point, GMANMatrix4 const& cameraToWorld) {
  if (!appearance.shader) {
    auto builder = BSDFBuilder(point.N);
    builder.addLambert(point.Cs.value_or(appearance.Cs));
    return builder.build().withBaseNormal(point.N);
  }
  const auto env = fillEnv(appearance, point, cameraToWorld);
  return appearance.shader->bsdf(env).withBaseNormal(point.N);
}

GMANColor opacity(Appearance const& appearance, SurfacePoint const& point, GMANMatrix4 const& cameraToWorld) {
  if (!appearance.shader) {
    return point.Os.value_or(appearance.Os);
  }
  const auto env = fillEnv(appearance, point, cameraToWorld);
  return appearance.shader->computeOi(env);
}

} // namespace gman
