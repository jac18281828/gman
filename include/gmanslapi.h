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

#pragma once

#include <algorithm>
#include <cmath>

#include "gman/export.h"
#include "gmanmath.h" // IWYU pragma: export
#include "gmanreal.h"
#include "gmanvector.h"
#include "ri.h"

/*
 * RenderMan SL API
 *
 */

// smoothstep returns 0 if value is less than min, 1 if value is greater than
// or equal to max, and performs a smooth Hermite interpolation between 0 and 1
// in the interval min to max
GMAN_EXPORT gman::Real GMANSmoothStep(gman::Real min, gman::Real max, gman::Real value);

inline gman::Real GMANSplineSegment(gman::Real value, int nbSeg, int& ptr) {
  const auto known = std::isnan(value) ? gman::Real{0} : value;
  const auto position = std::clamp(known, gman::Real(0.0), gman::Real(1.0)) * nbSeg;
  ptr = std::min((int)position, nbSeg - 1);
  return position - ptr;
}

// the spline family fits a spline to the control points given
// LJL - spline functions added - February 2001
template <class T> T GMANCatmullSpline(gman::Real value, int nvals, T fvals[]) {
  auto nbSeg = nvals - 3;
  int ptr;
  value = GMANSplineSegment(value, nbSeg, ptr);
  auto vv = value * value;
  auto vvv = vv * value;

  gman::Real c0, c1, c2, c3;
  c0 = -0.5 * vvv + vv - 0.5 * value;
  c1 = 1.5 * vvv - 2.5 * vv + 1;
  c2 = -1.5 * vvv + 2.0 * vv + 0.5 * value;
  c3 = 0.5 * vvv - 0.5 * vv;

  return (fvals[ptr] * c0 + fvals[ptr + 1] * c1 + fvals[ptr + 2] * c2 + fvals[ptr + 3] * c3);
}

template <class T> T GMANBezierSpline(gman::Real value, int nvals, T fvals[]) {
  auto nbSeg = 1 + (nvals - 4) / 3;
  int ptr;
  value = GMANSplineSegment(value, nbSeg, ptr);
  const auto first = ptr * RI_BEZIERSTEP;
  auto vv = value * value;
  auto vvv = vv * value;

  gman::Real c0, c1, c2, c3;
  c0 = -vvv + 3.0 * vv - 3.0 * value + 1.0;
  c1 = 3.0 * vvv - 6.0 * vv + 3.0 * value;
  c2 = -3.0 * vvv + 3.0 * vv;
  c3 = vvv;

  return (fvals[first] * c0 + fvals[first + 1] * c1 + fvals[first + 2] * c2 + fvals[first + 3] * c3);
}

template <class T> T GMANBsplineSpline(gman::Real value, int nvals, T fvals[]) {
  auto nbSeg = nvals - 3;
  int ptr;
  value = GMANSplineSegment(value, nbSeg, ptr);
  auto vv = value * value;
  auto vvv = vv * value;

  gman::Real c0, c1, c2, c3;
  c0 = -1.0 / 6 * vvv + 0.5 * vv - 0.5 * value + 1.0 / 6;
  c1 = 0.5 * vvv - vv + 2.0 / 3;
  c2 = -0.5 * vvv + 0.5 * vv + 0.5 * value + 1.0 / 6;
  c3 = 1.0 / 6 * vvv;

  return (fvals[ptr] * c0 + fvals[ptr + 1] * c1 + fvals[ptr + 2] * c2 + fvals[ptr + 3] * c3);
}

template <class T> T GMANHermiteSpline(gman::Real value, int nvals, T fvals[]) {
  auto nbSeg = 1 + (nvals - 4) / 2;
  int ptr;
  value = GMANSplineSegment(value, nbSeg, ptr);
  const auto first = ptr * RI_HERMITESTEP;
  auto vv = value * value;
  auto vvv = vv * value;

  gman::Real c0, c1, c2, c3;
  c0 = 2 * vvv - 3.0 * vv + 1.0;
  c1 = vvv - 2.0 * vv + value;
  c2 = -2.0 * vvv + 3.0 * vv;
  c3 = vvv - vv;

  return (fvals[first] * c0 + fvals[first + 1] * c1 + fvals[first + 2] * c2 + fvals[first + 3] * c3);
}

template <class T> T GMANLinearSpline(gman::Real value, int nvals, T fvals[]) {
  auto nbSeg = 1 + (nvals - 4);
  int ptr;
  value = GMANSplineSegment(value, nbSeg, ptr);

  return (fvals[ptr + 1] * (1 - value) + fvals[ptr + 2] * value);
}

// The shading-language faceforward, reflect, refract and fresnel carry the
// GMAN prefix, matching their definitions in gmanslapi.cpp.
GMAN_EXPORT GMANVector GMANFaceForward(const GMANVector& n, const GMANVector& i, const GMANVector& nr);
GMAN_EXPORT GMANVector GMANReflect(const GMANVector& i, const GMANVector& n);
GMAN_EXPORT GMANVector GMANRefract(const GMANVector& i, const GMANVector& n, gman::Real eta);
GMAN_EXPORT void GMANFresnel(const GMANVector& i, const GMANVector& n, gman::Real eta, gman::Real& kr, gman::Real& kt);
GMAN_EXPORT void GMANFresnel(const GMANVector& i, const GMANVector& n, gman::Real eta, gman::Real& kr, gman::Real& kt,
                             GMANVector& r, GMANVector& t);
