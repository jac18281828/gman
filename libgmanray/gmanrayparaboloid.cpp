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
#include "gmanrayparaboloid.h"
#include "gmanrayquadratic.h"
#include "gmanreal.h"
#include "gmantransform.h"
#include "gmanvector.h"

namespace {

void paraboloidTangents(gman::Real zSpan, gman::Real thetamaxRad, gman::Real theta, double px, double py, double radial,
                        gman::Real z, GMANVector& dPdu, GMANVector& dPdv) {
  const auto cosTheta = std::cos((double)theta);
  const auto sinTheta = std::sin((double)theta);
  const auto alongU = (double)thetamaxRad;
  const auto radialRate = (double)zSpan * radial / (2.0 * (double)z);
  dPdu = GMANVector((gman::Real)(-alongU * py), (gman::Real)(alongU * px), 0.0);
  dPdv = GMANVector((gman::Real)(radialRate * cosTheta), (gman::Real)(radialRate * sinTheta), zSpan);
}

// x^2 + y^2 == rmax^2 * z / zmax, so the radius peaks at |rmax| where
// z == zmax and |rmax| bounds x and y for the full revolution. A
// negative zmax is the sphere's own open question (intersect()'s own
// guard already rejects zmax == 0): leave the unbounded box rather than
// compute one.
GMANBBox paraboloidBBox(gman::Real rmax, gman::Real zmin, gman::Real zmax, GMANTransform const& transform) {
  if (zmax <= 0.0)
    return GMANBBox::unbounded();

  return gman::placedRevolutionBBox(transform, rmax, zmin, zmax);
}

} // namespace

GMANRayParaboloid::GMANRayParaboloid(gman::Real rmax, gman::Real zmin, gman::Real zmax, gman::Real thetamax,
                                     GMANParameterList pl, GMANTransform const& transform)
    : GMANPrimitive(paraboloidBBox(rmax, zmin, zmax, transform)), GMANParaboloid(rmax, zmin, zmax, thetamax, pl),
      objectToCamera(gman::InvertibleMatrix::of(transform.interpolate(0.0))) {}

gman::Owned<GMANPrimitive> GMANRayParaboloid::clone() const { return gman::make<GMANRayParaboloid>(*this); }

bool GMANRayParaboloid::intersect(GMANRay const& ray, GMANHit& hit) const {
  if (!objectToCamera)
    return false;
  auto const& placement = *objectToCamera;

  // A null wedge, a null z-band, a zero rmax or a zero zmax leaves no
  // surface to hit, the sphere's own guard against a NaN-filled hit: zmax
  // divides into k below. Its open question about negative thetamax and
  // negative radius stands unchanged here.
  if (thetamax == 0.0 || rmax == 0.0 || zmax == 0.0 || zmin == zmax)
    return false;

  const auto objOrigin = gman::transformPoint(placement.backward(), ray.getOrigin());
  const auto objDirection = gman::transformDirection(placement.backward(), ray.getDirection());

  // Every surface point satisfies x^2+y^2+z^2 <= r^2 + max(zmin^2,
  // zmax^2), r == |rmax| * sqrt(max(1, zmin/zmax)): the radius at the end
  // of the z band farther from the apex.
  const auto rParaboloid = std::fabs((double)rmax) * std::sqrt(std::max(1.0, (double)zmin / zmax));
  const auto boundingRadius = std::sqrt(rParaboloid * rParaboloid + std::max((double)zmin * zmin, (double)zmax * zmax));

  auto shifted = gman::ShiftedRay();
  if (!gman::shiftIntoBoundingSphere(objOrigin, objDirection, boundingRadius, shifted))
    return false;

  // GMANParaboloid::getLocation's radius is rmax*sqrt(z/zmax), so every
  // surface point satisfies x^2 + y^2 == k*z, k == rmax^2 / zmax --
  // quadratic in the ray parameter t.
  const auto k = (double)rmax * rmax / zmax;

  const auto a = shifted.dx * shifted.dx + shifted.dy * shifted.dy;
  const auto b = 2.0 * (shifted.dx * shifted.ox + shifted.dy * shifted.oy) - k * shifted.dz;
  const auto c = shifted.ox * shifted.ox + shifted.oy * shifted.oy - k * shifted.oz;

  // a vanishes for a ray parallel to the axis (dx == dy == 0), the
  // apex-seeking case. gman::solveRayQuadratic's own comment covers the
  // linear case and why a near-degenerate a needs no case of its own.
  auto t0 = 0.0;
  auto t1 = 0.0;
  const auto numRoots = gman::solveRayQuadratic(a, b, c, t0, t1);
  if (numRoots == 0)
    return false;

  double const roots[2] = {t0, t1};
  const auto thetamaxRad = GMANRadians(thetamax);

  for (auto i = 0; i < numRoots; ++i) {
    const auto tLocal = roots[i];
    const auto root = gman::shiftedRootPoint(shifted, tLocal, placement.forward());
    if (!(ray.getTMin() <= root.t && root.t <= ray.getTMax()))
      continue;

    const auto z = (gman::Real)root.pz;
    if (!(zmin <= z && z <= zmax))
      continue;

    const auto theta =
        GMANMod(GMANAtan((gman::Real)root.py, (gman::Real)root.px), gman::Real(2.0) * std::numbers::pi_v<gman::Real>);
    if (!(theta <= thetamaxRad))
      continue;

    // The implicit surface's gradient (2x, 2y, -k) points along
    // GMANParaboloid::getNormal's own (cos theta, sin theta, -dr/dz)
    // direction: dr/dz == k/(2*r), the same ratio to (x, y) == r*(cos
    // theta, sin theta) that (2x, 2y, -k) carries -- so no division by r
    // is needed, and the apex (r == 0) is not a special case here.
    const auto objNormal = GMANVector((gman::Real)(2.0 * root.px), (gman::Real)(2.0 * root.py), (gman::Real)(-k));
    auto normal = gman::transformNormal(placement, objNormal);
    normal = gman::normalized(normal).value_or(normal);

    const auto v = (z - zmin) / (zmax - zmin);
    auto objDPdu = GMANVector();
    auto objDPdv = GMANVector();
    if (((gman::Real)root.px != 0.0 || (gman::Real)root.py != 0.0) && z != 0.0)
      paraboloidTangents(zmax - zmin, thetamaxRad, theta, root.px, root.py,
                         std::sqrt(root.px * root.px + root.py * root.py), z, objDPdu, objDPdv);

    auto candidate = GMANHit();
    candidate.t = root.t;
    candidate.point = root.point;
    candidate.normal = normal;
    candidate.u = theta / thetamaxRad;
    candidate.v = v;
    candidate.dPdu = gman::transformDirection(placement, objDPdu);
    candidate.dPdv = gman::transformDirection(placement, objDPdv);
    candidate.primitive = this;
    if (gman::acceptFiniteHit(candidate, hit))
      return true;
  }

  return false;
}
