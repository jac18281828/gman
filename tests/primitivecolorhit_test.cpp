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
 * A primitive's own "Cs" and "Os" ride a GMANHit and the gman::SurfacePoint
 * built from it. gman::hitSurfacePoint copies both, empty where the hit's are
 * empty. gman::shade, gman::albedo, gman::bsdf and gman::opacity read the
 * point's colour when it is set and the appearance's otherwise.
 */

#include <cmath>
#include <memory>
#include <optional>
#include <vector>

#include "check.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanmatrix4.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanray.h"
#include "gmanraypolygon.h"
#include "gmanshaderenvironment.h"
#include "gmanshading.h"
#include "gmansurfaceshader.h"
#include "gmanvector.h"

namespace {

constexpr double kTolerance = 1e-6;

constexpr double kAppearanceCs[3] = {0.25, 0.5, 0.75};
constexpr double kAppearanceOs[3] = {0.5, 0.5, 0.5};
constexpr double kPointCs[3] = {0.75, 0.125, 0.375};
constexpr double kPointOs[3] = {0.25, 0.625, 0.875};

GMANColor colorOf(double const (&channels)[3]) {
  return GMANColor((RtFloat)channels[0], (RtFloat)channels[1], (RtFloat)channels[2]);
}

bool reads(GMANColor const& actual, double const (&expected)[3]) {
  return std::fabs((double)actual.getRed() - expected[0]) <= kTolerance &&
         std::fabs((double)actual.getGreen() - expected[1]) <= kTolerance &&
         std::fabs((double)actual.getBlue() - expected[2]) <= kTolerance;
}

class EnvelopeShader : public GMANSurfaceShader {
public:
  GMANColor computeCi(GMANSurfaceEnv const& se) const override { return se.Cs; }
  GMANColor computeOi(GMANSurfaceEnv const& se) const override { return se.Os; }
};

std::shared_ptr<GMANSurfaceShader const> asAppearanceShader(GMANSurfaceShader const& shader) {
  return std::shared_ptr<GMANSurfaceShader const>(&shader, [](GMANSurfaceShader const*) {});
}

gman::Owned<GMANRayPolygon> unitTriangle() {
  auto ring = std::vector<GMANPoint>{GMANPoint(-1, -1, 0), GMANPoint(1, -1, 0), GMANPoint(-1, 1, 0)};
  return gman::make<GMANRayPolygon>(ring, GMANParameterList());
}

gman::Appearance nullShaderAppearance() {
  auto appearance = gman::Appearance();
  appearance.Cs = colorOf(kAppearanceCs);
  appearance.Os = colorOf(kAppearanceOs);
  return appearance;
}

GMANHit handBuiltHit(GMANPrimitive const& primitive, bool withColors) {
  auto hit = GMANHit();
  hit.point = GMANPoint(0, 0, 0);
  hit.normal = GMANVector(0, 0, -1);
  hit.primitive = &primitive;
  if (withColors) {
    hit.Cs = colorOf(kPointCs);
    hit.Os = colorOf(kPointOs);
  }
  return hit;
}

GMANRay probeRay() { return GMANRay(GMANPoint(0, 0, -5), GMANVector(0, 0, 1)); }

void testHitSurfacePointCopiesColors() {
  const auto triangle = unitTriangle();
  const auto colored = gman::hitSurfacePoint(probeRay(), handBuiltHit(*triangle, true));
  check(colored.Cs && reads(*colored.Cs, kPointCs), "hitSurfacePoint copies the hit's Cs");
  check(colored.Os && reads(*colored.Os, kPointOs), "hitSurfacePoint copies the hit's Os");

  const auto bare = gman::hitSurfacePoint(probeRay(), handBuiltHit(*triangle, false));
  check(!bare.Cs && !bare.Os, "hitSurfacePoint leaves Cs and Os empty when the hit's are");
}

void testNullShaderReaders() {
  const auto triangle = unitTriangle();
  const auto appearance = nullShaderAppearance();
  const auto cameraToWorld = GMANMatrix4();
  const auto colored = gman::hitSurfacePoint(probeRay(), handBuiltHit(*triangle, true));
  const auto bare = gman::hitSurfacePoint(probeRay(), handBuiltHit(*triangle, false));

  check(reads(gman::albedo(appearance, colored, cameraToWorld), kPointCs),
        "albedo with a null shader answers the point's Cs when set");
  check(reads(gman::albedo(appearance, bare, cameraToWorld), kAppearanceCs),
        "albedo with a null shader answers the appearance's Cs when the point's is empty");

  check(reads(gman::bsdf(appearance, colored, cameraToWorld).rhoD(), kPointCs),
        "bsdf with a null shader answers the point's Cs as its rhoD when set");
  check(reads(gman::bsdf(appearance, bare, cameraToWorld).rhoD(), kAppearanceCs),
        "bsdf with a null shader answers the appearance's Cs as its rhoD when the point's is empty");

  check(reads(gman::opacity(appearance, colored, cameraToWorld), kPointOs),
        "opacity with a null shader answers the point's Os when set");
  check(reads(gman::opacity(appearance, bare, cameraToWorld), kAppearanceOs),
        "opacity with a null shader answers the appearance's Os when the point's is empty");
}

void testShadeFillsEnvironmentFromPoint() {
  const auto triangle = unitTriangle();
  const auto shader = EnvelopeShader();
  auto appearance = nullShaderAppearance();
  appearance.shader = asAppearanceShader(shader);
  const auto cameraToWorld = GMANMatrix4();
  const auto colored = gman::hitSurfacePoint(probeRay(), handBuiltHit(*triangle, true));
  const auto bare = gman::hitSurfacePoint(probeRay(), handBuiltHit(*triangle, false));

  const auto own = gman::shade(appearance, colored, cameraToWorld);
  check(reads(own.Ci, kPointCs) && reads(own.Oi, kPointOs), "shade hands a shader the point's Cs and Os when set");

  const auto attribute = gman::shade(appearance, bare, cameraToWorld);
  check(reads(attribute.Ci, kAppearanceCs) && reads(attribute.Oi, kAppearanceOs),
        "shade hands a shader the appearance's Cs and Os when the point's are empty");
}

} // namespace

int main() {
  testHitSurfacePointCopiesColors();
  testNullShaderReaders();
  testShadeFillsEnvironmentFromPoint();

  return checkSummary("a hit's own Cs and Os reach the surface point and every shading reader, and an empty hit "
                      "leaves the appearance's colour and opacity in force");
}
