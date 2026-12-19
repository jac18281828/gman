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
 * GMANSurfaceEnv::specular() sums the lights on the side of n that n.L > 0
 * names, the hemisphere of RISpec's illuminance(P, N, PI/2). A light behind n
 * adds no highlight although the half vector between it and a grazing view
 * still faces n, and a light in front adds the highlight it always did.
 */

#include <cmath>

#include "check.h"
#include "gmancolor.h"
#include "gmanlightsourcemgr.h"
#include "gmannormal.h"
#include "gmanpoint.h"
#include "gmanshaderenvironment.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

constexpr double kTolerance = 1e-5;
constexpr double kRoughness = 0.4;
constexpr double kLightDistanceAlong = 7.88;
constexpr double kLightHeight = 1.39;

GMANLight whiteLightAt(double z) {
  return GMANLight(GMAN_LIGHT_POINT, GMANColor(RtFloat{1.0}, RtFloat{1.0}, RtFloat{1.0}),
                   GMANPoint(RtFloat{kLightDistanceAlong}, RtFloat{0.0}, static_cast<RtFloat>(z)), GMANVector());
}

GMANVector towardLight(GMANSurfaceEnv const& env, GMANLight const& light) {
  auto l = GMANVector();
  auto cl = GMANColor();
  light.sample(env.P, l, cl);
  return gman::normalized(l).value_or(l);
}

} // namespace

int main() {
  const auto behind = whiteLightAt(-kLightHeight);
  const auto front = whiteLightAt(kLightHeight);
  const auto n = GMANVector(RtFloat{0.0}, RtFloat{0.0}, RtFloat{1.0});
  const auto roughness = RtFloat{kRoughness};

  auto env = GMANSurfaceEnv();
  env.P = GMANPoint(RtFloat{0.0}, RtFloat{0.0}, RtFloat{0.0});
  env.N = GMANNormal(RtFloat{0.0}, RtFloat{0.0}, RtFloat{1.0});
  env.Ng = env.N;

  const auto l = towardLight(env, behind);
  const auto half = gman::normalized(l + n).value_or(l + n);
  check(n.dot(l) < 0.0 && n.dot(half) > 0.0,
        "setup: the light behind n lies past the horizon while its half vector with a view along n faces n");

  env.lights = {&behind};
  const auto behindOnly = env.specular(n, n, roughness);
  check(behindOnly.getRed() == 0.0 && behindOnly.getGreen() == 0.0 && behindOnly.getBlue() == 0.0,
        "specular: a light behind n adds no highlight");

  env.lights = {&front};
  const auto frontOnly = env.specular(n, n, roughness);
  check(frontOnly.getRed() > 0.0, "specular: the light mirrored in front of n adds a highlight");

  env.lights = {&behind, &front};
  const auto both = env.specular(n, n, roughness);
  check(std::fabs(both.getRed() - frontOnly.getRed()) <= kTolerance &&
            std::fabs(both.getGreen() - frontOnly.getGreen()) <= kTolerance &&
            std::fabs(both.getBlue() - frontOnly.getBlue()) <= kTolerance,
        "specular: a light behind n adds nothing to the highlight of a light in front");

  return checkSummary("GMANSurfaceEnv::specular sums only the lights on n's side, n.L > 0");
}
