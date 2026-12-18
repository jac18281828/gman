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
#include <cassert>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

#include "gmanbbox.h"
#include "gmancolor.h"
#include "gmanemitter.h"
#include "gmaninvertiblematrix.h"
#include "gmanlightsourcemgr.h"
#include "gmanlog.h"
#include "gmanmath.h"
#include "gmanmatrix4.h"
#include "gmannormal.h"
#include "gmanplaneside.h"
#include "gmanpoint.h"
#include "gmanraydisk.h"
#include "gmanraypolygon.h"
#include "gmanraypolygonmesh.h"
#include "gmanrayprimitive.h"
#include "gmanraysphere.h"
#include "gmanreal.h"
#include "gmansampling.h"
#include "gmanselfshadow.h"
#include "gmanshading.h"
#include "gmanvector.h"
#include "gmanvector4.h"
#include "gmanworld.h"
#include "ri.h"

namespace gman {

namespace {

constexpr WideReal kReflexTurnTolerance = 1.0e-5;
constexpr WideReal kLargestBelowOne = 1.0 - std::numeric_limits<WideReal>::epsilon() / 2.0;

// Scales the radius of a full disk of a disk sector's area into the distance
// below which a receiving point draws through the sector's bounding rectangle
// by solid angle, with rejection, and at or beyond which it draws by area. A
// draw by area turns heavy through 1 / d^2 near the disk; a rejecting draw
// adds 0/1 noise far from it, where a draw by area is nearly noise-free. At
// 0.75 the choice keeps the noise within 1.08 times the better strategy's
// for a full disk and within 1.23 times for 30 to 270 degree sectors, over
// views 0 to 89 degrees off the normal and 1, 4 and 16 draws.
constexpr WideReal kDiskNearField = 0.75;

// Scales a partial sphere's radius into the distance from its full sphere's
// surface below which a receiving point draws in the cone the full sphere
// subtends, rejecting a point outside the zone, and at or beyond which it
// draws by area. The cone everywhere loses to the draw by area by up to 4.1
// times on a small cap seen from afar, and the draw by area everywhere by up
// to 5.5 times near any zone; at 1.5 the choice keeps the noise within 1.74
// times the better strategy's over six zones seen from twelve views.
constexpr WideReal kZoneNearField = 1.5;

// The power of |det L| that turns a linear map's determinant into the factor by
// which it scales an area, exact under a uniform scale.
constexpr WideReal kAreaDeterminantExponent = WideReal{2} / WideReal{3};

// A point or direction in WideReal, the precision the solid-angle draws keep
// from a receiving point to the point they place.
using WideVector = Vector<WideReal>;

// The placement of a shape that has none: empty, as a singular placement is.
const auto kNoPlacement = std::optional<InvertibleMatrix>();

RtFloat meanChannel(GMANColor const& c) { return (c.getRed() + c.getGreen() + c.getBlue()) / (RtFloat)3.0; }

// A degenerate sphere zone emits nothing: a non-positive radius, an empty or
// reversed z range, a z range reaching outside the surface of the sphere (for
// such a zone, r = sqrt(max(0, radius^2 - z^2)) in samplePoint would floor at
// 0 rather than describe a real point) or a non-positive thetamax.
bool sphereEligible(GMANRaySphere const& sphere) {
  const auto radius = sphere.getRadius();
  if (!(radius > 0.0f)) {
    return false;
  }
  const auto zmin = sphere.getZMin();
  const auto zmax = sphere.getZMax();
  if (!(zmax > zmin)) {
    return false;
  }
  if (std::fabs(zmax) > radius || std::fabs(zmin) > radius) {
    return false;
  }
  return sphere.getThetaMax() > 0.0f;
}

// A degenerate disk sector emits nothing: a non-positive radius or thetamax.
bool diskEligible(GMANRayDisk const& disk) { return disk.getRadius() > 0.0f && disk.getThetaMax() > 0.0f; }

// One lambda per alternative of a variant, or a generic lambda for several,
// as a std::visit visitor.
template <class... Arms> struct Overloaded : Arms... {
  using Arms::operator()...;
};

template <class... Arms> Overloaded(Arms...) -> Overloaded<Arms...>;

// shape downcast once to whichever supported type it is: a non-null sphere,
// disk or polygon mesh, std::monostate for an unsupported primitive type.
using EmittingShapeKind =
    std::variant<std::monostate, GMANRaySphere const*, GMANRayDisk const*, GMANRayPolygonMesh const*>;

EmittingShapeKind classifyEmittingShape(GMANRayPrimitive const& shape) {
  if (auto const* sphere = dynamic_cast<GMANRaySphere const*>(&shape)) {
    return sphere;
  }
  if (auto const* disk = dynamic_cast<GMANRayDisk const*>(&shape)) {
    return disk;
  }
  if (auto const* mesh = dynamic_cast<GMANRayPolygonMesh const*>(&shape)) {
    return mesh;
  }
  return std::monostate{};
}

// The mesh a face of a polygon mesh belongs to, else primitive itself: the
// shape an emitter names for that hit.
GMANRayPrimitive const* emittingShapeOf(GMANRayPrimitive const* primitive) {
  auto const* face = dynamic_cast<GMANRayPolygon const*>(primitive);
  if (face == nullptr) {
    return primitive;
  }
  auto const* mesh = face->getMesh();
  if (mesh == nullptr) {
    return primitive;
  }
  return mesh;
}

// True, and the object-space area filled, for a geometrically eligible sphere
// or disk. False for any other primitive type, a polygon mesh included, or a
// degenerate one; area is not modified.
bool emittingShapeArea(GMANRayPrimitive const& shape, RtFloat& area) {
  return std::visit(Overloaded{[&area](GMANRaySphere const* sphere) {
                                 if (!sphereEligible(*sphere)) {
                                   return false;
                                 }
                                 area = sphere->area();
                                 return true;
                               },
                               [&area](GMANRayDisk const* disk) {
                                 if (!diskEligible(*disk)) {
                                   return false;
                                 }
                                 area = disk->area();
                                 return true;
                               },
                               [](auto) { return false; }},
                    classifyEmittingShape(shape));
}

// The shutter-open placement of shape: empty for a singular one and for a
// shape of any type but GMANRaySphere or GMANRayDisk, the two emitting types
// a placement describes.
std::optional<InvertibleMatrix> const& emittingShapeObjectToCamera(GMANRayPrimitive const& shape) {
  return std::visit(Overloaded{[](GMANRaySphere const* sphere) -> std::optional<InvertibleMatrix> const& {
                                 return sphere->getObjectToCamera();
                               },
                               [](GMANRayDisk const* disk) -> std::optional<InvertibleMatrix> const& {
                                 return disk->getObjectToCamera();
                               },
                               [](auto) -> std::optional<InvertibleMatrix> const& { return kNoPlacement; }},
                    classifyEmittingShape(shape));
}

// The uniform-by-area draw of shape, in object space, for a GMANRaySphere or
// GMANRayDisk; the origin, with normal unchanged, for a shape of any other
// type.
GMANPoint emittingShapeSamplePoint(GMANRayPrimitive const& shape, WideReal u1, WideReal u2, GMANVector& normal) {
  return std::visit(
      Overloaded{[u1, u2, &normal](GMANRaySphere const* sphere) { return sphere->samplePoint(u1, u2, normal); },
                 [u1, u2, &normal](GMANRayDisk const* disk) { return disk->samplePoint(u1, u2, normal); },
                 [](auto) { return GMANPoint(0.0f, 0.0f, 0.0f); }},
      classifyEmittingShape(shape));
}

// Places an object-space point and normal by objectToCamera, the normal
// through its inverse transpose, then normalized, as in
// renderers/radiosity/gmanradiositymesh.cpp. RiOrientation and RiSides do not
// apply, as in that file.
void placeEmitterPoint(InvertibleMatrix const& objectToCamera, GMANPoint const& objectPoint,
                       GMANVector const& objectNormal, GMANPoint& cameraPoint, GMANVector& cameraNormal) {
  cameraPoint = gman::transformPoint(objectToCamera, objectPoint);
  cameraNormal = gman::transformNormal(objectToCamera, objectNormal);
  cameraNormal = gman::normalized(cameraNormal).value_or(cameraNormal);
}

// The Jacobian of the camera-space area element at a point whose object-space
// unit normal is objectNormal: |det L| * |n'|, with L the linear part of
// objectToCamera (the 4x4 determinant of an affine matrix equals det L, since
// the translation contributes nothing) and n' objectNormal transformed by the
// inverse transpose of objectToCamera, before normalizing. Exact for any
// invertible affine placement, and 1 within float rounding for a rigid one.
RtFloat areaJacobian(InvertibleMatrix const& objectToCamera, GMANVector const& objectNormal) {
  const auto linearDet = objectToCamera.determinant();
  const auto nPrime = gman::transformNormal(objectToCamera, objectNormal);
  return static_cast<RtFloat>(std::fabs(linearDet) * gman::magnitude(nPrime));
}

// Whether every coordinate of p is finite.
bool finitePoint(GMANPoint const& p) {
  return std::isfinite(p.getX()) && std::isfinite(p.getY()) && std::isfinite(p.getZ());
}

bool finiteVector(WideVector const& a) {
  return std::isfinite(a.getX()) && std::isfinite(a.getY()) && std::isfinite(a.getZ());
}

WideVector widePoint(GMANPoint const& p) { return WideVector(p.getX(), p.getY(), p.getZ()); }

GMANPoint toPoint(WideVector const& a) {
  return GMANPoint(static_cast<RtFloat>(a.getX()), static_cast<RtFloat>(a.getY()), static_cast<RtFloat>(a.getZ()));
}

// A vector's unit direction and its length.
struct Heading {
  WideVector direction;
  WideReal length;
};

// v over its length, one square root; empty for the zero vector, for a vector
// with a non-finite component and for a length that overflows, which has no
// finite length to report.
std::optional<Heading> headingOf(WideVector v) {
  const auto length = gman::magnitude(v);
  if (!(length > 0.0) || !std::isfinite(length)) {
    return std::nullopt;
  }
  return Heading{v / length, length};
}

// The angle between unit vectors u and v, accurate near 0 and near pi; not a
// number when either is not.
WideReal angleBetween(WideVector const& u, WideVector const& v) {
  if (u.dot(v) < 0.0) {
    return std::numbers::pi_v<WideReal> - 2.0 * std::asin(std::clamp(gman::magnitude(u + v) / 2.0, 0.0, 1.0));
  }
  return 2.0 * std::asin(std::clamp(gman::magnitude(v - u) / 2.0, 0.0, 1.0));
}

// The spherical triangle a triangle subtends from a point: the unit
// directions a, b and c to its corners, the interior angle alpha at a and
// its solid angle, the interior angles' sum less pi (Girard's theorem).
struct SphericalTriangle {
  WideVector a;
  WideVector b;
  WideVector c;
  WideReal alpha;
  WideReal solidAngle;
};

// Empty when a corner is p or two corners lie in line with it, where a
// direction or an edge's great circle has no unit vector. An edge's normal is
// the cross product of the unnormalized corner vectors, exact for RtFloat
// points where WideReal is wider, so corners in line with p cross to exactly 0;
// the corners' unit vectors cross to a rounding residue.
std::optional<SphericalTriangle> sphericalTriangle(WideVector const& p, WideVector const& v0, WideVector const& v1,
                                                   WideVector const& v2) {
  const auto a = gman::normalized(v0 - p);
  const auto b = gman::normalized(v1 - p);
  const auto c = gman::normalized(v2 - p);
  if (!a || !b || !c) {
    return std::nullopt;
  }
  const auto ab = gman::normalized((v0 - p).cross(v1 - p));
  const auto bc = gman::normalized((v1 - p).cross(v2 - p));
  const auto ca = gman::normalized((v2 - p).cross(v0 - p));
  if (!ab || !bc || !ca) {
    return std::nullopt;
  }
  const auto alpha = angleBetween(*ab, -*ca);
  const auto beta = angleBetween(*bc, -*ab);
  const auto gamma = angleBetween(*ca, -*bc);
  return SphericalTriangle{*a, *b, *c, alpha, alpha + beta + gamma - std::numbers::pi_v<WideReal>};
}

// The solid angle triangle (v0, v1, v2) subtends from p: 0 unless finite and
// positive, and empty where sphericalTriangle is.
std::optional<WideReal> triangleSolidAngle(WideVector const& p, WideVector const& v0, WideVector const& v1,
                                           WideVector const& v2) {
  const auto triangle = sphericalTriangle(p, v0, v1, v2);
  if (!triangle) {
    return std::nullopt;
  }
  const auto solidAngle = triangle->solidAngle;
  return (std::isfinite(solidAngle) && solidAngle > 0.0) ? solidAngle : 0.0;
}

// A direction uniform over triangle's solid angle, by Arvo's inversion
// ("Stratified sampling of spherical triangles", 1995): u1 sets the
// sub-triangle area u1 * solidAngle, which fixes the point c' on arc ac, and
// u2 sets the cosine z = 1 - u2 * (1 - c' . b) along arc bc'. Empty where the
// inversion has no unit vector to a corner's arc; not finite where it fails.
std::optional<WideVector> sphericalTriangleDirection(SphericalTriangle const& triangle, WideReal u1, WideReal u2) {
  const auto subArea = u1 * triangle.solidAngle;
  const auto s = std::sin(subArea - triangle.alpha);
  const auto t = std::cos(subArea - triangle.alpha);
  const auto cosAlpha = std::cos(triangle.alpha);
  const auto sinAlpha = std::sin(triangle.alpha);
  const auto u = t - cosAlpha;
  const auto v = s + sinAlpha * triangle.a.dot(triangle.b);
  const auto q = std::clamp(((v * t - u * s) * cosAlpha - v) / ((v * s + u * t) * sinAlpha), -1.0, 1.0);
  const auto awayFromA = gman::normalized(triangle.c - triangle.a * triangle.c.dot(triangle.a));
  if (!awayFromA) {
    return std::nullopt;
  }
  const auto cPrime = triangle.a * q + *awayFromA * std::sqrt((1.0 - q) * (1.0 + q));
  const auto oneMinusZ = u2 * (1.0 - cPrime.dot(triangle.b));
  const auto awayFromB = gman::normalized(cPrime - triangle.b * cPrime.dot(triangle.b));
  if (!awayFromB) {
    return std::nullopt;
  }
  const auto sinZ = std::sqrt(GMANMax(oneMinusZ * (2.0 - oneMinusZ), WideReal{0.0}));
  return triangle.b * (1.0 - oneMinusZ) + *awayFromB * sinZ;
}

// The point where the ray from p along direction meets the plane of triangle
// (v0, v1, v2); empty unless the ray meets it ahead of p at a finite point.
std::optional<WideVector> rayPlanePoint(WideVector const& p, WideVector const& direction, WideVector const& v0,
                                        WideVector const& v1, WideVector const& v2) {
  const auto normal = (v1 - v0).cross(v2 - v0);
  const auto t = (v0 - p).dot(normal) / direction.dot(normal);
  if (!std::isfinite(t) || !(t > 0.0)) {
    return std::nullopt;
  }
  const auto point = p + direction * t;
  if (!finiteVector(point)) {
    return std::nullopt;
  }
  return point;
}

// A point drawn uniformly in the solid angle an emitter subtends from a
// receiving point, the camera-space normal of its emitting side there and
// the density of the draw per unit solid angle.
struct SolidAngleDraw {
  WideVector point;
  GMANVector normal;
  WideReal pdf;
};

// The point of triangle (v0, v1, v2) seen from p along a direction drawn
// uniformly in its solid angle, where that ray meets the triangle's plane;
// empty when the direction or that point is not finite.
std::optional<WideVector> pointInSphericalTriangle(WideVector const& p, WideVector const& v0, WideVector const& v1,
                                                   WideVector const& v2, WideReal u1, WideReal u2) {
  const auto triangle = sphericalTriangle(p, v0, v1, v2);
  if (!triangle) {
    return std::nullopt;
  }
  const auto direction = sphericalTriangleDirection(*triangle, u1, u2);
  if (!direction || !finiteVector(*direction)) {
    return std::nullopt;
  }
  return rayPlanePoint(p, *direction, v0, v1, v2);
}

// density as a float, 0 unless that is finite and positive.
RtFloat positiveDensity(WideReal density) {
  const auto rounded = static_cast<RtFloat>(density);
  return (std::isfinite(rounded) && rounded > 0.0f) ? rounded : 0.0f;
}

// The area of triangle (a, b, c) along normal, negative when it winds against
// normal.
WideReal signedTriangleArea(GMANPoint const& a, GMANPoint const& b, GMANPoint const& c, GMANVector const& normal) {
  return 0.5 * GMANVector(a, b).cross(GMANVector(a, c)).dot(normal);
}

// The area of face's fan triangle (v0, v[i], v[i + 1]); 0 when it winds
// against the face or is not finite.
WideReal fanTriangleArea(GMANRayPolygon const& face, std::size_t i) {
  auto const& loop = face.getOuterLoop();
  const auto area = signedTriangleArea(loop[0], loop[i], loop[i + 1], face.getPlaneNormal());
  return (std::isfinite(area) && area > 0.0) ? area : 0.0;
}

// The sum of face's fan triangles' areas; 0 for a degenerate face, whose plane
// normal is unset.
WideReal faceArea(GMANRayPolygon const& face) {
  if (face.isDegenerate()) {
    return 0.0;
  }
  auto area = WideReal{0.0};
  for (auto i = std::size_t{1}; i + 1 < face.getOuterLoop().size(); ++i) {
    area += fanTriangleArea(face, i);
  }
  return area;
}

// The sum of mesh's faces' areas.
WideReal meshArea(GMANRayPolygonMesh const& mesh) {
  auto area = WideReal{0.0};
  for (auto f = std::size_t{0}; f < mesh.getFaceCount(); ++f) {
    area += faceArea(mesh.getFace(f));
  }
  return area;
}

// The index of the nearest vertex from i, forward or backward around loop,
// that differs from loop[i]; i when none does.
std::size_t distinctNeighbour(std::vector<GMANPoint> const& loop, std::size_t i, bool forward) {
  const auto count = loop.size();
  for (auto step = std::size_t{1}; step < count; ++step) {
    const auto offset = forward ? step : count - step;
    const auto j = (i + offset) % count;
    if (loop[j] != loop[i]) {
      return j;
    }
  }
  return i;
}

// Whether the turn at loop[i], its edges to its nearest distinct neighbours
// crossed along normal, falls below -kReflexTurnTolerance times area; a
// non-finite turn does not.
bool reflexVertex(std::vector<GMANPoint> const& loop, std::size_t i, GMANVector const& normal, WideReal area) {
  auto const& previous = loop[distinctNeighbour(loop, i, false)];
  auto const& next = loop[distinctNeighbour(loop, i, true)];
  const auto turn = static_cast<WideReal>(GMANVector(previous, loop[i]).cross(GMANVector(loop[i], next)).dot(normal));
  return turn < -kReflexTurnTolerance * area;
}

// Whether any vertex of the non-degenerate face is reflex.
bool concaveFace(GMANRayPolygon const& face) {
  auto const& loop = face.getOuterLoop();
  const auto area = faceArea(face);
  for (auto i = std::size_t{0}; i < loop.size(); ++i) {
    if (reflexVertex(loop, i, face.getPlaneNormal(), area)) {
      return true;
    }
  }
  return false;
}

// Whether mesh can emit: every vertex finite, a finite positive area and no
// face with a hole or a reflex vertex.
bool meshEligible(GMANRayPolygonMesh const& mesh) {
  for (auto f = std::size_t{0}; f < mesh.getFaceCount(); ++f) {
    auto const& face = mesh.getFace(f);
    if (!face.getHoles().empty() || !std::ranges::all_of(face.getOuterLoop(), finitePoint)) {
      return false;
    }
    if (!face.isDegenerate() && concaveFace(face)) {
      return false;
    }
  }
  const auto area = meshArea(mesh);
  return std::isfinite(area) && area > 0.0;
}

// The centre and half the diagonal of mesh's camera-space bounding box. The
// pair is a bounding sphere, which a box one float step loose still
// contains.
void meshCentreAndRadius(GMANRayPolygonMesh const& mesh, GMANPoint& centre, RtFloat& radius) {
  const auto low = mesh.getBBox().getMin();
  const auto high = mesh.getBBox().getMax();
  centre = GMANPoint((low.getX() + high.getX()) / (RtFloat)2.0, (low.getY() + high.getY()) / (RtFloat)2.0,
                     (low.getZ() + high.getZ()) / (RtFloat)2.0);
  auto diagonal = GMANVector(low, high);
  radius = gman::magnitude(diagonal) / (RtFloat)2.0;
}

// The solid angle from p of face's fan triangle (v0, v[i], v[i + 1]): 0
// unless its area is positive, p lies strictly in front of the face's float
// plane and of the plane of the triangle and that solid angle is finite and
// positive; empty where triangleSolidAngle is. The float plane rejects a
// receiver behind the face: the exact cross of a sliver can point against the
// normal of the face despite a positive float area, so the side of that cross
// alone does not determine the side of the face. planeSide rejects, exactly, a
// receiver in the plane of the triangle, where float arithmetic gives either
// side.
std::optional<WideReal> fanTriangleSolidAngle(GMANRayPolygon const& face, std::size_t i, WideVector const& p) {
  if (!(fanTriangleArea(face, i) > 0.0)) {
    return 0.0;
  }
  auto const& loop = face.getOuterLoop();
  const auto v0 = widePoint(loop[0]);
  if (!((p - v0).dot(WideVector(face.getPlaneNormal())) > 0.0)) {
    return 0.0;
  }
  const auto v1 = widePoint(loop[i]);
  const auto v2 = widePoint(loop[i + 1]);
  if (planeSide(v0, v1, v2, p) != 1) {
    return 0.0;
  }
  return triangleSolidAngle(p, v0, v1, v2);
}

// The sum of face's fan triangles' solid angles from p; 0 for a degenerate
// face, whose plane normal is unset, and empty where any fan triangle's is.
std::optional<WideReal> faceSolidAngle(GMANRayPolygon const& face, WideVector const& p) {
  if (face.isDegenerate()) {
    return 0.0;
  }
  auto solidAngle = WideReal{0.0};
  for (auto i = std::size_t{1}; i + 1 < face.getOuterLoop().size(); ++i) {
    const auto term = fanTriangleSolidAngle(face, i, p);
    if (!term) {
      return std::nullopt;
    }
    solidAngle += *term;
  }
  return solidAngle;
}

// The sum of mesh's faces' solid angles from p: the solid angle its emitting
// sides subtend there, back-facing faces excluded; empty where any face's is.
std::optional<WideReal> meshSolidAngle(GMANRayPolygonMesh const& mesh, WideVector const& p) {
  auto solidAngle = WideReal{0.0};
  for (auto f = std::size_t{0}; f < mesh.getFaceCount(); ++f) {
    const auto term = faceSolidAngle(mesh.getFace(f), p);
    if (!term) {
      return std::nullopt;
    }
    solidAngle += *term;
  }
  return solidAngle;
}

struct Pick {
  std::size_t index;
  WideReal fraction;
};

// The item whose interval in the running sum of weightOf(0 .. count - 1)
// holds u * total, and u rescaled to [0, 1) within it; the last item of
// positive weight when rounding puts u * total past the sum; empty when no
// weight is positive.
template <class WeightOf>
std::optional<Pick> pickByWeight(std::size_t count, WideReal total, WideReal u, WeightOf const& weightOf) {
  const auto target = u * total;
  auto lower = WideReal{0.0};
  auto pick = std::optional<Pick>();
  for (auto i = std::size_t{0}; i < count; ++i) {
    const auto weight = weightOf(i);
    if (!(weight > 0.0)) {
      continue;
    }
    pick = Pick{i, std::clamp((target - lower) / weight, 0.0, kLargestBelowOne)};
    const auto upper = lower + weight;
    if (target < upper) {
      return pick;
    }
    lower = upper;
  }
  return pick;
}

// A point drawn uniformly in the solid angle mesh's emitting sides subtend
// from p: u1 selects a face, then one of its fan triangles, each in proportion
// to its solid angle, and the rescaled u1 and u2 draw a direction in that
// triangle's spherical triangle. The density is 1 / that solid angle at
// every point. Empty when the mesh subtends none from p, a face has no unit
// direction from p or the draw is not finite.
std::optional<SolidAngleDraw> drawMeshBySolidAngle(GMANRayPolygonMesh const& mesh, WideVector const& p, WideReal u1,
                                                   WideReal u2) {
  const auto total = meshSolidAngle(mesh, p);
  if (!total || !std::isfinite(*total) || !(*total > 0.0)) {
    return std::nullopt;
  }
  const auto faceAt = [&mesh, &p](std::size_t f) { return faceSolidAngle(mesh.getFace(f), p).value_or(0.0); };
  const auto facePick = pickByWeight(mesh.getFaceCount(), *total, u1, faceAt);
  if (!facePick) {
    return std::nullopt;
  }
  auto const& face = mesh.getFace(facePick->index);
  auto const& loop = face.getOuterLoop();
  const auto triangleAt = [&face, &p](std::size_t t) { return fanTriangleSolidAngle(face, t + 1, p).value_or(0.0); };
  const auto trianglePick =
      pickByWeight(loop.size() - 2, faceSolidAngle(face, p).value_or(0.0), facePick->fraction, triangleAt);
  if (!trianglePick) {
    return std::nullopt;
  }
  const auto i = trianglePick->index + 1;
  const auto point = pointInSphericalTriangle(p, widePoint(loop[0]), widePoint(loop[i]), widePoint(loop[i + 1]),
                                              trianglePick->fraction, u2);
  if (!point) {
    return std::nullopt;
  }
  return SolidAngleDraw{*point, face.getPlaneNormal(), 1.0 / *total};
}

// p carried into object space by the inverse of objectToCamera, in WideReal.
WideVector objectPoint(InvertibleMatrix const& objectToCamera, GMANPoint const& p) {
  const auto row = Vector4<WideReal>(p.getX(), p.getY(), p.getZ(), 1.0) * Matrix4<WideReal>(objectToCamera.backward());
  return WideVector(row);
}

// An object-space point placed in camera space by objectToCamera, a placement
// in WideReal.
WideVector placedPoint(Matrix4<WideReal> const& objectToCamera, WideVector const& q) {
  const auto row = Vector4<WideReal>(q.getX(), q.getY(), q.getZ(), 1.0) * objectToCamera;
  return WideVector(row);
}

// thetamax in degrees clamped to [0, 360], as GMANDisk::area and
// GMANDisk::samplePoint clamp it.
WideReal clampedDegrees(RtFloat thetamax) {
  return GMANMin(GMANMax(static_cast<WideReal>(thetamax), WideReal{0.0}), WideReal{360.0});
}

WideReal turnRadians(WideReal degrees) { return degrees / 360.0 * 2.0 * std::numbers::pi_v<WideReal>; }

// The smallest axis-aligned rectangle in a disk's plane holding its sector:
// the centre, the arc's two ends and each axis point the arc passes.
struct SectorBounds {
  WideReal xMin;
  WideReal xMax;
  WideReal yMin;
  WideReal yMax;
};

SectorBounds sectorBounds(GMANRayDisk const& disk) {
  const auto radius = static_cast<WideReal>(disk.getRadius());
  const auto degrees = clampedDegrees(disk.getThetaMax());
  const auto angle = turnRadians(degrees);
  auto bounds = SectorBounds{0.0, radius, 0.0, 0.0};
  bounds.xMin = std::min(bounds.xMin, radius * std::cos(angle));
  bounds.yMin = std::min(bounds.yMin, radius * std::sin(angle));
  bounds.yMax = std::max(bounds.yMax, radius * std::sin(angle));
  if (degrees >= 90.0) {
    bounds.yMax = radius;
  }
  if (degrees >= 180.0) {
    bounds.xMin = -radius;
  }
  if (degrees >= 270.0) {
    bounds.yMin = -radius;
  }
  return bounds;
}

// The disk's bounding rectangle placed in camera space, corners in order
// around it from (xMin, yMin).
std::array<WideVector, 4> rectangleCorners(GMANRayDisk const& disk, InvertibleMatrix const& objectToCamera) {
  const auto bounds = sectorBounds(disk);
  const auto height = static_cast<WideReal>(disk.getHeight());
  const auto placement = Matrix4<WideReal>(objectToCamera.forward());
  return {placedPoint(placement, {bounds.xMin, bounds.yMin, height}),
          placedPoint(placement, {bounds.xMax, bounds.yMin, height}),
          placedPoint(placement, {bounds.xMax, bounds.yMax, height}),
          placedPoint(placement, {bounds.xMin, bounds.yMax, height})};
}

// How a disk draws from a receiving point: nothing from on or behind its
// plane, which its object-space normal (0, 0, -1) faces away from, the side
// that planeSide determines exactly against three corners of its placed
// bounding rectangle; through that rectangle by solid angle, with rejection,
// nearer it than kDiskNearField times the radius of a full disk of its
// sector's area; by area beyond.
enum class DiskStrategy { none, rectangle, area };

// Whether p lies strictly in front of the plane of the placed bounding
// rectangle, the side its object-space normal (0, 0, -1) faces. The corners
// wind counter-clockwise about object +z, so planeSide returns -1 for that
// side under a placement of positive determinant and 1 under a mirrored one.
bool inFrontOfPlacedRectangle(GMANRayDisk const& disk, InvertibleMatrix const& objectToCamera, GMANPoint const& p) {
  const auto corners = rectangleCorners(disk, objectToCamera);
  const auto front = objectToCamera.determinant() > 0.0 ? -1 : 1;
  return planeSide(corners[0], corners[1], corners[2], widePoint(p)) == front;
}

// The single decision that both sample() and lightSolidAnglePdf() use, so
// both give the same density at the same p.
DiskStrategy diskStrategy(GMANRayDisk const& disk, InvertibleMatrix const& objectToCamera, GMANPoint const& p) {
  if (!inFrontOfPlacedRectangle(disk, objectToCamera, p)) {
    return DiskStrategy::none;
  }
  const auto q = objectPoint(objectToCamera, p);
  const auto height = static_cast<WideReal>(disk.getHeight());
  const auto bounds = sectorBounds(disk);
  const auto dx = q.getX() - std::clamp(q.getX(), bounds.xMin, bounds.xMax);
  const auto dy = q.getY() - std::clamp(q.getY(), bounds.yMin, bounds.yMax);
  const auto distance = gman::magnitude(WideVector(dx, dy, q.getZ() - height));
  const auto equivalentRadius =
      static_cast<WideReal>(disk.getRadius()) * std::sqrt(clampedDegrees(disk.getThetaMax()) / 360.0);
  if (distance < kDiskNearField * equivalentRadius) {
    return DiskStrategy::rectangle;
  }
  return DiskStrategy::area;
}

// The solid angle from p of the rectangle's triangle t, (c0, c1, c2) or (c0,
// c2, c3); 0 unless finite and positive, empty where triangleSolidAngle is.
std::optional<WideReal> rectangleTriangleSolidAngle(std::array<WideVector, 4> const& corners, WideVector const& p,
                                                    std::size_t t) {
  return triangleSolidAngle(p, corners[0], corners[t + 1], corners[t + 2]);
}

// The sum of the rectangle's two triangles' solid angles from p; empty where
// either is.
std::optional<WideReal> rectangleSolidAngle(std::array<WideVector, 4> const& corners, WideVector const& p) {
  const auto first = rectangleTriangleSolidAngle(corners, p, 0);
  const auto second = rectangleTriangleSolidAngle(corners, p, 1);
  if (!first || !second) {
    return std::nullopt;
  }
  return *first + *second;
}

// The angle of the object-space point (x, y) about z from the +x axis, in
// [0, 2 pi), as GMANDisk::samplePoint and GMANSphere::samplePoint sweep it.
WideReal turnAngle(WideReal x, WideReal y) {
  const auto angle = std::atan2(y, x);
  if (angle < 0.0) {
    return angle + 2.0 * std::numbers::pi_v<WideReal>;
  }
  return angle;
}

// Whether the object-space point (x, y) lies within thetamax of the +x axis
// about z.
bool withinThetaMax(RtFloat thetamax, WideReal x, WideReal y) {
  return turnAngle(x, y) <= turnRadians(clampedDegrees(thetamax));
}

// Whether the object-space point (x, y) of the disk's plane lies within its
// radius and thetamax, measured as GMANDisk::samplePoint measures them.
bool inSector(GMANRayDisk const& disk, WideReal x, WideReal y) {
  if (!(std::sqrt(x * x + y * y) <= static_cast<WideReal>(disk.getRadius()))) {
    return false;
  }
  return withinThetaMax(disk.getThetaMax(), x, y);
}

// A point drawn uniformly in the solid angle the disk's bounding rectangle
// subtends from p, its two triangles selected by u1 in proportion to their
// solid angles as a mesh's are, kept when it maps back inside the sector.
// The density is 1 / the rectangle's solid angle. Empty for a rejected or
// non-finite draw.
std::optional<SolidAngleDraw> drawDiskBySolidAngle(GMANRayDisk const& disk, InvertibleMatrix const& objectToCamera,
                                                   WideVector const& p, WideReal u1, WideReal u2) {
  const auto corners = rectangleCorners(disk, objectToCamera);
  const auto total = rectangleSolidAngle(corners, p);
  if (!total || !std::isfinite(*total) || !(*total > 0.0)) {
    return std::nullopt;
  }
  const auto triangleAt = [&corners, &p](std::size_t t) {
    return rectangleTriangleSolidAngle(corners, p, t).value_or(0.0);
  };
  const auto pick = pickByWeight(2, *total, u1, triangleAt);
  if (!pick) {
    return std::nullopt;
  }
  const auto point =
      pointInSphericalTriangle(p, corners[0], corners[pick->index + 1], corners[pick->index + 2], pick->fraction, u2);
  if (!point) {
    return std::nullopt;
  }
  const auto alongX = corners[1] - corners[0];
  const auto alongY = corners[3] - corners[0];
  const auto offset = *point - corners[0];
  const auto xx = alongX.dot(alongX);
  const auto xy = alongX.dot(alongY);
  const auto yy = alongY.dot(alongY);
  const auto determinant = xx * yy - xy * xy;
  const auto s = (yy * offset.dot(alongX) - xy * offset.dot(alongY)) / determinant;
  const auto t = (xx * offset.dot(alongY) - xy * offset.dot(alongX)) / determinant;
  const auto bounds = sectorBounds(disk);
  if (!inSector(disk, bounds.xMin + s * (bounds.xMax - bounds.xMin), bounds.yMin + t * (bounds.yMax - bounds.yMin))) {
    return std::nullopt;
  }
  auto normal = gman::transformNormal(objectToCamera, GMANVector(0.0f, 0.0f, -1.0f));
  normal = gman::normalized(normal).value_or(normal);
  return SolidAngleDraw{*point, normal, 1.0 / *total};
}

// Whether sphere is its whole surface rather than a zone of it.
bool fullSphere(GMANRaySphere const& sphere) {
  const auto radius = sphere.getRadius();
  return sphere.getZMin() <= -radius && sphere.getZMax() >= radius && sphere.getThetaMax() >= 360.0f;
}

// How a sphere draws from a receiving point: nothing from on or inside it;
// in the cone its full sphere subtends, a full sphere at every distance and
// a zone nearer the full sphere than kZoneNearField times its radius; by area
// beyond.
enum class SphereStrategy { none, cone, area };

// The single decision that both sample() and lightSolidAnglePdf() use, so
// both give the same density at the same p.
SphereStrategy sphereStrategy(GMANRaySphere const& sphere, InvertibleMatrix const& objectToCamera, GMANPoint const& p) {
  const auto radius = static_cast<WideReal>(sphere.getRadius());
  const auto distance = gman::magnitude(objectPoint(objectToCamera, p));
  if (!(distance > radius)) {
    return SphereStrategy::none;
  }
  if (fullSphere(sphere) || distance - radius < kZoneNearField * radius) {
    return SphereStrategy::cone;
  }
  return SphereStrategy::area;
}

// The cone of directions from an object-space point q outside a sphere of
// radius about the origin that meet it: the unit direction from the centre
// toward q, q's distance, 1 - cos theta_max computed as sin^2 / (1 + cos) and
// the cone's solid angle 2 pi (1 - cos theta_max).
struct SphereCone {
  WideVector outward;
  WideReal distance;
  WideReal oneMinusCos;
  WideReal solidAngle;
};

// Empty when q is the centre, where it has no unit direction.
std::optional<SphereCone> sphereCone(WideVector const& q, WideReal radius) {
  const auto heading = headingOf(q);
  if (!heading) {
    return std::nullopt;
  }
  auto cone = SphereCone();
  cone.outward = heading->direction;
  cone.distance = heading->length;
  const auto sinSquared = (radius / cone.distance) * (radius / cone.distance);
  const auto cosMax = std::sqrt((cone.distance - radius) * (cone.distance + radius)) / cone.distance;
  cone.oneMinusCos = sinSquared / (1.0 + cosMax);
  cone.solidAngle = 2.0 * std::numbers::pi_v<WideReal> * cone.oneMinusCos;
  return cone;
}

// |L w|^3 / |det L|, L the linear part of objectToCamera and w an
// object-space unit direction: the reciprocal of the solid-angle Jacobian of
// w -> L w / |L w|, 1 for a rigid or uniformly scaled placement.
WideReal directionDensityScale(InvertibleMatrix const& objectToCamera, WideVector const& w) {
  auto linear = Matrix4<WideReal>(objectToCamera.forward());
  const auto direction = Vector4<WideReal>(w.getX(), w.getY(), w.getZ(), 0.0) * linear;
  const auto placed = gman::magnitude(WideVector(direction));
  return placed * placed * placed / std::fabs(objectToCamera.determinant());
}

// The camera-space density of a direction from the object-space point q
// toward the object-space point on the sphere, drawn uniformly in cone; empty
// where that direction has no unit vector.
std::optional<WideReal> coneDensity(InvertibleMatrix const& objectToCamera, SphereCone const& cone, WideVector const& q,
                                    WideVector const& onSphere) {
  const auto direction = gman::normalized(onSphere - q);
  if (!direction) {
    return std::nullopt;
  }
  return directionDensityScale(objectToCamera, *direction) / cone.solidAngle;
}

// The point where a direction drawn uniformly in cone first meets the sphere:
// cos theta = 1 - u1 (1 - cos theta_max) off the axis toward the centre and
// phi = 2 pi u2 about it. The point is placed through its angle alpha at the
// centre, cos alpha = (d sin^2 theta + cos theta sqrt(r^2 - d^2 sin^2
// theta)) / r, rather than by intersecting the ray, so a draw at the cone's
// rim lands on the sphere.
WideVector conePoint(SphereCone const& cone, WideReal radius, WideReal u1, WideReal u2) {
  const auto oneMinusCosTheta = u1 * cone.oneMinusCos;
  const auto cosTheta = 1.0 - oneMinusCosTheta;
  const auto sinSquared = oneMinusCosTheta * (2.0 - oneMinusCosTheta);
  const auto reach = std::sqrt(GMANMax(radius * radius - cone.distance * cone.distance * sinSquared, WideReal{0.0}));
  const auto cosAlpha = std::clamp((cone.distance * sinSquared + cosTheta * reach) / radius, -1.0, 1.0);
  const auto sinAlpha = std::sqrt((1.0 - cosAlpha) * (1.0 + cosAlpha));
  auto const& e = cone.outward;
  const auto sign = std::copysign(1.0, e.getZ());
  const auto a = -1.0 / (sign + e.getZ());
  const auto b = e.getX() * e.getY() * a;
  const auto tangent = WideVector(1.0 + sign * e.getX() * e.getX() * a, sign * b, -sign * e.getX());
  const auto bitangent = WideVector(b, sign + e.getY() * e.getY() * a, -e.getY());
  const auto phi = 2.0 * std::numbers::pi_v<WideReal> * u2;
  const auto around = tangent * std::cos(phi) + bitangent * std::sin(phi);
  return (e * cosAlpha + around * sinAlpha) * radius;
}

// Whether the object-space point lies in the sphere's zone, z within [zmin,
// zmax] and its angle within thetamax, measured as GMANSphere::samplePoint
// measures them.
bool inZone(GMANRaySphere const& sphere, WideVector const& point) {
  if (!(point.getZ() >= static_cast<WideReal>(sphere.getZMin()) &&
        point.getZ() <= static_cast<WideReal>(sphere.getZMax()))) {
    return false;
  }
  return withinThetaMax(sphere.getThetaMax(), point.getX(), point.getY());
}

// A point drawn uniformly in the cone of directions from p that meet
// sphere's full sphere, kept when it lies in a zone's bounds. The density is
// |L w|^3 / (|det L| * the cone's solid angle). Empty for a rejected or
// non-finite draw.
std::optional<SolidAngleDraw> drawSphereByCone(GMANRaySphere const& sphere, InvertibleMatrix const& objectToCamera,
                                               GMANPoint const& p, WideReal u1, WideReal u2) {
  const auto radius = static_cast<WideReal>(sphere.getRadius());
  const auto q = objectPoint(objectToCamera, p);
  const auto cone = sphereCone(q, radius);
  if (!cone) {
    return std::nullopt;
  }
  const auto onSphere = conePoint(*cone, radius, u1, u2);
  if (!finiteVector(onSphere) || (!fullSphere(sphere) && !inZone(sphere, onSphere))) {
    return std::nullopt;
  }
  const auto density = coneDensity(objectToCamera, *cone, q, onSphere);
  if (!density) {
    return std::nullopt;
  }
  auto normal = gman::transformNormal(objectToCamera, GMANVector(onSphere / radius));
  normal = gman::normalized(normal).value_or(normal);
  return SolidAngleDraw{placedPoint(Matrix4<WideReal>(objectToCamera.forward()), onSphere), normal, *density};
}

// The placed centre (camera space) and bounding radius of shape: the centre
// and radius of a sphere, or the point of a disk at its height and radius,
// each placed by the object-to-camera transform of shape; the centre of the
// bounding box of a polygon mesh and half its diagonal. False, with centre
// and radius unchanged, for a singular placement and for a shape of any other
// type.
bool emittingShapeCentreAndRadius(GMANRayPrimitive const& shape, GMANPoint& centre, RtFloat& radius) {
  return std::visit(Overloaded{[&centre, &radius](GMANRaySphere const* sphere) {
                                 auto const& objectToCamera = sphere->getObjectToCamera();
                                 if (!objectToCamera) {
                                   return false;
                                 }
                                 radius = sphere->getRadius();
                                 centre = gman::transformPoint(*objectToCamera, GMANPoint(0.0f, 0.0f, 0.0f));
                                 return true;
                               },
                               [&centre, &radius](GMANRayDisk const* disk) {
                                 auto const& objectToCamera = disk->getObjectToCamera();
                                 if (!objectToCamera) {
                                   return false;
                                 }
                                 radius = disk->getRadius();
                                 centre =
                                     gman::transformPoint(*objectToCamera, GMANPoint(0.0f, 0.0f, disk->getHeight()));
                                 return true;
                               },
                               [&centre, &radius](GMANRayPolygonMesh const* mesh) {
                                 meshCentreAndRadius(*mesh, centre, radius);
                                 return true;
                               },
                               [](std::monostate) { return false; }},
                    classifyEmittingShape(shape));
}

// The camera-space area that emitters() needs for power. It is exact for a
// disk, whose area Jacobian is constant over its plane and so needs no
// sampled point, evaluated from its fixed (0, 0, -1) normal. It is an
// estimate for a sphere, whose Jacobian varies pointwise, via |det L|^(2/3),
// the area factor that a uniform scale of that same determinant would give,
// exact under a rigid or uniformly scaled placement. A shape of any type but
// GMANRayDisk gets the estimate.
RtFloat emittingShapeCameraArea(GMANRayPrimitive const& shape, InvertibleMatrix const& objectToCamera,
                                RtFloat objectArea) {
  return std::visit(Overloaded{[&objectToCamera, objectArea](GMANRayDisk const*) {
                                 const auto diskNormal = GMANVector(0.0f, 0.0f, -1.0f);
                                 return objectArea * areaJacobian(objectToCamera, diskNormal);
                               },
                               [&objectToCamera, objectArea](auto) {
                                 const auto linearDet = std::fabs(objectToCamera.determinant());
                                 return static_cast<RtFloat>(objectArea *
                                                             std::pow(linearDet, kAreaDeterminantExponent));
                               }},
                    classifyEmittingShape(shape));
}

// One draw on an area emitter's shape, placed into camera space: sample(),
// samplePoint() and the callers of drawEmitterPoint all need the same point,
// normal, area and area Jacobian from the same draw.
struct EmitterDraw {
  GMANPoint point;
  GMANVector normal;
  RtFloat area;
  RtFloat jacobian;
};

// The point of triangle (a, b, c) that the square-root warp of (u1, u2) gives,
// uniform by area: barycentric weights (1 - sqrt(u1), u2 sqrt(u1), sqrt(u1) (1 - u2)).
GMANPoint pointInTriangle(GMANPoint const& a, GMANPoint const& b, GMANPoint const& c, WideReal u1, WideReal u2) {
  const auto root = std::sqrt(u1);
  const auto weightA = 1.0 - root;
  const auto weightB = u2 * root;
  const auto weightC = root * (1.0 - u2);
  return GMANPoint(static_cast<RtFloat>(weightA * a.getX() + weightB * b.getX() + weightC * c.getX()),
                   static_cast<RtFloat>(weightA * a.getY() + weightB * b.getY() + weightC * c.getY()),
                   static_cast<RtFloat>(weightA * a.getZ() + weightB * b.getZ() + weightC * c.getZ()));
}

// A point drawn uniformly by area over mesh, with its face's plane normal, the
// mesh's total area and area Jacobian 1; empty for a mesh with no area.
std::optional<EmitterDraw> drawMeshPoint(GMANRayPolygonMesh const& mesh, RtFloat u1, RtFloat u2) {
  const auto total = meshArea(mesh);
  if (!std::isfinite(total) || !(total > 0.0)) {
    return std::nullopt;
  }
  const auto faceAreaAt = [&mesh](std::size_t f) { return faceArea(mesh.getFace(f)); };
  const auto facePick = pickByWeight(mesh.getFaceCount(), total, u1, faceAreaAt);
  if (!facePick) {
    return std::nullopt;
  }
  auto const& face = mesh.getFace(facePick->index);
  const auto fanAreaAt = [&face](std::size_t t) { return fanTriangleArea(face, t + 1); };
  auto const& loop = face.getOuterLoop();
  const auto trianglePick = pickByWeight(loop.size() - 2, faceArea(face), facePick->fraction, fanAreaAt);
  if (!trianglePick) {
    return std::nullopt;
  }

  auto draw = EmitterDraw();
  draw.point = pointInTriangle(loop[0], loop[trianglePick->index + 1], loop[trianglePick->index + 2],
                               trianglePick->fraction, u2);
  draw.normal = face.getPlaneNormal();
  draw.area = static_cast<RtFloat>(total);
  draw.jacobian = (RtFloat)1.0;
  return draw;
}

// Empty for an emitter whose shape's placement is singular, or whose polygon
// mesh has no area.
std::optional<EmitterDraw> drawEmitterPoint(Emitter const& emitter, RtFloat u1, RtFloat u2) {
  const auto kind = classifyEmittingShape(*emitter.shape);
  if (auto const* mesh = std::get_if<GMANRayPolygonMesh const*>(&kind)) {
    return drawMeshPoint(**mesh, u1, u2);
  }
  auto const& placement = emittingShapeObjectToCamera(*emitter.shape);
  if (!placement) {
    return std::nullopt;
  }
  auto const& objectToCamera = *placement;

  auto objectNormal = GMANVector();
  const auto objectPoint = emittingShapeSamplePoint(*emitter.shape, u1, u2, objectNormal);

  auto draw = EmitterDraw();
  placeEmitterPoint(objectToCamera, objectPoint, objectNormal, draw.point, draw.normal);
  emittingShapeArea(*emitter.shape, draw.area);
  draw.jacobian = areaJacobian(objectToCamera, objectNormal);
  return draw;
}

// The largest absolute coordinate of a.
RtFloat largestCoordinate(GMANPoint const& a) {
  return GMANMax(std::fabs(a.getX()), std::fabs(a.getY()), std::fabs(a.getZ()));
}

// The end point of an area draw's shadow walk: drawPoint displaced along
// drawNormal to the side that faces p, by the clearance of the largest
// absolute coordinate among p, drawPoint and emitter's shape. The rounding
// error of a walk grows with the largest coordinate it touches, so a distance
// keyed on the emitter alone leaves the end point inside that error from a
// distant p. toP is the unit direction from drawPoint to p.
GMANPoint clearedShadowTarget(Emitter const& emitter, GMANPoint const& p, GMANPoint const& drawPoint,
                              GMANVector const& drawNormal, GMANVector const& toP) {
  const auto magnitude = GMANMax(largestCoordinate(p), largestCoordinate(drawPoint), emitter.shape->getMagnitude());
  const auto clearance = gman::selfShadowClearance(magnitude);
  const auto offset = (drawNormal.dot(toP) < (RtFloat)0.0) ? -clearance : clearance;
  return GMANPoint(drawPoint.getX() + drawNormal.getX() * offset, drawPoint.getY() + drawNormal.getY() * offset,
                   drawPoint.getZ() + drawNormal.getZ() * offset);
}

// The draw that sample() returns when it places nothing: every field zero, Cl
// black and pdf 0.
EmitterSample zeroSample() {
  auto result = EmitterSample();
  result.wi = GMANVector(0.0f, 0.0f, 0.0f);
  result.distance = 0.0f;
  result.shadowTarget = GMANPoint(0.0f, 0.0f, 0.0f);
  result.Cl = GMANColor(0.0f, 0.0f, 0.0f);
  result.pdf = 0.0f;
  result.isDelta = false;
  return result;
}

// The sample a solid-angle draw makes from p: the direction and distance to
// the drawn point, emitter's radiance, which the draw's emitting side sends
// toward p, the draw's density and the shadow walk's end point off the
// emitter's surface. zeroSample() when any of them is not finite or the drawn
// point is p, where it has no direction.
EmitterSample solidAngleSample(Emitter const& emitter, GMANPoint const& p, SolidAngleDraw const& draw) {
  const auto heading = headingOf(draw.point - widePoint(p));
  if (!heading) {
    return zeroSample();
  }
  const auto wi = GMANVector(heading->direction);
  const auto floatDistance = static_cast<RtFloat>(heading->length);
  const auto pdf = static_cast<RtFloat>(draw.pdf);
  if (!std::isfinite(floatDistance) || !(floatDistance > 0.0f) || !std::isfinite(pdf) || !(pdf > 0.0f) ||
      !std::isfinite(wi.getX()) || !std::isfinite(wi.getY()) || !std::isfinite(wi.getZ())) {
    return zeroSample();
  }
  auto result = zeroSample();
  result.wi = wi;
  result.distance = floatDistance;
  result.Cl = emitter.light->getCl();
  result.pdf = pdf;
  result.shadowTarget = clearedShadowTarget(emitter, p, toPoint(draw.point), draw.normal, -wi);
  return result;
}

// Draws a point on emitter's shape uniformly by area, places it and reports
// the solid-angle pdf that the area-to-solid-angle Jacobian gives, with Cl
// black on the non-emitting side of the emitter. zeroSample() for a singular
// placement or a polygon mesh with no area.
EmitterSample sampleByArea(Emitter const& emitter, GMANPoint const& p, RtFloat u1, RtFloat u2) {
  auto result = zeroSample();

  const auto drawn = drawEmitterPoint(emitter, u1, u2);
  if (!drawn) {
    return result;
  }
  auto const& draw = *drawn;

  auto toEmitter = GMANVector(p, draw.point);
  const auto distance = gman::magnitude(toEmitter);
  toEmitter = gman::normalized(toEmitter).value_or(toEmitter);
  result.wi = toEmitter;
  result.distance = distance;

  const auto cosTheta = draw.normal.dot(-toEmitter);
  const auto black = GMANColor((RtFloat)0.0, (RtFloat)0.0, (RtFloat)0.0);

  // pdf uses abs(cosTheta) of the area-to-solid-angle Jacobian, and is 0 only
  // where that Jacobian is singular. Cl is black separately, on the far side of
  // the emitter, since its emission is one-sided.
  if (cosTheta == 0.0f || !(distance > 0.0f)) {
    return result;
  }
  result.pdf = (distance * distance) / (draw.area * draw.jacobian * std::fabs(cosTheta));
  if (cosTheta > 0.0f) {
    result.Cl = emitter.light->getCl();
  } else {
    result.Cl = black;
  }

  result.shadowTarget = clearedShadowTarget(emitter, p, draw.point, draw.normal, -toEmitter);
  return result;
}

// sample() for a disk, by the strategy that diskStrategy selects at p.
EmitterSample sampleDisk(Emitter const& emitter, GMANRayDisk const& disk, GMANPoint const& p, RtFloat u1, RtFloat u2) {
  auto const& placement = disk.getObjectToCamera();
  if (!placement) {
    return zeroSample();
  }
  const auto strategy = diskStrategy(disk, *placement, p);
  if (strategy == DiskStrategy::none) {
    return zeroSample();
  }
  if (strategy == DiskStrategy::area) {
    return sampleByArea(emitter, p, u1, u2);
  }
  const auto drawn = drawDiskBySolidAngle(disk, *placement, widePoint(p), u1, u2);
  if (!drawn) {
    return zeroSample();
  }
  return solidAngleSample(emitter, p, *drawn);
}

// sample() for a sphere, by the strategy that sphereStrategy selects at p.
EmitterSample sampleSphere(Emitter const& emitter, GMANRaySphere const& sphere, GMANPoint const& p, RtFloat u1,
                           RtFloat u2) {
  auto const& placement = sphere.getObjectToCamera();
  if (!placement) {
    return zeroSample();
  }
  const auto strategy = sphereStrategy(sphere, *placement, p);
  if (strategy == SphereStrategy::none) {
    return zeroSample();
  }
  if (strategy == SphereStrategy::area) {
    return sampleByArea(emitter, p, u1, u2);
  }
  const auto drawn = drawSphereByCone(sphere, *placement, p, u1, u2);
  if (!drawn) {
    return zeroSample();
  }
  return solidAngleSample(emitter, p, *drawn);
}

// The area branch of sample(): a polygon mesh draws uniformly in the solid
// angle its emitting sides subtend from p, a disk by diskStrategy and a
// sphere by sphereStrategy.
EmitterSample sampleArea(Emitter const& emitter, GMANPoint const& p, RtFloat u1, RtFloat u2) {
  return std::visit(
      Overloaded{
          [&emitter, &p, u1, u2](GMANRaySphere const* sphere) { return sampleSphere(emitter, *sphere, p, u1, u2); },
          [&emitter, &p, u1, u2](GMANRayDisk const* disk) { return sampleDisk(emitter, *disk, p, u1, u2); },
          [&emitter, &p, u1, u2](GMANRayPolygonMesh const* mesh) {
            const auto drawn = drawMeshBySolidAngle(*mesh, widePoint(p), u1, u2);
            if (!drawn) {
              return zeroSample();
            }
            return solidAngleSample(emitter, p, *drawn);
          },
          [&emitter, &p, u1, u2](std::monostate) { return sampleByArea(emitter, p, u1, u2); }},
      classifyEmittingShape(*emitter.shape));
}

// lightSolidAnglePdf() for a hit distance away from p at cosTheta to
// hitNormal, on emitter's shape drawn uniformly by area: d^2 / (A J cos);
// 0 for a singular placement.
RtFloat areaPdf(Emitter const& emitter, GMANNormal const& hitNormal, RtFloat distance, RtFloat cosTheta) {
  auto const& placement = emittingShapeObjectToCamera(*emitter.shape);
  if (!placement) {
    return 0.0f;
  }
  auto const& objectToCamera = *placement;

  auto area = RtFloat{0.0f};
  emittingShapeArea(*emitter.shape, area);

  // The object-space normal of hitPoint, recovered by the inverse of the
  // object-to-camera map that placeEmitterPoint applies to a freshly drawn
  // one. It is exact for a point that a real draw or a real ray hit placed,
  // which hitPoint always is.
  auto objectNormal = gman::transformNormal(objectToCamera.inverse(), hitNormal);
  objectNormal = gman::normalized(objectNormal).value_or(objectNormal);
  const auto jacobian = areaJacobian(objectToCamera, objectNormal);

  return (distance * distance) / (area * jacobian * cosTheta);
}

// lightSolidAnglePdf() for a disk, by the strategy that diskStrategy selects
// at p.
RtFloat diskPdf(Emitter const& emitter, GMANRayDisk const& disk, GMANPoint const& p, GMANNormal const& hitNormal,
                RtFloat distance, RtFloat cosTheta) {
  auto const& placement = disk.getObjectToCamera();
  if (!placement) {
    return 0.0f;
  }
  const auto strategy = diskStrategy(disk, *placement, p);
  if (strategy == DiskStrategy::none) {
    return 0.0f;
  }
  if (strategy == DiskStrategy::area) {
    return areaPdf(emitter, hitNormal, distance, cosTheta);
  }
  const auto solidAngle = rectangleSolidAngle(rectangleCorners(disk, *placement), widePoint(p));
  if (!solidAngle) {
    return 0.0f;
  }
  return positiveDensity(1.0 / *solidAngle);
}

// lightSolidAnglePdf() for a polygon mesh: the density of its draw by solid
// angle, 0 where the draw is empty.
RtFloat meshPdf(GMANRayPolygonMesh const& mesh, GMANPoint const& p) {
  const auto solidAngle = meshSolidAngle(mesh, widePoint(p));
  if (!solidAngle) {
    return 0.0f;
  }
  return positiveDensity(1.0 / *solidAngle);
}

// lightSolidAnglePdf() for a sphere, by the strategy that sphereStrategy
// selects at p.
RtFloat spherePdf(Emitter const& emitter, GMANRaySphere const& sphere, GMANPoint const& p, GMANPoint const& hitPoint,
                  GMANNormal const& hitNormal, RtFloat distance, RtFloat cosTheta) {
  auto const& placement = sphere.getObjectToCamera();
  if (!placement) {
    return 0.0f;
  }
  const auto strategy = sphereStrategy(sphere, *placement, p);
  if (strategy == SphereStrategy::none) {
    return 0.0f;
  }
  if (strategy == SphereStrategy::area) {
    return areaPdf(emitter, hitNormal, distance, cosTheta);
  }
  const auto q = objectPoint(*placement, p);
  const auto cone = sphereCone(q, static_cast<WideReal>(sphere.getRadius()));
  if (!cone) {
    return 0.0f;
  }
  const auto density = coneDensity(*placement, *cone, q, objectPoint(*placement, hitPoint));
  if (!density) {
    return 0.0f;
  }
  return positiveDensity(*density);
}

// The area branch of samplePoint(): draws a point on emitter's shape and
// places it, reporting Le undoubled (no pi scale) and pdf per unit area.
// Every field zero, Le black and pdf 0, for a singular placement or a polygon
// mesh with no area.
EmitterPoint samplePointArea(Emitter const& emitter, RtFloat u1, RtFloat u2) {
  auto result = EmitterPoint();
  result.point = GMANPoint(0.0f, 0.0f, 0.0f);
  result.normal = GMANNormal(0.0f, 0.0f, 0.0f);
  result.Le = GMANColor(0.0f, 0.0f, 0.0f);
  result.pdf = 0.0f;
  result.isDelta = false;

  const auto drawn = drawEmitterPoint(emitter, u1, u2);
  if (!drawn) {
    return result;
  }
  auto const& draw = *drawn;

  result.point = draw.point;
  result.normal = GMANNormal(draw.normal.getX(), draw.normal.getY(), draw.normal.getZ());
  result.Le = emitter.light->getCl();
  result.pdf = 1.0f / (draw.area * draw.jacobian);
  return result;
}

// pi * mean(Cl) * the shape's camera-space area; empty for an ineligible or
// unsupported shape.
std::optional<RtFloat> areaEmitterPower(GMANRayPrimitive const& shape, GMANLight const& light) {
  const auto radiance = meanChannel(light.getCl());
  return std::visit(Overloaded{[radiance](GMANRayPolygonMesh const* mesh) -> std::optional<RtFloat> {
                                 if (!meshEligible(*mesh)) {
                                   return std::nullopt;
                                 }
                                 return std::numbers::pi_v<RtFloat> * radiance * static_cast<RtFloat>(meshArea(*mesh));
                               },
                               [](std::monostate) -> std::optional<RtFloat> { return std::nullopt; },
                               [&shape, radiance](auto const*) -> std::optional<RtFloat> {
                                 auto area = RtFloat{0.0f};
                                 if (!emittingShapeArea(shape, area)) {
                                   return std::nullopt;
                                 }
                                 auto const& objectToCamera = emittingShapeObjectToCamera(shape);
                                 if (!objectToCamera) {
                                   return std::nullopt;
                                 }
                                 return std::numbers::pi_v<RtFloat> * radiance *
                                        emittingShapeCameraArea(shape, *objectToCamera, area);
                               }},
                    classifyEmittingShape(shape));
}

bool isDome(Emitter const& emitter) { return emitter.light->getType() == GMAN_LIGHT_DOME; }

EmitterSample sampleDome(Emitter const& emitter, RtFloat u1, RtFloat u2) {
  auto result = EmitterSample();
  result.wi = gman::uniformSphere(u1, u2);
  result.distance = RI_INFINITY;
  result.Cl = emitter.light->getCl();
  result.pdf = gman::uniformSpherePdf();
  result.isDelta = false;
  return result;
}

RtFloat domeChoiceWeight(Emitter const& emitter) {
  const auto irradiance = std::numbers::pi_v<RtFloat> * meanChannel(emitter.light->getCl());
  return (std::isfinite(irradiance) && irradiance > 0.0f) ? irradiance : 0.0f;
}

} // namespace

std::vector<Emitter> emitters(GMANWorld const& world, std::vector<GMANLight const*>* ambientLights) {
  auto result = std::vector<Emitter>();
  auto shapelessSeen = std::vector<GMANLight const*>();
  auto ambientSeen = std::vector<GMANLight const*>();
  auto ineligibleCount = std::size_t{0};

  for (auto const& primitive : world.ofType<GMANRayPrimitive>()) {
    auto const& appearance = primitive.getAppearance();

    for (auto const* light : appearance.lights) {
      if (light->getType() == GMAN_LIGHT_AMBIENT) {
        if (ambientLights != nullptr && std::find(ambientSeen.begin(), ambientSeen.end(), light) == ambientSeen.end()) {
          ambientSeen.push_back(light);
        }
        continue;
      }
      if (std::find(shapelessSeen.begin(), shapelessSeen.end(), light) == shapelessSeen.end()) {
        shapelessSeen.push_back(light);
        result.push_back({light, nullptr, (RtFloat)0.0});
      }
    }

    if (appearance.areaLight == nullptr) {
      continue;
    }
    const auto power = areaEmitterPower(primitive, *appearance.areaLight);
    if (!power) {
      ++ineligibleCount;
      continue;
    }
    result.push_back({appearance.areaLight, &primitive, *power});
  }

  if (ambientLights != nullptr) {
    *ambientLights = std::move(ambientSeen);
  }
  if (ineligibleCount != 0) {
    warning("gman::emitters: {} area-light primitive(s) are ineligible or unsupported; skipped.", ineligibleCount);
  }
  return result;
}

std::optional<std::size_t> emitterIndex(std::vector<Emitter> const& emitters, GMANRayPrimitive const* hitPrimitive) {
  if (hitPrimitive == nullptr) {
    return std::nullopt;
  }
  auto const* const hitShape = emittingShapeOf(hitPrimitive);
  for (auto j = std::size_t{0}; j < emitters.size(); ++j) {
    if (emitters[j].shape == hitShape) {
      return j;
    }
  }
  return std::nullopt;
}

EmitterSample sample(Emitter const& emitter, GMANPoint const& p, RtFloat u1, RtFloat u2) {
  if (emitter.shape != nullptr) {
    return sampleArea(emitter, p, u1, u2);
  }
  if (isDome(emitter)) {
    return sampleDome(emitter, u1, u2);
  }

  auto result = EmitterSample();
  auto l = GMANVector();
  auto cl = GMANColor();
  emitter.light->sample(p, l, cl);
  if (emitter.light->getType() == GMAN_LIGHT_DISTANT) {
    result.distance = RI_INFINITY;
  } else {
    result.distance = gman::magnitude(l);
  }
  l = gman::normalized(l).value_or(l);
  result.wi = l;
  result.Cl = GMANColor(cl.getRed() * std::numbers::pi_v<RtFloat>, cl.getGreen() * std::numbers::pi_v<RtFloat>,
                        cl.getBlue() * std::numbers::pi_v<RtFloat>);
  result.pdf = 1.0f;
  result.isDelta = true;
  return result;
}

RtFloat lightSolidAnglePdf(Emitter const& emitter, GMANPoint const& p, GMANPoint const& hitPoint,
                           GMANNormal const& hitNormal) {
  assert(emitter.shape != nullptr);

  auto toHit = GMANVector(p, hitPoint);
  const auto distance = gman::magnitude(toHit);
  if (!(distance > 0.0f)) {
    return 0.0f;
  }
  toHit = gman::normalized(toHit).value_or(toHit);

  const auto cosTheta = hitNormal.dot(-toHit);
  if (!(cosTheta > 0.0f)) {
    return 0.0f;
  }

  return std::visit(Overloaded{[&emitter, &p, &hitPoint, &hitNormal, distance, cosTheta](GMANRaySphere const* sphere) {
                                 return spherePdf(emitter, *sphere, p, hitPoint, hitNormal, distance, cosTheta);
                               },
                               [&emitter, &p, &hitNormal, distance, cosTheta](GMANRayDisk const* disk) {
                                 return diskPdf(emitter, *disk, p, hitNormal, distance, cosTheta);
                               },
                               [&p](GMANRayPolygonMesh const* mesh) { return meshPdf(*mesh, p); },
                               [&emitter, &hitNormal, distance, cosTheta](std::monostate) {
                                 return areaPdf(emitter, hitNormal, distance, cosTheta);
                               }},
                    classifyEmittingShape(*emitter.shape));
}

EmitterPoint samplePoint(Emitter const& emitter, RtFloat u1, RtFloat u2) {
  if (emitter.shape != nullptr) {
    return samplePointArea(emitter, u1, u2);
  }
  if (isDome(emitter)) {
    return EmitterPoint();
  }

  auto result = EmitterPoint();
  result.isDelta = true;
  result.Le = emitter.light->getCl();
  result.pdf = 1.0f;
  switch (emitter.light->getType()) {
  case GMAN_LIGHT_POINT:
  case GMAN_LIGHT_SPOT:
    result.point = emitter.light->getPosition();
    break;
  default:
    // A distant or ambient light has no position: point and normal stay
    // default-constructed, as no caller uses either for a delta emitter.
    break;
  }
  return result;
}

RtFloat lightChoiceWeight(Emitter const& emitter, GMANPoint const& p) {
  if (emitter.shape == nullptr) {
    if (isDome(emitter)) {
      return domeChoiceWeight(emitter);
    }
    const auto preview = sample(emitter, p, 0.5f, 0.5f);
    const auto mean = meanChannel(preview.Cl);
    return (std::isfinite(mean) && mean > 0.0f) ? mean : 0.0f;
  }

  auto centre = GMANPoint();
  auto radius = RtFloat{0.0f};
  if (!emittingShapeCentreAndRadius(*emitter.shape, centre, radius)) {
    return 0.0f;
  }
  const auto toCentre = GMANVector(p, centre);
  const auto dSquared = toCentre.dot(toCentre);
  const auto w = emitter.power / ((RtFloat)4.0 * GMANMax(dSquared, radius * radius));
  return (std::isfinite(w) && w > 0.0f) ? w : 0.0f;
}

} // namespace gman
