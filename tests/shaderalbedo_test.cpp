/* SPDX-License-Identifier: LGPL-2.1-or-later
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

/*
 * The diffuse-albedo query: the base default (Cs, clamped), each built-in
 * shader's own answer, and its exclusions (Os, specular). Every shader
 * loads through GMANLoadableShader, exactly as mirrorglass_test.cpp loads
 * mirror and glass -- a real .so, because linking shaders/ sources
 * directly would put two plugins' GMANGetLoadableInfo/GMANLoadShader at
 * global scope in one binary, a duplicate-symbol error.
 */

#include <cmath>
#include <string>

#include "check.h"
#include "checkertexture.h"
#include "gmandictionary.h"
#include "gmanloadable.h"
#include "gmanloadableshader.h"
#include "gmanparameterlist.h"
#include "gmanshaderenvironment.h"
#include "gmansurfaceshader.h"
#include "gmantexture.h"
#include "ri.h"

namespace {

constexpr RtFloat kTol = (RtFloat)1.0e-6;

bool colorNear(GMANColor const& a, GMANColor const& b, RtFloat tol) {
  return std::fabs(a.getRed() - b.getRed()) <= tol && std::fabs(a.getGreen() - b.getGreen()) <= tol &&
         std::fabs(a.getBlue() - b.getBlue()) <= tol;
}

bool colorExactly(GMANColor const& a, GMANColor const& b) {
  return a.getRed() == b.getRed() && a.getGreen() == b.getGreen() && a.getBlue() == b.getBlue();
}

GMANParameterList floatParam(RtToken token, RtFloat value) {
  static GMANDictionary dictionary;
  RtToken tokens[1] = {token};
  RtPointer parms[1] = {&value};
  return GMANParameterList(dictionary, 1, tokens, parms);
}

GMANParameterList kdAndTextureParam(RtFloat kd, std::string const& texturename) {
  static GMANDictionary dictionary;
  RtToken tokens[2] = {RI_KD, RI_TEXTURENAME};
  auto* textureCStr = const_cast<char*>(texturename.c_str());
  RtPointer parms[2] = {&kd, &textureCStr};
  return GMANParameterList(dictionary, 2, tokens, parms);
}

GMANParameterList kdAndKsParam(RtFloat kd, RtFloat ks) {
  static GMANDictionary dictionary;
  RtToken tokens[2] = {RI_KD, RI_KS};
  RtPointer parms[2] = {&kd, &ks};
  return GMANParameterList(dictionary, 2, tokens, parms);
}

// Loads path with params, and answers its albedo for env se.
GMANColor loadAlbedo(std::string const& path, GMANParameterList const& params, GMANSurfaceEnv const& se) {
  auto textures = gman::TextureRegistry();
  auto loader = GMANLoadableShader(path.c_str(), params, textures);
  auto const* shader = loader.getSurface();
  return shader->albedo(se);
}

// Kd*Cs, the diffuse product every clamp and exclusion check compares
// against.
GMANColor kdCs(RtFloat kd, GMANColor const& cs) {
  return GMANColor(kd * cs.getRed(), kd * cs.getGreen(), kd * cs.getBlue());
}

// A minimal, in-file GMANSurfaceShader that inherits the base albedo
// default.
class BaseDefaultShader : public GMANSurfaceShader {
public:
  GMANColor computeCi(GMANSurfaceEnv const&) const override {
    return GMANColor((RtFloat)0.0, (RtFloat)0.0, (RtFloat)0.0);
  }
  GMANColor computeOi(GMANSurfaceEnv const&) const override {
    return GMANColor((RtFloat)0.0, (RtFloat)0.0, (RtFloat)0.0);
  }
};

// The base default: a Cs inside [0, 1] passes through exactly; a Cs with a
// channel above 1 and a channel below 0 clamps to exactly [0, 1].
void checkBaseDefault() {
  BaseDefaultShader const shader;

  const auto csInRange = GMANColor((RtFloat)0.5, (RtFloat)0.4, (RtFloat)0.3);
  GMANSurfaceEnv seInRange;
  seInRange.Cs = csInRange;
  check(colorExactly(shader.albedo(seInRange), csInRange), "A: base default albedo equals Cs exactly inside [0, 1]");

  const auto csOutOfRange = GMANColor((RtFloat)1.4, (RtFloat)0.2, (RtFloat)-0.3);
  const auto wantClamped = GMANColor((RtFloat)1.0, (RtFloat)0.2, (RtFloat)0.0);
  GMANSurfaceEnv seOutOfRange;
  seOutOfRange.Cs = csOutOfRange;
  check(colorExactly(shader.albedo(seOutOfRange), wantClamped), "A: base default albedo clamps Cs to [0, 1]");

  const auto nan = std::nanf("");
  const auto csWithNaN = GMANColor(nan, (RtFloat)0.4, (RtFloat)0.3);
  const auto wantNaNMapped = GMANColor((RtFloat)0.0, (RtFloat)0.4, (RtFloat)0.3);
  GMANSurfaceEnv seWithNaN;
  seWithNaN.Cs = csWithNaN;
  check(colorExactly(shader.albedo(seWithNaN), wantNaNMapped),
        "A: base default albedo maps a NaN Cs channel to exactly 0");
}

// matte, whose albedo comes from its bsdf override: a NaN Cs channel maps
// to exactly 0, matching the base default.
void checkMatteNaN() {
  const auto nan = std::nanf("");
  const auto cs = GMANColor(nan, (RtFloat)0.5, (RtFloat)0.4);
  const auto want = GMANColor((RtFloat)0.0, (RtFloat)0.5, (RtFloat)0.4);
  GMANSurfaceEnv se;
  se.Cs = cs;
  check(colorExactly(loadAlbedo(gman::pluginFileName("matte"), GMANParameterList(), se), want),
        "matte: albedo maps a NaN Cs channel to exactly 0");
}

// Shared between matte and plastic: a test Kd other than the shader's own
// spec default, Cs common to every case here, the two clamp bounds, and
// Os-invariance.
void checkMatteOrPlastic(std::string const& path, std::string const& name, RtFloat testKd) {
  const auto cs = GMANColor((RtFloat)0.5, (RtFloat)0.4, (RtFloat)0.3);
  const auto opaqueOs = GMANColor((RtFloat)1.0, (RtFloat)1.0, (RtFloat)1.0);

  {
    GMANSurfaceEnv se;
    se.Cs = cs;
    se.Os = opaqueOs;
    check(colorNear(loadAlbedo(path, floatParam(RI_KD, testKd), se), kdCs(testKd, cs), kTol),
          name + ": B albedo equals Kd*Cs within tolerance");
  }

  {
    const auto highKd = (RtFloat)2.0;
    const auto highCs = GMANColor((RtFloat)0.9, (RtFloat)0.9, (RtFloat)0.9);
    const auto want = GMANColor((RtFloat)1.0, (RtFloat)1.0, (RtFloat)1.0);
    GMANSurfaceEnv se;
    se.Cs = highCs;
    se.Os = opaqueOs;
    check(colorExactly(loadAlbedo(path, floatParam(RI_KD, highKd), se), want),
          name + ": B albedo clamps a raw product above 1 to exactly 1");
  }

  {
    const auto negativeKd = (RtFloat)-0.3;
    const auto want = GMANColor((RtFloat)0.0, (RtFloat)0.0, (RtFloat)0.0);
    GMANSurfaceEnv se;
    se.Cs = cs;
    se.Os = opaqueOs;
    check(colorExactly(loadAlbedo(path, floatParam(RI_KD, negativeKd), se), want),
          name + ": B albedo clamps a raw negative product to exactly 0");
  }

  {
    const auto transparentOs = GMANColor((RtFloat)0.2, (RtFloat)0.2, (RtFloat)0.2);
    const auto want = kdCs(testKd, cs);

    GMANSurfaceEnv seOpaque;
    seOpaque.Cs = cs;
    seOpaque.Os = opaqueOs;
    GMANSurfaceEnv seTransparent;
    seTransparent.Cs = cs;
    seTransparent.Os = transparentOs;

    check(colorNear(loadAlbedo(path, floatParam(RI_KD, testKd), seOpaque), want, kTol),
          name + ": B albedo is unaffected by Os at Os = (1, 1, 1)");
    check(colorNear(loadAlbedo(path, floatParam(RI_KD, testKd), seTransparent), want, kTol),
          name + ": B albedo is unaffected by Os at Os = (0.2, 0.2, 0.2)");
  }
}

// Plastic only: at Kd/Cs where every channel of Kd*Cs is below 1, so a
// leaked specular term is not hidden by the clamp, a lit env whose
// specular(...) is independently confirmed nonzero, and a named nonzero
// Ks, still answers Kd*Cs exactly: no Ks/specularcolor leakage.
void checkPlasticKsExcluded() {
  const auto kd = (RtFloat)0.7;
  const auto ks = (RtFloat)0.8;
  const auto cs = GMANColor((RtFloat)0.5, (RtFloat)0.4, (RtFloat)0.3);
  const auto plasticDefaultRoughness = (RtFloat)0.1;
  const auto lightPosition = GMANPoint((RtFloat)0.0, (RtFloat)0.0, (RtFloat)5.0);
  const auto lightColor = GMANColor((RtFloat)1.0, (RtFloat)1.0, (RtFloat)1.0);

  GMANSurfaceEnv se;
  se.Cs = cs;
  se.Os = GMANColor((RtFloat)1.0, (RtFloat)1.0, (RtFloat)1.0);
  se.P = GMANPoint((RtFloat)0.0, (RtFloat)0.0, (RtFloat)0.0);
  se.N = GMANNormal((RtFloat)0.0, (RtFloat)0.0, (RtFloat)1.0);
  se.Ng = GMANNormal((RtFloat)0.0, (RtFloat)0.0, (RtFloat)1.0);
  se.I = GMANVector((RtFloat)0.0, (RtFloat)0.0, (RtFloat)-1.0);

  const auto light = GMANLight(GMAN_LIGHT_POINT, lightColor, lightPosition, GMANVector());
  se.lights = {&light};

  // N.L and N.H both positive: the light sits straight above the surface,
  // on the same side as the eye.
  const auto nf = se.faceforward(se.N, se.I, se.Ng);
  const auto vf = GMANVector((RtFloat)-se.I.getX(), (RtFloat)-se.I.getY(), (RtFloat)-se.I.getZ());
  const auto specularTerm = se.specular(nf, vf, plasticDefaultRoughness);
  const auto specularMagnitude = specularTerm.getRed() + specularTerm.getGreen() + specularTerm.getBlue();
  check(specularMagnitude > (RtFloat)0.0, "B Ks-excluded: se.specular(...) at this env is nonzero");

  check(colorExactly(loadAlbedo(gman::pluginFileName("plastic"), kdAndKsParam(kd, ks), se), kdCs(kd, cs)),
        "B Ks-excluded: plastic's albedo excludes the nonzero specular term at Ks = 0.8");
}

// paintedplastic: an empty texturename matches the white-texture default; a
// real texture multiplies in the sampled texel at an asymmetric (s, t)
// whose swap would read a different texel; and its own clamp bounds, as
// matte and plastic have.
void checkPaintedPlastic() {
  const auto kd = (RtFloat)0.6;
  const auto cs = GMANColor((RtFloat)0.5, (RtFloat)0.4, (RtFloat)0.3);

  {
    GMANSurfaceEnv se;
    se.Cs = cs;
    check(colorNear(loadAlbedo(gman::pluginFileName("paintedplastic"), kdAndTextureParam(kd, std::string()), se),
                    kdCs(kd, cs), kTol),
          "C: paintedplastic albedo with an empty texturename equals Kd*Cs, matching B's matte/plastic case");
  }

  {
    const auto textureName = std::string("shaderalbedo_checker.tif");
    const auto s = (RtFloat)0.75; // the checker's top-right texel centre
    const auto t = (RtFloat)0.25;
    const auto whiteTexel = GMANColor((RtFloat)1.0, (RtFloat)1.0, (RtFloat)1.0);
    const auto greenTexel = GMANColor((RtFloat)0.0, (RtFloat)1.0, (RtFloat)0.0); // checkertexture.h's top-right

    check(writeCheckerTexture(textureName), textureName + " writes into the test's own working directory");

    GMANSurfaceEnv se;
    se.Cs = cs;
    se.s = s;
    se.t = t;

    auto textures = gman::TextureRegistry();
    const auto tex = se.texture(*textures.resolve(textureName), s, t);
    check(!colorExactly(tex, whiteTexel), "C: the sampled texel differs from white in at least one channel");
    check(colorExactly(tex, greenTexel), "C: the sampled texel equals the checker's own top-right texel");

    const auto want = GMANColor(kd * cs.getRed() * tex.getRed(), kd * cs.getGreen() * tex.getGreen(),
                                kd * cs.getBlue() * tex.getBlue());
    check(colorNear(loadAlbedo(gman::pluginFileName("paintedplastic"), kdAndTextureParam(kd, textureName), se), want,
                    kTol),
          "C: paintedplastic albedo equals Kd*Cs*tex within tolerance, at (s, t) whose swap reads a different "
          "texel");
  }

  {
    const auto highKd = (RtFloat)2.0;
    const auto highCs = GMANColor((RtFloat)0.9, (RtFloat)0.9, (RtFloat)0.9);
    const auto want = GMANColor((RtFloat)1.0, (RtFloat)1.0, (RtFloat)1.0);
    GMANSurfaceEnv se;
    se.Cs = highCs;
    check(colorExactly(loadAlbedo(gman::pluginFileName("paintedplastic"), kdAndTextureParam(highKd, std::string()), se),
                       want),
          "paintedplastic: C albedo clamps a raw product above 1 to exactly 1");
  }

  {
    const auto negativeKd = (RtFloat)-0.3;
    const auto want = GMANColor((RtFloat)0.0, (RtFloat)0.0, (RtFloat)0.0);
    GMANSurfaceEnv se;
    se.Cs = cs;
    check(
        colorExactly(
            loadAlbedo(gman::pluginFileName("paintedplastic"), kdAndTextureParam(negativeKd, std::string()), se), want),
        "paintedplastic: C albedo clamps a raw negative product to exactly 0");
  }
}

// metal and shinymetal build a GGX-only closure with no Lambert lobe, and
// mirror and glass a closure of one mirror or dielectric lobe, so none of
// the four counts toward the base default's bsdf(se).rhoD(), exactly
// black. None has a diffuse term, at Cs = (1, 1, 1) with every other
// parameter left at default, no light and no tracer bound.
void checkBlackShader(std::string const& path, std::string const& name) {
  const auto cs = GMANColor((RtFloat)1.0, (RtFloat)1.0, (RtFloat)1.0);
  const auto black = GMANColor((RtFloat)0.0, (RtFloat)0.0, (RtFloat)0.0);

  GMANSurfaceEnv se;
  se.Cs = cs;
  check(colorExactly(loadAlbedo(path, GMANParameterList(), se), black), name + ": D albedo is exactly black");
}

} // namespace

int main() {
  checkBaseDefault();

  checkMatteOrPlastic(gman::pluginFileName("matte"), "matte", (RtFloat)0.6);
  checkMatteNaN();
  checkMatteOrPlastic(gman::pluginFileName("plastic"), "plastic", (RtFloat)0.7);
  checkPlasticKsExcluded();

  checkPaintedPlastic();

  checkBlackShader(gman::pluginFileName("metal"), "metal");
  checkBlackShader(gman::pluginFileName("shinymetal"), "shinymetal");
  checkBlackShader(gman::pluginFileName("mirror"), "mirror");
  checkBlackShader(gman::pluginFileName("glass"), "glass");

  return checkSummary("albedo: the base default, each built-in shader's own diffuse reflectance, its clamp and its "
                      "exclusions");
}
