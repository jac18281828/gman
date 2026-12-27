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
#include <cmath>
#include <optional>

#include "gmanbbox.h"
#include "gmaninvertiblematrix.h"
#include "gmanmath.h"
#include "gmanmatrix4.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanprimitive.h"
#include "gmanprimitives.h"
#include "gmanray.h"
#include "gmanraybbox.h"
#include "gmanrayfinitehit.h"
#include "gmanrayhyperboloid.h"
#include "gmanrayquadratic.h"
#include "gmanraysweep.h"
#include "gmanreal.h"
#include "gmantransform.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

// GMANHyperboloid::getLocation sweeps the segment point1..point2 by v,
// r(v) == dist(P(v), axis), phi(v) == atan2(P(v).y, P(v).x); r(v)^2 is
// quadratic in v (P0sq + 2*Pdot*v + Dsq*v^2, expanding
// P(v) == point1 + v*(point2 - point1)). annulusHit and spanningHit read
// these in double: a merely tiny dxSeg or dySeg would otherwise underflow
// dSq's float square to 0 while pDot survives, and annulusHit's
// linear-case fallback would return a spurious root.
struct Sweep {
  double p1x, p1y, p1z;
  double p2x, p2y, p2z;
  double dxSeg, dySeg, dzSeg;
  double p0sq, pDot, dSq;
  gman::Real thetamaxRad;
};

Sweep sweepOf(GMANPoint const& point1, GMANPoint const& point2, gman::Real thetamax) {
  auto sweep = Sweep();
  sweep.p1x = (double)point1.getX();
  sweep.p1y = (double)point1.getY();
  sweep.p1z = (double)point1.getZ();
  sweep.p2x = (double)point2.getX();
  sweep.p2y = (double)point2.getY();
  sweep.p2z = (double)point2.getZ();

  sweep.dxSeg = sweep.p2x - sweep.p1x;
  sweep.dySeg = sweep.p2y - sweep.p1y;
  sweep.dzSeg = sweep.p2z - sweep.p1z;

  sweep.p0sq = sweep.p1x * sweep.p1x + sweep.p1y * sweep.p1y;
  sweep.pDot = sweep.p1x * sweep.dxSeg + sweep.p1y * sweep.dySeg;
  sweep.dSq = sweep.dxSeg * sweep.dxSeg + sweep.dySeg * sweep.dySeg;

  sweep.thetamaxRad = GMANRadians(thetamax);
  return sweep;
}

// theta is measured from the segment's own azimuth phi(v) at this v, not
// from the x-axis: GMANHyperboloid::getLocation adds theta to phi(v), so
// recovering it any other way would not round trip. In annulusHit, phi(v)
// itself moves with v, since a flat sweep traces a spiral sector.
std::optional<gman::SweepPosition<gman::Real>> wedgePosition(Sweep const& sweep, double v, double px, double py) {
  const auto xv = (gman::Real)(sweep.p1x + v * sweep.dxSeg);
  const auto yv = (gman::Real)(sweep.p1y + v * sweep.dySeg);
  const auto phi = GMANAtan(yv, xv);
  const auto pointPhi = GMANAtan((gman::Real)py, (gman::Real)px);
  return gman::sweepPosition(pointPhi - phi, sweep.thetamaxRad);
}

// Every surface point satisfies x^2+y^2+z^2 <= r^2 + max(point1.z^2,
// point2.z^2), r the greater of the two control points' own radii --
// gmanraybbox.h's revolutionBBox's own r, z0, z1 (the constructor's own
// bbox uses this same r).
double boundingRadius(Sweep const& sweep) {
  const auto r0 = std::sqrt(sweep.p1x * sweep.p1x + sweep.p1y * sweep.p1y);
  const auto r1 = std::sqrt(sweep.p2x * sweep.p2x + sweep.p2y * sweep.p2y);
  return std::sqrt(std::max(r0, r1) * std::max(r0, r1) + std::max(sweep.p1z * sweep.p1z, sweep.p2z * sweep.p2z));
}

void spanningCoefficients(Sweep const& sweep, gman::ShiftedRay const& shifted, double& a, double& b, double& c) {
  const auto v0 = (shifted.oz - sweep.p1z) / sweep.dzSeg;
  const auto vSlope = shifted.dz / sweep.dzSeg;

  const auto r2c = sweep.p0sq + 2.0 * sweep.pDot * v0 + sweep.dSq * v0 * v0;
  const auto r2b = 2.0 * vSlope * (sweep.pDot + sweep.dSq * v0);
  const auto r2a = sweep.dSq * vSlope * vSlope;

  a = shifted.dx * shifted.dx + shifted.dy * shifted.dy - r2a;
  b = 2.0 * (shifted.dx * shifted.ox + shifted.dy * shifted.oy) - r2b;
  c = shifted.ox * shifted.ox + shifted.oy * shifted.oy - r2c;
}

struct SweepHit {
  gman::Real t;
  GMANPoint point;
  GMANVector objNormal;
  gman::SweepPosition<gman::Real> swept;
  double v;
  double px, py;
};

void sweepTangents(Sweep const& sweep, SweepHit const& found, GMANVector& dPdu, GMANVector& dPdv) {
  const auto xv = (gman::Real)(sweep.p1x + found.v * sweep.dxSeg);
  const auto yv = (gman::Real)(sweep.p1y + found.v * sweep.dySeg);
  const auto pointOnAxis = (gman::Real)found.px == 0.0 && (gman::Real)found.py == 0.0;
  const auto segmentOnAxis = xv == 0.0 && yv == 0.0;
  if (pointOnAxis || segmentOnAxis)
    return;

  const auto cosTheta = std::cos((double)found.swept.theta);
  const auto sinTheta = std::sin((double)found.swept.theta);
  const auto alongU = (double)sweep.thetamaxRad;
  dPdu = GMANVector((gman::Real)(-alongU * found.py), (gman::Real)(alongU * found.px), 0.0);
  dPdv = GMANVector((gman::Real)(cosTheta * sweep.dxSeg - sinTheta * sweep.dySeg),
                    (gman::Real)(sinTheta * sweep.dxSeg + cosTheta * sweep.dySeg), (gman::Real)sweep.dzSeg);
}

// A segment with point1.z == point2.z sweeps a flat annulus: z is
// constant across it, so it carries no information about v, unlike
// spanningHit below, which divides by dzSeg. v instead comes from the
// plane hit's own radius, and the wedge is a spiral sector since phi(v)
// varies with v.
bool annulusHit(Sweep const& sweep, GMANPoint const& objOrigin, GMANVector const& objDirection, GMANRay const& ray,
                gman::InvertibleMatrix const& placement, SweepHit& found) {
  const auto dzPlane = static_cast<double>(objDirection.getZ());
  // A plane solve has no discriminant to cancel, so it runs in double
  // from the unshifted origin: no bounding-sphere shift applies here.
  const auto tLocal = (sweep.p1z - (double)objOrigin.getZ()) / dzPlane;
  const auto t = (gman::Real)tLocal;
  if (!(ray.getTMin() <= t && t <= ray.getTMax()))
    return false;

  const auto x = (double)objOrigin.getX() + (double)objDirection.getX() * tLocal;
  const auto y = (double)objOrigin.getY() + (double)objDirection.getY() * tLocal;

  // r(v)^2 == x*x + y*y at the plane hit: dSq*v^2 + 2*pDot*v +
  // (p0sq - x*x - y*y) == 0, solved in double. point1 == point2 forces
  // dSq == pDot == 0.0, so gman::solveRayQuadratic's own a == 0.0
  // contract already returns zero roots for that degeneracy.
  auto vRoot0 = 0.0;
  auto vRoot1 = 0.0;
  const auto numVRoots =
      gman::solveRayQuadratic(sweep.dSq, 2.0 * sweep.pDot, sweep.p0sq - x * x - y * y, vRoot0, vRoot1);

  double const vRoots[2] = {vRoot0, vRoot1};
  for (auto i = 0; i < numVRoots; ++i) {
    const auto v = vRoots[i];
    // Rejects NaN: NaN fails every comparison.
    if (!(v >= 0.0 && v <= 1.0))
      continue;

    const auto swept = wedgePosition(sweep, v, x, y);
    if (!swept)
      continue;

    // The fold, pDot + dSq*v == 0, is measure-zero: the formula and getNormal both vanish there in exact arithmetic.
    const auto objNormal = GMANVector(0.0, 0.0, (gman::Real)(-(sweep.pDot + sweep.dSq * v)));

    const auto objPoint = GMANPoint((gman::Real)x, (gman::Real)y, (gman::Real)sweep.p1z);

    found.t = t;
    found.point = gman::transformPoint(placement, objPoint);
    found.objNormal = objNormal;
    found.swept = *swept;
    found.v = v;
    found.px = x;
    found.py = y;
    return true;
  }

  return false;
}

// z spans the segment here, so v == (z - point1.z) / dzSeg is affine in
// z and so in t; x(t)^2 + y(t)^2 - r(v(t))^2 is then an ordinary
// quadratic in t.
bool spanningHit(Sweep const& sweep, GMANPoint const& objOrigin, GMANVector const& objDirection, GMANRay const& ray,
                 gman::InvertibleMatrix const& placement, SweepHit& found) {
  auto shifted = gman::ShiftedRay();
  if (!gman::shiftIntoBoundingSphere(objOrigin, objDirection, boundingRadius(sweep), shifted))
    return false;

  auto a = 0.0;
  auto b = 0.0;
  auto c = 0.0;
  spanningCoefficients(sweep, shifted, a, b, c);

  // a vanishes for a ray parallel to a ruling of the hyperboloid.
  // gman::solveRayQuadratic's own comment covers the linear case and why a
  // near-degenerate a needs no case of its own.
  auto t0 = 0.0;
  auto t1 = 0.0;
  const auto numRoots = gman::solveRayQuadratic(a, b, c, t0, t1);
  if (numRoots == 0)
    return false;
  double const roots[2] = {t0, t1};

  for (auto i = 0; i < numRoots; ++i) {
    const auto tLocal = roots[i];
    const auto root = gman::shiftedRootPoint(shifted, tLocal, placement.forward());
    if (!(ray.getTMin() <= root.t && root.t <= ray.getTMax()))
      continue;

    const auto v = (root.pz - sweep.p1z) / sweep.dzSeg;
    if (!(0.0 <= v && v <= 1.0))
      continue;

    const auto swept = wedgePosition(sweep, v, root.px, root.py);
    if (!swept)
      continue;

    // GMANHyperboloid::getNormal's cross product dPdu x dPdv reduces to
    // (kt*dzSeg*x, kt*dzSeg*y, -kt*(Pdot + Dsq*v)), kt == thetamaxRad:
    // dropping the common factor |kt| leaves the vector below for a positive
    // kt, which intersect turns over for a negative one. It also carries the
    // sign reversal getNormal's own comment documents for a segment
    // descending in z (dzSeg < 0).
    const auto objNormal = GMANVector((gman::Real)(sweep.dzSeg * root.px), (gman::Real)(sweep.dzSeg * root.py),
                                      (gman::Real)(-(sweep.pDot + sweep.dSq * v)));

    found.t = root.t;
    found.point = root.point;
    found.objNormal = objNormal;
    found.swept = *swept;
    found.v = v;
    found.px = root.px;
    found.py = root.py;
    return true;
  }

  return false;
}

// r(v)^2 (sweepOf's own p0sq + 2*pDot*v + dSq*v^2) is convex in v
// (dSq >= 0), so its max over the swept segment [0, 1] falls at an
// endpoint: the greater of the two control points' own radii bounds x
// and y for the full revolution. z takes the segment's own z extent
// exactly, the parameter that directly clips the shape.
GMANBBox hyperboloidBBox(RtPoint point1, RtPoint point2, GMANTransform const& transform) {
  const auto r0 = (gman::Real)std::sqrt((double)(point1[0] * point1[0] + point1[1] * point1[1]));
  const auto r1 = (gman::Real)std::sqrt((double)(point2[0] * point2[0] + point2[1] * point2[1]));
  const auto r = std::max(r0, r1);
  return gman::placedRevolutionBBox(transform, r, point1[2], point2[2]);
}

} // namespace

GMANRayHyperboloid::GMANRayHyperboloid(RtPoint point1, RtPoint point2, gman::Real thetamax, GMANParameterList pl,
                                       GMANTransform const& transform)
    : GMANPrimitive(hyperboloidBBox(point1, point2, transform)), GMANHyperboloid(point1, point2, thetamax, pl),
      objectToCamera(gman::InvertibleMatrix::of(transform.interpolate(0.0))) {}

gman::Owned<GMANPrimitive> GMANRayHyperboloid::clone() const { return gman::make<GMANRayHyperboloid>(*this); }

bool GMANRayHyperboloid::intersect(GMANRay const& ray, GMANHit& hit) const {
  if (!objectToCamera)
    return false;
  auto const& placement = *objectToCamera;

  // A null wedge leaves no surface to hit, the sphere's own guard; it
  // covers both annulusHit and spanningHit.
  if (thetamax == 0.0)
    return false;

  const auto objOrigin = gman::transformPoint(placement.backward(), ray.getOrigin());
  const auto objDirection = gman::transformDirection(placement.backward(), ray.getDirection());

  const auto sweep = sweepOf(point1, point2, thetamax);

  auto found = SweepHit();
  const auto isHit = sweep.dzSeg == 0.0 ? annulusHit(sweep, objOrigin, objDirection, ray, placement, found)
                                        : spanningHit(sweep, objOrigin, objDirection, ray, placement, found);
  if (!isHit)
    return false;

  auto normal = gman::transformNormal(placement, gman::sweptNormal(found.objNormal, thetamax));
  normal = gman::normalized(normal).value_or(normal);

  auto objDPdu = GMANVector();
  auto objDPdv = GMANVector();
  sweepTangents(sweep, found, objDPdu, objDPdv);

  auto candidate = GMANHit();
  candidate.t = found.t;
  candidate.point = found.point;
  candidate.normal = normal;
  candidate.u = found.swept.u;
  candidate.v = (gman::Real)found.v;
  candidate.dPdu = gman::transformDirection(placement, objDPdu);
  candidate.dPdv = gman::transformDirection(placement, objDPdv);
  candidate.primitive = this;
  return gman::acceptFiniteHit(candidate, hit);
}
