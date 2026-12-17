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
#include "gmanshader.h"
#include "gmanshaderenvironment.h"
#include "gmanshaderparams.h"
#include "gmansurfaceshader.h"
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
 * The path tracer samples one Lambert lobe of Kd * Cs, one diffuse
 * transmission lobe of Kt * Cs and, when Ks is above 0, a coat of tint s at
 * the alpha roughness maps to. Here s is Ks * specularcolor clamped to
 * [0, 1]. The coat is a GGX reflection weighted by F, the dielectric Fresnel
 * reflectance of an interface from index 1 into eta, and it scales both
 * diffuse lobes by 1 - s * F per channel, so the closure reflects and
 * transmits at most the light that arrives. eta is a float parameter that a
 * scene declares inline, 1.5 by default and for a value that is not finite or
 * not above 0:
 *
 *   Surface "translucent" "Kd" [0.5] "float Kt" [0.5] "Ks" [0.5]
 *           "float eta" [1.33]
 *
 * Option "pathtracer" "integer fresnel" [0] replaces the coat with a flat GGX
 * lobe of weight k * s (gman::BSDF::withFlatCoats). Here c is (Kd + Kt) * Cs
 * clamped to [0, 1], and k is the least of (1 - c) / s over the channels where
 * s is above 0, at most 1, so the three weights sum to at most 1 in every
 * channel. That weight is 0 in each channel where s is 0 and in every channel
 * when c is 1 in a channel where s is above 0, because k is 0 then.
 *
 * The ray tracer attenuates a shadow ray crossing the sheet by Kt * Cs at Os 1
 * and by (1 - Os) + Os * Kt * Cs in general, so a lit sheet lights what lies
 * behind it. The highlight does not enter the shadow ray, the radiosity pass
 * or albedo.
 */
namespace gmanshader {

namespace {

constexpr RtFloat kDefaultKd = 0.5f;
constexpr RtFloat kDefaultKt = 0.5f;
constexpr RtFloat kDefaultKs = 0;
constexpr RtFloat kDefaultRoughness = 0.1f;
constexpr RtFloat kDefaultSpecularChannel = 1;

RtFloat coefficient(RtFloat value) {
  return std::isfinite(value) ? std::clamp(value, RtFloat{0}, RtFloat{1}) : RtFloat{0};
}

bool supplied(GMANParameterList const& parameters, std::string_view name) { return !parameters.floats(name).empty(); }

RtFloat limitedToHeadroom(RtFloat kd, RtFloat kt) {
  if (kd + kt > RtFloat{1}) {
    return RtFloat{1} - kd;
  }
  return kt;
}

struct Coefficients {
  RtFloat kd;
  RtFloat kt;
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

private:
  translucent(GMANParameterList const& parameters, Coefficients const& coefficients)
      : ka(getFloatParam(parameters, RI_KA, 1.0)), kd(coefficients.kd), kt(coefficients.kt),
        ks(getFloatParam(parameters, RI_KS, kDefaultKs)),
        roughness(getFloatParam(parameters, RI_ROUGHNESS, kDefaultRoughness)),
        specularcolor(
            getColorParam(parameters, RI_SPECULARCOLOR,
                          GMANColor(kDefaultSpecularChannel, kDefaultSpecularChannel, kDefaultSpecularChannel))),
        eta(getEtaParam(parameters)) {}

  const RtFloat ka;
  const RtFloat kd;
  const RtFloat kt;
  const RtFloat ks;
  const RtFloat roughness;
  const GMANColor specularcolor;
  const RtFloat eta;
};

GMANColor translucent::computeCi(GMANSurfaceEnv const& se) const {
  const auto nf = se.faceforward(se.N, se.I, se.Ng);
  auto vf = GMANVector(-se.I.getX(), -se.I.getY(), -se.I.getZ());
  vf = gman::normalized(vf).value_or(vf);
  auto lit = se.ambient() * ka;
  lit = lit + (se.diffuse(nf) + se.indirectDiffuse()) * kd;
  lit = lit + se.diffuse(-nf) * kt;
  auto highlight = GMANColor();
  if (ks != RtFloat{0}) {
    highlight = se.specular(nf, vf, roughness) * ks;
  }
  return se.Cs * se.Os * lit + se.Os * specularcolor * highlight;
}

GMANColor translucent::computeOi(GMANSurfaceEnv const& se) const { return se.Os; }

gman::BSDF translucent::bsdf(GMANSurfaceEnv const& se) const {
  auto closure = gman::BSDF(se.N);
  const auto d = clampAlbedo(se.Cs * kd);
  const auto t = clampAlbedo(se.Cs * kt);
  closure.addLambert(d);
  closure.addDiffuseTransmission(t);
  if (!(ks > RtFloat{0})) {
    return closure;
  }
  const auto s = clampAlbedo(specularcolor * ks);
  closure.addCoat(s, alphaFromRoughness(roughness), eta);
  return closure;
}

} // namespace gmanshader

static GMANLoadableObjectInfo loadableInfo = {
    "Translucent surface shader",
    "Shriraj and John Cairns",
    "A thin surface shader with diffuse transmission and a specular highlight.",
};

extern "C" GMAN_PLUGIN_EXPORT GMANLoadableObjectInfo* GMANGetLoadableInfo(void) { return &loadableInfo; }

extern "C" GMAN_PLUGIN_EXPORT GMANShader* GMANLoadShader(GMANParameterList const& parameters) {
  return new gmanshader::translucent(parameters);
}

extern "C" GMAN_PLUGIN_EXPORT RtVoid GMANDestroyShader(GMANShader* shader) { delete shader; }
