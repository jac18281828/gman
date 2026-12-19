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

#include <string>

#include "gman/export.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanloadable.h"
#include "gmanparameterlist.h"
#include "gmanshader.h"
#include "gmanshaderenvironment.h"
#include "gmanshaderparams.h"
#include "gmansurfaceshader.h"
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
 * implementation without environment mapping behaves.
 */
namespace gmanshader {

class shinymetal : public GMANSurfaceShader {
public:
  explicit shinymetal(GMANParameterList const& parameters)
      : ka(getFloatParam(parameters, RI_KA, 1.0)), ks(getFloatParam(parameters, RI_KS, 1.0)),
        kr(getFloatParam(parameters, RI_KR, 1.0)), roughness(getFloatParam(parameters, RI_ROUGHNESS, 0.1)),
        texturename(getStringParam(parameters, RI_TEXTURENAME, std::string())) {}

  RtVoid illuminance(RtInt i, GMANVector L, GMANColor Cl, GMANColor Ol);

  GMANColor computeCi(GMANSurfaceEnv const& se) const override;
  GMANColor computeOi(GMANSurfaceEnv const& se) const override;
  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override;

private:
  RtFloat const ka;
  RtFloat const ks;
  RtFloat const kr;
  RtFloat const roughness;
  std::string const texturename;
};

RtVoid shinymetal::illuminance(RtInt /*i*/, GMANVector /*L*/, GMANColor /*Cl*/, GMANColor /*Ol*/) {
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

  if (!texturename.empty()) {
    auto reflected = se.reflect(se.I, nf);
    auto env = se.environment(texturename, se.toWorld(reflected));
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
  auto closure = gman::BSDF(se.N);
  const auto weight = clampAlbedo(GMANColor(ks * se.Cs.getRed(), ks * se.Cs.getGreen(), ks * se.Cs.getBlue()));
  closure.addGGX(weight, alphaFromRoughness(roughness));
  return closure;
}

} // namespace gmanshader

static GMANLoadableObjectInfo loadableInfo = {
    "Shiny metal surface shader",
    "John Cairns <john@2ad.com>",
    "A GMAN SurfaceShader for shiny metal surfaces: Cs-tinted specular "
    "response plus a world-space environment reflection.",
};

extern "C" GMAN_PLUGIN_EXPORT GMANLoadableObjectInfo* GMANGetLoadableInfo(void) { return &loadableInfo; }

extern "C" GMAN_PLUGIN_EXPORT GMANShader* GMANLoadShader(GMANParameterList const& parameters, gman::TextureRegistry&) {
  return new gmanshader::shinymetal(parameters);
}

extern "C" GMAN_PLUGIN_EXPORT void GMANDestroyShader(GMANShader* shader) { delete shader; }
