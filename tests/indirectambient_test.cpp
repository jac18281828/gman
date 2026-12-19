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
 * GMANSurfaceEnv::ambient() sums the ambient lights and ignores indirect;
 * indirectDiffuse() returns indirect, or black when none is bound. Through
 * gman::shade, matte, plastic and paintedplastic reflect the bounce with
 * Kd * Cs: Kd alone gates it, and Ka changes nothing.
 */

#include <array>
#include <cmath>
#include <format>
#include <string>

#include "check.h"
#include "gmanattributes.h"
#include "gmandictionary.h"
#include "gmanlightsourcemgr.h"
#include "gmanparameterlist.h"
#include "gmanshaderenvironment.h"
#include "gmanshading.h"
#include "gmantexture.h"
#include "ri.h"

namespace {

// Each term enters through one float addition or product: near float
// epsilon covers that accumulation without masking a wrong term.
constexpr RtFloat kTol = 1.0e-6;

constexpr auto kShaders = std::array{"matte", "plastic", "paintedplastic"};

GMANColor color(RtFloat red, RtFloat green, RtFloat blue) { return GMANColor(red, green, blue); }

bool colorNear(GMANColor const& a, GMANColor const& b, RtFloat tol) {
  return std::fabs(a.getRed() - b.getRed()) <= tol && std::fabs(a.getGreen() - b.getGreen()) <= tol &&
         std::fabs(a.getBlue() - b.getBlue()) <= tol;
}

bool colorExactly(GMANColor const& a, GMANColor const& b) {
  return a.getRed() == b.getRed() && a.getGreen() == b.getGreen() && a.getBlue() == b.getBlue();
}

GMANParameterList kaKdParams(RtFloat ka, RtFloat kd) {
  static auto dictionary = GMANDictionary();
  RtToken tokens[2] = {RI_KA, RI_KD};
  RtPointer parms[2] = {&ka, &kd};
  return GMANParameterList(dictionary, 2, tokens, parms);
}

void checkAmbientIgnoresIndirect() {
  const auto c = color(0.1, 0.2, 0.3);

  auto env = GMANSurfaceEnv();
  env.indirect = &c;
  check(colorExactly(env.ambient(), GMANColor()), "no lights, indirect bound: ambient() returns black");

  constexpr RtFloat a = 0.4;
  const auto ambientLight = GMANLight(GMAN_LIGHT_AMBIENT, GMANColor(a, a, a), GMANPoint(), GMANVector());
  env.lights = {&ambientLight};
  check(colorNear(env.ambient(), GMANColor(a, a, a), kTol),
        "one ambient light, indirect bound: ambient() returns the light's own contribution alone");

  env.indirect = nullptr;
  check(colorNear(env.ambient(), GMANColor(a, a, a), kTol),
        "one ambient light, indirect null: ambient() returns the light's own contribution alone");
}

void checkIndirectDiffuseReturnsIndirect() {
  const auto c = color(0.1, 0.2, 0.3);

  auto env = GMANSurfaceEnv();
  check(colorExactly(env.indirectDiffuse(), GMANColor()), "indirect null: indirectDiffuse() returns black");

  env.indirect = &c;
  check(colorExactly(env.indirectDiffuse(), c), "indirect bound: indirectDiffuse() returns indirect exactly");

  constexpr RtFloat a = 0.4;
  const auto ambientLight = GMANLight(GMAN_LIGHT_AMBIENT, GMANColor(a, a, a), GMANPoint(), GMANVector());
  env.lights = {&ambientLight};
  check(colorExactly(env.indirectDiffuse(), c), "an ambient light bound: indirectDiffuse() is still indirect alone");
}

// The Ci difference gman::shade reports when indirect is bound, for a
// shader loaded through GMANAttributes::setSurface, the factory path
// RiSurfaceV takes, under one ambient light and no other.
GMANColor indirectDelta(std::string const& shader, RtFloat ka, RtFloat kd, GMANColor const& cs, GMANColor const& c) {
  auto attributes = GMANAttributes();
  RtColor colour = {cs.getRed(), cs.getGreen(), cs.getBlue()};
  RtColor white = {1.0, 1.0, 1.0};
  attributes.setColor(colour);
  attributes.setOpacity(white);
  auto textures = gman::TextureRegistry();
  attributes.setSurface(shader, kaKdParams(ka, kd), textures);

  auto appearance = gman::appearanceOf(attributes);
  const auto ambientLight = GMANLight(GMAN_LIGHT_AMBIENT, color(0.3, 0.3, 0.3), GMANPoint(), GMANVector());
  appearance.lights = {&ambientLight};

  auto point = gman::SurfacePoint();
  point.P = GMANPoint(0.0, 0.0, 0.0);
  point.N = GMANNormal(0.0, 0.0, 1.0);
  point.Ng = GMANNormal(0.0, 0.0, 1.0);
  point.I = GMANVector(0.0, 0.0, -1.0);
  point.E = GMANPoint(0.0, 0.0, 5.0);
  const auto cameraToWorld = GMANMatrix4();

  const auto withIndirect = gman::shade(appearance, point, cameraToWorld, nullptr, nullptr, nullptr, &c);
  const auto withoutIndirect = gman::shade(appearance, point, cameraToWorld);
  return withIndirect.Ci - withoutIndirect.Ci;
}

void checkShaderReflectsWithKd(std::string const& shader) {
  const auto c = color(0.1, 0.2, 0.3);
  const auto cs = color(0.5, 0.6, 0.7);
  constexpr RtFloat kd = 0.4;
  const auto want =
      GMANColor(kd * cs.getRed() * c.getRed(), kd * cs.getGreen() * c.getGreen(), kd * cs.getBlue() * c.getBlue());

  for (const auto ka : {RtFloat{0.0}, RtFloat{0.5}, RtFloat{6.25}}) {
    check(colorNear(indirectDelta(shader, ka, kd, cs, c), want, kTol),
          std::format("{} through gman::shade, Ka {}: Ci's indirect delta is Kd * Cs * indirect", shader, ka));
  }
  for (const auto ka : {RtFloat{0.0}, RtFloat{1.0}}) {
    check(colorNear(indirectDelta(shader, ka, 0.0, cs, c), GMANColor(), kTol),
          std::format("{} through gman::shade, Kd 0, Ka {}: indirect adds nothing", shader, ka));
  }
}

} // namespace

int main() {
  checkAmbientIgnoresIndirect();
  checkIndirectDiffuseReturnsIndirect();
  for (const auto* shader : kShaders) {
    checkShaderReflectsWithKd(shader);
  }

  return checkSummary("ambient() ignores indirect; matte, plastic and paintedplastic reflect it with Kd");
}
