/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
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

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

#include "gmanbbox.h"
#include "gmancolor.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanpolygon.h"
#include "gmanprimitive.h"
#include "gmanprimitives.h"
#include "gmanray.h"
#include "gmanraybbox.h"
#include "gmanrayfinitehit.h"
#include "gmanraypolygon.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

// A dimensionless quantity -- ray.getDirection() and the polygon's own
// normal are both unit length -- so a ray this close to parallel with the
// polygon's plane reads the same tolerance at any scale, the same idiom
// gmanrasterprimitivefactory.cpp's kTriangulationTolerance uses for the
// same reason.
constexpr gman::Real kParallelTolerance = (gman::Real)1.0e-6;

constexpr double kCollapseTolerance = 1.0e-6;

// A pure number: doubled area over extent squared. It lies under 1/sqrt(3) of
// isDegeneratePolygon's tolerance, the least share of a face's area that
// projection along the dominant axis keeps, so every triangle that test
// admits has weights.
constexpr auto kFanAreaTolerance = gman::Real{5.0e-7};

constexpr auto kAxes = std::size_t{GMANVector::NCOORDS};

// The axis the normal's own largest component names: projecting the ring
// and the hit point onto the other two keeps a polygon nearly edge-on to
// one of the three coordinate planes from collapsing into a degenerate 2D
// shape for the fan's barycentric weights.
int dominantAxis(GMANVector const& n) {
  const auto ax = (gman::Real)std::fabs(n.getX());
  const auto ay = (gman::Real)std::fabs(n.getY());
  const auto az = (gman::Real)std::fabs(n.getZ());
  if (ax >= ay && ax >= az)
    return 0;
  if (ay >= az)
    return 1;
  return 2;
}

// p's two coordinates other than axis, in a fixed order every ring vertex
// and the hit point alike are projected through.
void project(GMANPoint const& p, int axis, gman::Real& a, gman::Real& b) {
  if (axis == 0) {
    a = p.getY();
    b = p.getZ();
  } else if (axis == 1) {
    a = p.getX();
    b = p.getZ();
  } else {
    a = p.getX();
    b = p.getY();
  }
}

// Barycentric weights of (px, py) in the 2D triangle (a, b, c); not
// clamped, so a point outside the triangle still returns a well-defined
// extrapolation rather than a failure. Returns false, leaving wa/wb/wc
// untouched, when the triangle's area is too small beside its own extent to
// divide by -- a's own fan vertex collinear with this pair -- so a degenerate
// triangle's leftover weights cannot pass for containment.
bool barycentric2D(gman::Real px, gman::Real py, gman::Real ax, gman::Real ay, gman::Real bx, gman::Real by,
                   gman::Real cx, gman::Real cy, gman::Real& wa, gman::Real& wb, gman::Real& wc) {
  const auto d = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy);
  const auto [minX, maxX] = std::minmax({ax, bx, cx});
  const auto [minY, maxY] = std::minmax({ay, by, cy});
  const auto extent = std::max(maxX - minX, maxY - minY);
  if (!(std::fabs(d) > kFanAreaTolerance * extent * extent)) {
    return false;
  }
  wa = ((by - cy) * (px - cx) + (cx - bx) * (py - cy)) / d;
  wb = ((cy - ay) * (px - cx) + (ax - cx) * (py - cy)) / d;
  wc = (gman::Real)1.0 - wa - wb;
  return true;
}

// True when (wa, wb, wc) place a point inside its own triangle; a small
// negative tolerance admits a point that lands right on a fan diagonal.
bool insideTriangle(gman::Real wa, gman::Real wb, gman::Real wc) {
  constexpr gman::Real kBaryTolerance = (gman::Real)1.0e-4;
  return wa >= -kBaryTolerance && wb >= -kBaryTolerance && wc >= -kBaryTolerance;
}

// The fan triangle (v0, vb, vc) of ring that holds hitPoint, fan-triangulated
// from vertex 0 ((v0, vi, vi+1) for i = 1..n-2) and projected onto the plane
// axis names, with hitPoint's barycentric weights in it. valid is false when
// every fan triangle is degenerate.
struct FanTriangle {
  std::size_t b = 1;
  std::size_t c = 2;
  gman::Real wa = 0.0;
  gman::Real wb = 0.0;
  gman::Real wc = 0.0;
  bool valid = false;
};

FanTriangle fanTriangleAt(std::vector<GMANPoint> const& ring, int axis, GMANPoint const& hitPoint) {
  auto px = gman::Real{};
  auto py = gman::Real{};
  project(hitPoint, axis, px, py);
  auto ax = gman::Real{};
  auto ay = gman::Real{};
  project(ring[0], axis, ax, ay);

  auto fan = FanTriangle();
  const auto n = ring.size();
  for (auto i = std::size_t{1}; i + 1 < n; i++) {
    auto bx = gman::Real{};
    auto by = gman::Real{};
    auto cx = gman::Real{};
    auto cy = gman::Real{};
    project(ring[i], axis, bx, by);
    project(ring[i + 1], axis, cx, cy);
    auto triWa = gman::Real{};
    auto triWb = gman::Real{};
    auto triWc = gman::Real{};
    // A degenerate fan triangle (vertex 0 collinear with this pair, e.g. a
    // pentagon whose first three vertices lie on one edge) contains no
    // hit -- skip it rather than let insideTriangle read its own
    // leftover weights as containment.
    if (!barycentric2D(px, py, ax, ay, bx, by, cx, cy, triWa, triWb, triWc))
      continue;
    fan.wa = triWa;
    fan.wb = triWb;
    fan.wc = triWc;
    fan.b = i;
    fan.c = i + 1;
    fan.valid = true;
    if (insideTriangle(fan.wa, fan.wb, fan.wc))
      break;
  }
  return fan;
}

// Interpolates each vertex's own (s, t) across fan. Exact for a triangle; for
// a per-vertex (s, t) that is itself affine in position, any triangulation
// gives the identical result at any interior point.
std::pair<gman::Real, gman::Real> interpolateTexCoord(std::vector<std::pair<gman::Real, gman::Real>> const& texCoords,
                                                      FanTriangle const& fan) {
  const auto s = fan.wa * texCoords[0].first + fan.wb * texCoords[fan.b].first + fan.wc * texCoords[fan.c].first;
  const auto t = fan.wa * texCoords[0].second + fan.wb * texCoords[fan.b].second + fan.wc * texCoords[fan.c].second;
  return {s, t};
}

std::optional<GMANVector> interpolateNormal(std::vector<GMANVector> const& normals, FanTriangle const& fan) {
  if (normals.empty() || !fan.valid)
    return std::nullopt;

  auto blend = normals[0] * fan.wa + normals[fan.b] * fan.wb + normals[fan.c] * fan.wc;
  const auto magnitude = gman::magnitude(blend);
  if (!(magnitude > (gman::Real)0.0) || !std::isfinite(magnitude))
    return std::nullopt;
  return blend / magnitude;
}

std::optional<GMANColor> interpolateColor(std::vector<GMANColor> const& colors, FanTriangle const& fan) {
  if (colors.empty() || !fan.valid)
    return std::nullopt;

  return colors[0] * fan.wa + colors[fan.b] * fan.wb + colors[fan.c] * fan.wc;
}

std::optional<GMANPoint> smoothSurfaceOrigin(std::vector<GMANPoint> const& ring, std::vector<GMANVector> const& normals,
                                             FanTriangle const& fan, GMANPoint const& hitPoint) {
  const auto corners = std::array<std::size_t, 3>{0, fan.b, fan.c};
  const auto weights = std::array<gman::Real, 3>{fan.wa, fan.wb, fan.wc};
  auto lift = GMANVector();
  for (auto i = std::size_t{0}; i < corners.size(); ++i) {
    auto const& normal = normals[corners[i]];
    const auto above = std::max((gman::Real)0.0, GMANVector(hitPoint, ring[corners[i]]).dot(normal));
    lift = lift + normal * (weights[i] * above);
  }
  const auto origin =
      GMANPoint(hitPoint.getX() + lift.getX(), hitPoint.getY() + lift.getY(), hitPoint.getZ() + lift.getZ());
  if (!std::isfinite(origin.getX()) || !std::isfinite(origin.getY()) || !std::isfinite(origin.getZ()))
    return std::nullopt;
  return origin;
}

void fanTangents(std::vector<GMANPoint> const& ring, std::vector<std::pair<gman::Real, gman::Real>> const& texCoords,
                 FanTriangle const& fan, GMANVector& dPds, GMANVector& dPdt) {
  dPds = GMANVector();
  dPdt = GMANVector();
  if (!fan.valid)
    return;

  const auto ds1 = (double)texCoords[fan.b].first - texCoords[0].first;
  const auto dt1 = (double)texCoords[fan.b].second - texCoords[0].second;
  const auto ds2 = (double)texCoords[fan.c].first - texCoords[0].first;
  const auto dt2 = (double)texCoords[fan.c].second - texCoords[0].second;
  const auto determinant = ds1 * dt2 - ds2 * dt1;
  if (std::fabs(determinant) <= kCollapseTolerance * (std::fabs(ds1 * dt2) + std::fabs(ds2 * dt1)))
    return;

  const auto edge1 = GMANVector(ring[0], ring[fan.b]);
  const auto edge2 = GMANVector(ring[0], ring[fan.c]);
  auto sTangent = std::array<gman::Real, GMANVector::NCOORDS>{};
  auto tTangent = std::array<gman::Real, GMANVector::NCOORDS>{};
  for (auto axis = std::size_t{0}; axis < GMANVector::NCOORDS; ++axis) {
    sTangent[axis] = (gman::Real)((dt2 * edge1[axis] - dt1 * edge2[axis]) / determinant);
    tTangent[axis] = (gman::Real)((ds1 * edge2[axis] - ds2 * edge1[axis]) / determinant);
  }
  dPds = GMANVector(sTangent.data());
  dPdt = GMANVector(tTangent.data());
}

struct RaySpace {
  GMANPoint origin;
  std::size_t kx;
  std::size_t ky;
  std::size_t kz;
  gman::Real sx;
  gman::Real sy;
};

RaySpace raySpaceOf(GMANRay const& ray) {
  auto const& direction = ray.getDirection();
  auto kz = std::size_t{0};
  for (auto axis = std::size_t{1}; axis < kAxes; ++axis) {
    if (std::fabs(direction[axis]) > std::fabs(direction[kz]))
      kz = axis;
  }
  const auto kx = (kz + 1) % kAxes;
  const auto ky = (kx + 1) % kAxes;
  return {ray.getOrigin(), kx, ky, kz, direction[kx] / direction[kz], direction[ky] / direction[kz]};
}

struct RaySpacePoint {
  gman::Real x;
  gman::Real y;
};

RaySpacePoint placeInRaySpace(RaySpace const& space, GMANPoint const& vertex) {
  const auto depth = vertex[space.kz] - space.origin[space.kz];
  return {vertex[space.kx] - space.origin[space.kx] - space.sx * depth,
          vertex[space.ky] - space.origin[space.ky] - space.sy * depth};
}

int edgeSide(RaySpacePoint const& from, RaySpacePoint const& to) {
  const auto side = gman::WideReal{from.x} * to.y - gman::WideReal{from.y} * to.x;
  return (side > 0) - (side < 0);
}

enum class EdgeCrossing { none, toggles, onRay };

EdgeCrossing crossing(RaySpacePoint const& from, RaySpacePoint const& to) {
  if (to.x == 0 && to.y == 0)
    return EdgeCrossing::onRay;

  const auto fromAbove = from.y > 0;
  const auto toAbove = to.y > 0;
  if (fromAbove == toAbove) {
    if (from.y == 0 && to.y == 0 && std::min(from.x, to.x) <= 0 && std::max(from.x, to.x) >= 0)
      return EdgeCrossing::onRay;
    return EdgeCrossing::none;
  }

  const auto side = edgeSide(from, to);
  if (side == 0)
    return EdgeCrossing::onRay;
  if ((side > 0) == toAbove)
    return EdgeCrossing::toggles;
  return EdgeCrossing::none;
}

enum class Containment { outside, onLoop, inside };

Containment containment(RaySpace const& space, std::vector<GMANPoint> const& loop) {
  if (loop.empty())
    return Containment::outside;

  auto from = placeInRaySpace(space, loop.back());
  auto inside = false;
  for (auto const& vertex : loop) {
    const auto to = placeInRaySpace(space, vertex);
    const auto edge = crossing(from, to);
    if (edge == EdgeCrossing::onRay)
      return Containment::onLoop;
    if (edge == EdgeCrossing::toggles)
      inside = !inside;
    from = to;
  }
  return inside ? Containment::inside : Containment::outside;
}

} // namespace

namespace gman {

GMANBBox polygonBBox(std::vector<GMANPoint> const& vertices) {
  if (vertices.empty())
    return GMANBBox::unbounded();

  auto minP = vertices[0];
  auto maxP = vertices[0];
  for (auto const& v : vertices) {
    minP = gman::pointMin(minP, v);
    maxP = gman::pointMax(maxP, v);
  }
  return GMANBBox(minP, maxP);
}

// Each point's own resolved (s, t), through polygonTexCoords, against its
// object-space "P" -- the same pre-CTM floats a request's own factory
// reads, not vertices, already camera space by the time it reaches here.
// Returns count entries of (0, 0) when pl carries no "P": a direct
// construction bypassing the primitive factory, or (for a mesh) a request
// whose "P" is already known present.
std::vector<std::pair<Real, Real>> resolvePointTexCoords(GMANParameterList const& pl, std::size_t count) {
  auto* p = gman::floatArray(pl, RI_P);
  if (!p)
    return std::vector<std::pair<Real, Real>>(count, {(Real)0.0, (Real)0.0});
  return polygonTexCoords(pl, p, count);
}

} // namespace gman

GMANRayPolygon::GMANRayPolygon(std::vector<GMANPoint> outer, GMANParameterList pl)
    : GMANRayPolygon(std::move(outer), {}, pl) {}

GMANRayPolygon::GMANRayPolygon(std::vector<GMANPoint> outer, std::vector<std::vector<GMANPoint>> holeLoops,
                               GMANParameterList pl)
    : GMANPrimitive(gman::polygonBBox(outer)), GMANPolygon((int)outer.size(), pl), vertices(std::move(outer)),
      holes(std::move(holeLoops)) {
  texCoords = gman::resolvePointTexCoords(pl, vertices.size());
  initGeometry();
}

GMANRayPolygon::GMANRayPolygon(std::vector<GMANPoint> outer, std::vector<std::vector<GMANPoint>> holeLoops,
                               std::vector<std::pair<gman::Real, gman::Real>> outerTexCoords,
                               std::vector<GMANVector> outerNormals, std::vector<GMANColor> outerColors,
                               std::vector<GMANColor> outerOpacities)
    : GMANPrimitive(gman::polygonBBox(outer)), GMANPolygon((int)outer.size(), GMANParameterList()),
      vertices(std::move(outer)), holes(std::move(holeLoops)), texCoords(std::move(outerTexCoords)),
      vertexNormals(std::move(outerNormals)), vertexColors(std::move(outerColors)),
      vertexOpacities(std::move(outerOpacities)) {
  initGeometry();
}

void GMANRayPolygon::initGeometry() {
  degenerate = gman::isDegeneratePolygon(vertices);

  if (degenerate)
    return;

  normal = gman::newellNormal(vertices);
  normal = gman::normalized(normal).value_or(normal);
}

gman::Owned<GMANPrimitive> GMANRayPolygon::clone() const {
  auto copy = gman::make<GMANRayPolygon>(*this);
  copy->mesh = nullptr;
  return copy;
}

bool GMANRayPolygon::intersect(GMANRay const& ray, GMANHit& hit) const {
  if (degenerate)
    return false;

  const auto denom = ray.getDirection().dot(normal);
  if (!((gman::Real)std::fabs(denom) >= kParallelTolerance))
    return false;

  const auto t = GMANVector(ray.getOrigin(), vertices[0]).dot(normal) / denom;
  if (!(ray.getTMin() <= t && t <= ray.getTMax()))
    return false;

  // The ray, translated to the origin and sheared until its direction is the
  // third axis, is the point (0, 0) of each loop's projection along it. It
  // hits when that point lies on or inside the outer loop and not inside
  // any hole, each loop tested even-odd on its own and exactly: overlapping
  // holes stay empty rather than refilled by a combined crossing count, a
  // hole reaching outside the outer loop adds nothing, and a hole's rim
  // belongs to the face. Two faces that share an edge place its ends by the
  // same arithmetic, so no ray passes between them.
  const auto space = raySpaceOf(ray);
  if (containment(space, vertices) == Containment::outside)
    return false;
  for (auto const& hole : holes) {
    if (containment(space, hole) == Containment::inside)
      return false;
  }

  const auto hitPoint = ray.pointAt(t);
  const auto axis = dominantAxis(normal);
  auto candidate = GMANHit();
  candidate.t = t;
  candidate.point = hitPoint;
  candidate.normal = normal;
  // Each vertex's own resolved (s, t) (see the constructor), interpolated
  // across the hit.
  const auto fan = fanTriangleAt(vertices, axis, hitPoint);
  const auto uv = interpolateTexCoord(texCoords, fan);
  candidate.u = uv.first;
  candidate.v = uv.second;
  fanTangents(vertices, texCoords, fan, candidate.dPdu, candidate.dPdv);
  candidate.shadingNormal = interpolateNormal(vertexNormals, fan);
  candidate.Cs = interpolateColor(vertexColors, fan);
  candidate.Os = interpolateColor(vertexOpacities, fan);
  if (candidate.shadingNormal)
    candidate.shadowOrigin = smoothSurfaceOrigin(vertices, vertexNormals, fan, hitPoint);
  candidate.primitive = this;
  return gman::acceptFiniteHit(candidate, hit);
}
