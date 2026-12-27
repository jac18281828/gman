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
 * GMANRadiosityMesh's element accessors: getElementPrimitive against the
 * face a GMANRayBVH hit reports, surfacePoint against a triangle's outer
 * loop, a holed polygon's hole and a sphere's analytic area density, and
 * sameNode across a sphere's seam and poles, two coincident spheres and
 * two faces of one mesh.
 */

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanmath.h"
#include "gmanmatrix4.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanradiositymesh.h"
#include "gmanray.h"
#include "gmanraybvh.h"
#include "gmanraypolygon.h"
#include "gmanraypolygonmesh.h"
#include "gmanraysphere.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "maketransform.h"

namespace {

// A sphere's density against R^2 (2 pi / nu)(pi / nv) cos(phi): the
// accessor's own central difference is accurate to about 1e-4 there.
constexpr double kDensityRelTolerance = 1e-3;

// A polygon's in-plane point against the bilinear blend of its cell's
// corner nodes, and its density against the cell's corner-node area:
// exact geometry at unit scale, float rounding only.
constexpr double kPlanarTolerance = 1e-5;

// A sphere's surface point lies on the sphere, and its normal is radial,
// up to float rounding through the placement; a polygon's normal is its
// plane normal to the same rounding.
constexpr double kOnSphereRelTolerance = 1e-5;
constexpr double kRadialDotTolerance = 1e-5;

// Samples per cell axis for the containment sweeps: enough to land on
// both sides of any clipped cell's boundary.
constexpr int kSweepSamples = 8;

double pointDistance(GMANPoint const& a, GMANPoint const& b) {
  const auto dx = (double)b.getX() - (double)a.getX();
  const auto dy = (double)b.getY() - (double)a.getY();
  const auto dz = (double)b.getZ() - (double)a.getZ();
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// The point at (s, t) across element's own cell, from its corner nodes
// alone: a polygon cell is a parallelogram, so the bilinear blend is the
// in-plane point.
GMANPoint cellPoint(GMANRadiosityMesh const& mesh, std::size_t element, double s, double t) {
  auto const& e = mesh.getElement(element);
  auto const& p0 = mesh.getNode(e.corners[0]).position;
  auto const& p1 = mesh.getNode(e.corners[1]).position;
  auto const& p3 = mesh.getNode(e.corners[3]).position;
  const auto alongS = GMANVector(p0, p1);
  const auto alongT = GMANVector(p0, p3);
  return p0 + alongS * (RtFloat)s + alongT * (RtFloat)t;
}

double cellArea(GMANRadiosityMesh const& mesh, std::size_t element) {
  auto const& e = mesh.getElement(element);
  auto const& p0 = mesh.getNode(e.corners[0]).position;
  const auto alongS = GMANVector(p0, mesh.getNode(e.corners[1]).position);
  const auto alongT = GMANVector(p0, mesh.getNode(e.corners[3]).position);
  const auto areaVector = alongS.cross(alongT);
  return std::sqrt((double)areaVector.dot(areaVector));
}

// Even-odd containment of p in a z = 0 loop, independent of the mesh's
// own in-plane basis.
bool insideLoopXY(std::vector<GMANPoint> const& loop, GMANPoint const& p) {
  auto inside = false;
  const auto n = loop.size();
  for (std::size_t i = 0, j = n - 1; i < n; j = i++) {
    const auto xi = static_cast<double>(loop[i].getX());
    const auto yi = static_cast<double>(loop[i].getY());
    const auto xj = static_cast<double>(loop[j].getX());
    const auto yj = static_cast<double>(loop[j].getY());
    if ((yi > p.getY()) != (yj > p.getY())) {
      const auto xCross = xi + (xj - xi) * ((double)p.getY() - yi) / (yj - yi);
      if ((double)p.getX() < xCross) {
        inside = !inside;
      }
    }
  }
  return inside;
}

// Sweeps every element of a z = 0 polygon: surfacePoint answers true
// exactly where the independent containment test does, and there its
// point, normal and density match the cell's own geometry.
void checkPlanarContainment(char const* name, std::vector<GMANPoint> const& outer,
                            std::vector<std::vector<GMANPoint>> const& holes) {
  auto builder = gman::WorldBuilder();
  builder.add(gman::make<GMANRayPolygon>(outer, holes, GMANParameterList()));
  auto mesh = GMANRadiosityMesh();
  const auto world = std::move(builder).freeze();
  mesh.build(world, 0.3f);

  auto onSurface = 0;
  auto offSurface = 0;
  auto disagreements = 0;
  auto worstPoint = double{0};
  auto worstDensity = double{0};
  auto normalsAgree = true;
  for (auto e = std::size_t{0}; e < mesh.getElementCount(); ++e) {
    const auto area = cellArea(mesh, e);
    for (auto a = 0; a < kSweepSamples; ++a) {
      for (auto b = 0; b < kSweepSamples; ++b) {
        const auto s = ((double)a + 0.5) / kSweepSamples;
        const auto t = ((double)b + 0.5) / kSweepSamples;
        const auto expected = cellPoint(mesh, e, s, t);
        auto expectedInside = insideLoopXY(outer, expected);
        for (auto const& hole : holes) {
          expectedInside = expectedInside && !insideLoopXY(hole, expected);
        }

        auto point = GMANRadiositySurfacePoint();
        const auto found = mesh.surfacePoint(e, s, t, point);
        if (found != expectedInside) {
          ++disagreements;
        }
        if (!found) {
          ++offSurface;
          continue;
        }
        ++onSurface;
        worstPoint = std::max(worstPoint, pointDistance(point.P, expected));
        worstDensity = std::max(worstDensity, std::fabs((double)point.density - area) / area);
        if (1.0 - (double)point.N.dot(mesh.getElement(e).normal) > kRadialDotTolerance) {
          normalsAgree = false;
        }
      }
    }
  }

  const auto label = std::string(name);
  std::printf("surfacePoint: %s elements=%zu on=%d off=%d disagreements=%d worstPoint=%.3g worstDensity=%.3g\n", name,
              mesh.getElementCount(), onSurface, offSurface, disagreements, worstPoint, worstDensity);
  check(onSurface > 0 && offSurface > 0, label + ": the sweep lands both on and off the surface");
  check(disagreements == 0, label + ": surfacePoint is true exactly inside the outer loop and outside every hole");
  check(worstPoint < kPlanarTolerance, label + ": the surface point is the cell's own in-plane point");
  check(worstDensity < kPlanarTolerance, label + ": the density is the full cell's area");
  check(normalsAgree, label + ": the normal is the element's own plane normal");
}

void testTriangleOuterLoop() {
  const auto triangle = std::vector<GMANPoint>{GMANPoint(0, 0, 0), GMANPoint(2, 0, 0), GMANPoint(0, 1.7f, 0)};
  checkPlanarContainment("triangle", triangle, {});
}

void testHoledPolygon() {
  const auto outer =
      std::vector<GMANPoint>{GMANPoint(0, 0, 0), GMANPoint(2, 0, 0), GMANPoint(2, 2, 0), GMANPoint(0, 2, 0)};
  // Off the grid's own lines, so cells straddle each hole edge.
  const auto hole = std::vector<GMANPoint>{GMANPoint(0.55f, 0.65f, 0), GMANPoint(1.35f, 0.65f, 0),
                                           GMANPoint(1.35f, 1.4f, 0), GMANPoint(0.55f, 1.4f, 0)};
  checkPlanarContainment("holed polygon", outer, {hole});
}

// A full sphere: nu from element 0's corners, which follow the grid's own
// row-major node order.
struct SphereGrid {
  std::size_t nu = 0;
  std::size_t nv = 0;
};

SphereGrid sphereGrid(GMANRadiosityMesh const& mesh) {
  auto grid = SphereGrid();
  auto const& first = mesh.getElement(0);
  grid.nu = first.corners[3] - first.corners[0] - 1;
  grid.nv = mesh.getElementCount() / grid.nu;
  return grid;
}

std::size_t gridNode(SphereGrid const& grid, std::size_t i, std::size_t j) { return j * (grid.nu + 1) + i; }

void testSphereDensity() {
  const auto radius = 1.5;
  const auto centre = GMANPoint(0.3f, -0.2f, 5.0f);
  // Rotate, then translate: p * M applies the left operand of operator* first.
  auto placement = GMANMatrix4();
  const auto axis = gman::normalized(GMANVector(0.2, 1.0, 0.4)).value();
  placement = placement * gman::rot<RtFloat>(GMANRadians(31.0), axis.getX(), axis.getY(), axis.getZ());
  auto move = GMANMatrix4();
  move = move * gman::trans<RtFloat>(centre.getX(), centre.getY(), centre.getZ());
  placement = placement * move;

  auto builder = gman::WorldBuilder();
  builder.add(gman::make<GMANRaySphere>((RtFloat)radius, (RtFloat)-radius, (RtFloat)radius, 360.0f, GMANParameterList(),
                                        makeTransform(placement)));
  auto mesh = GMANRadiosityMesh();
  const auto world = std::move(builder).freeze();
  mesh.build(world, 0.35f);
  const auto grid = sphereGrid(mesh);

  auto worstDensity = double{0};
  auto worstRadius = double{0};
  auto worstRadial = double{0};
  auto deepestFacetCentre = double{0};
  auto checked = 0;
  double const samples[][2] = {{0.5, 0.5}, {0.125, 0.875}, {0.8, 0.3}};
  for (auto j = std::size_t{1}; j + 1 < grid.nv; ++j) { // away from both pole rows
    for (auto i = std::size_t{0}; i < grid.nu; ++i) {
      const auto e = j * grid.nu + i;
      for (auto const& st : samples) {
        auto point = GMANRadiositySurfacePoint();
        if (!mesh.surfacePoint(e, st[0], st[1], point)) {
          worstDensity = 1;
          continue;
        }
        const auto phi = -std::numbers::pi / 2 + std::numbers::pi * ((double)j + st[1]) / (double)grid.nv;
        const auto analytic = radius * radius * (2 * std::numbers::pi / (double)grid.nu) *
                              (std::numbers::pi / (double)grid.nv) * std::cos(phi);
        worstDensity = std::max(worstDensity, std::fabs((double)point.density - analytic) / analytic);
        worstRadius = std::max(worstRadius, std::fabs(pointDistance(point.P, centre) - radius) / radius);

        auto radial = GMANVector(centre, point.P);
        radial = gman::normalized(radial).value_or(radial);
        worstRadial = std::max(worstRadial, 1.0 - (double)radial.dot(point.N));
        ++checked;
      }
      deepestFacetCentre =
          std::max(deepestFacetCentre, (radius - pointDistance(mesh.getElement(e).centre, centre)) / radius);
    }
  }

  std::printf("surfacePoint: sphere nu=%zu nv=%zu checked=%d worstDensity=%.3g worstRadius=%.3g worstRadial=%.3g "
              "deepestFacetCentre=%.3g\n",
              grid.nu, grid.nv, checked, worstDensity, worstRadius, worstRadial, deepestFacetCentre);
  check(checked > 0, "sphere: density samples were taken away from the poles");
  check(worstDensity < kDensityRelTolerance, "sphere: density matches R^2 (2pi/nu)(pi/nv) cos(phi) within 1e-3");
  check(worstRadius < kOnSphereRelTolerance, "sphere: the surface point lies on the sphere");
  check(deepestFacetCentre > 100 * kOnSphereRelTolerance,
        "sphere: facet centres lie measurably inside, so the on-sphere check can fail");
  check(worstRadial < kRadialDotTolerance, "sphere: the normal is the outward radial direction");
}

void testSphereSameNode() {
  auto placement = GMANMatrix4();
  placement = placement * gman::trans<RtFloat>(0.4f, 0.1f, 5.0f);
  auto builder = gman::WorldBuilder();
  builder.add(gman::make<GMANRaySphere>(1.2f, -1.2f, 1.2f, 360.0f, GMANParameterList(), makeTransform(placement)));
  // A second primitive at exactly the same place: every node coincides
  // with one of the first sphere's.
  builder.add(gman::make<GMANRaySphere>(1.2f, -1.2f, 1.2f, 360.0f, GMANParameterList(), makeTransform(placement)));
  auto mesh = GMANRadiosityMesh();
  const auto world = std::move(builder).freeze();
  mesh.build(world, 0.4f);

  const auto perSphere = mesh.getNodeCount() / 2;
  // Element 0 belongs to the first sphere; its own grid is the first half.
  auto grid = SphereGrid();
  auto const& first = mesh.getElement(0);
  grid.nu = first.corners[3] - first.corners[0] - 1;
  grid.nv = (mesh.getElementCount() / 2) / grid.nu;

  auto seamJoined = true;
  for (auto j = std::size_t{0}; j <= grid.nv; ++j) {
    seamJoined = seamJoined && mesh.sameNode(gridNode(grid, 0, j), gridNode(grid, grid.nu, j));
  }
  auto polesJoined = true;
  for (auto i = std::size_t{1}; i <= grid.nu; ++i) {
    polesJoined = polesJoined && mesh.sameNode(gridNode(grid, 0, 0), gridNode(grid, i, 0));
    polesJoined = polesJoined && mesh.sameNode(gridNode(grid, 0, grid.nv), gridNode(grid, i, grid.nv));
  }
  auto interiorApart = true;
  for (auto j = std::size_t{1}; j < grid.nv; ++j) {
    for (auto i = std::size_t{1}; i < grid.nu; ++i) {
      interiorApart = interiorApart && !mesh.sameNode(gridNode(grid, i, j), gridNode(grid, i - 1, j));
      interiorApart = interiorApart && !mesh.sameNode(gridNode(grid, i, j), gridNode(grid, i, j - 1));
    }
  }
  interiorApart = interiorApart && !mesh.sameNode(gridNode(grid, 0, 0), gridNode(grid, 0, grid.nv));

  auto primitivesApart = true;
  auto coincidentPairs = std::size_t{0};
  for (auto n = std::size_t{0}; n < perSphere; ++n) {
    const auto twin = perSphere + n;
    if (pointDistance(mesh.getNode(n).position, mesh.getNode(twin).position) == 0.0) {
      ++coincidentPairs;
    }
    primitivesApart = primitivesApart && !mesh.sameNode(n, twin);
  }

  std::printf("sameNode: sphere nu=%zu nv=%zu nodes=%zu coincidentAcrossPrimitives=%zu\n", grid.nu, grid.nv,
              mesh.getNodeCount(), coincidentPairs);
  check(seamJoined, "sphere: every u = 0 node is the same node as its u = 1 twin");
  check(polesJoined, "sphere: every node of each pole row is one node");
  check(interiorApart, "sphere: neighbouring grid nodes, and the two poles, stay apart");
  check(coincidentPairs == perSphere, "two spheres: every node coincides exactly with its twin's position");
  check(primitivesApart, "two spheres: coincident nodes of two primitives are distinct nodes");
}

std::unique_ptr<GMANRayPolygon> face(std::vector<GMANPoint> outer) {
  return std::make_unique<GMANRayPolygon>(std::move(outer), GMANParameterList());
}

// An L of two unit faces of one mesh, sharing the edge x = 0, z = 5.
void testMeshFaces() {
  auto faces = std::vector<std::unique_ptr<GMANRayPolygon>>();
  faces.push_back(face({GMANPoint(0, 0, 5), GMANPoint(1, 0, 5), GMANPoint(1, 1, 5), GMANPoint(0, 1, 5)}));
  faces.push_back(face({GMANPoint(0, 0, 5), GMANPoint(0, 1, 5), GMANPoint(0, 1, 6), GMANPoint(0, 0, 6)}));
  auto polygonMeshOwner = gman::make<GMANRayPolygonMesh>(std::move(faces));
  auto* const polygonMesh = polygonMeshOwner.get();

  auto builder = gman::WorldBuilder();
  builder.add(std::move(polygonMeshOwner));
  auto mesh = GMANRadiosityMesh();
  const auto world = std::move(builder).freeze();
  mesh.build(world, 0.25f);
  auto bvh = GMANRayBVH();
  bvh.build(world);

  auto everyFaceHit = true;
  auto matchesBvh = true;
  for (auto e = std::size_t{0}; e < mesh.getElementCount(); ++e) {
    auto const& element = mesh.getElement(e);
    const auto origin = element.centre + element.normal * 0.5f;
    const auto ray = GMANRay(origin, -element.normal);
    auto hit = GMANHit();
    auto const* hitPrimitive = static_cast<GMANRayPrimitive const*>(nullptr);
    if (!bvh.nearestHit(ray, hit, hitPrimitive)) {
      everyFaceHit = false;
      continue;
    }
    auto const* primitive = mesh.getElementPrimitive(e);
    matchesBvh = matchesBvh && primitive == hitPrimitive;
    matchesBvh = matchesBvh && (primitive == &polygonMesh->getFace(0) || primitive == &polygonMesh->getFace(1));
  }
  check(everyFaceHit, "mesh faces: a ray at each element's centre hits the mesh");
  check(matchesBvh, "mesh faces: getElementPrimitive is the face a GMANRayBVH hit reports");

  auto sharedPairs = std::size_t{0};
  auto facesApart = true;
  for (auto a = std::size_t{0}; a < mesh.getNodeCount(); ++a) {
    for (auto b = static_cast<std::size_t>(a + 1); b < mesh.getNodeCount(); ++b) {
      if (pointDistance(mesh.getNode(a).position, mesh.getNode(b).position) > 1e-6) {
        continue;
      }
      ++sharedPairs;
      facesApart = facesApart && !mesh.sameNode(a, b);
    }
  }
  std::printf("sameNode: mesh faces nodes=%zu coincidentPairs=%zu\n", mesh.getNodeCount(), sharedPairs);
  check(sharedPairs > 0, "mesh faces: the shared edge's nodes coincide across the two faces");
  check(facesApart, "mesh faces: nodes of two faces of one mesh are distinct nodes");
}

void testSpherePrimitive() {
  auto builder = gman::WorldBuilder();
  auto sphereOwner = gman::make<GMANRaySphere>(1.0f, -1.0f, 1.0f, 360.0f, GMANParameterList());
  auto* const sphere = sphereOwner.get();
  builder.add(std::move(sphereOwner));
  builder.add(gman::make<GMANRayPolygon>(
      std::vector<GMANPoint>{GMANPoint(-2, -2, -1.5f), GMANPoint(2, -2, -1.5f), GMANPoint(2, 2, -1.5f)},
      GMANParameterList()));
  auto mesh = GMANRadiosityMesh();
  const auto world = std::move(builder).freeze();
  mesh.build(world, 0.5f);

  auto onSphere = std::size_t{0};
  auto consistent = true;
  for (auto e = std::size_t{0}; e < mesh.getElementCount(); ++e) {
    auto const* primitive = mesh.getElementPrimitive(e);
    const auto nearSphere = std::fabs(pointDistance(mesh.getElement(e).centre, GMANPoint(0, 0, 0)) - 1.0) < 0.1;
    if (primitive == sphere) {
      ++onSphere;
    }
    consistent = consistent && ((primitive == sphere) == nearSphere);
  }
  check(onSphere > 0 && onSphere < mesh.getElementCount(), "two primitives: elements come from both");
  check(consistent, "two primitives: getElementPrimitive names the primitive each element lies on");
}

} // namespace

int main() {
  testTriangleOuterLoop();
  testHoledPolygon();
  testSphereDensity();
  testSphereSameNode();
  testMeshFaces();
  testSpherePrimitive();

  return checkSummary("GMANRadiosityMesh's element primitive, surface point and node groups hold");
}
