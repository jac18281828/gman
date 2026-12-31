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
 * GMANRadiosityPass against a reference built from the same public
 * functions it uses internally: a right-triangle floor with a small hole
 * and a square wall meeting one of its legs, plus a sphere, lit by one
 * point light in front of the wall. Two facing squares prove that the pass
 * bounces the light of a disk lamp and warns when light misses every
 * diffuse surface, and a closed sphere that the pass scales a surface's
 * albedo by its Opacity.
 */

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <memory>
#include <numbers>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmancolor.h"
#include "gmanerror.h"
#include "gmanlightsourcemgr.h"
#include "gmanlog.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanpolygon.h"
#include "gmanradiositymesh.h"
#include "gmanradiositypass.h"
#include "gmanradiositysolver.h"
#include "gmanray.h"
#include "gmanraybbox.h"
#include "gmanraybvh.h"
#include "gmanraycylinder.h"
#include "gmanraydisk.h"
#include "gmanrayoccluder.h"
#include "gmanraypolygon.h"
#include "gmanrayprimitive.h"
#include "gmanraysphere.h"
#include "gmanshaderenvironment.h"
#include "gmanshading.h"
#include "gmansurfaceshader.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "maketransform.h"
#include "ri.h"

namespace {

// ---- The main fixture's geometry ----

// The floor's two legs' shared length, and the wall's side (it shares a
// leg, so its side equals the leg it shares).
constexpr RtFloat kLegLength = 8.0f;

// The element size under test: chosen so the world's bbox-derived
// default (kLegLength / 8 = 1.0) differs from it, proving prepare() reads
// the option rather than always falling back to that default.
constexpr RtFloat kSizeUnderTest = 2.0f;

// The hole cell (i = 1, j = 0 at kSizeUnderTest's step of 2): spans
// [2, 4] x [0, 2], centred at (3, 1), a cell whose far corner (4, 2) sits
// well inside the triangle's hypotenuse (x + y = 8).
constexpr RtFloat kHoleCentreS = 3.0f;
constexpr RtFloat kHoleCentreT = 1.0f;
constexpr RtFloat kHoleHalfWidth = 0.1f; // under the cell's side (2) / 8 = 0.25

// The corner-variance cell (i = 0, j = 0): spans [0, 2] x [0, 2], no hole.
constexpr RtFloat kCornerCellS = 1.0f;
constexpr RtFloat kCornerCellT = 1.0f;
constexpr RtFloat kCornerCellHalf = 1.0f;

constexpr RtFloat kWallAlbedo = 0.6f;
constexpr RtFloat kSphereAlbedo = 0.4f;
constexpr RtFloat kFloorAlbedoBase = 0.3f;
constexpr RtFloat kFloorAlbedoSlopeS = 0.04f;
constexpr RtFloat kFloorAlbedoSlopeT = 0.03f;

constexpr RtFloat kSphereCentreX = 5.0f;
constexpr RtFloat kSphereCentreY = 2.0f;
constexpr RtFloat kSphereCentreZ = 2.0f;
constexpr RtFloat kSphereRadius = 0.6f;

constexpr RtFloat kLightX = 4.0f;
constexpr RtFloat kLightY = 3.0f;
constexpr RtFloat kLightZ = 4.0f;
constexpr RtFloat kLightIntensity = 8.0f;

// The comparison's tolerance: relative, with an absolute floor for a
// channel near 0.
constexpr double kRelativeTol = 1e-6;
constexpr double kAbsoluteFloor = 1e-9;

// ---- Fixtures for the mesh's two cap paths ----

constexpr RtFloat kCapElementSize = 0.5f;
constexpr RtFloat kThinPolygonLength = 200.0f;
constexpr RtFloat kThinPolygonWidth = 0.01f;
constexpr RtFloat kWideCylinderRadius = 25.0f;
constexpr RtFloat kWideCylinderHeight = 0.5f;

// ---- A reflectance out of range ----

constexpr char const* kOutOfRangeWarning =
    "Radiosity: a surface's reflectance is outside [0, 1]; this frame has no bounce light.";

// ---- Two facing squares: lit by a lamp, or not lit at all ----

constexpr char const* kNoLightWarning =
    "Radiosity: direct light misses every diffuse surface, so this frame matches a plain ray trace.";
constexpr RtFloat kNearDepth = 5.0f;
constexpr RtFloat kFarDepth = 6.0f;
constexpr RtFloat kLampDepth = 5.5f;
constexpr RtFloat kLampRadius = 0.2f;
constexpr RtFloat kLampRadiance = 10.0f;
constexpr RtFloat kPairAlbedo = 0.5f;
constexpr RtFloat kPairElementSize = 0.5f;

// ---- A closed sphere of partial coverage ----

constexpr RtFloat kOpacityAlbedo = 0.8f;
constexpr RtFloat kOpacities[] = {0.5f, 0.25f};
constexpr RtFloat kOpacitySphereDepth = 5.0f;
constexpr RtFloat kOpacityElementSize = 0.42f;
constexpr double kOpacityTolerance = 0.03;

// ---- The rim fixture: a sphere resting on a lit floor ----

// The element size is 5/8 of the radius, the ratio at which the diced
// facets are coarse enough for a facet's chord normal to cross a
// silhouette's tangent plane.
constexpr RtFloat kRimSphereRadius = 0.4f;
constexpr RtFloat kRimElementSize = 0.25f;
constexpr RtFloat kRimFloorHalfWidth = 1.0f;
constexpr RtFloat kRimFloorAlbedo = 0.8f;
constexpr RtFloat kRimSphereAlbedo = 0.5f;
constexpr RtFloat kRimLightX = 0.6f;
constexpr RtFloat kRimLightY = 0.4f;
constexpr RtFloat kRimLightZ = 1.8f;
constexpr RtFloat kRimLightIntensity = 6.0f;

// Rays graze the sphere at these fractions of its radius.
constexpr RtFloat kRimImpactParameters[] = {0.9f, 0.95f, 0.98f, 0.999f};
constexpr int kRimAzimuthStepDeg = 45;
constexpr int kRimPolarStepDeg = 45;
constexpr int kRimOffsetStepDeg = 60;

// The fewest grazing hits that make the rim check meaningful.
constexpr std::size_t kRimMinSelected = 20;

bool isBlack(GMANColor const& c) { return c.getRed() == 0.0f && c.getGreen() == 0.0f && c.getBlue() == 0.0f; }

bool colorExactly(GMANColor const& a, GMANColor const& b) {
  return a.getRed() == b.getRed() && a.getGreen() == b.getGreen() && a.getBlue() == b.getBlue();
}

// Shader identity, Cs, Os and lights, unchanged: prepare() must add,
// remove or reorder no light and swap no shader or colour.
bool appearanceUnchanged(gman::Appearance const& before, gman::Appearance const& after) {
  return before.shader.get() == after.shader.get() && before.lights == after.lights &&
         colorExactly(before.Cs, after.Cs) && colorExactly(before.Os, after.Os);
}

double relativeDeviation(double actual, double expected) {
  const auto denom = std::max(std::fabs(expected), kAbsoluteFloor / kRelativeTol);
  return std::fabs(actual - expected) / denom;
}

bool colorWithinTolerance(GMANColor const& actual, GMANColor const& expected, double& worstOut) {
  const auto dr = relativeDeviation(actual.getRed(), expected.getRed());
  const auto dg = relativeDeviation(actual.getGreen(), expected.getGreen());
  const auto db = relativeDeviation(actual.getBlue(), expected.getBlue());
  worstOut = std::max({worstOut, dr, dg, db});
  const auto okR = std::fabs((double)actual.getRed() - (double)expected.getRed()) <=
                   std::max(kRelativeTol * std::fabs((double)expected.getRed()), kAbsoluteFloor);
  const auto okG = std::fabs((double)actual.getGreen() - (double)expected.getGreen()) <=
                   std::max(kRelativeTol * std::fabs((double)expected.getGreen()), kAbsoluteFloor);
  const auto okB = std::fabs((double)actual.getBlue() - (double)expected.getBlue()) <=
                   std::max(kRelativeTol * std::fabs((double)expected.getBlue()), kAbsoluteFloor);
  return okR && okG && okB;
}

GMANTransform identityTransform() {
  auto matrix = GMANMatrix4();
  return makeTransform(matrix);
}

GMANTransform translationTransform(RtFloat x, RtFloat y, RtFloat z) {
  auto matrix = GMANMatrix4();
  matrix = matrix * gman::trans<RtFloat>(x, y, z);
  return makeTransform(matrix);
}

std::shared_ptr<GMANSurfaceShader const> asAppearanceShader(GMANSurfaceShader const& shader) {
  return std::shared_ptr<GMANSurfaceShader const>(&shader, [](GMANSurfaceShader const*) {});
}

std::string readFile(std::string const& path) {
  auto in = std::ifstream(path, std::ios::binary);
  auto contents = std::ostringstream();
  contents << in.rdbuf();
  return contents.str();
}

std::size_t countOccurrences(std::string const& haystack, std::string const& needle) {
  auto count = std::size_t{0};
  auto pos = std::size_t{0};
  while ((pos = haystack.find(needle, pos)) != std::string::npos) {
    ++count;
    pos += needle.size();
  }
  return count;
}

// ---- In-test shaders ----

// Varies with (s, t) so a hit's albedo depends on where it lands, in
// [kFloorAlbedoBase, kFloorAlbedoBase + slopeS * kLegLength + slopeT *
// kLegLength] over the floor's extent -- safely inside [0, 1].
class FloorAlbedoShader : public GMANSurfaceShader {
public:
  GMANColor computeCi(GMANSurfaceEnv const&) const override { return GMANColor(0.0f, 0.0f, 0.0f); }
  GMANColor computeOi(GMANSurfaceEnv const& se) const override { return se.Os; }
  GMANColor albedo(GMANSurfaceEnv const& se) const override {
    const auto rho = kFloorAlbedoBase + kFloorAlbedoSlopeS * se.s + kFloorAlbedoSlopeT * se.t;
    return GMANColor(rho, rho, rho);
  }
};

class ConstantAlbedoShader : public GMANSurfaceShader {
public:
  explicit ConstantAlbedoShader(RtFloat rho) : rho_(rho) {}
  GMANColor computeCi(GMANSurfaceEnv const&) const override { return GMANColor(0.0f, 0.0f, 0.0f); }
  GMANColor computeOi(GMANSurfaceEnv const& se) const override { return se.Os; }
  GMANColor albedo(GMANSurfaceEnv const&) const override { return GMANColor(rho_, rho_, rho_); }

private:
  RtFloat rho_;
};

// Answers 1.5, outside [0, 1]: a base bsdf() clamps, but an override
// answering albedo() directly cannot be clamped by that base.
class OutOfRangeAlbedoShader : public GMANSurfaceShader {
public:
  GMANColor computeCi(GMANSurfaceEnv const&) const override { return GMANColor(0.0f, 0.0f, 0.0f); }
  GMANColor computeOi(GMANSurfaceEnv const& se) const override { return se.Os; }
  GMANColor albedo(GMANSurfaceEnv const&) const override { return GMANColor(1.5f, 1.5f, 1.5f); }
};

GMANLight makePointLight(GMANPoint const& position, RtFloat intensity) {
  return GMANLight(GMAN_LIGHT_POINT, GMANColor(intensity, intensity, intensity), position, GMANVector());
}

// ---- The main fixture: floor (holed right triangle) + wall (square,
// sharing the floor's X leg) + sphere, one point light in front of
// the wall (Y > 0). ----

struct MainFixture {
  GMANWorld world;
  GMANRayBVH bvh;
  GMANRayOccluder occluder;
  GMANRayPolygon* floor = nullptr;
  GMANRayPolygon* wall = nullptr;
  GMANRaySphere* sphere = nullptr;

  MainFixture() : occluder(bvh) {}
};

// sphereShader swaps in an out-of-range answer for the sphere alone,
// keeping the floor and wall shaders in range.
std::unique_ptr<MainFixture> buildMainFixture(FloorAlbedoShader const& floorShader,
                                              ConstantAlbedoShader const& wallShader,
                                              GMANSurfaceShader const& sphereShader, GMANLight const& light) {
  auto fx = std::make_unique<MainFixture>();
  auto builder = gman::WorldBuilder();

  const auto floorOuter = std::vector<GMANPoint>{GMANPoint(0.0f, 0.0f, 0.0f), GMANPoint(kLegLength, 0.0f, 0.0f),
                                                 GMANPoint(0.0f, kLegLength, 0.0f)};
  const auto hole = std::vector<GMANPoint>{
      GMANPoint(kHoleCentreS - kHoleHalfWidth, kHoleCentreT - kHoleHalfWidth, 0.0f),
      GMANPoint(kHoleCentreS + kHoleHalfWidth, kHoleCentreT - kHoleHalfWidth, 0.0f),
      GMANPoint(kHoleCentreS + kHoleHalfWidth, kHoleCentreT + kHoleHalfWidth, 0.0f),
      GMANPoint(kHoleCentreS - kHoleHalfWidth, kHoleCentreT + kHoleHalfWidth, 0.0f),
  };
  // "st" pins the floor's (s, t) to its object-space (x, y): plain "P"
  // already defaults there (GMANRayPolygon's resolvePointTexCoords), so
  // this keeps the mapping explicit instead of relying on that default.
  RtFloat floorP[] = {0.0f, 0.0f, 0.0f, kLegLength, 0.0f, 0.0f, 0.0f, kLegLength, 0.0f};
  RtFloat floorSt[] = {0.0f, 0.0f, kLegLength, 0.0f, 0.0f, kLegLength};
  RtToken floorTokens[] = {RI_P, RI_ST};
  RtPointer floorParms[] = {(RtPointer)floorP, (RtPointer)floorSt};
  const auto floorPl = GMANParameterList(gman::standardDictionary(), 2, floorTokens, floorParms, 3, 3, 1, 3);
  auto floor = gman::make<GMANRayPolygon>(floorOuter, std::vector<std::vector<GMANPoint>>{hole}, floorPl);
  fx->floor = floor.get();
  auto floorAppearance = gman::Appearance();
  floorAppearance.shader = asAppearanceShader(floorShader);
  floorAppearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  floorAppearance.lights = {&light};
  fx->floor->setAppearance(floorAppearance);
  builder.add(std::move(floor));

  // Front normal +Y (verified by construction order): shares the floor's
  // (0, 0, 0)-(kLegLength, 0, 0) leg, rising to Z = kLegLength.
  const auto wallOuter =
      std::vector<GMANPoint>{GMANPoint(0.0f, 0.0f, 0.0f), GMANPoint(0.0f, 0.0f, kLegLength),
                             GMANPoint(kLegLength, 0.0f, kLegLength), GMANPoint(kLegLength, 0.0f, 0.0f)};
  auto wall = gman::make<GMANRayPolygon>(wallOuter, GMANParameterList());
  fx->wall = wall.get();
  auto wallAppearance = gman::Appearance();
  wallAppearance.shader = asAppearanceShader(wallShader);
  wallAppearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  wallAppearance.lights = {&light};
  fx->wall->setAppearance(wallAppearance);
  builder.add(std::move(wall));

  auto sphere = gman::make<GMANRaySphere>(kSphereRadius, -kSphereRadius, kSphereRadius, 360.0f, GMANParameterList(),
                                          translationTransform(kSphereCentreX, kSphereCentreY, kSphereCentreZ));
  fx->sphere = sphere.get();
  auto sphereAppearance = gman::Appearance();
  sphereAppearance.shader = asAppearanceShader(sphereShader);
  sphereAppearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  sphereAppearance.lights = {&light};
  fx->sphere->setAppearance(sphereAppearance);
  builder.add(std::move(sphere));

  fx->world = std::move(builder).freeze();
  fx->bvh.build(fx->world);
  return fx;
}

// ---- The reference: the same tiered reflectance lookup and bilinear
// corner sum GMANRadiosityPass itself computes, built from the same
// public functions it calls, tracking which tier each element's
// reflectance came from. ----

struct TierCounts {
  std::size_t receiver = 0;
  std::size_t sample = 0;
  std::size_t fallback = 0;
};

gman::SurfacePoint referenceElementSurfacePoint(GMANRadiosityMesh const& mesh, std::size_t element, TierCounts& tiers) {
  auto const* primitive = mesh.getElementPrimitive(element);
  const auto receiver = gman::radiosityReceiver(mesh, element);

  const auto receiverRay =
      GMANRay(gman::offsetOrigin(receiver.P, receiver.N, receiver.N, receiver.surfaceMagnitude), -receiver.N);
  auto hit = GMANHit();
  if (primitive->intersect(receiverRay, hit)) {
    ++tiers.receiver;
    return gman::hitSurfacePoint(receiverRay, hit);
  }

  const auto area = gman::radiosityElementArea(mesh, element, GMANRadiositySolver::kDefaultSamples);
  const auto samples = gman::placeRadiositySamples(mesh, element, area, GMANRadiositySolver::kDefaultSamples);
  for (auto const& sample : samples) {
    const auto sampleRay =
        GMANRay(gman::offsetOrigin(sample.P, sample.N, sample.N, receiver.surfaceMagnitude), -sample.N);
    if (primitive->intersect(sampleRay, hit)) {
      ++tiers.sample;
      return gman::hitSurfacePoint(sampleRay, hit);
    }
  }

  ++tiers.fallback;
  auto fallback = GMANHit();
  fallback.point = receiver.P;
  fallback.normal = receiver.N;
  fallback.primitive = primitive;
  return gman::hitSurfacePoint(receiverRay, fallback);
}

std::vector<GMANColor> referenceReflectance(GMANRadiosityMesh const& mesh, TierCounts& tiers) {
  auto reflectance = std::vector<GMANColor>(mesh.getElementCount());
  const auto identity = GMANMatrix4();
  for (auto element = std::size_t{0}; element < reflectance.size(); ++element) {
    auto const& appearance = mesh.getElementPrimitive(element)->getAppearance();
    const auto point = referenceElementSurfacePoint(mesh, element, tiers);
    reflectance[element] = gman::albedo(appearance, point, identity);
  }
  return reflectance;
}

struct Reference {
  GMANRadiosityMesh mesh;
  GMANRadiositySolution solution;
  TierCounts tiers;
};

Reference buildReference(GMANWorld const& world, GMANRayOccluder const& occluder, RtFloat elementSize) {
  auto ref = Reference();
  ref.mesh.build(world, elementSize);
  const auto reflectance = referenceReflectance(ref.mesh, ref.tiers);
  ref.solution = GMANRadiositySolver().solve(ref.mesh, occluder, reflectance);
  return ref;
}

GMANColor referenceIrradiance(Reference const& ref, GMANHit const& hit, GMANVector const& I) {
  auto location = GMANRadiosityLocation();
  if (!ref.mesh.locate(hit, location)) {
    return GMANColor(0.0f, 0.0f, 0.0f);
  }
  const auto facing = hit.normal.dot(I);
  const auto side = facing <= (RtFloat)0 ? GMANRadiositySide::front : GMANRadiositySide::back;
  auto sum = GMANColor();
  for (auto k = std::size_t{0}; k < location.corners.size(); ++k) {
    auto term = ref.solution.getNodeIndirect(location.corners[k], side);
    term = term * location.weights[k];
    sum = sum + term;
  }
  return sum;
}

// ---- Ray grids over each surface ----

std::vector<GMANRay> floorGridRays() {
  auto rays = std::vector<GMANRay>();
  for (auto x = 0.3; x < (double)kLegLength; x += 0.5) {
    for (auto y = 0.3; y < (double)kLegLength; y += 0.5) {
      if (x + y >= (double)kLegLength - 0.3) {
        continue;
      }
      rays.emplace_back(GMANPoint((RtFloat)x, (RtFloat)y, 12.0f), GMANVector(0.0f, 0.0f, -1.0f));
    }
  }
  return rays;
}

std::vector<GMANRay> wallGridRays(bool front) {
  auto rays = std::vector<GMANRay>();
  const auto y = front ? 6.0f : -6.0f;
  const auto dy = front ? -1.0f : 1.0f;
  for (auto x = 0.3; x < (double)kLegLength; x += 0.7) {
    for (auto z = 0.3; z < (double)kLegLength; z += 0.7) {
      rays.emplace_back(GMANPoint((RtFloat)x, y, (RtFloat)z), GMANVector(0.0f, dy, 0.0f));
    }
  }
  return rays;
}

std::vector<GMANRay> sphereGridRays() {
  auto rays = std::vector<GMANRay>();
  const auto centre = GMANPoint(kSphereCentreX, kSphereCentreY, kSphereCentreZ);
  for (auto thetaDeg = 0; thetaDeg < 360; thetaDeg += 30) {
    for (auto phiDeg = 30; phiDeg < 180; phiDeg += 60) {
      const auto theta = thetaDeg * std::numbers::pi / 180.0;
      const auto phi = phiDeg * std::numbers::pi / 180.0;
      const auto dir = GMANVector((RtFloat)(std::sin(phi) * std::cos(theta)),
                                  (RtFloat)(std::sin(phi) * std::sin(theta)), (RtFloat)std::cos(phi));
      const auto origin = GMANPoint(centre.getX() - dir.getX() * 5.0f, centre.getY() - dir.getY() * 5.0f,
                                    centre.getZ() - dir.getZ() * 5.0f);
      rays.emplace_back(origin, dir);
    }
  }
  return rays;
}

// Runs every ray in rays through fixture's BVH, comparing pass's and the
// reference's irradiance at each real hit. Updates worstDeviation,
// sawNonzero and mismatches; returns the number of hits compared.
std::size_t compareOverRays(std::vector<GMANRay> const& rays, MainFixture const& fixture, GMANRadiosityPass const& pass,
                            Reference const& ref, double& worstDeviation, bool& sawNonzero, long& mismatches) {
  auto compared = std::size_t{0};
  for (auto const& ray : rays) {
    auto hit = GMANHit();
    auto const* hitPrimitive = static_cast<GMANRayPrimitive const*>(nullptr);
    if (!fixture.bvh.nearestHit(ray, hit, hitPrimitive)) {
      continue;
    }
    ++compared;
    const auto actual = pass.irradiance(hit, ray.getDirection());
    const auto expected = referenceIrradiance(ref, hit, ray.getDirection());
    if (!isBlack(actual) || !isBlack(expected)) {
      sawNonzero = true;
    }
    if (!colorWithinTolerance(actual, expected, worstDeviation)) {
      ++mismatches;
    }
  }
  return compared;
}

std::vector<GMANRay> allGridRays() {
  auto rays = floorGridRays();
  const auto frontWall = wallGridRays(true);
  const auto backWall = wallGridRays(false);
  const auto sphereRays = sphereGridRays();
  rays.insert(rays.end(), frontWall.begin(), frontWall.end());
  rays.insert(rays.end(), backWall.begin(), backWall.end());
  rays.insert(rays.end(), sphereRays.begin(), sphereRays.end());
  return rays;
}

// The element whose centre lies within tol of point -- used to find the
// hole cell and the corner-variance cell by their geometry.
std::size_t findElementNear(GMANRadiosityMesh const& mesh, GMANPoint const& point, RtFloat tol) {
  for (auto e = std::size_t{0}; e < mesh.getElementCount(); ++e) {
    const auto delta = GMANVector(mesh.getElement(e).centre, point);
    if (std::fabs(delta.getX()) <= tol && std::fabs(delta.getY()) <= tol && std::fabs(delta.getZ()) <= tol) {
      return e;
    }
  }
  return mesh.getElementCount();
}

// ---- check 1: before prepare(), every hit answers black ----
void testBeforePrepareIsBlack(MainFixture const& fixture) {
  auto pass = GMANRadiosityPass();
  auto hit = GMANHit();
  hit.point = GMANPoint(1.0f, 1.0f, 0.0f);
  hit.normal = GMANVector(0.0f, 0.0f, 1.0f);
  hit.primitive = fixture.floor;
  check(isBlack(pass.irradiance(hit, GMANVector(0.0f, 0.0f, -1.0f))), "before prepare(): irradiance() answers black");
}

// ---- check 2: at the size under test, every answer equals the reference
// within tolerance ----
void testSizeSetMatchesReference(MainFixture const& fixture, GMANRadiosityPass& pass, Reference const& ref,
                                 double& outWorstDeviation) {
  auto worst = double{0};
  auto sawNonzero = false;
  auto mismatches = long{0};
  const auto rays = allGridRays();
  const auto compared = compareOverRays(rays, fixture, pass, ref, worst, sawNonzero, mismatches);

  std::printf("radiositypass: size-set comparison: %zu hits compared, worst relative deviation %.3g\n", compared,
              worst);
  std::printf("radiositypass: reflectance tiers: receiver=%zu sample=%zu fallback=%zu\n", ref.tiers.receiver,
              ref.tiers.sample, ref.tiers.fallback);

  check(compared > 20, "size set: enough hits were compared to be meaningful");
  check(mismatches == 0, "size set: every answer equals the reference within tolerance");
  check(sawNonzero, "size set: at least one answer is nonzero");
  check(ref.tiers.sample > 0, "size set: the reference took the form-factor sample tier at least once");
  outWorstDeviation = worst;
}

// ---- check: one element's four corners differ, and two hits inside it
// answer differently ----
void testCornersDifferAndInterpolate(GMANRadiosityPass const& pass, Reference const& ref, MainFixture const& fixture) {
  const auto element = findElementNear(ref.mesh, GMANPoint(kCornerCellS, kCornerCellT, 0.0f), 0.05f);
  check(element < ref.mesh.getElementCount(), "corner variance: the corner-test cell was found");
  if (element >= ref.mesh.getElementCount()) {
    return;
  }

  auto const& elem = ref.mesh.getElement(element);
  const auto c0 = ref.solution.getNodeIndirect(elem.corners[0], GMANRadiositySide::front);
  const auto c1 = ref.solution.getNodeIndirect(elem.corners[1], GMANRadiositySide::front);
  const auto c2 = ref.solution.getNodeIndirect(elem.corners[2], GMANRadiositySide::front);
  const auto c3 = ref.solution.getNodeIndirect(elem.corners[3], GMANRadiositySide::front);
  const auto allEqual = colorExactly(c0, c1) && colorExactly(c1, c2) && colorExactly(c2, c3);
  check(!allEqual, "corner variance: the corner-test cell's four corners are not all equal");

  const auto lo = kCornerCellS - kCornerCellHalf;
  auto hitA = GMANHit();
  hitA.point = GMANPoint(lo + 0.2f * (2.0f * kCornerCellHalf), lo + 0.2f * (2.0f * kCornerCellHalf), 0.0f);
  hitA.normal = GMANVector(0.0f, 0.0f, 1.0f);
  hitA.primitive = fixture.floor;
  auto hitB = GMANHit();
  hitB.point = GMANPoint(lo + 0.8f * (2.0f * kCornerCellHalf), lo + 0.8f * (2.0f * kCornerCellHalf), 0.0f);
  hitB.normal = GMANVector(0.0f, 0.0f, 1.0f);
  hitB.primitive = fixture.floor;

  const auto down = GMANVector(0.0f, 0.0f, -1.0f);
  const auto answerA = pass.irradiance(hitA, down);
  const auto answerB = pass.irradiance(hitB, down);
  check(!colorExactly(answerA, answerB), "corner variance: two hits inside the cell answer differently");
}

// ---- check 3: one wall point hit from the front and from behind answers
// the front and back reference values, which differ ----
void testWallFrontAndBack(GMANRadiosityPass const& pass, Reference const& ref, MainFixture const& fixture) {
  auto hit = GMANHit();
  hit.point = GMANPoint(kLegLength / 2, 0.0f, kLegLength / 2);
  hit.normal = GMANVector(0.0f, 1.0f, 0.0f);
  hit.primitive = fixture.wall;

  const auto towardFront = GMANVector(0.0f, -1.0f, 0.0f); // normal . I < 0: front
  const auto towardBack = GMANVector(0.0f, 1.0f, 0.0f);   // normal . I > 0: back

  const auto passFront = pass.irradiance(hit, towardFront);
  const auto passBack = pass.irradiance(hit, towardBack);
  const auto refFront = referenceIrradiance(ref, hit, towardFront);
  const auto refBack = referenceIrradiance(ref, hit, towardBack);

  auto worst = double{0};
  check(colorWithinTolerance(passFront, refFront, worst), "wall sides: the front answer matches the reference");
  check(colorWithinTolerance(passBack, refBack, worst), "wall sides: the back answer matches the reference");
  check(!colorExactly(passFront, passBack), "wall sides: the front and back answers differ");
}

// ---- check 4: with no size set, every answer equals the reference at
// the world's bbox-derived default, which differs from the size under
// test ----
void testDefaultSizeMatchesReference(MainFixture& fixture) {
  auto expectedDefault = RtFloat{0};
  {
    auto any = false;
    auto boxMin = GMANPoint();
    auto boxMax = GMANPoint();
    for (auto const& rp : fixture.world.ofType<GMANRayPrimitive>()) {
      const auto lo = rp.getBBox().getMin();
      const auto hi = rp.getBBox().getMax();
      RtFloat const coords[6] = {lo.getX(), lo.getY(), lo.getZ(), hi.getX(), hi.getY(), hi.getZ()};
      auto finite = true;
      for (const auto c : coords) {
        if (std::fabs(c) >= RI_INFINITY) {
          finite = false;
          break;
        }
      }
      if (finite) {
        if (!any) {
          boxMin = lo;
          boxMax = hi;
          any = true;
        } else {
          boxMin = gman::pointMin(boxMin, lo);
          boxMax = gman::pointMax(boxMax, hi);
        }
      }
    }
    if (any) {
      const auto dx = boxMax.getX() - boxMin.getX();
      const auto dy = boxMax.getY() - boxMin.getY();
      const auto dz = boxMax.getZ() - boxMin.getZ();
      expectedDefault = std::max({dx, dy, dz}) / (RtFloat)8;
    }
  }

  check(expectedDefault != kSizeUnderTest, "default size: the world's default differs from the size under test");

  auto options = GMANOptions(); // radiosityElementSize left unset (0)
  auto pass = GMANRadiosityPass();
  pass.prepare(fixture.world, fixture.occluder, options);

  const auto ref = buildReference(fixture.world, fixture.occluder, expectedDefault);

  auto worst = double{0};
  auto sawNonzero = false;
  auto mismatches = long{0};
  const auto rays = allGridRays();
  const auto compared = compareOverRays(rays, fixture, pass, ref, worst, sawNonzero, mismatches);
  std::printf("radiositypass: default-size comparison: %zu hits compared, worst relative deviation %.3g, default=%f\n",
              compared, worst, (double)expectedDefault);

  check(compared > 20, "default size: enough hits were compared to be meaningful");
  check(mismatches == 0, "default size: every answer equals the reference at the default size");
}

// ---- check 5: a hit on a primitive outside the world answers black ----
void testPrimitiveOutsideWorldIsBlack(GMANRadiosityPass const& pass) {
  auto stray = GMANRaySphere(1.0f, -1.0f, 1.0f, 360.0f, GMANParameterList(), identityTransform());
  auto hit = GMANHit();
  hit.point = GMANPoint(0.0f, 0.0f, 1.0f);
  hit.normal = GMANVector(0.0f, 0.0f, 1.0f);
  hit.primitive = &stray;
  check(isBlack(pass.irradiance(hit, GMANVector(0.0f, 0.0f, -1.0f))),
        "outside primitive: a hit on a primitive outside the mesh answers black");
}

// ---- check 6: prepare() changes nothing ----
void testPrepareChangesNothing(MainFixture& fixture) {
  auto before = std::vector<GMANPrimitive const*>();
  for (auto const& p : fixture.world) {
    before.push_back(&p);
  }

  auto const* floorRay = dynamic_cast<GMANRayPrimitive const*>(fixture.floor);
  auto const* wallRay = dynamic_cast<GMANRayPrimitive const*>(fixture.wall);
  auto const* sphereRay = dynamic_cast<GMANRayPrimitive const*>(fixture.sphere);
  const auto floorBefore = floorRay->getAppearance();
  const auto wallBefore = wallRay->getAppearance();
  const auto sphereBefore = sphereRay->getAppearance();

  auto pass = GMANRadiosityPass();
  auto options = GMANOptions();
  options.setRadiosityElementSize(kSizeUnderTest);
  pass.prepare(fixture.world, fixture.occluder, options);

  auto after = std::vector<GMANPrimitive const*>();
  for (auto const& p : fixture.world) {
    after.push_back(&p);
  }

  check(before == after, "prepare unchanged: a walk of the world yields the same primitives in the same order");
  check(appearanceUnchanged(floorBefore, floorRay->getAppearance()),
        "prepare unchanged: the floor's appearance is intact");
  check(appearanceUnchanged(wallBefore, wallRay->getAppearance()),
        "prepare unchanged: the wall's appearance is intact");
  check(appearanceUnchanged(sphereBefore, sphereRay->getAppearance()),
        "prepare unchanged: the sphere's appearance is intact");
}

// ---- check 7: an out-of-range albedo makes prepare() answer black
// everywhere, without throwing ----
void testOutOfRangeAlbedoAnswersBlack(FloorAlbedoShader const& floorShader, ConstantAlbedoShader const& wallShader,
                                      GMANLight const& light) {
  const auto badShader = OutOfRangeAlbedoShader();
  auto fixture = buildMainFixture(floorShader, wallShader, badShader, light);

  auto pass = GMANRadiosityPass();
  auto options = GMANOptions();
  options.setRadiosityElementSize(kSizeUnderTest);

  const auto logPath = std::string("radiositypass_albedo.log");
  std::remove(logPath.c_str());
  setLogFile(logPath.c_str());
  setScreenOutput(false);
  pass.prepare(fixture->world, fixture->occluder, options);
  setLogFile("/dev/null");
  setScreenOutput(true);

  const auto log = readFile(logPath);
  check(countOccurrences(log, kOutOfRangeWarning) == 1, "out-of-range albedo: prepare() logs the warning once");
  check(countOccurrences(log, "Radiosity: ") + countOccurrences(log, "radiosity: ") == 1,
        "out-of-range albedo: the log holds the prefix once");

  const auto rays = allGridRays();
  auto nonBlack = long{0};
  for (auto const& ray : rays) {
    auto hit = GMANHit();
    auto const* hitPrimitive = static_cast<GMANRayPrimitive const*>(nullptr);
    if (!fixture->bvh.nearestHit(ray, hit, hitPrimitive)) {
      continue;
    }
    if (!isBlack(pass.irradiance(hit, ray.getDirection()))) {
      ++nonBlack;
    }
  }
  check(nonBlack == 0, "out-of-range albedo: prepare() answers black everywhere, " + std::to_string(nonBlack) +
                           " non-black hit(s) found");
}

// ---- check 8: a lone sphere lit from outside answers exactly black on
// every outside hit ----
void testLoneSphereAnswersExactlyBlack() {
  const auto shader = ConstantAlbedoShader(0.5f);
  const auto light = makePointLight(GMANPoint(0.0f, 0.0f, -6.0f), 20.0);

  auto builder = gman::WorldBuilder();
  auto sphere = gman::make<GMANRaySphere>(1.0f, -1.0f, 1.0f, 360.0f, GMANParameterList(), identityTransform());
  auto appearance = gman::Appearance();
  appearance.shader = asAppearanceShader(shader);
  appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  appearance.lights = {&light};
  sphere->setAppearance(appearance);
  builder.add(std::move(sphere));

  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);

  auto pass = GMANRadiosityPass();
  auto options = GMANOptions();
  options.setRadiosityElementSize(0.3f);
  pass.prepare(world, occluder, options);

  auto checked = long{0};
  for (auto thetaDeg = 0; thetaDeg < 360; thetaDeg += 20) {
    for (auto phiDeg = 20; phiDeg < 180; phiDeg += 40) {
      const auto theta = thetaDeg * std::numbers::pi / 180.0;
      const auto phi = phiDeg * std::numbers::pi / 180.0;
      const auto dir = GMANVector((RtFloat)(std::sin(phi) * std::cos(theta)),
                                  (RtFloat)(std::sin(phi) * std::sin(theta)), (RtFloat)std::cos(phi));
      const auto origin = GMANPoint(-dir.getX() * 5.0f, -dir.getY() * 5.0f, -dir.getZ() * 5.0f);
      const auto ray = GMANRay(origin, dir);
      auto hit = GMANHit();
      auto const* hitPrimitive = static_cast<GMANRayPrimitive const*>(nullptr);
      if (!bvh.nearestHit(ray, hit, hitPrimitive)) {
        continue;
      }
      ++checked;
      check(isBlack(pass.irradiance(hit, ray.getDirection())), "lone sphere: an outside hit answers exactly black");
    }
  }
  check(checked > 10, "lone sphere: enough hits were checked to be meaningful");
}

// A direction on the sphere of directions, polar angle phiDeg from +z.
GMANVector directionAt(int thetaDeg, int phiDeg) {
  const auto theta = thetaDeg * std::numbers::pi / 180.0;
  const auto phi = phiDeg * std::numbers::pi / 180.0;
  return GMANVector((RtFloat)(std::sin(phi) * std::cos(theta)), (RtFloat)(std::sin(phi) * std::sin(theta)),
                    (RtFloat)std::cos(phi));
}

// ---- check 8b: at a sphere's silhouette, where a diced facet's chord normal
// can fall on the far side of the ray from the surface's own normal, the
// pass answers the front side's value whenever the hit's own normal faces
// the ray ----
void testSilhouetteSideFollowsHitNormal() {
  const auto floorShader = ConstantAlbedoShader(kRimFloorAlbedo);
  const auto sphereShader = ConstantAlbedoShader(kRimSphereAlbedo);
  const auto light = makePointLight(GMANPoint(kRimLightX, kRimLightY, kRimLightZ), kRimLightIntensity);

  auto fixture = MainFixture();
  auto builder = gman::WorldBuilder();
  const auto h = kRimFloorHalfWidth;
  const auto floorOuter = std::vector<GMANPoint>{GMANPoint(-h, -h, 0.0f), GMANPoint(h, -h, 0.0f), GMANPoint(h, h, 0.0f),
                                                 GMANPoint(-h, h, 0.0f)};
  auto floor = gman::make<GMANRayPolygon>(floorOuter, GMANParameterList());
  fixture.floor = floor.get();
  auto floorAppearance = gman::Appearance();
  floorAppearance.shader = asAppearanceShader(floorShader);
  floorAppearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  floorAppearance.lights = {&light};
  fixture.floor->setAppearance(floorAppearance);
  builder.add(std::move(floor));

  const auto centre = GMANPoint(0.0f, 0.0f, kRimSphereRadius);
  auto sphere = gman::make<GMANRaySphere>(kRimSphereRadius, -kRimSphereRadius, kRimSphereRadius, 360.0f,
                                          GMANParameterList(), translationTransform(0.0f, 0.0f, kRimSphereRadius));
  fixture.sphere = sphere.get();
  auto sphereAppearance = gman::Appearance();
  sphereAppearance.shader = asAppearanceShader(sphereShader);
  sphereAppearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  sphereAppearance.lights = {&light};
  fixture.sphere->setAppearance(sphereAppearance);
  builder.add(std::move(sphere));
  fixture.world = std::move(builder).freeze();
  fixture.bvh.build(fixture.world);

  auto pass = GMANRadiosityPass();
  auto options = GMANOptions();
  options.setRadiosityElementSize(kRimElementSize);
  pass.prepare(fixture.world, fixture.occluder, options);
  const auto ref = buildReference(fixture.world, fixture.occluder, kRimElementSize);

  auto selected = std::size_t{0};
  auto mismatches = long{0};
  auto blackAnswers = long{0};
  for (auto thetaDeg = 0; thetaDeg < 360; thetaDeg += kRimAzimuthStepDeg) {
    for (auto phiDeg = kRimPolarStepDeg; phiDeg < 180; phiDeg += kRimPolarStepDeg) {
      const auto dir = directionAt(thetaDeg, phiDeg);
      const auto crossed = dir.cross(GMANVector(0.0f, 0.0f, 1.0f));
      const auto across = gman::normalized(crossed).value_or(crossed);
      const auto up = dir.cross(across);
      for (auto offsetDeg = 0; offsetDeg < 360; offsetDeg += kRimOffsetStepDeg) {
        const auto offset = offsetDeg * std::numbers::pi / 180.0;
        const auto perpendicular = across * (RtFloat)std::cos(offset) + up * (RtFloat)std::sin(offset);
        for (const auto impact : kRimImpactParameters) {
          const auto toOrigin = perpendicular * (impact * kRimSphereRadius) - dir * 5.0f;
          const auto origin = GMANPoint(centre.getX() + toOrigin.getX(), centre.getY() + toOrigin.getY(),
                                        centre.getZ() + toOrigin.getZ());
          const auto ray = GMANRay(origin, dir);
          auto hit = GMANHit();
          auto const* hitPrimitive = static_cast<GMANRayPrimitive const*>(nullptr);
          if (!fixture.bvh.nearestHit(ray, hit, hitPrimitive) || hit.primitive != fixture.sphere) {
            continue;
          }
          auto location = GMANRadiosityLocation();
          if (!ref.mesh.locate(hit, location)) {
            continue;
          }
          const auto hitSaysFront = hit.normal.dot(dir) < 0.0f;
          const auto facetSaysBack = ref.mesh.getElement(location.element).normal.dot(dir) > 0.0f;
          if (!hitSaysFront || !facetSaysBack) {
            continue;
          }
          ++selected;

          auto expected = GMANColor();
          for (auto k = std::size_t{0}; k < location.corners.size(); ++k) {
            auto term = ref.solution.getNodeIndirect(location.corners[k], GMANRadiositySide::front);
            term = term * location.weights[k];
            expected = expected + term;
          }
          const auto actual = pass.irradiance(hit, dir);
          auto worst = double{0};
          if (!colorWithinTolerance(actual, expected, worst)) {
            ++mismatches;
          }
          if (isBlack(actual)) {
            ++blackAnswers;
          }
        }
      }
    }
  }

  std::printf("radiositypass: silhouette: %zu hits where the hit's normal faces the ray and the facet's does not, "
              "%ld mismatched, %ld black\n",
              selected, mismatches, blackAnswers);
  check(selected >= kRimMinSelected, "silhouette: enough grazing hits disagree between the hit's and the facet's "
                                     "normal to be meaningful");
  check(mismatches == 0, "silhouette: every such hit answers the front side's value");
  check(blackAnswers == 0, "silhouette: no such hit answers black");
}

// What prepare() logs on the two squares, and the indirect answer of a ray that hits the farther
// square. lights are on both squares and, when lamp is set, a disk lamp between them emits toward
// the nearer one.
struct PairAnswer {
  std::string log;
  GMANColor farSquare;
};

PairAnswer pairAnswer(std::vector<GMANLight const*> const& lights, GMANLight const* lamp) {
  const auto shader = ConstantAlbedoShader(kPairAlbedo);
  const auto lampShader = ConstantAlbedoShader(0.0f);
  auto builder = gman::WorldBuilder();
  for (const auto depth : {kNearDepth, kFarDepth}) {
    auto square =
        gman::make<GMANRayPolygon>(std::vector<GMANPoint>{GMANPoint(0.0f, 0.0f, depth), GMANPoint(1.0f, 0.0f, depth),
                                                          GMANPoint(1.0f, 1.0f, depth), GMANPoint(0.0f, 1.0f, depth)},
                                   GMANParameterList());
    auto appearance = gman::Appearance();
    appearance.shader = asAppearanceShader(shader);
    appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
    appearance.lights = lights;
    square->setAppearance(appearance);
    builder.add(std::move(square));
  }
  if (lamp != nullptr) {
    auto facingNear = GMANMatrix4();
    facingNear = facingNear * gman::rot<RtFloat>(GMANRadians(180.0f), 1.0f, 0.0f, 0.0f) *
                 gman::trans<RtFloat>(0.5f, 0.5f, kLampDepth);
    auto disk = gman::make<GMANRayDisk>(0.0f, kLampRadius, 360.0f, GMANParameterList(), makeTransform(facingNear));
    auto appearance = gman::Appearance();
    appearance.shader = asAppearanceShader(lampShader);
    appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
    appearance.areaLight = lamp;
    disk->setAppearance(appearance);
    builder.add(std::move(disk));
  }

  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);

  const auto logPath = std::string("radiositypass_pair.log");
  std::remove(logPath.c_str());
  setLogFile(logPath.c_str());
  setScreenOutput(false);
  auto pass = GMANRadiosityPass();
  auto options = GMANOptions();
  options.setRadiosityElementSize(kPairElementSize);
  pass.prepare(world, occluder, options);
  setLogFile("/dev/null");
  setScreenOutput(true);

  const auto ray = GMANRay(GMANPoint(0.9f, 0.9f, kLampDepth), GMANVector(0.0f, 0.0f, 1.0f));
  auto hit = GMANHit();
  auto const* hitPrimitive = static_cast<GMANRayPrimitive const*>(nullptr);
  check(bvh.nearestHit(ray, hit, hitPrimitive), "pair: the ray hits the farther square");
  return {readFile(logPath), pass.irradiance(hit, ray.getDirection())};
}

// ---- check 10: the pass bounces a lamp's light, and warns once when light misses every diffuse surface ----
void testLampAndNoLight() {
  const auto lamp =
      GMANLight(GMAN_LIGHT_AREA, GMANColor(kLampRadiance, kLampRadiance, kLampRadiance), GMANPoint(), GMANVector());
  const auto lit = pairAnswer({}, &lamp);
  check(countOccurrences(lit.log, kNoLightWarning) == 0, "lamp: a lamp-lit world logs no no-light warning");
  check(lit.farSquare.getRed() > 0, "lamp: the farther square gathers the bounce of the lamp's light");

  const auto dark = pairAnswer({}, nullptr);
  check(countOccurrences(dark.log, kNoLightWarning) == 1, "no light: a world with no light logs the warning once");
  check(isBlack(dark.farSquare), "no light: the pass answers black");

  const auto ambient = GMANLight(GMAN_LIGHT_AMBIENT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(), GMANVector());
  const auto ambientAlone = pairAnswer({&ambient}, nullptr);
  check(countOccurrences(ambientAlone.log, kNoLightWarning) == 1,
        "no light: a world lit by ambient light alone logs the warning once");
}

// ---- check 11: a surface reflects at most what its Opacity covers ----

// The indirect light on the inside of a closed sphere of radius 1 with a point light of
// intensity 1 at its centre: c * rho / (1 - c * rho), its coverage being c and albedo rho.
double closedSphereIndirect(RtFloat opacity) {
  const auto shader = ConstantAlbedoShader(kOpacityAlbedo);
  const auto light = makePointLight(GMANPoint(0.0f, 0.0f, kOpacitySphereDepth), 1.0f);
  auto builder = gman::WorldBuilder();
  auto sphere = gman::make<GMANRaySphere>(1.0f, -1.0f, 1.0f, 360.0f, GMANParameterList(),
                                          translationTransform(0.0f, 0.0f, kOpacitySphereDepth));
  auto appearance = gman::Appearance();
  appearance.shader = asAppearanceShader(shader);
  appearance.Os = GMANColor(opacity, opacity, opacity);
  appearance.lights = {&light};
  sphere->setAppearance(appearance);
  builder.add(std::move(sphere));
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);

  auto pass = GMANRadiosityPass();
  auto options = GMANOptions();
  options.setRadiosityElementSize(kOpacityElementSize);
  pass.prepare(world, occluder, options);

  auto sum = double{0};
  auto hits = 0;
  for (auto thetaDeg = 0; thetaDeg < 360; thetaDeg += 30) {
    for (auto phiDeg = 30; phiDeg < 180; phiDeg += 30) {
      const auto ray = GMANRay(GMANPoint(0.0f, 0.0f, kOpacitySphereDepth), directionAt(thetaDeg, phiDeg));
      auto hit = GMANHit();
      auto const* hitPrimitive = static_cast<GMANRayPrimitive const*>(nullptr);
      if (!bvh.nearestHit(ray, hit, hitPrimitive)) {
        continue;
      }
      sum += pass.irradiance(hit, ray.getDirection()).getRed();
      ++hits;
    }
  }
  check(hits > 40, "opacity: enough rays from the centre hit the sphere");
  return sum / hits;
}

void testOpacityScalesReflectance() {
  for (const auto opacity : kOpacities) {
    const auto reflected = static_cast<double>(opacity) * kOpacityAlbedo;
    const auto expected = reflected / (1 - reflected);
    const auto actual = closedSphereIndirect(opacity);
    std::printf("radiositypass: closed sphere of Opacity %.2f: H_ind %.4f, expected %.4f\n",
                static_cast<double>(opacity), actual, expected);
    check(relativeDeviation(actual, expected) < kOpacityTolerance,
          "opacity: a closed sphere reflects its albedo scaled by its Opacity, within 3%");
  }
}

// ---- check 9: the mesh's two cap paths, each reached alone, each log
// exactly one warning naming elementsize; the size-set fixture logs none
// ----
void testCapWarnings(MainFixture& fixture) {
  const auto logPath = std::string("radiositypass_cap.log");

  // The size-set main fixture: no capped primitive, so no such warning.
  {
    std::remove(logPath.c_str());
    setLogFile(logPath.c_str());
    setScreenOutput(false);
    auto pass = GMANRadiosityPass();
    auto options = GMANOptions();
    options.setRadiosityElementSize(kSizeUnderTest);
    pass.prepare(fixture.world, fixture.occluder, options);
    setLogFile("/dev/null");
    setScreenOutput(true);
  }
  const auto sizeSetLog = readFile(logPath);
  check(countOccurrences(sizeSetLog, "elementsize") == 0, "cap warnings: the size-set fixture logs no such warning");

  // World A: two thin, long polygons -- the polygon cap path alone.
  {
    auto builder = gman::WorldBuilder();
    const auto shader = ConstantAlbedoShader(0.5f);
    for (auto zOffset : {RtFloat{0}, RtFloat{1}}) {
      const auto verts = std::vector<GMANPoint>{
          GMANPoint(0.0f, 0.0f, zOffset), GMANPoint(kThinPolygonLength, 0.0f, zOffset),
          GMANPoint(kThinPolygonLength, kThinPolygonWidth, zOffset), GMANPoint(0.0f, kThinPolygonWidth, zOffset)};
      auto polygon = gman::make<GMANRayPolygon>(verts, GMANParameterList());
      auto appearance = gman::Appearance();
      appearance.shader = asAppearanceShader(shader);
      appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
      appearance.lights = {}; // lit by nothing
      polygon->setAppearance(appearance);
      builder.add(std::move(polygon));
    }
    auto bvh = GMANRayBVH();
    const auto world = std::move(builder).freeze();
    bvh.build(world);
    const auto occluder = GMANRayOccluder(bvh);

    std::remove(logPath.c_str());
    setLogFile(logPath.c_str());
    setScreenOutput(false);
    auto pass = GMANRadiosityPass();
    auto options = GMANOptions();
    options.setRadiosityElementSize(kCapElementSize);
    pass.prepare(world, occluder, options);
    setLogFile("/dev/null");
    setScreenOutput(true);

    const auto log = readFile(logPath);
    check(countOccurrences(log, "elementsize") == 1,
          "cap warnings: the thin-polygon world logs exactly one warning naming elementsize");
  }

  // World B: one short, wide cylinder -- the quadric cap path alone.
  {
    auto builder = gman::WorldBuilder();
    const auto shader = ConstantAlbedoShader(0.5f);
    auto cylinder = gman::make<GMANRayCylinder>(kWideCylinderRadius, 0.0f, kWideCylinderHeight, 360.0f,
                                                GMANParameterList(), identityTransform());
    auto appearance = gman::Appearance();
    appearance.shader = asAppearanceShader(shader);
    appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
    appearance.lights = {};
    cylinder->setAppearance(appearance);
    builder.add(std::move(cylinder));

    auto bvh = GMANRayBVH();
    const auto world = std::move(builder).freeze();
    bvh.build(world);
    const auto occluder = GMANRayOccluder(bvh);

    std::remove(logPath.c_str());
    setLogFile(logPath.c_str());
    setScreenOutput(false);
    auto pass = GMANRadiosityPass();
    auto options = GMANOptions();
    options.setRadiosityElementSize(kCapElementSize);
    pass.prepare(world, occluder, options);
    setLogFile("/dev/null");
    setScreenOutput(true);

    const auto log = readFile(logPath);
    check(countOccurrences(log, "elementsize") == 1,
          "cap warnings: the wide-cylinder world logs exactly one warning naming elementsize");
  }
}

} // namespace

int main() {
  const auto floorShader = FloorAlbedoShader();
  const auto wallShader = ConstantAlbedoShader(kWallAlbedo);
  const auto sphereShader = ConstantAlbedoShader(kSphereAlbedo);
  const auto light = makePointLight(GMANPoint(kLightX, kLightY, kLightZ), kLightIntensity);

  auto fixture = buildMainFixture(floorShader, wallShader, sphereShader, light);

  testBeforePrepareIsBlack(*fixture);
  testPrepareChangesNothing(*fixture);

  auto pass = GMANRadiosityPass();
  auto options = GMANOptions();
  options.setRadiosityElementSize(kSizeUnderTest);
  pass.prepare(fixture->world, fixture->occluder, options);
  const auto ref = buildReference(fixture->world, fixture->occluder, kSizeUnderTest);

  auto worstDeviation = double{0};
  testSizeSetMatchesReference(*fixture, pass, ref, worstDeviation);
  testCornersDifferAndInterpolate(pass, ref, *fixture);
  testWallFrontAndBack(pass, ref, *fixture);
  testDefaultSizeMatchesReference(*fixture);
  testPrimitiveOutsideWorldIsBlack(pass);
  testOutOfRangeAlbedoAnswersBlack(floorShader, wallShader, light);
  testLoneSphereAnswersExactlyBlack();
  testSilhouetteSideFollowsHitNormal();
  testCapWarnings(*fixture);
  testLampAndNoLight();
  testOpacityScalesReflectance();

  return checkSummary("GMANRadiosityPass matches a reference built from the same public functions, interpolates "
                      "bilinearly across an element's four corners, answers each side of a two-sided wall "
                      "correctly, matches the reference at the world's default element size, answers black for an "
                      "unknown primitive, changes nothing during prepare(), answers black after an out-of-range "
                      "albedo, answers exactly black for a lone convex sphere, answers the front side at a sphere's "
                      "silhouette whenever the hit's own normal faces the ray, logs the mesh's cap warning "
                      "exactly once per prepare(), bounces a disk lamp's light, warns once when light "
                      "misses every diffuse surface and reflects no more than a surface's Opacity covers");
}
