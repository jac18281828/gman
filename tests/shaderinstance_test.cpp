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
 * One shader instance per Surface call. Every check loads a plugin through
 * GMANAttributes::setSurface, the path RiSurfaceV takes, and shades through
 * gman::appearanceOf and gman::shade.
 */

#include <cmath>
#include <string>
#include <vector>

#include "check.h"
#include "gmanattributes.h"
#include "gmandictionary.h"
#include "gmanerror.h"
#include "gmanloadable.h"
#include "gmanloadableshader.h"
#include "gmanmodule.h"
#include "gmanparameterlist.h"
#include "gmanshaderenvironment.h"
#include "gmanshading.h"
#include "gmansurfaceshader.h"
#include "gmantexture.h"
#include "gmantrace.h"
#include "ri.h"

namespace {

constexpr RtFloat kTol = (RtFloat)1.0e-6;

bool colorNear(GMANColor const& a, GMANColor const& b, RtFloat tol) {
  return std::fabs(a.getRed() - b.getRed()) <= tol && std::fabs(a.getGreen() - b.getGreen()) <= tol &&
         std::fabs(a.getBlue() - b.getBlue()) <= tol;
}

GMANParameterList floatParam(RtToken token, RtFloat value) {
  static auto dictionary = GMANDictionary();
  RtToken tokens[1] = {token};
  RtPointer parms[1] = {&value};
  return GMANParameterList(dictionary, 1, tokens, parms);
}

// countingshader is a plugin, loaded at runtime by GMANAttributes::
// setSurface and not linked into this binary, so its own live-count
// function is resolved the same way: gman::openModule (idempotent: the
// plugin may already be loaded) then gman::findSymbol, once, memoized here.
// The handle is never closed.
int countingShaderLiveCount() {
  using LiveCountFn = int (*)();
  static const auto fn = []() -> LiveCountFn {
    auto* const handle = gman::openModule(gman::pluginFileName("countingshader").c_str());
    if (handle == nullptr) {
      return nullptr;
    }
    return reinterpret_cast<LiveCountFn>(gman::findSymbol(handle, "GMANCountingShaderLiveCount"));
  }();
  return fn ? fn() : -1;
}

// Always returns the same colour, regardless of what it is asked to trace
// -- mirror's Kr is what this check varies, not what trace() finds.
class FixedAnswerTracer : public gman::Tracer {
public:
  explicit FixedAnswerTracer(GMANColor answer) : answer_(answer) {}
  GMANColor trace(GMANPoint const&, GMANVector const&, GMANVector const&, RtFloat, GMANColor const&) const override {
    return answer_;
  }

private:
  GMANColor answer_;
};

// For each of the seven shipped plugins, two setSurface calls on two
// GMANAttributes yield distinct, non-null shader instances.
void checkDistinctInstances() {
  const auto plugins =
      std::vector<std::string>{RI_MATTE, RI_PLASTIC, RI_METAL, RI_PAINTEDPLASTIC, RI_SHINYMETAL, "mirror", "glass"};
  const auto emptyPl = GMANParameterList();
  auto textures = gman::TextureRegistry();
  for (auto const& name : plugins) {
    auto attrA = GMANAttributes();
    auto attrB = GMANAttributes();
    attrA.setSurface(name, emptyPl, textures);
    attrB.setSurface(name, emptyPl, textures);
    auto const shaderA = attrA.getSurface(0.0);
    auto const shaderB = attrB.getSurface(0.0);
    check(shaderA != nullptr && shaderB != nullptr, name + ": two setSurface calls each yield a non-null shader");
    check(shaderA != shaderB, name + ": two setSurface calls on two GMANAttributes yield distinct instances");
  }
}

// Two mirror instances differing in Kr, and two matte instances
// differing in Ka, each shaded A, B, A, B once all four exist -- a shared
// singleton or a rebound parameter list would leak one instance's own
// value into the other's Ci.
void checkInterleavedShading() {
  const auto cameraToWorld = GMANMatrix4();
  auto point = gman::SurfacePoint();
  point.P = GMANPoint(0.0f, 0.0f, 0.0f);
  point.N = GMANNormal(0.0f, 0.0f, 1.0f);
  point.Ng = GMANNormal(0.0f, 0.0f, 1.0f);
  point.I = GMANVector(0.0f, 0.0f, -1.0f);
  point.E = GMANPoint(0.0f, 0.0f, 5.0f);

  // ---- mirror pair: differ in Kr ----
  const auto mirrorCsA = GMANColor(0.5f, 0.4f, 0.3f);
  const auto mirrorCsB = GMANColor(0.2f, 0.6f, 0.9f);
  const auto krA = RtFloat{0.3};
  const auto krB = RtFloat{0.7};

  auto mirrorAttrA = GMANAttributes();
  auto mirrorAttrB = GMANAttributes();
  RtColor mirrorColorA = {mirrorCsA.getRed(), mirrorCsA.getGreen(), mirrorCsA.getBlue()};
  RtColor mirrorColorB = {mirrorCsB.getRed(), mirrorCsB.getGreen(), mirrorCsB.getBlue()};
  mirrorAttrA.setColor(mirrorColorA);
  mirrorAttrB.setColor(mirrorColorB);
  auto textures = gman::TextureRegistry();
  mirrorAttrA.setSurface("mirror", floatParam(RI_KR, krA), textures);
  mirrorAttrB.setSurface("mirror", floatParam(RI_KR, krB), textures);

  const auto mirrorAppA = gman::appearanceOf(mirrorAttrA);
  const auto mirrorAppB = gman::appearanceOf(mirrorAttrB);

  // ---- matte pair: differ in Ka, lit by one ambient light ----
  const auto matteCsA = GMANColor(0.6f, 0.2f, 0.8f);
  const auto matteCsB = GMANColor(0.3f, 0.5f, 0.1f);
  const auto kaA = RtFloat{0.4};
  const auto kaB = RtFloat{0.9};

  auto matteAttrA = GMANAttributes();
  auto matteAttrB = GMANAttributes();
  RtColor matteColorA = {matteCsA.getRed(), matteCsA.getGreen(), matteCsA.getBlue()};
  RtColor matteColorB = {matteCsB.getRed(), matteCsB.getGreen(), matteCsB.getBlue()};
  matteAttrA.setColor(matteColorA);
  matteAttrB.setColor(matteColorB);
  matteAttrA.setSurface(RI_MATTE, floatParam(RI_KA, kaA), textures);
  matteAttrB.setSurface(RI_MATTE, floatParam(RI_KA, kaB), textures);

  auto matteAppA = gman::appearanceOf(matteAttrA);
  auto matteAppB = gman::appearanceOf(matteAttrB);
  const auto ambient = GMANLight(GMAN_LIGHT_AMBIENT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(), GMANVector());
  matteAppA.lights = {&ambient};
  matteAppB.lights = {&ambient};

  // Only once all four instances above exist does any shading run.

  const auto tracerAnswer = GMANColor(0.5f, 0.25f, 0.75f);
  auto tracer = FixedAnswerTracer(tracerAnswer);
  const auto wantMirrorA =
      GMANColor(mirrorCsA.getRed() * krA * tracerAnswer.getRed(), mirrorCsA.getGreen() * krA * tracerAnswer.getGreen(),
                mirrorCsA.getBlue() * krA * tracerAnswer.getBlue());
  const auto wantMirrorB =
      GMANColor(mirrorCsB.getRed() * krB * tracerAnswer.getRed(), mirrorCsB.getGreen() * krB * tracerAnswer.getGreen(),
                mirrorCsB.getBlue() * krB * tracerAnswer.getBlue());

  const auto mirrorA1 = gman::shade(mirrorAppA, point, cameraToWorld, nullptr, &tracer);
  const auto mirrorB1 = gman::shade(mirrorAppB, point, cameraToWorld, nullptr, &tracer);
  const auto mirrorA2 = gman::shade(mirrorAppA, point, cameraToWorld, nullptr, &tracer);
  const auto mirrorB2 = gman::shade(mirrorAppB, point, cameraToWorld, nullptr, &tracer);
  check(colorNear(mirrorA1.Ci, wantMirrorA, kTol), "mirror: A's first interleaved Ci matches its own Kr");
  check(colorNear(mirrorB1.Ci, wantMirrorB, kTol), "mirror: B's first interleaved Ci matches its own Kr");
  check(colorNear(mirrorA2.Ci, wantMirrorA, kTol), "mirror: A's second interleaved Ci still matches its own Kr");
  check(colorNear(mirrorB2.Ci, wantMirrorB, kTol), "mirror: B's second interleaved Ci still matches its own Kr");

  const auto wantMatteA = GMANColor(matteCsA.getRed() * kaA, matteCsA.getGreen() * kaA, matteCsA.getBlue() * kaA);
  const auto wantMatteB = GMANColor(matteCsB.getRed() * kaB, matteCsB.getGreen() * kaB, matteCsB.getBlue() * kaB);

  const auto matteA1 = gman::shade(matteAppA, point, cameraToWorld);
  const auto matteB1 = gman::shade(matteAppB, point, cameraToWorld);
  const auto matteA2 = gman::shade(matteAppA, point, cameraToWorld);
  const auto matteB2 = gman::shade(matteAppB, point, cameraToWorld);
  check(colorNear(matteA1.Ci, wantMatteA, kTol), "matte: A's first interleaved Ci matches its own Ka");
  check(colorNear(matteB1.Ci, wantMatteB, kTol), "matte: B's first interleaved Ci matches its own Ka");
  check(colorNear(matteA2.Ci, wantMatteA, kTol), "matte: A's second interleaved Ci still matches its own Ka");
  check(colorNear(matteB2.Ci, wantMatteB, kTol), "matte: B's second interleaved Ci still matches its own Ka");
}

// countingshader's live count, read through the plugin's own
// GMANCountingShaderLiveCount, tracks GMANLoadableShader's own ownership.
void checkLifetimeAndDestruction() {
  check(countingShaderLiveCount() == 0, "countingshader's live count starts at 0");

  const auto csA = GMANColor(0.2f, 0.4f, 0.6f);
  const auto csB = GMANColor(0.8f, 0.1f, 0.3f);

  auto appearanceA = gman::Appearance();
  auto appearanceB = gman::Appearance();
  {
    auto attrA = GMANAttributes();
    auto attrB = GMANAttributes();
    RtColor colorA = {csA.getRed(), csA.getGreen(), csA.getBlue()};
    RtColor colorB = {csB.getRed(), csB.getGreen(), csB.getBlue()};
    attrA.setColor(colorA);
    attrB.setColor(colorB);

    const auto emptyPl = GMANParameterList();
    auto textures = gman::TextureRegistry();
    attrA.setSurface("countingshader", emptyPl, textures);
    attrB.setSurface("countingshader", emptyPl, textures);
    check(countingShaderLiveCount() == 2, "the count is 2 after setSurface on two GMANAttributes");

    const auto copyOfAttrA = GMANAttributes(attrA); // AttributeBegin's own copy
    check(countingShaderLiveCount() == 2, "copying a GMANAttributes leaves the count at 2");

    appearanceA = gman::appearanceOf(attrA);
    appearanceB = gman::appearanceOf(attrB);
  }
  check(countingShaderLiveCount() == 2, "the count stays 2 once every GMANAttributes holding the shader is destroyed");

  auto point = gman::SurfacePoint();
  point.P = GMANPoint(0.0f, 0.0f, 0.0f);
  point.N = GMANNormal(0.0f, 0.0f, 1.0f);
  point.Ng = GMANNormal(0.0f, 0.0f, 1.0f);
  point.I = GMANVector(0.0f, 0.0f, -1.0f);
  point.E = GMANPoint(0.0f, 0.0f, 5.0f);
  const auto cameraToWorld = GMANMatrix4();

  const auto shadingA = gman::shade(appearanceA, point, cameraToWorld);
  const auto shadingB = gman::shade(appearanceB, point, cameraToWorld);
  check(colorNear(shadingA.Ci, csA, kTol), "shading through the first Appearance returns its expected colour");
  check(colorNear(shadingB.Ci, csB, kTol), "shading through the second Appearance returns its expected colour");

  appearanceA.shader.reset();
  appearanceB.shader.reset();
  check(countingShaderLiveCount() == 0, "the count returns to 0 once every Appearance releases the shader");
}

// nodestroyshader defines GMANLoadShader but not GMANDestroyShader,
// standing in for a plugin lacking the destroy entry point.
void checkRefusalInProcess() {
  auto threw = false;
  auto code = int{0};
  auto message = std::string();
  auto textures = gman::TextureRegistry();
  try {
    const auto loader =
        GMANLoadableShader(gman::pluginFileName("nodestroyshader").c_str(), GMANParameterList(), textures);
  } catch (GMANError const& error) {
    threw = true;
    code = error.getCode();
    message = error.getMessage();
  }
  check(threw, "constructing GMANLoadableShader on nodestroyshader throws");
  check(code == RIE_NOSHADER, "the thrown error carries RIE_NOSHADER");
  check(message.find("GMANDestroyShader") != std::string::npos, "the thrown error names GMANDestroyShader");

  auto attr = GMANAttributes();
  const auto emptyPl = GMANParameterList();
  attr.setSurface("nodestroyshader", emptyPl, textures); // must throw nothing
  check(attr.getSurface(0.0) == nullptr, "setSurface leaves getSurface() null");

  const auto appearance = gman::appearanceOf(attr);
  check(appearance.shader == gman::appearanceOf(GMANAttributes()).shader,
        "appearanceOf falls back to the default surface's instance");
}

} // namespace

int main() {
  checkDistinctInstances();
  checkInterleavedShading();
  checkLifetimeAndDestruction();
  checkRefusalInProcess();

  return checkSummary("one shader instance per Surface call: distinct, correctly shaded, correctly destroyed, and a "
                      "plugin missing GMANDestroyShader is refused");
}
