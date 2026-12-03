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
 * Every ray primitive, at every scale and placement this tree cares
 * about, casts no shadow on itself. Each cell places one primitive alone in
 * its own BVH, samples it with real GMANRayPrimitive::intersect hits
 * (not a hand-placed point), and calls GMANRayOccluder::transmission
 * toward a light on its own outward side. A sample where a shadow ray
 * re-cast from well off the surface still hits the same primitive is
 * excluded as legitimate self-occlusion (the torus's own tube, a saddle
 * on the skewed hyperboloid) rather than a numerical self-hit; every
 * other lit sample must transmit white. This file proves the shipped
 * kSelfShadowOffsetScale clears every cell; it does not derive it.
 */

#include <cmath>
#include <cstdio>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanlightsourcemgr.h"
#include "gmanmath.h"
#include "gmanmatrix4.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanray.h"
#include "gmanraybbox.h"
#include "gmanraycone.h"
#include "gmanraycylinder.h"
#include "gmanraydisk.h"
#include "gmanrayhyperboloid.h"
#include "gmanrayoccluder.h"
#include "gmanrayparaboloid.h"
#include "gmanraypolygon.h"
#include "gmanraysphere.h"
#include "gmanraytorus.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "maketransform.h"
#include "ri.h"

namespace {

// translated 3x the scale, no rotation or shear: the plain placement this
// sweep contrasts against skewedPlacement below.
GMANMatrix4 translatedPlacement(RtFloat scale) {
  auto m = GMANMatrix4();
  m = m * gman::trans<RtFloat>(3.0 * scale, 0.0, 0.0);
  return m;
}

// The same translation, behind a rotation off every axis and the
// non-uniform scale (1, 2, 0.5) -- the sweep's skewed placement, a
// condition-number-4 case.
GMANMatrix4 skewedPlacement(RtFloat scale) {
  auto m = GMANMatrix4();
  m = m * gman::trans<RtFloat>(3.0 * scale, 0.0, 0.0);
  auto rx = GMANMatrix4();
  rx = rx * gman::rot<RtFloat>(GMANRadians(25.0), 1.0, 0.0, 0.0);
  m = m * rx;
  auto ry = GMANMatrix4();
  ry = ry * gman::rot<RtFloat>(GMANRadians(35.0), 0.0, 1.0, 0.0);
  m = m * ry;
  auto rz = GMANMatrix4();
  rz = rz * gman::rot<RtFloat>(GMANRadians(15.0), 0.0, 0.0, 1.0);
  m = m * rz;
  auto s = GMANMatrix4();
  s = s * gman::scale<RtFloat>(1.0, 2.0, 0.5);
  m = m * s;
  return m;
}

// The object-space origin's own camera-space image under a placement built
// by translatedPlacement/skewedPlacement above: rotation and scale fix the
// origin, so only the translation row survives -- the sweep's own ray
// origins circle this point, not the world origin.
GMANPoint placementCenter(GMANMatrix4 const& placement) {
  return gman::transformPoint(placement, GMANPoint(0.0, 0.0, 0.0));
}

// One sweep cell's own fixture: a single primitive, alone in its own BVH,
// its own outward light direction (object space, transformed by the same
// placement the primitive was built with) and the placement's own centre,
// where the sweep's ray origins circle.
struct Cell {
  std::string name;
  GMANRayPrimitive* primitive; // owned by world below
  GMANWorld world;
  GMANRayBVH bvh;
  GMANVector towardLight; // camera space, unit length
  GMANPoint center;
  RtFloat scale;

  Cell(std::string cellName, gman::Owned<GMANRayPrimitive> prim, GMANVector const& objectTowardLight,
       GMANMatrix4 const& placement, RtFloat cellScale)
      : name(std::move(cellName)), primitive(prim.get()), scale(cellScale) {
    // A bare GMANRayPrimitive's appearance defaults to black (fully
    // transparent, rayoccluder_test.cpp's own sphereAt comment): opaque
    // white here so a real self-hit actually attenuates transmission
    // rather than passing through unnoticed.
    auto opaque = gman::Appearance();
    opaque.Os = GMANColor(1.0f, 1.0f, 1.0f);
    primitive->setAppearance(opaque);
    auto builder = gman::WorldBuilder();
    builder.add(std::move(prim));
    world = std::move(builder).freeze();
    bvh.build(world);
    towardLight = gman::transformDirection(placement, objectTowardLight);
    towardLight = gman::normalized(towardLight).value_or(towardLight);
    center = placementCenter(placement);
  }
};

gman::Owned<GMANRaySphere> buildSphere(RtFloat scale, GMANMatrix4 const& placement) {
  return gman::make<GMANRaySphere>(scale, -scale, scale, 360.0f, GMANParameterList(), makeTransform(placement));
}

gman::Owned<GMANRayCylinder> buildCylinder(RtFloat scale, GMANMatrix4 const& placement) {
  return gman::make<GMANRayCylinder>(scale, -scale, scale, 360.0f, GMANParameterList(), makeTransform(placement));
}

gman::Owned<GMANRayCone> buildCone(RtFloat scale, GMANMatrix4 const& placement) {
  return gman::make<GMANRayCone>(2.0f * scale, scale, 360.0f, GMANParameterList(), makeTransform(placement));
}

// GMANParaboloid::getLocation's own radius at z == zmax is rmax -- rmax ==
// scale here keeps the whole shape's own extent linear in scale the way
// every other primitive's is.
gman::Owned<GMANRayParaboloid> buildParaboloid(RtFloat scale, GMANMatrix4 const& placement) {
  return gman::make<GMANRayParaboloid>(scale, 0.0f, scale, 360.0f, GMANParameterList(), makeTransform(placement));
}

// A spanning (non-flat-annulus) hyperboloid: point1 and point2 differ in
// both radius and z, so the swept surface spans a genuine one-sheet
// hyperboloid rather than the flat-annulus special case.
gman::Owned<GMANRayHyperboloid> buildHyperboloid(RtFloat scale, GMANMatrix4 const& placement) {
  RtPoint point1 = {0.5f * scale, 0.0f, -1.0f * scale};
  RtPoint point2 = {1.2f * scale, 0.0f, 1.0f * scale};
  return gman::make<GMANRayHyperboloid>(point1, point2, 360.0f, GMANParameterList(), makeTransform(placement));
}

gman::Owned<GMANRayDisk> buildDisk(RtFloat scale, GMANMatrix4 const& placement) {
  return gman::make<GMANRayDisk>(0.0f, scale, 360.0f, GMANParameterList(), makeTransform(placement));
}

gman::Owned<GMANRayTorus> buildTorus(RtFloat scale, GMANMatrix4 const& placement) {
  return gman::make<GMANRayTorus>(scale, 0.3f * scale, -180.0f, 180.0f, 360.0f, GMANParameterList(),
                                  makeTransform(placement));
}

// Camera space already: transforms a canonical, CCW-from-+z square through
// placement by hand, the way every other ray primitive's own transform
// argument would.
gman::Owned<GMANRayPolygon> buildPolygon(RtFloat scale, GMANMatrix4 const& placement) {
  const auto objectVerts = std::vector<GMANPoint>{
      GMANPoint(-scale, -scale, 0.0f),
      GMANPoint(scale, -scale, 0.0f),
      GMANPoint(scale, scale, 0.0f),
      GMANPoint(-scale, scale, 0.0f),
  };
  auto verts = std::vector<GMANPoint>();
  verts.reserve(objectVerts.size());
  for (auto const& v : objectVerts) {
    verts.push_back(gman::transformPoint(placement, v));
  }
  return gman::make<GMANRayPolygon>(verts, GMANParameterList());
}

// Off-axis in every coordinate, so a revolution primitive's radial and
// axial normals both see plenty of lit samples -- the same direction
// rayoccluder_test.cpp's own testSelfShadowAtScale uses.
GMANVector const kGenericTowardLight(1.0f, 0.6f, 0.3f);

struct PrimitiveKind {
  char const* name;
  gman::Owned<GMANRayPrimitive> (*build)(RtFloat, GMANMatrix4 const&);
  GMANVector towardLight;
};

// The disk's own object-space normal is (0,0,-1) (GMANDisk's own
// convention); lighting it from -z is the only placement that ever lights
// its face. Every other kind uses the generic off-axis direction.
PrimitiveKind const kPrimitiveKinds[] = {
    {"sphere", [](RtFloat s, GMANMatrix4 const& p) -> gman::Owned<GMANRayPrimitive> { return buildSphere(s, p); },
     kGenericTowardLight},
    {"cylinder", [](RtFloat s, GMANMatrix4 const& p) -> gman::Owned<GMANRayPrimitive> { return buildCylinder(s, p); },
     kGenericTowardLight},
    {"cone", [](RtFloat s, GMANMatrix4 const& p) -> gman::Owned<GMANRayPrimitive> { return buildCone(s, p); },
     kGenericTowardLight},
    {"paraboloid",
     [](RtFloat s, GMANMatrix4 const& p) -> gman::Owned<GMANRayPrimitive> { return buildParaboloid(s, p); },
     kGenericTowardLight},
    {"hyperboloid",
     [](RtFloat s, GMANMatrix4 const& p) -> gman::Owned<GMANRayPrimitive> { return buildHyperboloid(s, p); },
     kGenericTowardLight},
    {"disk", [](RtFloat s, GMANMatrix4 const& p) -> gman::Owned<GMANRayPrimitive> { return buildDisk(s, p); },
     GMANVector(0.0f, 0.0f, -1.0f)},
    {"torus", [](RtFloat s, GMANMatrix4 const& p) -> gman::Owned<GMANRayPrimitive> { return buildTorus(s, p); },
     kGenericTowardLight},
    {"polygon", [](RtFloat s, GMANMatrix4 const& p) -> gman::Owned<GMANRayPrimitive> { return buildPolygon(s, p); },
     GMANVector(0.0f, 0.0f, 1.0f)},
};

// hitPoint offset by 1e-3 * scale along Ng, oriented toward reference --
// far past any self-shadow offset this constant could ever reach, so a
// second hit found from here is a genuine second surface, not a numerical
// self-hit. Mirrors offsetOrigin's own orientation rule
// (gmanraytracerenderer.cpp) at a fixed, much larger bias.
GMANPoint probeOffset(GMANPoint const& hitPoint, GMANVector const& Ng, GMANVector const& reference, RtFloat scale) {
  const auto bias = (RtFloat)1.0e-3 * scale;
  const auto signedBias = (Ng.dot(reference) < 0.0f) ? -bias : bias;
  return GMANPoint(hitPoint.getX() + Ng.getX() * signedBias, hitPoint.getY() + Ng.getY() * signedBias,
                   hitPoint.getZ() + Ng.getZ() * signedBias);
}

// One cell's own sweep: samples a (theta, phi) grid of ray origins on a
// sphere of radius 5*scale around the cell's own centre, keeps every lit
// hit (N.towardLight > 0), excludes legitimate self-occlusion (probeOffset
// above still hits the same primitive) and asserts every remaining sample
// transmits white toward the light.
void sweepCell(Cell& cell) {
  const auto occluder = GMANRayOccluder(cell.bvh);
  auto lightToScene = GMANVector(-cell.towardLight.getX(), -cell.towardLight.getY(), -cell.towardLight.getZ());
  const auto light = GMANLight(GMAN_LIGHT_DISTANT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(), lightToScene);

  constexpr int kThetaSteps = 48;
  constexpr int kPhiSteps = 24;
  const auto radius = 5.0f * cell.scale;

  auto litSamples = 0;
  auto excluded = 0;
  auto selfShadowed = 0;

  for (auto ti = 0; ti < kThetaSteps; ++ti) {
    const auto theta = (RtFloat)ti / (RtFloat)kThetaSteps * 2.0f * std::numbers::pi_v<RtFloat>;
    for (auto pi = 1; pi < kPhiSteps; ++pi) {
      const auto phi = (RtFloat)pi / (RtFloat)kPhiSteps * std::numbers::pi_v<RtFloat>;
      const auto dir = GMANVector((RtFloat)(std::sin(phi) * std::cos(theta)),
                                  (RtFloat)(std::sin(phi) * std::sin(theta)), (RtFloat)std::cos(phi));
      const auto origin = GMANPoint(cell.center.getX() + dir.getX() * radius, cell.center.getY() + dir.getY() * radius,
                                    cell.center.getZ() + dir.getZ() * radius);
      const auto direction = GMANVector(origin, cell.center);
      const auto ray = GMANRay(origin, direction);
      auto hit = GMANHit();
      if (!cell.primitive->intersect(ray, hit)) {
        continue;
      }
      const auto nDotL = hit.normal.dot(cell.towardLight);
      if (nDotL <= 0.0f) {
        continue;
      }
      ++litSamples;

      const auto probeOrigin = probeOffset(hit.point, hit.normal, cell.towardLight, cell.scale);
      const auto probeRay = GMANRay(probeOrigin, cell.towardLight, RI_EPSILON, RI_INFINITY);
      auto probeHit = GMANHit();
      if (cell.primitive->intersect(probeRay, probeHit)) {
        ++excluded;
        continue;
      }

      const auto magnitude = gman::primitiveMagnitude(cell.primitive->getBBox());
      const auto result = occluder.transmission(light, hit.point, cell.towardLight, hit.normal, RI_INFINITY, magnitude);
      if (result.getRed() < 0.99f || result.getGreen() < 0.99f || result.getBlue() < 0.99f) {
        ++selfShadowed;
      }
    }
  }

  const auto remaining = litSamples - excluded;
  constexpr int kMinRemaining = 40;
  check(remaining >= kMinRemaining, cell.name +
                                        ": enough non-excluded lit samples were gathered to trust a zero "
                                        "count (" +
                                        std::to_string(remaining) + "/" + std::to_string(litSamples) + " lit, " +
                                        std::to_string(excluded) + " excluded)");
  check(selfShadowed == 0, cell.name + ": every non-excluded lit sample transmits white toward the light (" +
                               std::to_string(selfShadowed) + "/" + std::to_string(remaining) + " self-shadowed)");
}

void sweepAllCells() {
  RtFloat const scales[] = {1.0f, 1000.0f, 0.001f};
  for (const auto scale : scales) {
    for (auto const& kind : kPrimitiveKinds) {
      {
        const auto placement = translatedPlacement(scale);
        auto cell = Cell(std::string(kind.name) + " x" + std::to_string(scale) + " translated",
                         kind.build(scale, placement), kind.towardLight, placement, scale);
        sweepCell(cell);
      }
      {
        const auto placement = skewedPlacement(scale);
        auto cell = Cell(std::string(kind.name) + " x" + std::to_string(scale) + " skewed",
                         kind.build(scale, placement), kind.towardLight, placement, scale);
        sweepCell(cell);
      }
    }
  }
}

// The large-primitive row: a sphere of radius R placed so its own hits sit
// at max|P| ~ 5 (centre (0,0,R+5)), rays cast from the camera origin
// rather than 5*scale out -- the case max|P| keying alone cannot clear,
// since M grows with R while max|P| stays ~5. Runs the same hit under
// both keyings, the real occluder.transmission both times: the magnitude
// rule (the primitive's own M) and max|P| alone (surfaceMagnitude forced
// to 0), so both readings come from the one production code path.
void sweepLargePrimitiveRow(RtFloat radius) {
  auto placement = GMANMatrix4();
  placement = placement * gman::trans<RtFloat>(0.0, 0.0, (double)radius + 5.0);
  auto sphereOwner =
      gman::make<GMANRaySphere>(radius, -radius, radius, 360.0f, GMANParameterList(), makeTransform(placement));
  auto* const sphere = sphereOwner.get();
  auto opaque = gman::Appearance();
  opaque.Os = GMANColor(1.0f, 1.0f, 1.0f);
  sphere->setAppearance(opaque);

  auto builder = gman::WorldBuilder();
  builder.add(std::move(sphereOwner));
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);

  // The near cap's own outward normal is close to (0,0,-1); towardLight
  // sits 87 degrees off it, close enough to graze that N.L stays small
  // and positive across the whole sampled cap -- self-hit risk grows
  // toward a grazing shadow ray (gmanraytracerenderer.cpp's own comment),
  // so a light aimed straight down the normal would not stress it.
  const auto kGrazeAngle = GMANRadians(89.9f);
  const auto towardLight = GMANVector((RtFloat)std::sin(kGrazeAngle), 0.0f, (RtFloat)-std::cos(kGrazeAngle));
  const auto light = GMANLight(GMAN_LIGHT_DISTANT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(),
                               GMANVector(-towardLight.getX(), -towardLight.getY(), -towardLight.getZ()));
  const auto magnitude = gman::primitiveMagnitude(sphere->getBBox());

  const auto origin = GMANPoint(0.0f, 0.0f, 0.0f);
  constexpr int kThetaSteps = 36;
  constexpr int kConeSteps = 12;
  // Keeps every sampled hit's own max|P| close to 5: a wider cone would
  // sweep further round the sphere's own visible cap, where max|P| itself
  // grows with the sample instead of staying pinned near the camera.
  constexpr RtFloat kMaxConeAngle = (RtFloat)0.05;

  auto lit = 0;
  auto magnitudeRuleSelfHit = 0;
  auto maxPOnlySelfHit = 0;
  for (auto ti = 0; ti < kThetaSteps; ++ti) {
    const auto theta = (RtFloat)ti / (RtFloat)kThetaSteps * 2.0f * std::numbers::pi_v<RtFloat>;
    for (auto ci = 1; ci <= kConeSteps; ++ci) {
      const auto phi = (RtFloat)ci / (RtFloat)kConeSteps * kMaxConeAngle;
      const auto dir = GMANVector((RtFloat)(std::sin(phi) * std::cos(theta)),
                                  (RtFloat)(std::sin(phi) * std::sin(theta)), (RtFloat)std::cos(phi));
      const auto ray = GMANRay(origin, dir);
      auto hit = GMANHit();
      if (!sphere->intersect(ray, hit)) {
        continue;
      }
      const auto nDotL = hit.normal.dot(towardLight);
      if (nDotL <= 0.0f) {
        continue;
      }
      ++lit;

      const auto withMagnitude =
          occluder.transmission(light, hit.point, towardLight, hit.normal, RI_INFINITY, magnitude);
      if (withMagnitude.getRed() < 0.99f || withMagnitude.getGreen() < 0.99f || withMagnitude.getBlue() < 0.99f) {
        ++magnitudeRuleSelfHit;
      }

      const auto maxPOnly = occluder.transmission(light, hit.point, towardLight, hit.normal, RI_INFINITY, 0.0f);
      if (maxPOnly.getRed() < 0.99f || maxPOnly.getGreen() < 0.99f || maxPOnly.getBlue() < 0.99f) {
        ++maxPOnlySelfHit;
      }
    }
  }

  const auto label = "large sphere R=" + std::to_string((int)radius);
  std::printf("%s: lit=%d magnitude-rule self-hits=%d max|P|-only self-hits=%d (M=%.6g)\n", label.c_str(), lit,
              magnitudeRuleSelfHit, maxPOnlySelfHit, (double)magnitude);
  check(lit >= 40, label + ": enough lit samples were gathered to trust a zero count");
  check(magnitudeRuleSelfHit == 0, label + ": every lit sample transmits white under the magnitude rule");
  // Under max|P| keying alone, R = 100 self-hits at a smaller c (4 and 8
  // measured, both builds) but clears at the shipped c = 16, the same as
  // every smaller R; only R = 1000 still self-hits under max|P| alone at
  // c = 16, so only its own assertion below pins the need for M at the
  // shipped constant.
  if (radius >= 1000.0f) {
    check(maxPOnlySelfHit > 0, label + ": max|P| keying alone self-shadows, the gap the magnitude rule closes");
  }
}

} // namespace

int main() {
  sweepAllCells();

  sweepLargePrimitiveRow(10.0f);
  sweepLargePrimitiveRow(100.0f);
  sweepLargePrimitiveRow(1000.0f);

  return checkSummary("the self-shadow sweep: every ray primitive, at every scale and placement, casts no shadow "
                      "on itself once legitimate self-occlusion is excluded, and a large primitive near the camera "
                      "needs the magnitude rule");
}
