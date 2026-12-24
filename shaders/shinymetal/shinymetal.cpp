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

#include <memory>
#include <string>

#include "gman/export.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanloadable.h"
#include "gmanparameterlist.h"
#include "gmanreal.h"
#include "gmanshader.h"
#include "gmanshaderenvironment.h"
#include "gmanshaderparams.h"
#include "gmansurfaceshader.h"
#include "gmantexture.h"
#include "gmanvector.h"
#include "ri.h"

/**
 * surface shinymetal(float Ka=1, Ks=1, Kr=1, roughness=.1;
 *                     string texturename="")
 * {
 *   normal Nf = faceforward(normalize(N), I);
 *   vector V = -normalize(I);
 *   vector D = vtransform("current", "world", reflect(I, Nf));
 *   Ci = Os * Cs * (Ka*ambient() + Ks*specular(Nf, V, roughness)
 *                   + Kr*environment(texturename, D));
 *   Oi = Os;
 * }
 *
 * RISpec A.2.4. environment() is indexed in world space (D), so a
 * reflection stays put when the camera moves -- see toWorld's own
 * comment. An empty texturename skips the lookup and adds black, so
 * shinymetal degrades to metal (metal.cpp), as the RISpec says an
 * implementation without environment mapping behaves. A named texturename
 * resolves once, when the shader is built, through the gman::TextureResolver
 * that GMANLoadShader receives, and the shader holds the map for every
 * sample.
 *
 * The path tracer samples, and the ray tracer lights through, one GGX lobe of
 * Ks * Cs, clamped to [0, 1], at the alpha roughness maps to. The specular() of
 * the listing is the z-buffer's highlight alone.
 */
namespace gmanshader {

namespace {

std::shared_ptr<gman::Texture const> resolveNamed(gman::TextureResolver const& textures, std::string const& name) {
  if (name.empty()) {
    return nullptr;
  }
  return textures.resolve(name);
}

} // namespace

class shinymetal : public GMANSurfaceShader {
public:
  shinymetal(GMANParameterList const& parameters, gman::TextureResolver const& textures)
      : ka(getFloatParam(parameters, RI_KA, 1.0)), ks(getFloatParam(parameters, RI_KS, 1.0)),
        kr(getFloatParam(parameters, RI_KR, 1.0)), roughness(getFloatParam(parameters, RI_ROUGHNESS, 0.1)),
        environmentMap(resolveNamed(textures, getStringParam(parameters, RI_TEXTURENAME, std::string()))) {}

  void illuminance(int i, GMANVector L, GMANColor Cl, GMANColor Ol);

  GMANColor computeCi(GMANSurfaceEnv const& se) const override;
  GMANColor computeOi(GMANSurfaceEnv const& se) const override;
  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override;
  bool definesBSDF() const override { return true; }

private:
  gman::Real const ka;
  gman::Real const ks;
  gman::Real const kr;
  gman::Real const roughness;
  std::shared_ptr<gman::Texture const> const environmentMap;
};

void shinymetal::illuminance(int /*i*/, GMANVector /*L*/, GMANColor /*Cl*/, GMANColor /*Ol*/) {
  // Unused: computeCi sums lights itself via env.ambient()/specular(),
  // the C++-shader equivalent of an SL illuminance() loop.
}

GMANColor shinymetal::computeCi(GMANSurfaceEnv const& se) const {
  auto nf = se.faceforward(se.N, se.I, se.Ng);
  auto vf = GMANVector(-se.I.getX(), -se.I.getY(), -se.I.getZ());
  vf = gman::normalized(vf).value_or(vf);

  auto lit = se.ambient();
  lit = lit * ka;

  auto specularTerm = se.specular(nf, vf, roughness);
  specularTerm = specularTerm * ks;
  lit = lit + specularTerm;

  if (environmentMap) {
    auto reflected = se.reflect(se.I, nf);
    auto env = se.environment(*environmentMap, se.toWorld(reflected));
    env = env * kr;
    lit = lit + env;
  }

  return GMANColor(se.Os.getRed() * se.Cs.getRed() * lit.getRed(), se.Os.getGreen() * se.Cs.getGreen() * lit.getGreen(),
                   se.Os.getBlue() * se.Cs.getBlue() * lit.getBlue());
}

GMANColor shinymetal::computeOi(GMANSurfaceEnv const& se) const { return se.Os; }

// One GGX lobe of Ks*Cs, clamped: Kr and texturename stay out, since
// environment() lights the surface from a map the path tracer has none
// of. No diffuse term, so albedo (the base default's bsdf(se).rhoD()) is
// exactly black.
gman::BSDF shinymetal::bsdf(GMANSurfaceEnv const& se) const {
  auto builder = gman::BSDFBuilder(se.N);
  const auto weight = clampAlbedo(GMANColor(ks * se.Cs.getRed(), ks * se.Cs.getGreen(), ks * se.Cs.getBlue()));
  builder.addGGX(weight, alphaFromRoughness(roughness));
  return builder.build();
}

} // namespace gmanshader

static GMANLoadableObjectInfo loadableInfo = {
    "Shiny metal surface shader",
    "John Cairns <john@2ad.com>",
    "A GMAN SurfaceShader for shiny metal surfaces: Cs-tinted specular "
    "response plus a world-space environment reflection.",
};

extern "C" GMAN_PLUGIN_EXPORT GMANLoadableObjectInfo* GMANGetLoadableInfo(void) { return &loadableInfo; }

extern "C" GMAN_PLUGIN_EXPORT GMANShader* GMANLoadShader(GMANParameterList const& parameters,
                                                         gman::TextureResolver const& textures) {
  return new gmanshader::shinymetal(parameters, textures);
}

extern "C" GMAN_PLUGIN_EXPORT void GMANDestroyShader(GMANShader* shader) { delete shader; }
