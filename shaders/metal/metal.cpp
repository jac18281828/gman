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
 * surface metal(float Ka=1, Ks=1, roughness=.1; color specularcolor=1)
 * {
 *   normal Nf = faceforward(normalize(N), I);
 *   vector Vf = -normalize(I);
 *   Oi = Os;
 *   Ci = Os * Cs * (Ka*ambient() + specularcolor*Ks*specular(Nf, Vf, roughness));
 * }
 *
 * The standard RenderMan metal shader: no diffuse term -- a metal's color
 * comes entirely from its (Cs-tinted) specular response, unlike plastic's
 * Cs-tinted diffuse base plus separately-tinted highlight.
 *
 * The path tracer samples, and the ray tracer lights through, one GGX lobe of
 * Ks * specularcolor * Cs, clamped to [0, 1], at the alpha roughness maps to.
 * The specular() of the listing is the z-buffer's highlight alone.
 */
namespace gmanshader {

class metal : public GMANSurfaceShader {
public:
  explicit metal(GMANParameterList const& parameters)
      : ka(getFloatParam(parameters, RI_KA, 1.0)), ks(getFloatParam(parameters, RI_KS, 1.0)),
        roughness(getFloatParam(parameters, RI_ROUGHNESS, 0.1)),
        specularcolor(getColorParam(parameters, RI_SPECULARCOLOR, gman::kWhite)) {}

  void illuminance(int i, GMANVector L, GMANColor Cl, GMANColor Ol);

  GMANColor computeCi(GMANSurfaceEnv const& se) const override;
  GMANColor computeOi(GMANSurfaceEnv const& se) const override;
  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override;
  bool definesBSDF() const override { return true; }

private:
  gman::Real const ka;
  gman::Real const ks;
  gman::Real const roughness;
  GMANColor const specularcolor;
};

void metal::illuminance(int /*i*/, GMANVector /*L*/, GMANColor /*Cl*/, GMANColor /*Ol*/) {
  // Unused: computeCi sums lights itself via env.ambient()/specular(),
  // the C++-shader equivalent of an SL illuminance() loop.
}

GMANColor metal::computeCi(GMANSurfaceEnv const& se) const {
  auto nf = se.faceforward(se.N, se.I, se.Ng);
  auto vf = GMANVector(-se.I.getX(), -se.I.getY(), -se.I.getZ());
  vf = gman::normalized(vf).value_or(vf);

  auto lit = se.ambient();
  lit = lit * ka;

  auto specularTerm = se.specular(nf, vf, roughness);
  specularTerm = specularTerm * ks;
  lit = lit + GMANColor(specularcolor.getRed() * specularTerm.getRed(),
                        specularcolor.getGreen() * specularTerm.getGreen(),
                        specularcolor.getBlue() * specularTerm.getBlue());

  return GMANColor(se.Os.getRed() * se.Cs.getRed() * lit.getRed(), se.Os.getGreen() * se.Cs.getGreen() * lit.getGreen(),
                   se.Os.getBlue() * se.Cs.getBlue() * lit.getBlue());
}

GMANColor metal::computeOi(GMANSurfaceEnv const& se) const { return se.Os; }

// One GGX lobe of Ks*specularcolor*Cs, clamped: no diffuse term, so
// albedo (the base default's bsdf(se).rhoD()) is exactly black.
gman::BSDF metal::bsdf(GMANSurfaceEnv const& se) const {
  auto builder = gman::BSDFBuilder(se.N);
  const auto weight = clampAlbedo(GMANColor(ks * specularcolor.getRed() * se.Cs.getRed(),
                                            ks * specularcolor.getGreen() * se.Cs.getGreen(),
                                            ks * specularcolor.getBlue() * se.Cs.getBlue()));
  builder.addGGX(weight, alphaFromRoughness(roughness));
  return builder.build();
}

} // namespace gmanshader

static GMANLoadableObjectInfo loadableInfo = {
    "Metal surface shader",
    "John Cairns <john@2ad.com>",
    "A GMAN SurfaceShader for metal surfaces: Cs-tinted specular response, "
    "no diffuse term.",
};

extern "C" GMAN_PLUGIN_EXPORT GMANLoadableObjectInfo* GMANGetLoadableInfo(void) { return &loadableInfo; }

extern "C" GMAN_PLUGIN_EXPORT GMANShader* GMANLoadShader(GMANParameterList const& parameters,
                                                         gman::TextureResolver const&) {
  return new gmanshader::metal(parameters);
}

extern "C" GMAN_PLUGIN_EXPORT void GMANDestroyShader(GMANShader* shader) { delete shader; }
