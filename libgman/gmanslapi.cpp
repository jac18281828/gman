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

#include <cmath>

#include "gmanmath.h"
#include "gmanmatrix4.h"
#include "gmanslapi.h"
#include "gmanvector.h"
#include "ri.h"

/*
 * RenderMan SL API
 *
 */

namespace {
// sin(phi) or |cos(phi)| below this is close enough to exactly zero that
// GMANFresnel's general reflectance formula divides by zero or reduces to
// 0/0; well under any angle step a fixture ray is meant to hit obliquely
// by, so a genuinely oblique hit stays clear of it.
constexpr RtFloat kFresnelGuardTol = (RtFloat)1.0e-5;
} // namespace

// LJL - February 2001
RtFloat GMANSmoothStep(RtFloat min, RtFloat max, RtFloat value) {
  if (value < min)
    return 0.0;
  else if (value >= max)
    return 1.0;

  auto u = (value - min) / (max - min);
  return (u * u * (3.0 - 2.0 * u));
}

// LJL - March 2001
// distance, ptlined, rotate, faceforward, reflect, refract, fresnel
RtFloat GMANDistance(GMANPoint const& p1, GMANPoint const& p2) {
  auto res = GMANVector(p1, p2);
  return gman::magnitude(res);
}

RtFloat GMANPTLined(const GMANPoint& p0, const GMANPoint& p1, const GMANPoint& q) {
  auto p0q = GMANVector(p0, q);
  if (p0 == p1)
    return gman::magnitude(p0q);

  auto p0p1 = GMANVector(p0, p1);

  const auto u = p0p1.dot(p0q) / p0p1.dot(p0p1);
  if (u < 0) {
    auto res = GMANVector(p0, q);
    return gman::magnitude(res);
  } else if (u > 1) {
    auto res = GMANVector(p1, q);
    return gman::magnitude(res);
  } else {
    auto res = GMANVector(p1 + p0p1 * u, q);
    return gman::magnitude(res);
  }
}

GMANPoint GMANRotate(const GMANPoint& q, RtFloat angle, const GMANPoint& p1, const GMANPoint& p2) {
  const auto axis = gman::normalized(GMANVector(p1, p2));
  if (!axis) {
    return q;
  }
  const auto m = gman::rot(angle, axis->getX(), axis->getY(), axis->getZ());
  auto b = GMANVector(p1, q);
  return p1 + gman::transformDirection(m, b);
}

GMANVector GMANFaceForward(const GMANVector& n, const GMANVector& i, const GMANVector& nr) {
  if (nr.dot(i) < 0)
    return n;
  else
    return -n;
}

GMANVector GMANReflect(const GMANVector& i, const GMANVector& n) { return GMANVector(i - n * i.dot(n) * 2); }

GMANVector GMANRefract(const GMANVector& i, const GMANVector& n, RtFloat eta) {
  auto cphi = i.dot(n);
  auto k = 1 - eta * eta * (1 - cphi * cphi);
  if (k < 0) {
    return GMANVector(0, 0, 0);
  } else
    return (i * eta - n * (eta * cphi + sqrt(k)));
}

namespace {

// Which of GMANFresnel's three cases produced kr/kt: general, the
// normal- or grazing-incidence guard (guarded -- their r/t agree), or
// total internal reflection (tir -- the one case needing its own t, the
// zero vector, rather than GMANRefract's).
enum class FresnelCase { general, guarded, tir };

// GMANFresnel's reflectance core, shared between its two overloads: the
// incidence-cosine clamp, the three numerical guards (normal incidence,
// grazing incidence, total internal reflection) and the general trig
// formula. cost is meaningful only when fresnelCase is general: that
// path's own r/t formulas need it, while guarded and tir compute r/t
// through GMANReflect/GMANRefract instead and ignore it.
struct FresnelReflectance {
  RtFloat kr;
  RtFloat kt;
  RtFloat cost;
  FresnelCase fresnelCase;
};

FresnelReflectance fresnelReflectance(RtFloat cosphi, RtFloat eta) {
  // The reflectance math below needs the incidence angle's own cosine:
  // non-negative, and clamped to 1 against the fp slop that can carry
  // fabs(i.dot(n)) a ulp past it for an anti-parallel, normal-incidence
  // pair, which would otherwise leave 1 - incidenceCosine^2 negative
  // and every guard below false against a NaN sinphi.
  const auto incidenceCosine = GMANMin(std::fabs(cosphi), (RtFloat)1.0);
  const auto sinphi = std::sqrt(1 - incidenceCosine * incidenceCosine);

  if (sinphi <= kFresnelGuardTol) {
    // Normal incidence: sinamb/sinapb and tanamb/tanapb below are all 0/0.
    const auto kr0 = (eta - 1) / (eta + 1);
    const auto kr = kr0 * kr0;
    return {kr, 1 - kr, 0.0f, FresnelCase::guarded};
  }
  if (incidenceCosine <= kFresnelGuardTol) {
    // Grazing incidence: tanphi below divides by zero.
    return {1.0f, 0.0f, 0.0f, FresnelCase::guarded};
  }

  const auto sint = sinphi * eta;
  if (sint >= 1) {
    // Total internal reflection: cost below is NaN.
    return {1.0f, 0.0f, 0.0f, FresnelCase::tir};
  }

  const auto cost = std::sqrt(1 - sint * sint);
  const auto sinapb = sinphi * cost + sint * incidenceCosine;
  const auto sinamb = sinphi * cost - sint * incidenceCosine;
  const auto tanphi = sinphi / incidenceCosine;
  const auto tant = sint / cost;
  const auto tanapb = (tanphi + tant) / (1 - tanphi * tant);
  const auto tanamb = (tanphi - tant) / (1 + tanphi * tant);
  const auto kr =
      static_cast<RtFloat>(0.5 * ((sinamb * sinamb) / (sinapb * sinapb) + (tanamb * tanamb) / (tanapb * tanapb)));
  return {kr, 1 - kr, cost, FresnelCase::general};
}

} // namespace

RtVoid GMANFresnel(const GMANVector& i, const GMANVector& n, RtFloat eta, RtFloat& kr, RtFloat& kt) {
  const auto refl = fresnelReflectance(i.dot(n), eta);
  kr = refl.kr;
  kt = refl.kt;
}

RtVoid GMANFresnel(const GMANVector& i, const GMANVector& n, RtFloat eta, RtFloat& kr, RtFloat& kt, GMANVector& r,
                   GMANVector& t) {
  const auto cosphi = i.dot(n);
  const auto refl = fresnelReflectance(cosphi, eta);
  kr = refl.kr;
  kt = refl.kt;

  if (refl.fresnelCase == FresnelCase::tir) {
    r = GMANReflect(i, n);
    t = GMANVector(0, 0, 0);
    return;
  }
  if (refl.fresnelCase == FresnelCase::guarded) {
    r = GMANReflect(i, n);
    t = GMANRefract(i, n, eta);
    return;
  }

  // The unchanged r/t formulas, kept inline rather than calling
  // GMANReflect/GMANRefract: a different floating-point path than the
  // guarded cases take, reaching the same value.
  r = (i - n * cosphi * 2);
  t = (i * eta - n * (eta * cosphi + refl.cost));
}
