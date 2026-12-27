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
#include <cmath>

#include "gman/export.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmancomposite.h"
#include "gmanloadable.h"
#include "gmanparameterlist.h"
#include "gmanreal.h"
#include "gmanshader.h"
#include "gmanshaderenvironment.h"
#include "gmanshaderparams.h"
#include "gmansurfaceshader.h"
#include "gmantexture.h"
#include "gmanuntraced.h"
#include "gmanvector.h"
#include "ri.h"

/**
 * surface glass(float eta=1.5, Kr=1, Kt=1)
 * {
 *   normal Nf = faceforward(normalize(N), I);
 *   float e = (Ng . I < 0) ? 1/eta : eta;
 *   vector Rr = reflect(I, Nf);
 *   vector Rt = refract(I, Nf, e);
 *   float kr, kt;
 *   fresnel(I, Nf, e, kr, kt);   // kr=1, kt=0 at TIR
 *   kr *= Kr;
 *   kt *= Kt;
 *   Oi = Os;
 *   Ci = Os * (kr*trace(P, Rr) + kt*trace(P, Rt));
 * }
 *
 * Each ray carries as its weight the factor on its colour, Os*kr and Os*kt,
 * with Os clamped as the composite clamps it.
 *
 * A surface shaded without rays (gman::untraced), as under the z-buffer,
 * takes instead:
 *
 *   normal Nf = faceforward(normalize(N), I);
 *   vector V = -normalize(I);
 *   float F, T;
 *   fresnel(I, Nf, 1/eta, F, T);
 *   color highlight = (Ng . I < 0) ? specular(Nf, V, 0.01) : 0;
 *   Oi = Os * (1 - Kt*(1 - F));
 *   Ci = Os * Kr * (F*ambient() + highlight);
 *
 * What stands behind the glass shows through it, as opaque as the face is to
 * a shadow ray, and the edge reflects the ambient light, which stands for the
 * scene around it. Both faces take the ratio 1/eta, and the outside face
 * alone has a highlight. For ambient light of at most 1, Ci without its
 * highlight is at most Oi in every channel.
 *
 * The parameters and their defaults are those of BMRT's glass shader: eta
 * is the index of refraction, Kr scales the reflected ray and Kt the
 * refracted one. Kr is a standard token; eta and Kt are not, so a scene
 * declares them inline:
 *
 *   Surface "glass" "float eta" [1.33] "float Kt" [0.5] "Kr" [0.3]
 *
 * Kr and Kt clamp to [0, 1], a NaN to 0. An eta that is not finite or not
 * above 0 becomes 1.5; any other eta clamps to [0.01, 100]. The ray tracer
 * and the path tracer read the same three values: the path tracer samples
 * one dielectric lobe of reflection weight Kr, transmission weight Kt and
 * index eta.
 *
 * A shadow ray crossing glass passes Kt * (1 - F) of the light at each
 * face, F the Fresnel reflectance at the ray's angle to the face with
 * index eta behind it. Kr carries no light through the glass.
 *
 * No branch for total internal reflection: fresnel() already returns
 * kr=1, kt=0 there, so kt*trace(Rt) contributes exactly zero regardless
 * of what refract()'s own zero-vector return finds, and Kr alone scales
 * the reflected ray.
 */
namespace gmanshader {

constexpr gman::Real kDefaultEta = 1.5f;
constexpr gman::Real kMinEta = 0.01f;
constexpr gman::Real kMaxEta = 100.0f;
constexpr gman::Real kHighlightRoughness = 0.01f;

class glass : public GMANSurfaceShader {
public:
  explicit glass(GMANParameterList const& parameters);

  GMANColor computeCi(GMANSurfaceEnv const& se) const override;
  GMANColor computeOi(GMANSurfaceEnv const& se) const override;
  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override;
  bool definesBSDF() const override { return true; }

private:
  gman::Real outsideReflectance(GMANSurfaceEnv const& se, GMANVector const& nf) const;
  GMANColor untracedCi(GMANSurfaceEnv const& se, GMANVector const& nf, bool outside) const;

  gman::Real const indexOfRefraction;
  gman::Real const reflectScale;
  gman::Real const transmitScale;
};

namespace {

gman::Real sanitizedEta(gman::Real eta) {
  if (!(std::isfinite(eta) && eta > 0.0f)) {
    return kDefaultEta;
  }
  return std::clamp(eta, kMinEta, kMaxEta);
}

gman::Real sanitizedScale(gman::Real scale) {
  if (std::isnan(scale)) {
    return gman::Real{0};
  }
  return std::clamp(scale, gman::Real{0}, gman::Real{1});
}

// The unit shading normal, turned against the incident ray.
GMANVector facedNormal(GMANSurfaceEnv const& se) {
  auto n = GMANVector(se.N.getX(), se.N.getY(), se.N.getZ());
  n = gman::normalized(n).value_or(n);
  return se.faceforward(n, se.I, se.Ng);
}

} // namespace

glass::glass(GMANParameterList const& parameters)
    : indexOfRefraction(sanitizedEta(getFloatParam(parameters, "eta", kDefaultEta))),
      reflectScale(sanitizedScale(getFloatParam(parameters, RI_KR, 1.0f))),
      transmitScale(sanitizedScale(getFloatParam(parameters, "Kt", 1.0f))) {}

// The Fresnel reflectance at se's angle to nf with index eta behind the face.
gman::Real glass::outsideReflectance(GMANSurfaceEnv const& se, GMANVector const& nf) const {
  auto kr = gman::Real{0};
  auto kt = gman::Real{0};
  se.fresnel(se.I, nf, gman::Real{1} / indexOfRefraction, kr, kt);
  return kr;
}

GMANColor glass::untracedCi(GMANSurfaceEnv const& se, GMANVector const& nf, bool outside) const {
  auto light = se.ambient() * outsideReflectance(se, nf);
  if (outside) {
    light = light + se.specular(nf, -se.I, kHighlightRoughness);
  }
  return se.Os * light * reflectScale;
}

GMANColor glass::computeCi(GMANSurfaceEnv const& se) const {
  const auto nf = facedNormal(se);
  const auto ng = GMANVector(se.Ng.getX(), se.Ng.getY(), se.Ng.getZ());
  const auto outside = ng.dot(se.I) < (gman::Real)0.0;
  if (gman::untraced(se)) {
    return untracedCi(se, nf, outside);
  }
  const auto eta = outside ? ((gman::Real)1.0 / indexOfRefraction) : indexOfRefraction;

  const auto rr = se.reflect(se.I, nf);
  const auto rt = se.refract(se.I, nf, eta);

  auto kr = gman::Real{0.0};
  auto kt = gman::Real{0.0};
  se.fresnel(se.I, nf, eta, kr, kt);
  kr *= reflectScale;
  kt *= transmitScale;

  const auto coverage = gman::clampCoverage(se.Os);
  const auto tracedR = se.trace(rr, coverage * kr);
  const auto tracedT = se.trace(rt, coverage * kt);

  const auto combined =
      GMANColor(kr * tracedR.getRed() + kt * tracedT.getRed(), kr * tracedR.getGreen() + kt * tracedT.getGreen(),
                kr * tracedR.getBlue() + kt * tracedT.getBlue());
  return GMANColor(se.Os.getRed() * combined.getRed(), se.Os.getGreen() * combined.getGreen(),
                   se.Os.getBlue() * combined.getBlue());
}

GMANColor glass::computeOi(GMANSurfaceEnv const& se) const {
  if (!gman::untraced(se)) {
    return se.Os;
  }
  const auto passed = transmitScale * (gman::Real{1} - outsideReflectance(se, facedNormal(se)));
  return se.Os * (gman::Real{1} - passed);
}

// One dielectric lobe of reflection weight Kr, transmission weight Kt and
// index eta: glass reads no Cs, so the lobe carries no tint of its own. The
// normal faces the outside, Ng's side, since computeCi enters when Ng . I <
// 0; negating N where N and Ng disagree keeps the ray tracer and the path
// tracer agreeing about which side is which. An env with Ng zero leaves N as
// it is. albedo (the base default's bsdf(se).rhoD()) is exactly black, since
// rhoD counts only Lambert lobes.
gman::BSDF glass::bsdf(GMANSurfaceEnv const& se) const {
  const auto n = GMANVector(se.N.getX(), se.N.getY(), se.N.getZ());
  const auto ng = GMANVector(se.Ng.getX(), se.Ng.getY(), se.Ng.getZ());
  auto builder = gman::BSDFBuilder(n.dot(ng) < gman::Real{0} ? -n : n);
  builder.addDielectric(GMANColor(reflectScale, reflectScale, reflectScale),
                        GMANColor(transmitScale, transmitScale, transmitScale), indexOfRefraction);
  return builder.build();
}

} // namespace gmanshader

static GMANLoadableObjectInfo loadableInfo = {
    "Glass surface shader",
    "John Cairns <john@2ad.com>",
    "A GMAN SurfaceShader for real refraction and reflection: fresnel() "
    "weights trace() along the reflected and refracted rays; eta sets the "
    "index of refraction and Kr and Kt scale the reflected and refracted "
    "rays.",
};

extern "C" GMAN_PLUGIN_EXPORT GMANLoadableObjectInfo* GMANGetLoadableInfo(void) { return &loadableInfo; }

extern "C" GMAN_PLUGIN_EXPORT GMANShader* GMANLoadShader(GMANParameterList const& parameters,
                                                         gman::TextureResolver const&) {
  return new gmanshader::glass(parameters);
}

extern "C" GMAN_PLUGIN_EXPORT void GMANDestroyShader(GMANShader* shader) { delete shader; }
