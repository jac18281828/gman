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
 * Kd clamps to [0, 1] and Kt to [0, 1 - Kd], so the diffuse lobes return no
 * more light than they receive; every non-finite value maps to 0. When a
 * coefficient the scene supplies differs from the one used, the shader logs
 * one warning naming the values given and the values used. A Kt the scene
 * omits clamps without a warning. Ks defaults to 0, which adds no highlight,
 * and is neither clamped nor warned about. specularcolor tints the highlight,
 * Cs does not, and Os scales it.
 *
 * The path tracer samples one Lambert lobe of Kd * Cs, one diffuse
 * transmission lobe of Kt * Cs and, when Ks is above 0, one GGX lobe of
 * k * Ks * specularcolor at the alpha roughness maps to. The scalar k is the
 * least (1 - (Kd + Kt) * Cs) / (Ks * specularcolor) over the channels where
 * Ks * specularcolor is above 0, at most 1, so the three weights sum to at
 * most 1 in every channel and the closure returns no more light than it
 * receives. Where (Kd + Kt) * Cs is 1 or more in a channel the highlight is
 * black. The ray tracer attenuates a shadow ray crossing the sheet by
 * Kt * Cs at Os 1 and by (1 - Os) + Os * Kt * Cs in general, so a lit sheet
 * lights what lies behind it; the highlight does not enter the shadow ray,
 * the radiosity pass or albedo.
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
                          GMANColor(kDefaultSpecularChannel, kDefaultSpecularChannel, kDefaultSpecularChannel))) {}

  const RtFloat ka;
  const RtFloat kd;
  const RtFloat kt;
  const RtFloat ks;
  const RtFloat roughness;
  const GMANColor specularcolor;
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
  return GMANColor(se.Cs.getRed() * se.Os.getRed() * lit.getRed() +
                       se.Os.getRed() * specularcolor.getRed() * highlight.getRed(),
                   se.Cs.getGreen() * se.Os.getGreen() * lit.getGreen() +
                       se.Os.getGreen() * specularcolor.getGreen() * highlight.getGreen(),
                   se.Cs.getBlue() * se.Os.getBlue() * lit.getBlue() +
                       se.Os.getBlue() * specularcolor.getBlue() * highlight.getBlue());
}

GMANColor translucent::computeOi(GMANSurfaceEnv const& se) const { return se.Os; }

gman::BSDF translucent::bsdf(GMANSurfaceEnv const& se) const {
  auto closure = gman::BSDF(se.N);
  const auto d = clampAlbedo(GMANColor(kd * se.Cs.getRed(), kd * se.Cs.getGreen(), kd * se.Cs.getBlue()));
  const auto t = clampAlbedo(GMANColor(kt * se.Cs.getRed(), kt * se.Cs.getGreen(), kt * se.Cs.getBlue()));
  closure.addLambert(d);
  closure.addDiffuseTransmission(t);
  if (!(ks > RtFloat{0})) {
    return closure;
  }
  const auto s =
      clampAlbedo(GMANColor(ks * specularcolor.getRed(), ks * specularcolor.getGreen(), ks * specularcolor.getBlue()));
  const auto k = ggxHeadroom(clampAlbedo(d + t), s);
  closure.addGGX(GMANColor(k * s.getRed(), k * s.getGreen(), k * s.getBlue()), alphaFromRoughness(roughness));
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
