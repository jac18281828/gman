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
#include <optional>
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
#include "gmanshadingnormal.h"
#include "gmansurfaceshader.h"
#include "gmantexture.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

constexpr gman::Real kFrameTolerance = 1.0e-4;

} // namespace

/**
 * surface paintedplastic(float Ka=1, Kd=.5, Ks=.5, roughness=.1;
 *                        color specularcolor=1; string texturename="";
 *                        string opacityname="", normalname="";
 *                        float normalgreendown=0)
 * {
 *   normal Nn = (normalname == "") ? N : mapnormal(N, texture(normalname));
 *   normal Nf = faceforward(normalize(Nn), I);
 *   Oi = (opacityname == "") ? Os : Os * float texture(opacityname);
 *   Ci = Oi * (color texture(texturename) * Cs *
 *              (Ka*ambient() + Kd*(diffuse(Nf) + indirectDiffuse()))
 *              + specularcolor*Ks*specular(Nf, -normalize(I), roughness));
 * }
 *
 * plastic (plastic.cpp) with texturename tinting the diffuse base. An
 * empty texturename multiplies by white, degrading to plastic rather than
 * to black. A named opacityname cuts the surface out: the map's first
 * channel scales Os, and Ci scales with it. An empty opacityname, the
 * default, leaves Oi = Os.
 *
 * Each named map is resolved once, when the shader is built, through the
 * gman::TextureResolver that GMANLoadShader receives, and held for every
 * sample: a file that several instances name decodes once. An empty name
 * resolves nothing.
 *
 * A named normalname bends the shading normal by a tangent-space normal
 * map: the texel's channels, each c in [0, 1], decode to 2c - 1 along the
 * tangent, the bitangent and N. The tangent is dPdu and the bitangent dPdv,
 * each made perpendicular to N and the earlier axis. Green points up the
 * image, along -dPdv; a nonzero normalgreendown reads a DirectX map, green
 * along +dPdv. A degenerate dPdu or dPdv leaves N unbent, as an empty
 * normalname, the default, does. A bent normal that faces away from the
 * viewer turns toward the viewer by the least amount that puts the
 * reflection of the view direction above Ng (gman::ensureValidReflection),
 * so both renderers shade it from the viewer's side.
 *
 * The path tracer samples, and the ray tracer lights through, plastic's lobes
 * over the textured base: one Lambert lobe of Kd * Cs * texture under a coat of
 * tint Ks * specularcolor, with plastic's alpha, its "float eta" parameter and
 * its Fresnel weighting (plastic.cpp). The specular() of the listing is the
 * z-buffer's highlight alone. albedo is Kd * Cs * texture.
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

class paintedplastic : public GMANSurfaceShader {
public:
  paintedplastic(GMANParameterList const& parameters, gman::TextureResolver const& textures)
      : ka(getFloatParam(parameters, RI_KA, 1.0)), kd(getFloatParam(parameters, RI_KD, 0.5)),
        ks(getFloatParam(parameters, RI_KS, 0.5)), roughness(getFloatParam(parameters, RI_ROUGHNESS, 0.1)),
        specularcolor(getColorParam(parameters, RI_SPECULARCOLOR, gman::kWhite)), eta(getEtaParam(parameters)),
        baseMap(resolveNamed(textures, getStringParam(parameters, RI_TEXTURENAME, std::string()))),
        opacityMap(resolveNamed(textures, getStringParam(parameters, "opacityname", std::string()))),
        normalMap(resolveNamed(textures, getStringParam(parameters, "normalname", std::string()))),
        normalgreendown(getFloatParam(parameters, "normalgreendown", 0.0) != 0.0) {}

  void illuminance(int i, GMANVector L, GMANColor Cl, GMANColor Ol);

  GMANColor computeCi(GMANSurfaceEnv const& se) const override;
  GMANColor computeOi(GMANSurfaceEnv const& se) const override;
  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override;
  bool definesBSDF() const override { return true; }

private:
  GMANVector shadingNormal(GMANSurfaceEnv const& se) const;
  GMANColor baseColor(GMANSurfaceEnv const& se) const;

  gman::Real const ka;
  gman::Real const kd;
  gman::Real const ks;
  gman::Real const roughness;
  GMANColor const specularcolor;
  gman::Real const eta;
  std::shared_ptr<gman::Texture const> const baseMap;
  std::shared_ptr<gman::Texture const> const opacityMap;
  std::shared_ptr<gman::Texture const> const normalMap;
  bool const normalgreendown;
};

namespace {

GMANVector withoutComponent(GMANVector const& v, GMANVector const& unitAxis) { return v - unitAxis * v.dot(unitAxis); }

std::optional<GMANVector> unitVector(GMANVector v, gman::Real originalLength) {
  const auto length = gman::magnitude(v);
  if (!(length > kFrameTolerance * originalLength)) {
    return std::nullopt;
  }
  return v / length;
}

} // namespace

GMANVector paintedplastic::shadingNormal(GMANSurfaceEnv const& se) const {
  if (!normalMap) {
    return se.N;
  }

  auto n = GMANVector(se.N);
  n = gman::normalized(n).value_or(n);
  auto dPdu = se.dPdu;
  auto dPdv = se.dPdv;
  const auto tangent = unitVector(withoutComponent(dPdu, n), gman::magnitude(dPdu));
  if (!tangent) {
    return se.N;
  }
  const auto bitangent = unitVector(withoutComponent(withoutComponent(dPdv, n), *tangent), gman::magnitude(dPdv));
  if (!bitangent) {
    return se.N;
  }

  const auto texel = se.texture(*normalMap, se.s, se.t);
  const auto alongTangent = (gman::Real)2.0 * texel.getRed() - (gman::Real)1.0;
  const auto alongGreen = (gman::Real)2.0 * texel.getGreen() - (gman::Real)1.0;
  const auto alongNormal = (gman::Real)2.0 * texel.getBlue() - (gman::Real)1.0;
  const auto alongBitangent = normalgreendown ? alongGreen : -alongGreen;

  const auto bent = gman::normalized(*tangent * alongTangent + *bitangent * alongBitangent + n * alongNormal);
  if (!bent) {
    return se.N;
  }
  return gman::ensureValidReflection(se.Ng, -se.I, *bent);
}

GMANColor paintedplastic::baseColor(GMANSurfaceEnv const& se) const {
  if (!baseMap) {
    return gman::kWhite;
  }
  return se.texture(*baseMap, se.s, se.t);
}

void paintedplastic::illuminance(int /*i*/, GMANVector /*L*/, GMANColor /*Cl*/, GMANColor /*Ol*/) {
  // Unused: computeCi sums lights itself via env.ambient()/diffuse()/
  // specular(), the C++-shader equivalent of an SL illuminance() loop.
}

GMANColor paintedplastic::computeCi(GMANSurfaceEnv const& se) const {
  auto tex = baseColor(se);

  auto nf = se.faceforward(shadingNormal(se), se.I, se.Ng);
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

  auto paint =
      GMANColor(se.Cs.getRed() * tex.getRed(), se.Cs.getGreen() * tex.getGreen(), se.Cs.getBlue() * tex.getBlue());

  auto lit = GMANColor(paint.getRed() * diffuseTerm.getRed() + tintedSpecular.getRed(),
                       paint.getGreen() * diffuseTerm.getGreen() + tintedSpecular.getGreen(),
                       paint.getBlue() * diffuseTerm.getBlue() + tintedSpecular.getBlue());

  const auto oi = computeOi(se);
  return GMANColor(oi.getRed() * lit.getRed(), oi.getGreen() * lit.getGreen(), oi.getBlue() * lit.getBlue());
}

GMANColor paintedplastic::computeOi(GMANSurfaceEnv const& se) const {
  if (!opacityMap) {
    return se.Os;
  }
  const auto coverage = se.texture(*opacityMap, se.s, se.t).getRed();
  return GMANColor(se.Os.getRed() * coverage, se.Os.getGreen() * coverage, se.Os.getBlue() * coverage);
}

// plastic's lobes (plastic.cpp) with the diffuse base tinted by the
// texture, white when texturename is empty. The coat scales that textured
// Lambert lobe, texel by texel.
gman::BSDF paintedplastic::bsdf(GMANSurfaceEnv const& se) const {
  const auto tex = baseColor(se);

  auto builder = gman::BSDFBuilder(shadingNormal(se));
  const auto d = clampAlbedo(GMANColor(kd * se.Cs.getRed() * tex.getRed(), kd * se.Cs.getGreen() * tex.getGreen(),
                                       kd * se.Cs.getBlue() * tex.getBlue()));
  const auto s =
      clampAlbedo(GMANColor(ks * specularcolor.getRed(), ks * specularcolor.getGreen(), ks * specularcolor.getBlue()));
  addPlasticLobes(builder, d, s, roughness, eta);
  return builder.build();
}

} // namespace gmanshader

static GMANLoadableObjectInfo loadableInfo = {
    "Painted plastic surface shader",
    "John Cairns <john@2ad.com>",
    "A GMAN SurfaceShader for plastic surfaces with a texture-mapped diffuse "
    "colour: the RISpec's own paintedplastic.",
};

extern "C" GMAN_PLUGIN_EXPORT GMANLoadableObjectInfo* GMANGetLoadableInfo(void) { return &loadableInfo; }

extern "C" GMAN_PLUGIN_EXPORT GMANShader* GMANLoadShader(GMANParameterList const& parameters,
                                                         gman::TextureResolver const& textures) {
  return new gmanshader::paintedplastic(parameters, textures);
}

extern "C" GMAN_PLUGIN_EXPORT void GMANDestroyShader(GMANShader* shader) { delete shader; }
