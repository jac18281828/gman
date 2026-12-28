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
#include "gmanmatrix4.h"
#include "gmanocclude.h"
#include "gmanprimitive.h"
#include "gmanray.h"
#include "gmanrayoffset.h"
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
  const auto wo = -ray.getDirection();
  const auto shading = hit.shadingNormal ? ensureValidReflection(hit.normal, wo, *hit.shadingNormal) : hit.normal;
  const auto geometric = hit.normal.dot(shading) < (Real)0.0 ? -hit.normal : hit.normal;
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

// The fill of a material or opacity query. A shader whose definesBSDF() is true
// reads no lights there.
GMANSurfaceEnv fillQueryEnv(Appearance const& appearance, SurfacePoint const& point, GMANMatrix4 const& cameraToWorld) {
  if (appearance.shader->definesBSDF()) {
    return fillEnvWithoutLights(appearance, point, cameraToWorld);
  }
  return fillEnv(appearance, point, cameraToWorld);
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

// The start of a shadow ray toward towardLight from P on the surface of point:
// the one rule behind shadowStart and ShadowStartOccluder.
ShadowStart startOn(SurfacePoint const& point, GMANPoint const& P, GMANVector const& Ng, Real surfaceMagnitude,
                    GMANVector const& towardLight) {
  auto start = ShadowStart{P};
  if (point.shadowOrigin && towardLight.dot(point.N) > Real{0}) {
    start.origin = smoothShadowOrigin(P, *point.shadowOrigin, Ng, towardLight);
    start.terminatorOrigin = towardLight.dot(Ng) < Real{0} ? point.primitive : nullptr;
  }
  start.origin = startNearViewer({P, point.E, point.I, Ng, surfaceMagnitude}, start.origin, towardLight);
  return start;
}

// Starts each shadow ray of a shading call where shadowStart does.
class ShadowStartOccluder : public Occluder {
public:
  ShadowStartOccluder(Occluder const* answering, SurfacePoint const& point) : answering(answering), point(point) {}

  GMANColor transmission(GMANLight const& light, GMANPoint const& P, GMANVector const& towardLight,
                         GMANVector const& Ng, Real distance, Real surfaceMagnitude) const override {
    const auto start = startOn(point, P, Ng, surfaceMagnitude, towardLight);
    return transmissionFrom(start, *answering, light, towardLight, Ng, distance, surfaceMagnitude);
  }

  std::uint32_t domeLightSamples() const override { return answering->domeLightSamples(); }

private:
  Occluder const* answering;
  SurfacePoint const& point;
};

// Binds the rays of a shading call to env: the occluder, behind a
// ShadowStartOccluder held in holder, the tracer and the indirect light. holder
// and point outlive env's use.
void bindRays(GMANSurfaceEnv& env, std::optional<ShadowStartOccluder>& holder, SurfacePoint const& point,
              Occluder const* occluder, Tracer const* tracer, GMANColor const* indirect) {
  env.occluder = occluder;
  if (occluder != nullptr) {
    holder.emplace(occluder, point);
    env.occluder = &*holder;
  }
  env.tracer = tracer;
  env.indirect = indirect;
}

} // namespace

ShadowStart shadowStart(SurfacePoint const& point, GMANVector const& towardLight) {
  return startOn(point, point.P, point.Ng, point.surfaceMagnitude, towardLight);
}

GMANPoint rayStart(SurfacePoint const& point, GMANVector const& w) {
  return startNearViewer({point.P, point.E, point.I, point.Ng, point.surfaceMagnitude}, point.P, w);
}

Shading shade(Appearance const& appearance, SurfacePoint const& point, GMANMatrix4 const& cameraToWorld,
              Occluder const* occluder, Tracer const* tracer, GMANColor const* indirect) {
  auto env = fillEnv(appearance, point, cameraToWorld);
  auto shadowStartOccluder = std::optional<ShadowStartOccluder>();
  bindRays(env, shadowStartOccluder, point, occluder, tracer, indirect);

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
  auto shadowStartOccluder = std::optional<ShadowStartOccluder>();
  bindRays(env, shadowStartOccluder, point, occluder, tracer, indirect);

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
    return GMANColor(std::clamp(Cs.getRed(), Real(0.0), Real(1.0)), std::clamp(Cs.getGreen(), Real(0.0), Real(1.0)),
                     std::clamp(Cs.getBlue(), Real(0.0), Real(1.0)));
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
  const auto env = fillQueryEnv(appearance, point, cameraToWorld);
  return appearance.shader->bsdf(env).withBaseNormal(point.N);
}

GMANColor opacity(Appearance const& appearance, SurfacePoint const& point, GMANMatrix4 const& cameraToWorld) {
  if (!appearance.shader) {
    return point.Os.value_or(appearance.Os);
  }
  const auto env = fillQueryEnv(appearance, point, cameraToWorld);
  return appearance.shader->computeOi(env);
}

} // namespace gman
