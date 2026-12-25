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
 * tests/rib/translucent_sheen_front.rib lights a translucent square (Kd 0.3,
 * Kt 0.6, Ks 0.5, roughness 0.2, specularcolor 1 0.5 0.25, Cs 0.8 0.6 0.4) by
 * one distant light of intensity 1 at cos theta 0.8, in front of the square.
 * The centre of the square, within one 8-bit level, is under gmanraytracer and
 * gmanpathtracer alike
 *   (1 - tint * F) * Kd * Cs * Cl * cos + pi * Cl * cos * tint * Fh * g,
 * tint being Ks * specularcolor, F the Fresnel reflectance
 * ((eta - 1) / (eta + 1))^2 of the coat facing the viewer at eta 1.5, Fh the
 * reflectance at the half vector, which equals F to 0.011 of an 8-bit level
 * here, and g the f of a GGX lobe of weight 1.
 * tests/rib/translucent_sheen_half_opacity.rib is the same square at Opacity
 * 0.5, where the ray tracer's centre is half the front fixture's: Os scales
 * the highlight with the diffuse term.
 * tests/rib/translucent_sheen_ks0_grazing_light.rib is the backlit square at Ks 0
 * under a second distant light of infinite intensity at N.L 0, where the ray
 * tracer's centre is the diffuse term alone: a Ks of 0 adds no highlight.
 */

#include <cmath>
#include <cstdio>
#include <numbers>
#include <string>

#include "centremean.h"
#include "check.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

constexpr double kKd = 0.3;
constexpr double kKs = 0.5;
constexpr double kSpecularColor[3] = {1.0, 0.5, 0.25};
constexpr double kCoatEta = 1.5;
constexpr double kFacingFresnel = ((kCoatEta - 1.0) / (kCoatEta + 1.0)) * ((kCoatEta - 1.0) / (kCoatEta + 1.0));
constexpr double kOpacity = 0.5;
constexpr double kLightY = 0.6;
constexpr double kLightZ = -0.8;
constexpr double kViewZ = -1.0;
constexpr RtFloat kGgxAlpha = 0.607387f;
const std::string kRayTracer = "gmanraytracer";
const std::string kFront = "translucent_sheen_front";
const std::string kHalfOpacity = "translucent_sheen_half_opacity";
const std::string kGrazingLight = "translucent_sheen_ks0_grazing_light";

translucenttest::ChannelMean diffuseMean() {
  const auto scale = kKd * translucenttest::kBacklitCosTheta * translucenttest::kBacklitLightIntensity *
                     translucenttest::kEightBitSteps;
  return {scale * translucenttest::kBacklitSurfaceColor[0], scale * translucenttest::kBacklitSurfaceColor[1],
          scale * translucenttest::kBacklitSurfaceColor[2]};
}

translucenttest::ChannelMean scaled(translucenttest::ChannelMean const& mean, double factor) {
  return {mean.red * factor, mean.green * factor, mean.blue * factor};
}

translucenttest::ChannelMean coatedFront() {
  auto unitGgxBuilder = gman::BSDFBuilder(GMANVector(0.0f, 0.0f, static_cast<RtFloat>(kViewZ)));
  unitGgxBuilder.addGGX(GMANColor(1.0f, 1.0f, 1.0f), kGgxAlpha);
  const auto unitGgx = unitGgxBuilder.build();
  const auto wo = GMANVector(0.0f, 0.0f, static_cast<RtFloat>(kViewZ));
  const auto wi = GMANVector(0.0f, static_cast<RtFloat>(kLightY), static_cast<RtFloat>(kLightZ));
  const auto gTimesCosine = static_cast<double>(unitGgx.toward(wo).eval(wi).getRed());
  const auto diffuse = diffuseMean();
  const auto scale = std::numbers::pi * translucenttest::kBacklitLightIntensity * translucenttest::kEightBitSteps;
  const auto coated = [&](double diffuseReading, double specularColor) {
    const auto tint = kKs * specularColor;
    return diffuseReading * (1.0 - tint * kFacingFresnel) + scale * tint * kFacingFresnel * gTimesCosine;
  };
  return {coated(diffuse.red, kSpecularColor[0]), coated(diffuse.green, kSpecularColor[1]),
          coated(diffuse.blue, kSpecularColor[2])};
}

void checkCentre(std::string const& rendererFlag, std::string const& ribDir, std::string const& gman,
                 std::string const& name, translucenttest::ChannelMean const& expected, std::string const& what) {
  const auto render = translucenttest::renderFixture(gman, rendererFlag, ribDir, name);
  if (!render.image.ok) {
    return;
  }
  const auto actual = translucenttest::centreMean(render.image);
  check(translucenttest::nearTo(actual, expected), rendererFlag + ": " + what + " is " +
                                                       translucenttest::describe(actual) + ", expected " +
                                                       translucenttest::describe(expected));
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 4) {
    std::fprintf(stderr, "usage: %s <gman-binary> <renderer-flag> <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto rendererFlag = std::string(argv[2]);
  const auto ribDir = std::string(argv[3]);

  const auto front = coatedFront();
  checkCentre(rendererFlag, ribDir, gman, kFront, front, "the lit square with a highlight");
  if (rendererFlag == kRayTracer) {
    checkCentre(rendererFlag, ribDir, gman, kHalfOpacity, scaled(front, kOpacity), "the same square at Opacity 0.5");
    checkCentre(rendererFlag, ribDir, gman, kGrazingLight, diffuseMean(),
                "the square at Ks 0 under a light of infinite intensity at N.L 0");
  }

  return checkSummary(
      ("a translucent square's centre is its diffuse term plus plastic's highlight under " + rendererFlag).c_str());
}
