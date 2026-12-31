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
 * surface plastic(float Ka=1, Kd=.5, Ks=.5, roughness=.1;
 *                 color specularcolor=1)
 * {
 *   normal Nf = faceforward(normalize(N), I);
 *   vector Vf = -normalize(I);
 *   Oi = Os;
 *   Ci = Os * (Cs*(Ka*ambient() + Kd*(diffuse(Nf) + indirectDiffuse()))
 *              + specularcolor*Ks*specular(Nf, Vf, roughness));
 * }
 *
 * The standard RenderMan plastic shader: a diffuse base tinted by Cs, plus
 * a specular highlight tinted by specularcolor (not Cs -- this is what
 * makes plastic look like plastic instead of metal).
 *
 * The path tracer samples, and the ray tracer lights through, one Lambert lobe
 * of Kd * Cs under a coat of tint Ks * specularcolor, each clamped to [0, 1], at
 * the alpha roughness maps to. The specular() of the listing is the z-buffer's
 * highlight alone. The coat is a GGX reflection weighted by F, the dielectric
 * Fresnel reflectance of an interface from index 1 into eta, taken at the half
 * vector of the view and light directions. The coat scales the Lambert lobe by
 * 1 - tint * F per channel, F there taken at the view. eta is a float
 * parameter that a scene declares inline, 1.5 by default and for a value that
 * is not finite or not above 0. A value above 0 and below 1 counts as 1, and
 * the coat then reflects nothing:
 *
 *   Surface "plastic" "float eta" [1.33]
 *
 * At eta 1.5, F is 0.04 facing the viewer and 1 at grazing incidence. A Ks of 0
 * reflects nothing through the coat. computeCi, the ray tracer's shadow rays,
 * the radiosity pass and albedo do not use eta or the coat: albedo is Kd * Cs.
 */
namespace gmanshader {

class plastic : public GMANSurfaceShader {
public:
  explicit plastic(GMANParameterList const& parameters)
      : ka(getFloatParam(parameters, RI_KA, 1.0)), kd(getFloatParam(parameters, RI_KD, 0.5)),
        ks(getFloatParam(parameters, RI_KS, 0.5)), roughness(getFloatParam(parameters, RI_ROUGHNESS, 0.1)),
        specularcolor(getColorParam(parameters, RI_SPECULARCOLOR, gman::kWhite)), eta(getEtaParam(parameters)) {}

  void illuminance(int i, GMANVector L, GMANColor Cl, GMANColor Ol);

  GMANColor computeCi(GMANSurfaceEnv const& se) const override;
  GMANColor computeOi(GMANSurfaceEnv const& se) const override;
  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override;
  bool definesBSDF() const override { return true; }

private:
  gman::Real const ka;
  gman::Real const kd;
  gman::Real const ks;
  gman::Real const roughness;
  GMANColor const specularcolor;
  gman::Real const eta;
};

void plastic::illuminance(int /*i*/, GMANVector /*L*/, GMANColor /*Cl*/, GMANColor /*Ol*/) {
  // Unused: computeCi sums lights itself via env.ambient()/diffuse()/
  // specular(), the C++-shader equivalent of an SL illuminance() loop.
}

GMANColor plastic::computeCi(GMANSurfaceEnv const& se) const {
  auto nf = se.faceforward(se.N, se.I, se.Ng);
  auto vf = GMANVector(-se.I.getX(), -se.I.getY(), -se.I.getZ());
  vf = gman::normalized(vf).value_or(vf);

  auto diffuseTerm = se.ambient();
  diffuseTerm = diffuseTerm * ka;
  auto d = se.diffuse(nf) + se.indirectDiffuse();
  d = d * kd;
  diffuseTerm = diffuseTerm + d;

  auto specularTerm = se.specular(nf, vf, roughness);
  specularTerm = specularTerm * ks;
  auto tintedSpecular =
      GMANColor(specularcolor.getRed() * specularTerm.getRed(), specularcolor.getGreen() * specularTerm.getGreen(),
                specularcolor.getBlue() * specularTerm.getBlue());

  auto lit = GMANColor(se.Cs.getRed() * diffuseTerm.getRed() + tintedSpecular.getRed(),
                       se.Cs.getGreen() * diffuseTerm.getGreen() + tintedSpecular.getGreen(),
                       se.Cs.getBlue() * diffuseTerm.getBlue() + tintedSpecular.getBlue());

  return GMANColor(se.Os.getRed() * lit.getRed(), se.Os.getGreen() * lit.getGreen(), se.Os.getBlue() * lit.getBlue());
}

GMANColor plastic::computeOi(GMANSurfaceEnv const& se) const { return se.Os; }

// A Lambert lobe of Kd*Cs under a coat of Ks*specularcolor: the coat scales
// the Lambert lobe by 1 - tint * F, F taken at the view, so for eta from 1 to 3
// the two reflect at most 1.001 times the light that arrives. albedo (the base
// default's bsdf(se).rhoD()) is Kd*Cs exactly, as the coat does not enter rhoD.
gman::BSDF plastic::bsdf(GMANSurfaceEnv const& se) const {
  auto builder = gman::BSDFBuilder(se.N);
  const auto d = clampAlbedo(GMANColor(kd * se.Cs.getRed(), kd * se.Cs.getGreen(), kd * se.Cs.getBlue()));
  const auto s =
      clampAlbedo(GMANColor(ks * specularcolor.getRed(), ks * specularcolor.getGreen(), ks * specularcolor.getBlue()));
  addPlasticLobes(builder, d, s, roughness, eta);
  return builder.build();
}

} // namespace gmanshader

static GMANLoadableObjectInfo loadableInfo = {
    "Plastic surface shader",
    "John Cairns <john@2ad.com>",
    "A GMAN SurfaceShader for plastic surfaces: diffuse base plus a "
    "specularcolor-tinted specular highlight.",
};

extern "C" GMAN_PLUGIN_EXPORT GMANLoadableObjectInfo* GMANGetLoadableInfo(void) { return &loadableInfo; }

extern "C" GMAN_PLUGIN_EXPORT GMANShader* GMANLoadShader(GMANParameterList const& parameters,
                                                         gman::TextureResolver const&) {
  return new gmanshader::plastic(parameters);
}

extern "C" GMAN_PLUGIN_EXPORT void GMANDestroyShader(GMANShader* shader) { delete shader; }
