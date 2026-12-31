/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026 Shriraj <shriraj399@gmail.com>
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
#include <cmath>
#include <string_view>

#include "gman/export.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanloadable.h"
#include "gmanlog.h"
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
 * surface translucent(float Ka = 1, Kd = 0.5, Kt = 0.5, Ks = 0,
 *                     roughness = 0.1; color specularcolor = 1)
 * {
 *   normal Nf = faceforward(normalize(N), I);
 *   vector Vf = -normalize(I);
 *   Oi = Os;
 *   Ci = Os * (Cs * (Ka*ambient() + Kd*(diffuse(Nf) + indirectDiffuse())
 *                    + Kt*diffuse(-Nf))
 *              + specularcolor*Ks*specular(Nf, Vf, roughness));
 * }
 *
 * A thin surface that reflects diffuse light on the side it arrives from by
 * Kd and passes it diffusely to the other side by Kt, so a sheet lit from
 * behind glows, with plastic's specular highlight on top. Kt is not a
 * standard token, so a scene declares it inline; Ks, roughness and
 * specularcolor are standard tokens:
 *
 *   Surface "translucent" "Kd" [0.5] "float Kt" [0.5] "Ks" [0.5]
 *           "roughness" [0.1] "specularcolor" [1 1 1]
 *
 * Kd clamps to [0, 1] and Kt to [0, 1 - Kd], so the diffuse lobes reflect and
 * transmit at most the light that arrives; every non-finite value maps to 0.
 * When a supplied coefficient differs from the one used, the shader logs one
 * warning with the values supplied and the values used. An omitted Kt clamps
 * without a warning. Ks defaults to 0, which adds no highlight, and is neither
 * clamped nor warned about. specularcolor tints the highlight and Os scales
 * it; Cs does not tint it.
 *
 * The path tracer samples, and the ray tracer lights through, one Lambert lobe
 * of Kd * Cs, one diffuse transmission lobe of Kt * Cs and, when Ks is above 0,
 * a coat of tint s at the alpha roughness maps to. The specular() of the listing
 * is the z-buffer's highlight alone. Here s is Ks * specularcolor clamped to
 * [0, 1]. The coat is a GGX reflection weighted by F, the dielectric Fresnel
 * reflectance of an interface from index 1 into eta, taken at the half vector
 * of the view and light directions. The coat scales both diffuse lobes by
 * 1 - s * F per channel, F there taken at the view, so for eta from 1 to 3 the
 * BSDF reflects and transmits at most 1.001 times the light that arrives. eta
 * is a float parameter that a scene declares inline, 1.5 by default and for a
 * value that is not finite or not above 0. A value above 0 and below 1 counts
 * as 1, and the coat then reflects nothing:
 *
 *   Surface "translucent" "Kd" [0.5] "float Kt" [0.5] "Ks" [0.5]
 *           "float eta" [1.33]
 *
 * A lit sheet lights what lies behind it. For a hit of a shader whose
 * definesBSDF() is true, the ray tracer gathers the sheet's glow over the
 * directions of that hit's BSDF. For any other hit, for a dome light and at
 * Option "raytracer" "integer gathersamples" 0, it attenuates the shadow ray
 * crossing the sheet by Kt * Cs at Os 1 and by (1 - Os) + Os * Kt * Cs in
 * general. The highlight does not enter the shadow ray, the radiosity pass or
 * albedo. Under the radiosity pass the ray tracer also adds Kt * Cs times the
 * pass's light on the far side of the sheet.
 */
namespace gmanshader {

namespace {

constexpr gman::Real kDefaultKd = 0.5f;
constexpr gman::Real kDefaultKt = 0.5f;
constexpr gman::Real kDefaultKs = 0;
constexpr gman::Real kDefaultRoughness = 0.1f;
constexpr gman::Real kDefaultSpecularChannel = 1;

gman::Real coefficient(gman::Real value) {
  return std::isfinite(value) ? std::clamp(value, gman::Real{0}, gman::Real{1}) : gman::Real{0};
}

bool supplied(GMANParameterList const& parameters, std::string_view name) { return !parameters.floats(name).empty(); }

gman::Real limitedToHeadroom(gman::Real kd, gman::Real kt) {
  if (kd + kt > gman::Real{1}) {
    return gman::Real{1} - kd;
  }
  return kt;
}

struct Coefficients {
  gman::Real kd;
  gman::Real kt;
};

Coefficients coefficientsOf(GMANParameterList const& parameters) {
  const auto givenKd = getFloatParam(parameters, RI_KD, kDefaultKd);
  const auto givenKt = getFloatParam(parameters, "Kt", kDefaultKt);
  const auto kd = coefficient(givenKd);
  const auto kt = limitedToHeadroom(kd, coefficient(givenKt));
  const auto changedKd = supplied(parameters, RI_KD) && givenKd != kd;
  const auto changedKt = supplied(parameters, "Kt") && givenKt != kt;
  if (changedKd || changedKt) {
    warningOnce("translucent: Kd {:.3g} and Kt {:.3g} must each lie in [0, 1] and sum to at most 1; using Kd {:.3g} "
                "and Kt {:.3g}",
                givenKd, givenKt, kd, kt);
  }
  return {kd, kt};
}

} // namespace

class translucent : public GMANSurfaceShader {
public:
  explicit translucent(GMANParameterList const& parameters) : translucent(parameters, coefficientsOf(parameters)) {}

  GMANColor computeCi(GMANSurfaceEnv const& se) const override;
  GMANColor computeOi(GMANSurfaceEnv const& se) const override;
  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override;
  bool definesBSDF() const override { return true; }

private:
  translucent(GMANParameterList const& parameters, Coefficients const& coefficients)
      : ka(getFloatParam(parameters, RI_KA, 1.0)), kd(coefficients.kd), kt(coefficients.kt),
        ks(getFloatParam(parameters, RI_KS, kDefaultKs)),
        roughness(getFloatParam(parameters, RI_ROUGHNESS, kDefaultRoughness)),
        specularcolor(
            getColorParam(parameters, RI_SPECULARCOLOR,
                          GMANColor(kDefaultSpecularChannel, kDefaultSpecularChannel, kDefaultSpecularChannel))),
        eta(getEtaParam(parameters)) {}

  const gman::Real ka;
  const gman::Real kd;
  const gman::Real kt;
  const gman::Real ks;
  const gman::Real roughness;
  const GMANColor specularcolor;
  const gman::Real eta;
};

GMANColor translucent::computeCi(GMANSurfaceEnv const& se) const {
  const auto nf = se.faceforward(se.N, se.I, se.Ng);
  auto vf = GMANVector(-se.I.getX(), -se.I.getY(), -se.I.getZ());
  vf = gman::normalized(vf).value_or(vf);
  auto lit = se.ambient() * ka;
  lit = lit + (se.diffuse(nf) + se.indirectDiffuse()) * kd;
  lit = lit + se.diffuse(-nf) * kt;
  auto highlight = GMANColor();
  if (ks != gman::Real{0}) {
    highlight = se.specular(nf, vf, roughness) * ks;
  }
  return se.Cs * se.Os * lit + se.Os * specularcolor * highlight;
}

GMANColor translucent::computeOi(GMANSurfaceEnv const& se) const { return se.Os; }

gman::BSDF translucent::bsdf(GMANSurfaceEnv const& se) const {
  auto builder = gman::BSDFBuilder(se.N);
  const auto d = clampAlbedo(se.Cs * kd);
  const auto t = clampAlbedo(se.Cs * kt);
  builder.addLambert(d);
  builder.addDiffuseTransmission(t);
  if (!(ks > gman::Real{0})) {
    return builder.build();
  }
  const auto s = clampAlbedo(specularcolor * ks);
  builder.addCoat(s, alphaFromRoughness(roughness), eta);
  return builder.build();
}

} // namespace gmanshader

static GMANLoadableObjectInfo loadableInfo = {
    "Translucent surface shader",
    "Shriraj and John Cairns",
    "A thin surface shader with diffuse transmission and a specular highlight.",
};

extern "C" GMAN_PLUGIN_EXPORT GMANLoadableObjectInfo* GMANGetLoadableInfo(void) { return &loadableInfo; }

extern "C" GMAN_PLUGIN_EXPORT GMANShader* GMANLoadShader(GMANParameterList const& parameters,
                                                         gman::TextureResolver const&) {
  return new gmanshader::translucent(parameters);
}

extern "C" GMAN_PLUGIN_EXPORT void GMANDestroyShader(GMANShader* shader) { delete shader; }
