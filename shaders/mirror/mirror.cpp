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
 * surface mirror(float Kr=1)
 * {
 *   normal Nf = faceforward(normalize(N), I);
 *   vector R = reflect(I, Nf);
 *   Oi = Os;
 *   Ci = Os * Cs * Kr * trace(P, R);
 * }
 *
 * The ray carries as its weight the factor on its colour, Os*Cs*Kr, with Os
 * clamped as the composite clamps it.
 *
 * A real reflection, through trace() (gmantrace.h), rather than
 * shinymetal's texture environment-map lookup. Kr reuses the existing
 * standard token.
 *
 * A surface shaded without rays (gman::untraced), as under the z-buffer,
 * reflects no scene and reads as polished metal: shinymetal without a map,
 * times Kr.
 *
 *   normal Nf = faceforward(normalize(N), I);
 *   vector V = -normalize(I);
 *   Oi = Os;
 *   Ci = Os * Cs * Kr * (ambient() + specular(Nf, V, 0.1));
 *
 * Under no light it is black, as metal is.
 */
namespace gmanshader {

constexpr gman::Real kHighlightRoughness = 0.1f;

class mirror : public GMANSurfaceShader {
public:
  explicit mirror(GMANParameterList const& parameters) : kr(getFloatParam(parameters, RI_KR, 1.0)) {}

  GMANColor computeCi(GMANSurfaceEnv const& se) const override;
  GMANColor computeOi(GMANSurfaceEnv const& se) const override;
  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override;
  bool definesBSDF() const override { return true; }

private:
  gman::Real const kr;
};

GMANColor mirror::computeCi(GMANSurfaceEnv const& se) const {
  auto n = GMANVector(se.N.getX(), se.N.getY(), se.N.getZ());
  n = gman::normalized(n).value_or(n);
  const auto nf = se.faceforward(n, se.I, se.Ng);
  if (gman::untraced(se)) {
    const auto light = se.ambient() + se.specular(nf, -se.I, kHighlightRoughness);
    return se.Os * se.Cs * light * kr;
  }
  const auto r = se.reflect(se.I, nf);
  const auto traced = se.trace(r, gman::clampCoverage(se.Os) * se.Cs * kr);

  return GMANColor(se.Os.getRed() * se.Cs.getRed() * kr * traced.getRed(),
                   se.Os.getGreen() * se.Cs.getGreen() * kr * traced.getGreen(),
                   se.Os.getBlue() * se.Cs.getBlue() * kr * traced.getBlue());
}

GMANColor mirror::computeOi(GMANSurfaceEnv const& se) const { return se.Os; }

// One mirror lobe of Kr*Cs, clamped by addMirror: RSL's mirror() scales
// trace() by Kr alone, and Os stays out, as computeCi's own Os factor does
// not reach the path tracer's BSDF. albedo (the base default's
// bsdf(se).rhoD()) is exactly black, since rhoD counts only Lambert lobes.
gman::BSDF mirror::bsdf(GMANSurfaceEnv const& se) const {
  auto builder = gman::BSDFBuilder(se.N);
  builder.addMirror(GMANColor(kr * se.Cs.getRed(), kr * se.Cs.getGreen(), kr * se.Cs.getBlue()));
  return builder.build();
}

} // namespace gmanshader

static GMANLoadableObjectInfo loadableInfo = {
    "Mirror surface shader",
    "John Cairns <john@2ad.com>",
    "A GMAN SurfaceShader for a real reflection: Kr scales the colour "
    "trace() finds along the reflected ray, rather than shinymetal's "
    "texture environment-map lookup.",
};

extern "C" GMAN_PLUGIN_EXPORT GMANLoadableObjectInfo* GMANGetLoadableInfo(void) { return &loadableInfo; }

extern "C" GMAN_PLUGIN_EXPORT GMANShader* GMANLoadShader(GMANParameterList const& parameters,
                                                         gman::TextureResolver const&) {
  return new gmanshader::mirror(parameters);
}

extern "C" GMAN_PLUGIN_EXPORT void GMANDestroyShader(GMANShader* shader) { delete shader; }
