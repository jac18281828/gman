/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
 *
 * Author: John Cairns <john@2ad.com>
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
#include "gmanrayquadratic.h"
#include "gmanraysphere.h"
#include "gmanreal.h"
#include "gmantransform.h"
#include "gmanvector.h"

namespace {

void sphereTangents(gman::Real radius, gman::Real thetamaxRad, gman::Real phiSpan, gman::Real theta, gman::Real phi,
                    double px, double py, GMANVector& dPdu, GMANVector& dPdv) {
  const auto cosTheta = std::cos((double)theta);
  const auto sinTheta = std::sin((double)theta);
  const auto cosPhi = std::cos((double)phi);
  const auto sinPhi = std::sin((double)phi);
  const auto absRadius = std::fabs((double)radius);
  const auto alongU = (double)thetamaxRad;
  const auto alongV = (double)phiSpan;
  dPdu = GMANVector((gman::Real)(-alongU * py), (gman::Real)(alongU * px), 0.0);
  dPdv =
      GMANVector((gman::Real)(-alongV * absRadius * sinPhi * cosTheta),
                 (gman::Real)(-alongV * absRadius * sinPhi * sinTheta), (gman::Real)(alongV * (double)radius * cosPhi));
}

// The full sphere's revolution bounds x and y in +/-radius regardless of
// thetamax (conservative when the wedge is narrower); z takes zmin/zmax
// exactly, the parameters that directly clip the shape.
GMANBBox sphereBBox(gman::Real radius, gman::Real zmin, gman::Real zmax, GMANTransform const& transform) {
  return gman::placedRevolutionBBox(transform, radius, zmin, zmax);
}

} // namespace

GMANRaySphere::GMANRaySphere(gman::Real radius, gman::Real zmin, gman::Real zmax, gman::Real tmax, GMANParameterList pl,
                             GMANTransform const& transform)
    : GMANPrimitive(sphereBBox(radius, zmin, zmax, transform)), GMANSphere(radius, zmin, zmax, tmax, pl),
      objectToCamera(gman::InvertibleMatrix::of(transform.interpolate(0.0))) {}

gman::Owned<GMANPrimitive> GMANRaySphere::clone() const { return gman::make<GMANRaySphere>(*this); }

bool GMANRaySphere::intersect(GMANRay const& ray, GMANHit& hit) const {
  if (!objectToCamera)
    return false;
  auto const& placement = *objectToCamera;

  // A null z-band, a null wedge or a zero radius leaves no surface to hit;
  // without this guard, phi's z/radius division and u's theta/thetamaxRad
  // division below fill the hit with NaN instead of reporting a miss.
  //
  // Open question: a negative thetamax hits nothing here, while
  // GMANSphere::getLocation sweeps a real clockwise wedge for one. Which
  // behavior is right is undecided.
  if (zmin == zmax || thetamax == 0.0 || radius == 0.0)
    return false;

  // Move the ray into the sphere's object space, centred at the origin,
  // through placement.backward(). transformDirection keeps the length
  // placement.backward() gives it, so a root along objDirection is already a
  // camera-space distance, with no rescaling needed for hit.t.
  const auto objOrigin = gman::transformPoint(placement.backward(), ray.getOrigin());
  const auto objDirection = gman::transformDirection(placement.backward(), ray.getDirection());

  // Every surface point satisfies x^2+y^2+z^2 <= radius^2 + max(zmin^2,
  // zmax^2), gmanraybbox.h's revolutionBBox's own r, z0, z1 bound
  // (radius, zmin, zmax here).
  const auto boundingRadius = std::sqrt((double)radius * radius + std::max((double)zmin * zmin, (double)zmax * zmax));

  auto shifted = gman::ShiftedRay();
  if (!gman::shiftIntoBoundingSphere(objOrigin, objDirection, boundingRadius, shifted))
    return false;

  // The shifted origin's own distance from the centre and the ray's
  // direction give the sphere quadratic directly: no separate deltaP is
  // needed once the centre sits at the object-space origin.
  const auto a = shifted.dirSq;
  const auto b = 2.0 * (shifted.ox * shifted.dx + shifted.oy * shifted.dy + shifted.oz * shifted.dz);
  const auto c =
      shifted.ox * shifted.ox + shifted.oy * shifted.oy + shifted.oz * shifted.oz - (double)radius * (double)radius;

  auto t0 = 0.0;
  auto t1 = 0.0;
  const auto numRoots = gman::solveRayQuadratic(a, b, c, t0, t1);
  if (numRoots == 0)
    return false;

  double const roots[2] = {t0, t1};
  const auto phimin = (gman::Real)asin(std::clamp<double>(zmin / radius, -1.0, 1.0));
  const auto phimax = (gman::Real)asin(std::clamp<double>(zmax / radius, -1.0, 1.0));
  const auto thetamaxRad = GMANRadians(thetamax);

  // Test the near root first and fall through to the far one rather than
  // choosing a root and then validating it: a root can fail on the ray's
  // own interval, on zmin/zmax, or on thetamax, and a ray from inside the
  // sphere or one grazing a clipped cap can still hit on its far root.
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

    const auto phi = (gman::Real)asin(std::clamp<double>(root.pz / radius, -1.0, 1.0));

    // The sphere is centred at the object-space origin, so the outward
    // normal is the point itself, normalized: valid for either sign of
    // radius, unlike dividing by radius, which points inward when it is
    // negative.
    auto objNormal = GMANVector((gman::Real)root.px, (gman::Real)root.py, (gman::Real)root.pz);
    objNormal = gman::normalized(objNormal).value_or(objNormal);

    auto normal = gman::transformNormal(placement, objNormal);
    normal = gman::normalized(normal).value_or(normal);

    auto objDPdu = GMANVector();
    auto objDPdv = GMANVector();
    if ((gman::Real)root.px != 0.0 || (gman::Real)root.py != 0.0)
      sphereTangents(radius, thetamaxRad, phimax - phimin, theta, phi, root.px, root.py, objDPdu, objDPdv);

    auto candidate = GMANHit();
    candidate.t = root.t;
    candidate.point = root.point;
    candidate.normal = normal;
    candidate.u = theta / thetamaxRad;
    candidate.v = (phi - phimin) / (phimax - phimin);
    candidate.dPdu = gman::transformDirection(placement, objDPdu);
    candidate.dPdv = gman::transformDirection(placement, objDPdv);
    candidate.primitive = this;
    if (gman::acceptFiniteHit(candidate, hit))
      return true;
  }

  return false;
}
