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
#include "gmanraydisk.h"
#include "gmanrayfinitehit.h"
#include "gmanreal.h"
#include "gmantransform.h"
#include "gmanvector.h"

namespace {

void diskTangents(gman::Real radius, gman::Real thetamaxRad, gman::Real theta, double x, double y, GMANVector& dPdu,
                  GMANVector& dPdv) {
  const auto cosTheta = std::cos((double)theta);
  const auto sinTheta = std::sin((double)theta);
  const auto alongU = (double)thetamaxRad;
  dPdu = GMANVector((gman::Real)(-alongU * y), (gman::Real)(alongU * x), 0.0);
  dPdv = GMANVector((gman::Real)((double)radius * cosTheta), (gman::Real)((double)radius * sinTheta), 0.0);
}

// The flat plate's z is height exactly, the parameter that directly clips
// the shape; x and y bound in +/-radius, the full revolution.
GMANBBox diskBBox(gman::Real height, gman::Real radius, GMANTransform const& transform) {
  return gman::placedRevolutionBBox(transform, radius, height, height);
}

} // namespace

GMANRayDisk::GMANRayDisk(gman::Real height, gman::Real radius, gman::Real thetamax, GMANParameterList pl,
                         GMANTransform const& transform)
    : GMANPrimitive(diskBBox(height, radius, transform)), GMANDisk(height, radius, thetamax, pl),
      objectToCamera(gman::InvertibleMatrix::of(transform.interpolate(0.0))) {}

gman::Owned<GMANPrimitive> GMANRayDisk::clone() const { return gman::make<GMANRayDisk>(*this); }

bool GMANRayDisk::intersect(GMANRay const& ray, GMANHit& hit) const {
  if (!objectToCamera)
    return false;
  auto const& placement = *objectToCamera;

  // A null wedge or a zero radius leaves no surface to hit; without this
  // guard, u's theta/thetamaxRad division below fills the hit with NaN
  // instead of reporting a miss.
  //
  // Open question, the same one GMANRaySphere's own intersect leaves open:
  // a negative thetamax hits nothing here (thetamaxRad goes negative, and
  // theta -- always in [0, 2*pi) -- exceeds it), and a negative radius
  // likewise hits nothing (r is non-negative, so r > radius always holds),
  // while GMANDisk::getLocation sweeps or mirrors a real shape for either.
  // Which behavior is right is undecided.
  if (thetamax == 0.0 || radius == 0.0)
    return false;

  const auto objOrigin = gman::transformPoint(placement.backward(), ray.getOrigin());
  const auto objDirection = gman::transformDirection(placement.backward(), ray.getDirection());

  const auto dz = static_cast<double>(objDirection.getZ());
  // The plane z == height, in object space. A ray exactly parallel to it
  // is a miss, whatever its origin.
  if (dz == 0.0)
    return false;

  const auto ox = static_cast<double>(objOrigin.getX());
  const auto oy = static_cast<double>(objOrigin.getY());
  const auto oz = static_cast<double>(objOrigin.getZ());
  const auto dx = static_cast<double>(objDirection.getX());
  const auto dy = static_cast<double>(objDirection.getY());

  // A plane solve has no discriminant to cancel, so it runs in double
  // from the unshifted origin: no bounding-sphere shift applies here.
  const auto tLocal = ((double)height - oz) / dz;
  const auto t = (gman::Real)tLocal;
  if (!(ray.getTMin() <= t && t <= ray.getTMax()))
    return false;

  const auto x = ox + dx * tLocal;
  const auto y = oy + dy * tLocal;
  const auto r = std::sqrt(x * x + y * y);
  if (!(r <= (double)radius))
    return false;

  const auto thetamaxRad = GMANRadians(thetamax);
  const auto theta = GMANMod(GMANAtan((gman::Real)y, (gman::Real)x), gman::Real(2.0) * std::numbers::pi_v<gman::Real>);
  if (!(theta <= thetamaxRad))
    return false;

  // (0, 0, -1), GMANDisk::getNormal's own value: this flat plate's normal
  // does not depend on u or v, so there is no per-hit case to compute.
  const auto objNormal = GMANVector(0.0, 0.0, -1.0);
  auto normal = gman::transformNormal(placement, objNormal);
  normal = gman::normalized(normal).value_or(normal);

  const auto objPoint = GMANPoint((gman::Real)x, (gman::Real)y, height);

  auto objDPdu = GMANVector();
  auto objDPdv = GMANVector();
  if ((gman::Real)x != 0.0 || (gman::Real)y != 0.0)
    diskTangents(radius, thetamaxRad, theta, x, y, objDPdu, objDPdv);

  auto candidate = GMANHit();
  candidate.t = t;
  candidate.point = gman::transformPoint(placement, objPoint);
  candidate.normal = normal;
  candidate.u = theta / thetamaxRad;
  candidate.v = (gman::Real)(r / (double)radius);
  candidate.dPdu = gman::transformDirection(placement, objDPdu);
  candidate.dPdv = gman::transformDirection(placement, objDPdv);
  candidate.primitive = this;
  return gman::acceptFiniteHit(candidate, hit);
}
