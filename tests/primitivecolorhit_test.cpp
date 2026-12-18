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
 * point's colour when it is set and the appearance's otherwise. A
 * GMANRayPolygon built with a colour and an opacity at each corner reports
 * their barycentric blend at a hit, and one built without reports neither.
 */

#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <utility>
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

constexpr double kCornerCs[3][3] = {{1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}, {0.0, 0.0, 1.0}};
constexpr double kCornerOs[3][3] = {{0.75, 0.5, 0.25}, {0.25, 0.75, 0.5}, {0.5, 0.25, 0.75}};
constexpr double kBlendTolerance = 1e-5;

struct Probe {
  double x;
  double y;
};

constexpr Probe kProbes[3] = {{-0.5, -0.5}, {0.25, -0.75}, {-0.75, 0.5}};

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

gman::Owned<GMANRayPolygon> coloredTriangle(bool withColors) {
  auto ring = std::vector<GMANPoint>{GMANPoint(-1, -1, 0), GMANPoint(1, -1, 0), GMANPoint(-1, 1, 0)};
  auto texCoords = std::vector<std::pair<RtFloat, RtFloat>>(3, {RtFloat{0}, RtFloat{0}});
  auto colors = std::vector<GMANColor>();
  auto opacities = std::vector<GMANColor>();
  if (withColors) {
    for (auto corner = 0; corner < 3; ++corner) {
      colors.push_back(colorOf(kCornerCs[corner]));
      opacities.push_back(colorOf(kCornerOs[corner]));
    }
  }
  return gman::make<GMANRayPolygon>(std::move(ring), std::vector<std::vector<GMANPoint>>(), std::move(texCoords),
                                    std::vector<GMANVector>(), std::move(colors), std::move(opacities));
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

std::array<double, 3> barycentricBlend(double const (&corners)[3][3], Probe const& probe) {
  const auto toSecond = (probe.x + 1.0) / 2.0;
  const auto toThird = (probe.y + 1.0) / 2.0;
  const auto weights = std::array<double, 3>{1.0 - toSecond - toThird, toSecond, toThird};
  auto blend = std::array<double, 3>{0.0, 0.0, 0.0};
  for (auto corner = 0; corner < 3; ++corner) {
    for (auto channel = 0; channel < 3; ++channel) {
      blend[channel] += weights[corner] * corners[corner][channel];
    }
  }
  return blend;
}

bool readsBlend(GMANColor const& actual, std::array<double, 3> const& expected) {
  return std::fabs((double)actual.getRed() - expected[0]) <= kBlendTolerance &&
         std::fabs((double)actual.getGreen() - expected[1]) <= kBlendTolerance &&
         std::fabs((double)actual.getBlue() - expected[2]) <= kBlendTolerance;
}

std::optional<GMANHit> castAt(GMANRayPolygon const& triangle, Probe const& probe) {
  auto hit = GMANHit();
  const auto ray = GMANRay(GMANPoint((RtFloat)probe.x, (RtFloat)probe.y, -5), GMANVector(0, 0, 1));
  if (!triangle.intersect(ray, hit)) {
    return std::nullopt;
  }
  return hit;
}

void testIntersectBlendsCornerColors() {
  const auto triangle = coloredTriangle(true);
  for (auto const& probe : kProbes) {
    const auto where = "(" + std::to_string(probe.x) + ", " + std::to_string(probe.y) + "): ";
    const auto hit = castAt(*triangle, probe);
    check(hit.has_value(), where + "the ray hits the colored triangle");
    if (!hit) {
      continue;
    }
    check(hit->Cs && readsBlend(*hit->Cs, barycentricBlend(kCornerCs, probe)),
          where + "the hit's Cs is the barycentric blend of the corner colors");
    check(hit->Os && readsBlend(*hit->Os, barycentricBlend(kCornerOs, probe)),
          where + "the hit's Os is the barycentric blend of the corner opacities");
  }
}

void testIntersectWithoutColorsLeavesThemEmpty() {
  const auto triangle = coloredTriangle(false);
  for (auto const& probe : kProbes) {
    const auto hit = castAt(*triangle, probe);
    check(hit.has_value(), "the ray hits the triangle built without colors");
    if (!hit) {
      continue;
    }
    check(!hit->Cs && !hit->Os, "a triangle built without colors reports an empty Cs and Os");
  }
}

} // namespace

int main() {
  testHitSurfacePointCopiesColors();
  testNullShaderReaders();
  testShadeFillsEnvironmentFromPoint();
  testIntersectBlendsCornerColors();
  testIntersectWithoutColorsLeavesThemEmpty();

  return checkSummary("a hit's own Cs and Os reach the surface point and every shading reader, an empty hit leaves "
                      "the appearance's colour and opacity in force, and a polygon with corner colours reports "
                      "their barycentric blend");
}
