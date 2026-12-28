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
 * gman::hitSurfacePoint turns a hit's shading normal until the view reflects
 * above the facet, and orients Ng by the turned normal. Each ray runs along +z,
 * so wo is (0, 0, -1), and an angle names the direction (sin a, 0, -cos a): 0
 * degrees points at the viewer and a normal past 90 degrees faces away.
 */

#include <cmath>
#include <numbers>
#include <string>
#include <vector>

#include "check.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanray.h"
#include "gmanraypolygon.h"
#include "gmanshading.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

constexpr double kLitTolerance = 0.05;
constexpr double kAimTolerance = 1e-5;
constexpr double kWellAbove = 0.5;

GMANVector const kTowardViewer(0, 0, -1);

GMANVector toward(double degrees) {
  const auto radians = degrees * std::numbers::pi / 180.0;
  return GMANVector(static_cast<RtFloat>(std::sin(radians)), 0.0f, static_cast<RtFloat>(-std::cos(radians)));
}

bool sameBits(GMANVector const& a, GMANVector const& b) {
  return a.getX() == b.getX() && a.getY() == b.getY() && a.getZ() == b.getZ();
}

gman::Owned<GMANRayPolygon> unitTriangle() {
  const auto ring = std::vector<GMANPoint>{GMANPoint(-1, -1, 0), GMANPoint(1, -1, 0), GMANPoint(-1, 1, 0)};
  return gman::make<GMANRayPolygon>(ring, GMANParameterList());
}

gman::SurfacePoint surfaceAt(GMANRayPolygon const& triangle, GMANVector const& facetNormal,
                             GMANVector const& shadingNormal) {
  auto hit = GMANHit();
  hit.point = GMANPoint(0, 0, 0);
  hit.normal = facetNormal;
  hit.shadingNormal = shadingNormal;
  hit.primitive = &triangle;
  const auto ray = GMANRay(GMANPoint(0, 0, -5), GMANVector(0, 0, 1));
  return gman::hitSurfacePoint(ray, hit);
}

double lambertFrom(gman::SurfacePoint const& point, double degrees) {
  auto builder = gman::BSDFBuilder(point.N);
  builder.addLambert(GMANColor(1.0f, 1.0f, 1.0f));
  return builder.build().toward(kTowardViewer).eval(toward(degrees)).getRed();
}

void checkLitAsUnbent(GMANRayPolygon const& triangle, gman::SurfacePoint const& point, double facetDegrees,
                      double lightDegrees, std::string const& what) {
  const auto unbent = surfaceAt(triangle, toward(facetDegrees), toward(facetDegrees));
  const auto expected = lambertFrom(unbent, lightDegrees);
  const auto actual = lambertFrom(point, lightDegrees);
  check(expected > 0.0 && std::fabs(actual - expected) <= kLitTolerance * expected,
        what + ": lit " + std::to_string(actual) + " against " + std::to_string(expected));
}

void testLightAtAnOutline(GMANRayPolygon const& triangle) {
  const auto point = surfaceAt(triangle, toward(80), toward(100));
  checkLitAsUnbent(triangle, point, 80, 80, "a light in front of an outline");
  check(lambertFrom(point, 200) == 0.0, "a light behind the facet of an outline leaves it black");

  const auto across = surfaceAt(triangle, toward(80), GMANVector(1, 0, 0));
  checkLitAsUnbent(triangle, across, 80, 80, "a light in front of a normal across the view");
}

void testReflectionUnderTheFacet(GMANRayPolygon const& triangle) {
  const auto point = surfaceAt(triangle, toward(80), toward(88));
  const auto reflected = point.N * (2.0f * point.N.dot(kTowardViewer)) - kTowardViewer;
  const auto elevation = reflected.dot(toward(80));
  check(elevation > 0.0f, "the view reflects above the facet, elevation " + std::to_string(elevation));
}

void testInsidePastAnOutline(GMANRayPolygon const& triangle) {
  const auto point = surfaceAt(triangle, toward(100), toward(80));
  checkLitAsUnbent(triangle, point, 100, 290, "a light on the viewer's side of a back face");
  check(lambertFrom(point, 100) == 0.0, "a light behind a back face leaves it black");
}

void testFacetWoundAway(GMANRayPolygon const& triangle) {
  const auto inPlane = surfaceAt(triangle, GMANVector(0, 0, 1), GMANVector(1, 0, 0));
  const auto withFacet = inPlane.N.dot(inPlane.Ng);
  const auto withViewer = inPlane.N.dot(kTowardViewer);
  check(withFacet > kWellAbove && withViewer > kWellAbove, "a normal in the plane of a facet wound away: N . Ng " +
                                                               std::to_string(withFacet) + ", N . wo " +
                                                               std::to_string(withViewer));

  const auto outline = surfaceAt(triangle, toward(260), toward(100));
  check(outline.Ng.dot(toward(80)) >= 1.0 - kAimTolerance, "Ng of a facet wound away at an outline faces the viewer");
  check(outline.N.dot(kTowardViewer) > 0.0f, "N of a facet wound away at an outline faces the viewer");
}

void testValidNormalKeepsItsBits(GMANRayPolygon const& triangle) {
  const auto valid = surfaceAt(triangle, toward(30), toward(35));
  check(sameBits(valid.N, toward(35)), "an N that needs no turn comes back bit for bit");
}

} // namespace

int main() {
  const auto triangle = unitTriangle();
  testLightAtAnOutline(*triangle);
  testReflectionUnderTheFacet(*triangle);
  testInsidePastAnOutline(*triangle);
  testFacetWoundAway(*triangle);
  testValidNormalKeepsItsBits(*triangle);

  return checkSummary("a hit's shading normal agrees with its facet, and a valid one keeps its bits");
}
