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
#include "gmanraycone.h"
#include "gmanrayfinitehit.h"
#include "gmanrayquadratic.h"
#include "gmanreal.h"
#include "gmantransform.h"
#include "gmanvector.h"

namespace {

void coneTangents(gman::Real height, gman::Real radius, gman::Real thetamaxRad, gman::Real theta, double px, double py,
                  GMANVector& dPdu, GMANVector& dPdv) {
  const auto cosTheta = std::cos((double)theta);
  const auto sinTheta = std::sin((double)theta);
  const auto absRadius = std::fabs((double)radius);
  const auto alongU = (double)thetamaxRad;
  dPdu = GMANVector((gman::Real)(-alongU * py), (gman::Real)(alongU * px), 0.0);
  dPdv = GMANVector((gman::Real)(-absRadius * cosTheta), (gman::Real)(-absRadius * sinTheta), height);
}

// r(z) == radius*(1 - z/height) (GMANCone::intersect's own radial factor)
// is linear from radius at z == 0 to 0 at z == height, so its magnitude
// over [0, height] is at most |radius|; z spans 0..height exactly, the
// parameter that directly clips the shape.
GMANBBox coneBBox(gman::Real height, gman::Real radius, GMANTransform const& transform) {
  return gman::placedRevolutionBBox(transform, radius, (gman::Real)0.0, height);
}

} // namespace

GMANRayCone::GMANRayCone(gman::Real height, gman::Real radius, gman::Real thetamax, GMANParameterList pl,
                         GMANTransform const& transform)
    : GMANPrimitive(coneBBox(height, radius, transform)), GMANCone(height, radius, thetamax, pl),
      objectToCamera(gman::InvertibleMatrix::of(transform.interpolate(0.0))) {}

gman::Owned<GMANPrimitive> GMANRayCone::clone() const { return gman::make<GMANRayCone>(*this); }

bool GMANRayCone::intersect(GMANRay const& ray, GMANHit& hit) const {
  if (!objectToCamera)
    return false;
  auto const& placement = *objectToCamera;

  // A null wedge, a zero radius or a zero height leaves no surface to hit,
  // the sphere's own guard against a NaN-filled hit: height also divides
  // into A and B below. Its open question about negative thetamax and
  // negative radius stands unchanged here, and a negative height belongs
  // to the same question.
  if (thetamax == 0.0 || radius == 0.0 || height == 0.0)
    return false;

  const auto objOrigin = gman::transformPoint(placement.backward(), ray.getOrigin());
  const auto objDirection = gman::transformDirection(placement.backward(), ray.getDirection());

  // Every surface point satisfies x^2+y^2+z^2 <= radius^2 + height^2,
  // gmanraybbox.h's revolutionBBox's own r, z0, z1 bound (radius, 0,
  // height here).
  const auto boundingRadius = std::sqrt((double)radius * radius + (double)height * height);

  auto shifted = gman::ShiftedRay();
  if (!gman::shiftIntoBoundingSphere(objOrigin, objDirection, boundingRadius, shifted))
    return false;

  // x^2 + y^2 == g(z)^2, g(z) = radius*(1 - z/height) (GMANCone::getLocation's
  // own radial factor). g(z(u)) is affine in the ray parameter t, g(z(t)) ==
  // A + B*t, so substituting collects into an ordinary a*t^2+b*t+c == 0.
  const auto A = (double)radius * (1.0 - shifted.oz / (double)height);
  const auto B = -(double)radius * shifted.dz / (double)height;

  const auto a = shifted.dx * shifted.dx + shifted.dy * shifted.dy - B * B;
  const auto b = 2.0 * (shifted.dx * shifted.ox + shifted.dy * shifted.oy - A * B);
  const auto c = shifted.ox * shifted.ox + shifted.oy * shifted.oy - A * A;

  // a vanishes for a ray parallel to a generatrix: an ordinary ray with no
  // quadratic term left to solve, not a degenerate direction.
  // gman::solveRayQuadratic's own comment covers the linear case and why a
  // near-degenerate a needs no case of its own.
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
    if (!(0.0 <= z && z <= height))
      continue;

    const auto theta =
        GMANMod(GMANAtan((gman::Real)root.py, (gman::Real)root.px), gman::Real(2.0) * std::numbers::pi_v<gman::Real>);
    if (!(theta <= thetamaxRad))
      continue;

    // GMANCone::getNormal's own closed form: independent of the radial
    // coordinate, so well-defined at the apex too.
    auto objNormal = GMANVector((gman::Real)cos(theta), (gman::Real)sin(theta), radius / height);
    auto normal = gman::transformNormal(placement, objNormal);
    normal = gman::normalized(normal).value_or(normal);

    auto objDPdu = GMANVector();
    auto objDPdv = GMANVector();
    if ((gman::Real)root.px != 0.0 || (gman::Real)root.py != 0.0)
      coneTangents(height, radius, thetamaxRad, theta, root.px, root.py, objDPdu, objDPdv);

    auto candidate = GMANHit();
    candidate.t = root.t;
    candidate.point = root.point;
    candidate.normal = normal;
    candidate.u = theta / thetamaxRad;
    candidate.v = z / height;
    candidate.dPdu = gman::transformDirection(placement, objDPdu);
    candidate.dPdv = gman::transformDirection(placement, objDPdv);
    candidate.primitive = this;
    if (gman::acceptFiniteHit(candidate, hit))
      return true;
  }

  return false;
}
