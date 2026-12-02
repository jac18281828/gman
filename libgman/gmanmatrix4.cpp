/* SPDX-License-Identifier: LGPL-2.1-or-later */

/*---------------------------------------------------------
  Copyright (C) Lionel Joseph Lacour 2000, 2001
  November 2000  First release

  April 2002:   JAC - major rewrite of this code.

  ---------------------------------------------------------
  4x4 matrix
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

#include <array>
#include <cmath>

#include "gmanerror.h"
#include "gmanmath.h"
#include "gmanmatrix.h"
#include "gmanmatrix4.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "ri.h"

namespace gman {

// near=1 far=+infinity (The RenderMan Companion)
template <typename T> Matrix4<T> persp(T fov) {
  const auto t = T(tan((fov / 2) * DEGTORAD));
  const T entries[4][4] = {{1, 0, 0, t}, {0, 1, 0, -t}, {0, 0, 1, t}, {0, 0, 0, 0}};
  return Matrix4<T>(entries);
}

template <typename T> Matrix4<T> trans(T dx, T dy, T dz) {
  const T entries[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {dx, dy, dz, 1}};
  return Matrix4<T>(entries);
}

template <typename T> Matrix4<T> rot(T angle, T dx, T dy, T dz) {
  T s, c, omc, xx, xy, xz, yy, yz, zz;

  // Normalize the axis
  auto mag = sqrt(dx * dx + dy * dy + dz * dz);
  dx /= mag;
  dy /= mag;
  dz /= mag;

  s = sin(angle);
  c = cos(angle);
  omc = 1 - c;
  xx = dx * dx;
  xy = dx * dy;
  xz = dx * dz;
  yy = dy * dy;
  yz = dy * dz;
  zz = dz * dz;

  const T entries[4][4] = {{omc * xx + c, omc * xy + dz * s, omc * xz - dy * s, 0},
                           {omc * xy - dz * s, omc * yy + c, omc * yz + dx * s, 0},
                           {omc * xz + dy * s, omc * yz - dx * s, omc * zz + c, 0},
                           {0, 0, 0, 1}};
  return Matrix4<T>(entries);
}

template <typename T> Matrix4<T> scale(T sx, T sy, T sz) {
  const T entries[4][4] = {{sx, 0, 0, 0}, {0, sy, 0, 0}, {0, 0, sz, 0}, {0, 0, 0, 1}};
  return Matrix4<T>(entries);
}

template <typename T> Matrix4<T> skew(T angle, Vector<T>& a, Vector<T>& b) {
  auto n1 = Vector<T>();
  auto n2 = Vector<T>();
  auto a1 = Vector<T>();
  auto a2 = Vector<T>();
  T an1, an2;
  T rx, ry;
  T alpha;

  n2 = gman::normalized(b).value_or(b);
  a1 = n2 * a.dot(n2);
  a2 = a - a1;
  n1 = gman::normalized(a2).value_or(a2);

  an1 = a.dot(n1);
  an2 = a.dot(n2);

  rx = an1 * cos(angle * DEGTORAD) - an2 * sin(angle * DEGTORAD);
  ry = an1 * sin(angle * DEGTORAD) + an2 * cos(angle * DEGTORAD);

  if (rx <= 0.0) {
    auto error = GMANError(RIE_CONSISTENCY, RIE_ERROR, "Skew: angle too large");
    throw error;
  }

  // A parallel to B??
  if (an1 == 0) {
    alpha = 0;
  } else {
    alpha = ry / rx - an2 / an1;
  }

  const T entries[4][4] = {{static_cast<T>(n1.getX() * n2.getX() * alpha + 1.0), n1.getX() * n2.getY() * alpha,
                            n1.getX() * n2.getZ() * alpha, 0},
                           {n1.getY() * n2.getX() * alpha, static_cast<T>(n1.getY() * n2.getY() * alpha + 1.0),
                            n1.getY() * n2.getZ() * alpha, 0},
                           {n1.getZ() * n2.getX() * alpha, n1.getZ() * n2.getY() * alpha,
                            static_cast<T>(n1.getZ() * n2.getZ() * alpha + 1.0), 0},
                           {0, 0, 0, 1}};
  return Matrix4<T>(entries);
}

// RiProjection perspective and orthographic matrix.
//
// Consumed via GMANVector4::projTransform / GMANPoint::operator*=, which
// both compute out[i] = row_i(M).(x,y,z) + M[i][3] -- the convention already
// in use for the projection stage (see persp(), above, which the RiPerspective
// transform command builds the same way). w is placed in row 3 so it carries
// z directly (RenderMan's camera looks down +z) instead of a constant.
template <typename T> Matrix4<T> prjPersp(T fov, T nearDist, T farDist) {
  const auto invT = T(1.0 / tan((fov / 2) * DEGTORAD));
  const T entries[4][4] = {{invT, 0, 0, 0},
                           {0, invT, 0, 0},
                           {0, 0, (farDist + nearDist) / (farDist - nearDist),
                            static_cast<T>(-2.0 * farDist * nearDist / (farDist - nearDist))},
                           {0, 0, 1, 0}};
  return Matrix4<T>(entries);
}

template <typename T> Matrix4<T> prjOrtho(T nearDist, T farDist) {
  const T entries[4][4] = {
      {1, 0, 0, 0},
      {0, 1, 0, 0},
      {0, 0, static_cast<T>(2.0 / (farDist - nearDist)), -(farDist + nearDist) / (farDist - nearDist)},
      {0, 0, 0, 1}};
  return Matrix4<T>(entries);
}

// Row-vector (p*M) transform of a non-homogeneous point: dest_j =
// sum_i src_i*M[i][j] + M[3][j], matching trans()/rot()/scale(),
// which store translation in row 3. Divides by the resulting w so a
// (rare) projective matrix passed here still produces a valid point.
template <typename T> void Matrix4<T>::p3m(int nbpts, T* src, T* dest) const {
  for (auto i = 0; i < nbpts * 3; i += 3) {
    const auto x = src[0 + i];
    const auto y = src[1 + i];
    const auto z = src[2 + i];
    auto rx = x * mtrx[0][0] + y * mtrx[1][0] + z * mtrx[2][0] + mtrx[3][0];
    auto ry = x * mtrx[0][1] + y * mtrx[1][1] + z * mtrx[2][1] + mtrx[3][1];
    auto rz = x * mtrx[0][2] + y * mtrx[1][2] + z * mtrx[2][2] + mtrx[3][2];
    const auto rw = x * mtrx[0][3] + y * mtrx[1][3] + z * mtrx[2][3] + mtrx[3][3];
    if (rw != 1.0 && rw != 0.0) {
      const auto invw = T(1.0 / rw);
      rx *= invw;
      ry *= invw;
      rz *= invw;
    }
    dest[0 + i] = rx;
    dest[1 + i] = ry;
    dest[2 + i] = rz;
  }
}

// Homogeneous counterpart of p3m: carries w through unnormalized, for
// callers (e.g. normal transforms) that need the raw row-vector product
// rather than a perspective-divided point.
template <typename T> void Matrix4<T>::p4m(int nbpts, T* src, T* dest) const {
  for (auto i = 0; i < nbpts * 4; i += 4) {
    const auto x = src[0 + i];
    const auto y = src[1 + i];
    const auto z = src[2 + i];
    const auto w = src[3 + i];
    dest[0 + i] = x * mtrx[0][0] + y * mtrx[1][0] + z * mtrx[2][0] + w * mtrx[3][0];
    dest[1 + i] = x * mtrx[0][1] + y * mtrx[1][1] + z * mtrx[2][1] + w * mtrx[3][1];
    dest[2 + i] = x * mtrx[0][2] + y * mtrx[1][2] + z * mtrx[2][2] + w * mtrx[3][2];
    dest[3 + i] = x * mtrx[0][3] + y * mtrx[1][3] + z * mtrx[2][3] + w * mtrx[3][3];
  }
}

GMANPoint transformPoint(GMANMatrix4 const& m, GMANPoint const& p) {
  auto src = std::array{p.getX(), p.getY(), p.getZ()};
  auto dest = src;
  m.p3m(1, src.data(), dest.data());
  return GMANPoint(dest[0], dest[1], dest[2]);
}

GMANVector transformDirection(GMANMatrix4 const& m, GMANVector const& v) {
  const RtFloat linear[3][3] = {{m[0][0], m[0][1], m[0][2]}, {m[1][0], m[1][1], m[1][2]}, {m[2][0], m[2][1], m[2][2]}};
  const auto out = Matrix<RtFloat, 3>(linear).rowProduct({v.getX(), v.getY(), v.getZ()});
  return GMANVector(out[0], out[1], out[2]);
}

} // namespace gman

template class gman::Matrix4<RtFloat>;
template class gman::Matrix4<gman::PartnerReal>;

template gman::Matrix4<RtFloat> gman::persp<RtFloat>(RtFloat);
template gman::Matrix4<RtFloat> gman::trans<RtFloat>(RtFloat, RtFloat, RtFloat);
template gman::Matrix4<RtFloat> gman::rot<RtFloat>(RtFloat, RtFloat, RtFloat, RtFloat);
template gman::Matrix4<RtFloat> gman::scale<RtFloat>(RtFloat, RtFloat, RtFloat);
template gman::Matrix4<RtFloat> gman::skew<RtFloat>(RtFloat, gman::Vector<RtFloat>&, gman::Vector<RtFloat>&);
template gman::Matrix4<RtFloat> gman::prjPersp<RtFloat>(RtFloat, RtFloat, RtFloat);
template gman::Matrix4<RtFloat> gman::prjOrtho<RtFloat>(RtFloat, RtFloat);

template gman::Matrix4<gman::PartnerReal> gman::persp<gman::PartnerReal>(gman::PartnerReal);
template gman::Matrix4<gman::PartnerReal> gman::trans<gman::PartnerReal>(gman::PartnerReal, gman::PartnerReal,
                                                                         gman::PartnerReal);
template gman::Matrix4<gman::PartnerReal> gman::rot<gman::PartnerReal>(gman::PartnerReal, gman::PartnerReal,
                                                                       gman::PartnerReal, gman::PartnerReal);
template gman::Matrix4<gman::PartnerReal> gman::scale<gman::PartnerReal>(gman::PartnerReal, gman::PartnerReal,
                                                                         gman::PartnerReal);
template gman::Matrix4<gman::PartnerReal>
gman::skew<gman::PartnerReal>(gman::PartnerReal, gman::Vector<gman::PartnerReal>&, gman::Vector<gman::PartnerReal>&);
template gman::Matrix4<gman::PartnerReal> gman::prjPersp<gman::PartnerReal>(gman::PartnerReal, gman::PartnerReal,
                                                                            gman::PartnerReal);
template gman::Matrix4<gman::PartnerReal> gman::prjOrtho<gman::PartnerReal>(gman::PartnerReal, gman::PartnerReal);
