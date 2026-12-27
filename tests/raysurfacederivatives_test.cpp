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
 * GMANHit's dPdu and dPdv. Every ray primitive reports, with each hit, the
 * camera-space partial derivatives of its hit point along the u and v it
 * reports. The proof observes them: a second ray aimed at P + h*dPdu hits
 * at (u + h, v) and at P + h*dPdu to first order, and likewise for dPdv, so
 * no derivative formula is repeated here. The tangents are perpendicular to
 * the normal, zero where u is undefined or the parameterization is singular,
 * and reach a shader through gman::hitSurfacePoint and gman::shade. A quadric
 * of either sweep reports the u, v and normal of its own getLocation and
 * getNormal, and two sweeps that turn opposite ways from +x split its full
 * turn between them.
 */

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "check.h"
#include "gmancolor.h"
#include "gmanmatrix4.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanpolygon.h"
#include "gmanray.h"
#include "gmanraycone.h"
#include "gmanraycylinder.h"
#include "gmanraydisk.h"
#include "gmanrayhyperboloid.h"
#include "gmanrayparaboloid.h"
#include "gmanraypolygon.h"
#include "gmanraypolygonmesh.h"
#include "gmanrayprimitive.h"
#include "gmanraysphere.h"
#include "gmanraytorus.h"
#include "gmanshaderenvironment.h"
#include "gmanshading.h"
#include "gmansurfaceshader.h"
#include "gmantransform.h"
#include "gmanvector.h"
#include "maketransform.h"
#include "ri.h"

namespace {

constexpr double kStep = 1.0e-3;
constexpr double kStepTolerance = 0.05;
constexpr double kTangentTolerance = 1.0e-4;
constexpr double kThetamax = 270.0;
constexpr double kRoundTripTolerance = 1.0e-4;
constexpr double kNormalTolerance = 1.0e-5;
constexpr RtFloat kFullTurn = 360.0f;
constexpr RtFloat kForwardWedge = 90.0f;
constexpr RtFloat kBackwardWedge = -270.0f;
constexpr RtFloat kCrossingReach = 0.02f;
constexpr double kWedgeHeight = 0.5;

struct WorstError {
  double along = 0.0;
  double across = 0.0;
  double point = 0.0;
  double tangent = 0.0;
  double parallel = 0.0;
};

WorstError worst;

double lengthOf(GMANVector const& v) {
  return std::sqrt((double)v.getX() * v.getX() + (double)v.getY() * v.getY() + (double)v.getZ() * v.getZ());
}

double dotOf(GMANVector const& a, GMANVector const& b) {
  return (double)a.getX() * b.getX() + (double)a.getY() * b.getY() + (double)a.getZ() * b.getZ();
}

bool isZero(GMANVector const& v) { return v.getX() == 0.0f && v.getY() == 0.0f && v.getZ() == 0.0f; }

GMANMatrix4 placementMatrix() {
  auto matrix = GMANMatrix4();
  const auto axis = gman::normalized(GMANVector(1.0f, 2.0f, 0.5f)).value();
  matrix = matrix * gman::rot<RtFloat>(0.5f, axis.getX(), axis.getY(), axis.getZ());
  matrix = matrix * gman::scale<RtFloat>(1.0f, 1.4f, 0.8f);
  matrix = matrix * gman::trans<RtFloat>(0.2f, -0.1f, 5.0f);
  return matrix;
}

GMANTransform placement() { return makeTransform(placementMatrix()); }

GMANTransform translation() {
  auto matrix = GMANMatrix4();
  matrix = matrix * gman::trans<RtFloat>(0.0f, 0.0f, 5.0f);
  return makeTransform(matrix);
}

GMANPoint cameraPoint(RtFloat x, RtFloat y, RtFloat z) {
  return gman::transformPoint(placementMatrix(), GMANPoint(x, y, z));
}

GMANPoint const kCameraOrigin(0.0f, 0.0f, 0.0f);

GMANRay rayTo(GMANPoint const& target) { return GMANRay(kCameraOrigin, GMANVector(kCameraOrigin, target)); }

void checkStep(std::string const& name, GMANRayPrimitive const& primitive, GMANHit const& hit,
               GMANVector const& tangent, bool alongU) {
  const auto label = name + (alongU ? ": dPdu" : ": dPdv");
  const auto target = GMANPoint(hit.point.getX() + (RtFloat)(kStep * tangent.getX()),
                                hit.point.getY() + (RtFloat)(kStep * tangent.getY()),
                                hit.point.getZ() + (RtFloat)(kStep * tangent.getZ()));
  auto moved = GMANHit();
  const auto hitMoved = primitive.intersect(rayTo(target), moved);
  check(hitMoved, label + ": a ray aimed at P + h*tangent hits");
  if (!hitMoved) {
    return;
  }

  const auto deltaU = (double)moved.u - hit.u;
  const auto deltaV = (double)moved.v - hit.v;
  const auto along = std::fabs((alongU ? deltaU : deltaV) / kStep - 1.0);
  const auto across = std::fabs((alongU ? deltaV : deltaU) / kStep);
  const auto offset = lengthOf(GMANVector(target, moved.point)) / (kStep * lengthOf(tangent));

  worst.along = std::fmax(worst.along, along);
  worst.across = std::fmax(worst.across, across);
  worst.point = std::fmax(worst.point, offset);

  check(along <= kStepTolerance, label + ": the moved hit's own parameter advances by h");
  check(across <= kStepTolerance, label + ": the moved hit's other parameter holds");
  check(offset <= kStepTolerance, label + ": the moved hit lies at P + h*tangent to first order");
}

void checkTangency(std::string const& name, GMANHit const& hit) {
  auto normal = hit.normal;
  normal = gman::normalized(normal).value_or(normal);
  const auto lengthU = lengthOf(hit.dPdu);
  const auto lengthV = lengthOf(hit.dPdv);
  check(lengthU > 0.0 && lengthV > 0.0, name + ": both tangents are non-zero");

  const auto tangentU = std::fabs(dotOf(hit.dPdu, normal)) / lengthU;
  const auto tangentV = std::fabs(dotOf(hit.dPdv, normal)) / lengthV;
  worst.tangent = std::max({worst.tangent, tangentU, tangentV});
  check(tangentU <= kTangentTolerance, name + ": dPdu is perpendicular to the normal");
  check(tangentV <= kTangentTolerance, name + ": dPdv is perpendicular to the normal");

  const auto cross = hit.dPdu.cross(hit.dPdv);
  const auto alignment = dotOf(cross, normal) / lengthOf(cross);
  worst.parallel = std::fmax(worst.parallel, 1.0 - alignment);
  check(1.0 - alignment <= kTangentTolerance, name + ": dPdu x dPdv points along the normal");
}

void checkSurface(std::string const& name, GMANRayPrimitive const& primitive, GMANPoint const& aim) {
  auto hit = GMANHit();
  const auto hitSurface = primitive.intersect(rayTo(aim), hit);
  check(hitSurface, name + ": the ray hits");
  if (!hitSurface) {
    return;
  }
  checkTangency(name, hit);
  checkStep(name, primitive, hit, hit.dPdu, true);
  checkStep(name, primitive, hit, hit.dPdv, false);
}

// Calls visit(name, make, aim) for each quadric, make(thetamax) building it
// under the placement and aim a camera-space point of its surface.
template <class Visit> void forEachQuadric(Visit const& visit) {
  const auto transform = placement();
  const auto none = GMANParameterList();
  RtPoint spanningStart = {1.0f, 0.0f, -0.5f};
  RtPoint spanningEnd = {0.6f, 0.4f, 1.0f};
  RtPoint annulusStart = {0.4f, 0.0f, 0.3f};
  RtPoint annulusEnd = {1.2f, 0.3f, 0.3f};

  visit(
      "sphere", [&](RtFloat sweep) { return GMANRaySphere(1.0f, -0.8f, 0.9f, sweep, none, transform); },
      cameraPoint(-0.17f, 0.96f, 0.2f));
  visit(
      "cylinder", [&](RtFloat sweep) { return GMANRayCylinder(1.0f, -0.5f, 1.5f, sweep, none, transform); },
      cameraPoint(-0.17f, 0.98f, 0.4f));
  visit(
      "cone", [&](RtFloat sweep) { return GMANRayCone(1.5f, 1.0f, sweep, none, transform); },
      cameraPoint(-0.1f, 0.55f, 0.5f));
  visit(
      "disk", [&](RtFloat sweep) { return GMANRayDisk(0.3f, 1.0f, sweep, none, transform); },
      cameraPoint(-0.2f, 0.6f, 0.3f));
  visit(
      "hyperboloid spanning",
      [&](RtFloat sweep) { return GMANRayHyperboloid(spanningStart, spanningEnd, sweep, none, transform); },
      cameraPoint(-0.3f, 0.85f, 0.3f));
  visit(
      "hyperboloid annulus",
      [&](RtFloat sweep) { return GMANRayHyperboloid(annulusStart, annulusEnd, sweep, none, transform); },
      cameraPoint(-0.2f, 0.7f, 0.3f));
  visit(
      "paraboloid", [&](RtFloat sweep) { return GMANRayParaboloid(2.0f, 0.5f, 1.0f, sweep, none, transform); },
      cameraPoint(-0.4f, 1.45f, 0.6f));
  visit(
      "torus", [&](RtFloat sweep) { return GMANRayTorus(1.0f, 0.3f, -120.0f, 160.0f, sweep, none, transform); },
      cameraPoint(-0.2f, 1.2f, 0.1f));
}

// A hit's u and v lead back to its point through getLocation, and its normal is
// getNormal(u, v), both placed.
template <class Quadric> void checkRoundTrip(std::string const& name, Quadric const& quadric, GMANPoint const& aim) {
  auto hit = GMANHit();
  if (!quadric.intersect(rayTo(aim), hit)) {
    return;
  }
  auto const& placed = *quadric.getObjectToCamera();
  const auto location = gman::transformPoint(placed, quadric.getLocation(hit.u, hit.v));
  check(lengthOf(GMANVector(location, hit.point)) <= kRoundTripTolerance,
        name + ": the hit's u and v lead back to its point");
  auto normal = gman::transformNormal(placed, quadric.getNormal(hit.u, hit.v));
  normal = gman::normalized(normal).value_or(normal);
  check(1.0 - dotOf(normal, hit.normal) <= kNormalTolerance, name + ": the hit's normal is getNormal(u, v)");
}

void checkQuadrics(double thetamax) {
  forEachQuadric([thetamax](std::string const& name, auto const& make, GMANPoint const& aim) {
    const auto quadric = make((RtFloat)thetamax);
    const auto label = name + " at " + std::to_string((int)thetamax);
    checkSurface(label, quadric, aim);
    checkRoundTrip(label, quadric, aim);
  });
}

GMANPoint offsetBy(GMANPoint const& p, GMANVector const& n, RtFloat distance) {
  return GMANPoint(p.getX() + distance * n.getX(), p.getY() + distance * n.getY(), p.getZ() + distance * n.getZ());
}

// A short ray through the point of full that lies turn degrees around, along
// the normal there, so it meets full once.
template <class Quadric> GMANRay crossingRay(Quadric const& full, double turn) {
  const auto u = turn / kFullTurn;
  const auto point = full.getLocation(u, kWedgeHeight);
  const auto normal = full.getNormal(u, kWedgeHeight);
  auto const& placed = *full.getObjectToCamera();
  const auto start = gman::transformPoint(placed, offsetBy(point, normal, kCrossingReach));
  const auto end = gman::transformPoint(placed, offsetBy(point, normal, -kCrossingReach));
  auto direction = GMANVector(start, end);
  const auto reach = gman::magnitude(direction);
  return GMANRay(start, direction, RI_EPSILON, reach);
}

void checkWedges() {
  forEachQuadric([](std::string const& name, auto const& make, GMANPoint const&) {
    const auto full = make(kFullTurn);
    const auto forward = make(kForwardWedge);
    const auto backward = make(kBackwardWedge);
    for (const auto turn : {45.0, 135.0, 225.0, 315.0}) {
      const auto ray = crossingRay(full, turn);
      auto hit = GMANHit();
      const auto label = name + " at " + std::to_string((int)turn) + " degrees";
      check(full.intersect(ray, hit), label + ": the ray meets the full shape");
      const auto inForward = turn < kForwardWedge;
      check(forward.intersect(ray, hit) == inForward, label + ": the sweep of 90 meets it below 90 degrees only");
      check(backward.intersect(ray, hit) != inForward, label + ": the sweep of -270 meets it past 90 degrees only");
    }
  });
}

// The RISpec's closed hemisphere, Sphere 1 0 1 360 on Disk 0 1 -360: the disk
// faces down and the sphere away from the centre.
void checkClosedHemisphere() {
  const auto transform = translation();
  const auto none = GMANParameterList();
  const auto dome = GMANRaySphere(1.0f, 0.0f, 1.0f, 360.0f, none, transform);
  const auto floor = GMANRayDisk(0.0f, 1.0f, -360.0f, none, transform);
  const auto centre = GMANPoint(0.0f, 0.0f, 5.0f);

  const auto upward = GMANRay(GMANPoint(0.2f, 0.1f, 0.0f), GMANVector(0.0f, 0.0f, 1.0f));
  auto domeHit = GMANHit();
  auto floorHit = GMANHit();
  const auto meetsDome = dome.intersect(upward, domeHit);
  const auto meetsFloor = floor.intersect(upward, floorHit);
  check(meetsDome && meetsFloor && floorHit.t < domeHit.t, "hemisphere: a ray from below meets the disk first");
  check(meetsFloor && floorHit.normal.getX() == 0.0f && floorHit.normal.getY() == 0.0f &&
            floorHit.normal.getZ() == -1.0f,
        "hemisphere: the disk's normal is (0, 0, -1)");

  const auto downward = GMANRay(GMANPoint(0.2f, 0.1f, 10.0f), GMANVector(0.0f, 0.0f, -1.0f));
  const auto meetsDomeAbove = dome.intersect(downward, domeHit);
  const auto meetsFloorAbove = floor.intersect(downward, floorHit);
  check(meetsDomeAbove && meetsFloorAbove && domeHit.t < floorHit.t,
        "hemisphere: a ray from above meets the sphere first");
  check(meetsDomeAbove && domeHit.normal.dot(GMANVector(centre, domeHit.point)) > 0.0f,
        "hemisphere: the sphere's normal points away from the centre");
}

std::vector<GMANPoint> quadAt(GMANPoint const& corner, GMANVector const& edgeA, GMANVector const& edgeB, RtFloat size) {
  auto vertex = [&](RtFloat a, RtFloat b) {
    return GMANPoint(corner.getX() + size * (a * edgeA.getX() + b * edgeB.getX()),
                     corner.getY() + size * (a * edgeA.getY() + b * edgeB.getY()),
                     corner.getZ() + size * (a * edgeA.getZ() + b * edgeB.getZ()));
  };
  return {vertex(0.0f, 0.0f), vertex(1.0f, 0.0f), vertex(1.0f, 1.0f), vertex(0.0f, 1.0f)};
}

std::unique_ptr<GMANRayPolygon> quadWithSt(RtFloat const* p, RtFloat const* st,
                                           std::vector<GMANPoint> const& vertices) {
  RtToken tokens[] = {RI_P, RI_ST};
  RtPointer parms[] = {(RtPointer)p, (RtPointer)st};
  auto pl = GMANParameterList(gman::standardDictionary(), 2, tokens, parms, 4, 4, 1, 1);
  return std::make_unique<GMANRayPolygon>(vertices, pl);
}

std::unique_ptr<GMANRayPolygon> quadWithoutSt(RtFloat const* p, std::vector<GMANPoint> const& vertices) {
  RtToken tokens[] = {RI_P};
  RtPointer parms[] = {(RtPointer)p};
  auto pl = GMANParameterList(gman::standardDictionary(), 1, tokens, parms, 4, 4, 1, 1);
  return std::make_unique<GMANRayPolygon>(vertices, pl);
}

GMANVector const kEdgeA(1.0f, 0.1f, 0.3f);
GMANVector const kEdgeB(-0.1f, 1.0f, 0.2f);
GMANPoint const kQuadCorner(-1.0f, -1.0f, 5.0f);
constexpr RtFloat kQuadSize = 2.0f;

constexpr RtFloat kBentSt[] = {0.0f, 0.0f, 1.0f, 0.0f, 2.0f, 2.0f, 0.0f, 1.0f};
constexpr RtFloat kSquareP[] = {0.0f, 0.0f, 0.0f, 2.0f, 0.0f, 0.0f, 2.0f, 2.0f, 0.0f, 0.0f, 2.0f, 0.0f};

GMANPoint pointOnQuad(RtFloat a, RtFloat b) {
  return GMANPoint(kQuadCorner.getX() + kQuadSize * (a * kEdgeA.getX() + b * kEdgeB.getX()),
                   kQuadCorner.getY() + kQuadSize * (a * kEdgeA.getY() + b * kEdgeB.getY()),
                   kQuadCorner.getZ() + kQuadSize * (a * kEdgeA.getZ() + b * kEdgeB.getZ()));
}

void checkPolygons() {
  const auto vertices = quadAt(kQuadCorner, kEdgeA, kEdgeB, kQuadSize);
  auto const polygon = quadWithSt(kSquareP, kBentSt, vertices);
  const auto upperLeft = pointOnQuad(0.25f, 0.75f);
  auto hit = GMANHit();
  const auto hitPolygon = polygon->intersect(rayTo(upperLeft), hit);
  check(hitPolygon, "polygon: the ray hits the second fan triangle");
  if (hitPolygon) {
    check(std::fabs(hit.u - 0.5f) < 1.0e-5 && std::fabs(hit.v - 1.0f) < 1.0e-5,
          "polygon: the hit's (s, t) is the second fan triangle's own interpolation");
  }
  checkSurface("polygon second fan triangle", *polygon, upperLeft);
  checkSurface("polygon first fan triangle", *polygon, pointOnQuad(0.75f, 0.25f));

  auto faces = std::vector<std::unique_ptr<GMANRayPolygon>>();
  faces.emplace_back(quadWithSt(kSquareP, kBentSt, quadAt(GMANPoint(-3.0f, -1.0f, 5.0f), kEdgeA, kEdgeB, kQuadSize)));
  faces.emplace_back(quadWithSt(kSquareP, kBentSt, vertices));
  const auto mesh = GMANRayPolygonMesh(std::move(faces));
  checkSurface("polygon mesh face", mesh, upperLeft);
}

GMANHit axisHit(std::string const& name, GMANRayPrimitive const& primitive) {
  auto hit = GMANHit();
  const auto hitAxis = primitive.intersect(GMANRay(kCameraOrigin, GMANVector(0.0f, 0.0f, 1.0f)), hit);
  check(hitAxis, name + ": the axis ray hits");
  return hit;
}

void checkZero(std::string const& name, GMANHit const& hit) {
  check(isZero(hit.dPdu), name + ": dPdu is the zero vector");
  check(isZero(hit.dPdv), name + ": dPdv is the zero vector");
}

void checkUndefinedAxisPoints() {
  const auto transform = translation();
  const auto none = GMANParameterList();

  const auto sphere = GMANRaySphere(1.0f, -1.0f, 1.0f, kThetamax, none, transform);
  auto hit = axisHit("sphere pole", sphere);
  check(hit.v == 0.0f, "sphere pole: the ray reaches the pole");
  checkZero("sphere pole", hit);

  const auto disk = GMANRayDisk(0.0f, 1.0f, kThetamax, none, transform);
  hit = axisHit("disk centre", disk);
  check(hit.v == 1.0f, "disk centre: the ray reaches the centre");
  checkZero("disk centre", hit);

  const auto cone = GMANRayCone(1.0f, 1.0f, kThetamax, none, transform);
  hit = axisHit("cone apex", cone);
  check(hit.v == 1.0f, "cone apex: the ray reaches the apex");
  checkZero("cone apex", hit);

  const auto paraboloid = GMANRayParaboloid(2.0f, 0.0f, 1.0f, kThetamax, none, transform);
  hit = axisHit("paraboloid apex", paraboloid);
  check(hit.v == 0.0f, "paraboloid apex: the ray reaches the apex");
  checkZero("paraboloid apex", hit);

  const auto vertices = quadAt(kQuadCorner, GMANVector(1.0f, 0.2f, 0.5f), GMANVector(-0.1f, 1.0f, 0.1f), kQuadSize);
  RtFloat const parallelToZ[] = {0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f};
  auto const polygon = quadWithoutSt(parallelToZ, vertices);
  auto polygonHit = GMANHit();
  const auto hitPolygon = polygon->intersect(rayTo(pointOnQuad(0.5f, 0.5f)), polygonHit);
  check(hitPolygon, "polygon without st, parallel to z: the ray hits");
  if (hitPolygon) {
    checkZero("polygon without st, parallel to z", polygonHit);
  }

  RtFloat const nearlyCollinear[] = {0.0f, 0.0f, 0.0f, 3.0f, 0.3f, 0.0f, 3.0f, 0.3f, 1.0f, 1.0f, 0.1f, 1.0f};
  auto const collapsed = quadWithoutSt(nearlyCollinear, quadAt(kQuadCorner, kEdgeA, kEdgeB, kQuadSize));
  auto collapsedHit = GMANHit();
  const auto hitCollapsed = collapsed->intersect(rayTo(pointOnQuad(0.25f, 0.75f)), collapsedHit);
  check(hitCollapsed, "polygon without st, collapsing in float: the ray hits");
  if (hitCollapsed) {
    check(
        std::fabs(collapsedHit.u - 1.25f) < 1.0e-4 && std::fabs(collapsedHit.v - 0.125f) < 1.0e-4,
        "polygon without st, collapsing in float: the hit's (s, t) interpolates the fan triangle on the first, third and fourth vertices");
    checkZero("polygon without st, collapsing in float", collapsedHit);
  }

  const auto nearApex = GMANRayParaboloid(2.0f, 0.0f, 1.0f, kThetamax, none, transform);
  auto nearApexHit = GMANHit();
  const auto nearApexOffset = (RtFloat)std::sqrt(0.1 * std::numeric_limits<RtFloat>::denorm_min());
  const auto hitNearApex = nearApex.intersect(rayTo(GMANPoint(nearApexOffset, 0.0f, 5.0f)), nearApexHit);
  check(hitNearApex, "paraboloid near its apex: the ray hits");
  if (hitNearApex) {
    check(nearApexHit.v == 0.0f && std::fabs(nearApexHit.point.getX()) > nearApexOffset / 2,
          "paraboloid near its apex: z rounds to 0 away from the axis");
    checkZero("paraboloid near its apex", nearApexHit);
  }

  RtPoint crossingStart = {-1.0f, 0.0f, 0.3f};
  RtPoint crossingEnd = {1.0f, 0.0f, 0.3f};
  const auto crossing = GMANRayHyperboloid(crossingStart, crossingEnd, kThetamax, none, transform);
  hit = axisHit("hyperboloid annulus crossing the axis", crossing);
  check(std::fabs(hit.v - 0.5f) < 1.0e-6f, "hyperboloid annulus crossing the axis: the ray reaches v = 0.5");
  checkZero("hyperboloid annulus crossing the axis", hit);
}

class TangentShader : public GMANSurfaceShader {
public:
  GMANColor computeCi(GMANSurfaceEnv const& se) const override {
    return GMANColor(se.dPdu.getX(), se.dPdu.getY(), se.dPdu.getZ());
  }
  GMANColor computeOi(GMANSurfaceEnv const& se) const override {
    return GMANColor(se.dPdv.getX(), se.dPdv.getY(), se.dPdv.getZ());
  }
};

void checkShaderSeesTangents() {
  const auto sphere = GMANRaySphere(1.0f, -0.8f, 0.9f, kThetamax, GMANParameterList(), placement());
  const auto ray = rayTo(cameraPoint(-0.17f, 0.96f, 0.2f));
  auto hit = GMANHit();
  const auto hitSphere = sphere.intersect(ray, hit);
  check(hitSphere, "shader: the ray hits the sphere");
  if (!hitSphere) {
    return;
  }

  const auto shader = TangentShader();
  auto appearance = gman::Appearance();
  appearance.shader = std::shared_ptr<GMANSurfaceShader const>(&shader, [](GMANSurfaceShader const*) {});
  const auto point = gman::hitSurfacePoint(ray, hit);
  const auto shading = gman::shade(appearance, point, GMANMatrix4());

  check(!isZero(hit.dPdu) && !isZero(hit.dPdv), "shader: the hit carries non-zero tangents");
  check(shading.Ci.getRed() == hit.dPdu.getX() && shading.Ci.getGreen() == hit.dPdu.getY() &&
            shading.Ci.getBlue() == hit.dPdu.getZ(),
        "shader: dPdu through gman::shade equals the hit's dPdu");
  check(shading.Oi.getRed() == hit.dPdv.getX() && shading.Oi.getGreen() == hit.dPdv.getY() &&
            shading.Oi.getBlue() == hit.dPdv.getZ(),
        "shader: dPdv through gman::shade equals the hit's dPdv");
}

} // namespace

int main() {
  checkQuadrics(kThetamax);
  checkQuadrics(-kThetamax);
  checkWedges();
  checkClosedHemisphere();
  checkPolygons();
  checkUndefinedAxisPoints();
  checkShaderSeesTangents();

  std::printf("worst error: along %.3g, across %.3g, point %.3g, tangent %.3g, parallel %.3g\n", worst.along,
              worst.across, worst.point, worst.tangent, worst.parallel);
  return checkSummary("every ray primitive's dPdu and dPdv are the partial derivatives of its hit point along "
                      "its reported u and v, tangent to the surface, zero where u is undefined, and reach a "
                      "shader through gman::shade");
}
