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
#include <numbers>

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
#include "gmanrayquartic.h"
#include "gmanraytorus.h"
#include "gmanreal.h"
#include "gmantransform.h"
#include "gmanvector.h"

namespace {

// The implicit torus (x^2+y^2+z^2+R^2-r^2)^2 == 4*R^2*(x^2+y^2), R ==
// majorradius, r == minorradius, matches GMANTorus::getLocation's own
// parametrization exactly (expand x, y, z there and both sides agree).
// Substituting the shifted ray's x(t), y(t), z(t) (origin (sox, soy,
// soz), direction (dx, dy, dz)) and collecting powers of t gives this
// quartic's coefficients: U(t) == S(t)+R^2-r^2 is quadratic in t (S(t) ==
// x^2+y^2+z^2), and (U(t))^2 - 4*R^2*Q(t) == 0, Q(t) == x(t)^2+y(t)^2.
void torusQuarticCoefficients(double sox, double soy, double soz, double dx, double dy, double dz, double dirSq,
                              double R, double r, double& a, double& b, double& c, double& d, double& e) {
  const auto K = R * R - r * r;
  const auto S0 = sox * sox + soy * soy + soz * soz;
  const auto S1 = sox * dx + soy * dy + soz * dz;
  const auto Q0 = sox * sox + soy * soy;
  const auto Q1 = sox * dx + soy * dy;
  const auto Q2 = dx * dx + dy * dy;

  const auto U0 = S0 + K;
  const auto U1 = 2.0 * S1;
  const auto U2 = dirSq;

  a = U2 * U2;
  b = 2.0 * U1 * U2;
  c = U1 * U1 + 2.0 * U0 * U2 - 4.0 * R * R * Q2;
  d = 2.0 * U0 * U1 - 8.0 * R * R * Q1;
  e = U0 * U0 - 4.0 * R * R * Q0;
}

// phi is only defined up to a whole turn; its representative in
// [loBound, loBound + 360) is what modular arithmetic gives directly, for
// a band offset by any number of turns. A descending band (phimax <
// phimin) takes the same computation, since loBound and hiBound are
// already sorted by the caller. The inner fmod's result carries the sign
// of phiDeg - loBound; adding 360 before the outer fmod folds a negative
// result back into [0, 360). Returns false when that representative sits
// past hiBound; otherwise writes v, computed from it through
// GMANTorus::getLocation's own inverse (phimin and phimax unsorted).
bool torusBandParameter(double phiDeg, double loBound, double hiBound, double phimin, double phimax, double& v) {
  const auto candidate = loBound + std::fmod(std::fmod(phiDeg - loBound, 360.0) + 360.0, 360.0);
  if (!(candidate <= hiBound))
    return false;
  v = (candidate - phimin) / (phimax - phimin);
  return true;
}

void torusTangents(double R, double r, double thetamaxRad, double phiSpanDeg, double px, double py, double pz,
                   double radial, GMANVector& dPdu, GMANVector& dPdv) {
  const auto cosTheta = px / radial;
  const auto sinTheta = py / radial;
  const auto cosPhi = (radial - R) / r;
  const auto sinPhi = pz / r;
  const auto alongV = phiSpanDeg * DEGTORAD * r;
  dPdu = GMANVector((gman::Real)(-thetamaxRad * py), (gman::Real)(thetamaxRad * px), 0.0);
  dPdv = GMANVector((gman::Real)(-alongV * sinPhi * cosTheta), (gman::Real)(-alongV * sinPhi * sinTheta),
                    (gman::Real)(alongV * cosPhi));
}

// majorradius/minorradius are the shape's own named extrema: x and y
// bound in +/-(majorradius + minorradius), z in +/-minorradius, for the
// full revolution. Absolute values keep the box finite and well-ordered
// even for a majorradius/minorradius pair intersect() itself rejects
// (the spindle/horn torus, a negative radius).
GMANBBox torusBBox(gman::Real majorradius, gman::Real minorradius, GMANTransform const& transform) {
  const auto majorAbs = (gman::Real)std::fabs(majorradius);
  const auto minorAbs = (gman::Real)std::fabs(minorradius);
  return gman::placedRevolutionBBox(transform, majorAbs + minorAbs, -minorAbs, minorAbs);
}

} // namespace

GMANRayTorus::GMANRayTorus(gman::Real majorradius, gman::Real minorradius, gman::Real phimin, gman::Real phimax,
                           gman::Real thetamax, GMANParameterList pl, GMANTransform const& transform)
    : GMANPrimitive(torusBBox(majorradius, minorradius, transform)),
      GMANTorus(majorradius, minorradius, phimin, phimax, thetamax, pl),
      objectToCamera(gman::InvertibleMatrix::of(transform.interpolate(0.0))) {}

gman::Owned<GMANPrimitive> GMANRayTorus::clone() const { return gman::make<GMANRayTorus>(*this); }

bool GMANRayTorus::intersect(GMANRay const& ray, GMANHit& hit) const {
  if (!objectToCamera)
    return false;
  auto const& placement = *objectToCamera;

  // Degenerate parameters leave no surface to hit; without this guard,
  // dividing by them below fills the hit with NaN instead of reporting a
  // miss: (phimax - phimin) in the band's v formula, r in the normal's
  // cosPhi and pz/r, and thetamaxRad in u's theta/thetamaxRad.
  if (minorradius == 0.0 || thetamax == 0.0 || phimin == phimax)
    return false;

  // The quartic below sees only majorradius^2 and minorradius^2, but
  // GMANTorus::getLocation's phi shift for a negative minorradius (and the
  // spindle guard a negative majorradius falls into regardless) would
  // leave the (u, v) inverse and the normal's sign below wrong.
  if (majorradius < 0.0 || minorradius < 0.0)
    return false;

  // The spindle and horn torus (minorradius >= majorradius) returns
  // false: the tube crosses the axis there, and a surface point gets a
  // second parameterization -- (theta, phi) and (theta + 180, phi') --
  // whose wedge/band membership would decide the hit; that second inverse
  // mapping is unimplemented.
  if (minorradius >= majorradius)
    return false;

  // Open question, matching gmanraysphere.cpp's own: a negative thetamax
  // hits nothing here, while GMANTorus::getLocation sweeps a real
  // clockwise wedge for one. Which behavior is right is undecided.

  const auto objOrigin = gman::transformPoint(placement.backward(), ray.getOrigin());
  const auto objDirection = gman::transformDirection(placement.backward(), ray.getDirection());

  auto shifted = gman::ShiftedRay();
  if (!gman::shiftIntoBoundingSphere(objOrigin, objDirection, majorradius + minorradius, shifted))
    return false;

  const auto R = static_cast<double>(majorradius);
  const auto r = static_cast<double>(minorradius);
  auto a = 0.0;
  auto b = 0.0;
  auto c = 0.0;
  auto d = 0.0;
  auto e = 0.0;
  torusQuarticCoefficients(shifted.ox, shifted.oy, shifted.oz, shifted.dx, shifted.dy, shifted.dz, shifted.dirSq, R, r,
                           a, b, c, d, e);

  double localRoots[4];
  const auto numRoots = gman::solveQuartic(a, b, c, d, e, localRoots);
  if (numRoots == 0)
    return false;

  const auto thetamaxRad = thetamax / 360.0 * 2.0 * std::numbers::pi;
  const auto loBound = std::min<double>(phimin, phimax);
  const auto hiBound = std::max<double>(phimin, phimax);

  // Roots nearest first, falling through on a wedge, band or interval
  // miss: a root can fail any of the three while a later one is still the
  // hit (GMANRaySphere's own pattern).
  for (auto i = 0; i < numRoots; ++i) {
    const auto tLocal = localRoots[i];
    const auto root = gman::shiftedRootPoint(shifted, tLocal, placement.forward());
    if (!(ray.getTMin() <= root.t && root.t <= ray.getTMax()))
      continue;

    auto rawTheta = std::atan2(root.py, root.px);
    if (rawTheta < 0.0)
      rawTheta += 2.0 * std::numbers::pi;
    if (!(rawTheta <= thetamaxRad))
      continue;

    const auto radial =
        std::sqrt(root.px * root.px + root.py * root.py); // > 0: minorradius < majorradius, guarded above.
    const auto phiRad = std::atan2(root.pz, radial - R);
    const auto phiDeg0 = phiRad / DEGTORAD;

    auto v = 0.0;
    if (!torusBandParameter(phiDeg0, loBound, hiBound, phimin, phimax, v))
      continue;

    // The outward normal: the unit vector from the tube's centre circle
    // (radius R around z) to the hit point. cos(theta) == px/radial,
    // sin(theta) == py/radial, cos(phi) == (radial-R)/r, sin(phi) == pz/r
    // -- GMANTorus::getNormal's own formula before its normalization.
    const auto cosPhi = (radial - R) / r;
    auto objNormal = GMANVector((gman::Real)(cosPhi * root.px / radial), (gman::Real)(cosPhi * root.py / radial),
                                (gman::Real)(root.pz / r));
    auto normal = gman::transformNormal(placement, objNormal);
    normal = gman::normalized(normal).value_or(normal);

    auto objDPdu = GMANVector();
    auto objDPdv = GMANVector();
    torusTangents(R, r, thetamaxRad, (double)phimax - phimin, root.px, root.py, root.pz, radial, objDPdu, objDPdv);

    auto candidate = GMANHit();
    candidate.t = root.t;
    candidate.point = root.point;
    candidate.normal = normal;
    candidate.u = (gman::Real)(rawTheta / thetamaxRad);
    candidate.v = (gman::Real)v;
    candidate.dPdu = gman::transformDirection(placement, objDPdu);
    candidate.dPdv = gman::transformDirection(placement, objDPdv);
    candidate.primitive = this;
    if (gman::acceptFiniteHit(candidate, hit))
      return true;
  }

  return false;
}
