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

#include "gmanbsdf.h"
#include "gmanreal.h"
#include "gmanslapi.h"
#include "gmanvector.h"

/*
 * RenderMan SL API
 *
 */

// LJL - February 2001
gman::Real GMANSmoothStep(gman::Real min, gman::Real max, gman::Real value) {
  if (value < min)
    return 0.0;
  else if (value >= max)
    return 1.0;

  auto u = (value - min) / (max - min);
  return (u * u * (3.0 - 2.0 * u));
}

// LJL - March 2001
// faceforward, reflect, refract, fresnel
GMANVector GMANFaceForward(const GMANVector& n, const GMANVector& i, const GMANVector& nr) {
  if (nr.dot(i) < 0)
    return n;
  else
    return -n;
}

GMANVector GMANReflect(const GMANVector& i, const GMANVector& n) { return GMANVector(i - n * i.dot(n) * 2); }

GMANVector GMANRefract(const GMANVector& i, const GMANVector& n, gman::Real eta) {
  auto cphi = i.dot(n);
  auto k = 1 - eta * eta * (1 - cphi * cphi);
  if (k < 0) {
    return GMANVector(0, 0, 0);
  } else
    return (i * eta - n * (eta * cphi + std::sqrt(k)));
}

// GMANFresnel's eta is RSL's n1/n2, the incident index over the transmitted,
// the ratio dielectricFresnel's Snell step takes from its two indices.
void GMANFresnel(const GMANVector& i, const GMANVector& n, gman::Real eta, gman::Real& kr, gman::Real& kt) {
  const auto fresnel = gman::dielectricFresnel(eta, gman::Real{1}, i.dot(n));
  kr = fresnel.reflectance;
  kt = 1 - kr;
}

// As the four-argument overload, with r the reflected direction and t the
// transmitted one: the zero vector under total internal reflection.
void GMANFresnel(const GMANVector& i, const GMANVector& n, gman::Real eta, gman::Real& kr, gman::Real& kt,
                 GMANVector& r, GMANVector& t) {
  const auto fresnel = gman::dielectricFresnel(eta, gman::Real{1}, i.dot(n));
  kr = fresnel.reflectance;
  kt = 1 - kr;
  r = GMANReflect(i, n);
  if (fresnel.reflectance == 1 && fresnel.cosThetaT == 0) {
    t = GMANVector(0, 0, 0);
    return;
  }
  t = GMANRefract(i, n, eta);
}
