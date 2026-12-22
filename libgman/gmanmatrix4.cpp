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

#include <cmath>
#include <numbers>

#include "gman/export.h"
#include "gmanerror.h"
#include "gmanmath.h"
#include "gmanmatrix4.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "gmanvector4.h"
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
  const auto s = std::sin(angle);
  const auto c = std::cos(angle);
  const auto omc = 1 - c;
  const auto xx = dx * dx;
  const auto xy = dx * dy;
  const auto xz = dx * dz;
  const auto yy = dy * dy;
  const auto yz = dy * dz;
  const auto zz = dz * dz;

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

namespace {

[[noreturn]] void refuseSkewAxes() {
  throw GMANError(RIE_MATH, RIE_ERROR, "Skew: an axis has no direction or the axes are parallel");
}

} // namespace

template <typename T> Matrix4<T> skew(T angle, Vector<T> const& a, Vector<T> const& b) {
  if (!gman::normalized(b)) {
    refuseSkewAxes();
  }
  const auto a2 = a - b * a.dot(b);
  const auto remainder = gman::normalized(a2);
  if (!remainder) {
    refuseSkewAxes();
  }
  const auto n1 = *remainder;
  const auto an1 = a.dot(n1);
  if (an1 == 0) {
    refuseSkewAxes();
  }
  const auto an2 = a.dot(b);

  constexpr T radiansPerDegree = std::numbers::pi_v<T> / 180;
  const auto radians = angle * radiansPerDegree;
  const auto sine = std::sin(radians);
  const auto cosine = std::cos(radians);
  const auto rx = an1 * cosine - an2 * sine;
  const auto ry = an1 * sine + an2 * cosine;

  if (rx <= 0) {
    auto error = GMANError(RIE_CONSISTENCY, RIE_ERROR, "Skew: angle too large");
    throw error;
  }

  const auto alpha = ry / rx - an2 / an1;
  const auto shear = [alpha](T row, T column) { return row * column * alpha; };

  const T entries[4][4] = {{1 + shear(n1.getX(), b.getX()), shear(n1.getX(), b.getY()), shear(n1.getX(), b.getZ()), 0},
                           {shear(n1.getY(), b.getX()), 1 + shear(n1.getY(), b.getY()), shear(n1.getY(), b.getZ()), 0},
                           {shear(n1.getZ(), b.getX()), shear(n1.getZ(), b.getY()), 1 + shear(n1.getZ(), b.getZ()), 0},
                           {0, 0, 0, 1}};
  return Matrix4<T>(entries);
}

// RiProjection perspective and orthographic matrix.
//
// Consumed via GMANVector4::projTransform, which computes
// out[i] = row_i(M).(x,y,z) + M[i][3] -- the convention already in use for
// the projection stage (see persp(), above, which the RiPerspective
// transform command builds the same way). w is placed in row 3 so it carries
// z directly (RenderMan's camera looks down +z) instead of a constant.
//
// A far distance of kRiInfinity or more is no far plane. The perspective z row
// is then (0, 0, 0, -near): clip z is -near and the depth z/w is -near/w, which
// is -1 at the hither plane and, for a near distance above 0, strictly less for
// a nearer point. The finite mapping's constant term 1 rounds away every depth
// at a small near distance. The orthographic z row is (0, 0, 1, -(1 + near)):
// the depth is camera z less a constant, which the hither plane takes to -1,
// and it exceeds w, so a clipper that tests the far plane must drop it
// (GMANViewingSystem::hasFarPlane).
template <typename T> Matrix4<T> prjPersp(T fov, T nearDist, T farDist) {
  const auto invT = T(1.0 / tan((fov / 2) * DEGTORAD));
  if (farDist >= kRiInfinity<T>) {
    const T unbounded[4][4] = {{invT, 0, 0, 0}, {0, invT, 0, 0}, {0, 0, 0, -nearDist}, {0, 0, 1, 0}};
    return Matrix4<T>(unbounded);
  }
  const T entries[4][4] = {{invT, 0, 0, 0},
                           {0, invT, 0, 0},
                           {0, 0, (farDist + nearDist) / (farDist - nearDist),
                            static_cast<T>(-2.0 * farDist * nearDist / (farDist - nearDist))},
                           {0, 0, 1, 0}};
  return Matrix4<T>(entries);
}

template <typename T> Matrix4<T> prjOrtho(T nearDist, T farDist) {
  if (farDist >= kRiInfinity<T>) {
    const T unbounded[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, -(1 + nearDist)}, {0, 0, 0, 1}};
    return Matrix4<T>(unbounded);
  }
  const T entries[4][4] = {
      {1, 0, 0, 0},
      {0, 1, 0, 0},
      {0, 0, static_cast<T>(2.0 / (farDist - nearDist)), -(farDist + nearDist) / (farDist - nearDist)},
      {0, 0, 0, 1}};
  return Matrix4<T>(entries);
}

// Row-vector transform of nbpts points through Point's operator*: dest = (src, 1) * M, divided by the
// resulting w when it is neither 0 nor 1.
template <typename T> void Matrix4<T>::p3m(int nbpts, T* src, T* dest) const {
  for (auto i = 0; i < nbpts * 3; i += 3) {
    const auto p = Point<T>(src[0 + i], src[1 + i], src[2 + i]) * *this;
    dest[0 + i] = p.getX();
    dest[1 + i] = p.getY();
    dest[2 + i] = p.getZ();
  }
}

// Homogeneous counterpart of p3m: nbpts row vectors through Vector4's operator*, w carried through
// unnormalized.
template <typename T> void Matrix4<T>::p4m(int nbpts, T* src, T* dest) const {
  for (auto i = 0; i < nbpts * 4; i += 4) {
    const auto v = Vector4<T>(src[0 + i], src[1 + i], src[2 + i], src[3 + i]) * *this;
    dest[0 + i] = v.getX();
    dest[1 + i] = v.getY();
    dest[2 + i] = v.getZ();
    dest[3 + i] = v.getW();
  }
}

GMANPoint transformPoint(GMANMatrix4 const& m, GMANPoint const& p) { return p * m; }

GMANVector transformDirection(GMANMatrix4 const& m, GMANVector const& v) { return v * m; }

} // namespace gman

template class GMAN_TEMPLATE_EXPORT gman::Matrix4<RtFloat>;
template class GMAN_TEMPLATE_EXPORT gman::Matrix4<gman::PartnerReal>;

template gman::Matrix4<RtFloat> gman::persp<RtFloat>(RtFloat);
template gman::Matrix4<RtFloat> gman::trans<RtFloat>(RtFloat, RtFloat, RtFloat);
template gman::Matrix4<RtFloat> gman::rot<RtFloat>(RtFloat, RtFloat, RtFloat, RtFloat);
template gman::Matrix4<RtFloat> gman::scale<RtFloat>(RtFloat, RtFloat, RtFloat);
template gman::Matrix4<RtFloat> gman::skew<RtFloat>(RtFloat, gman::Vector<RtFloat> const&,
                                                    gman::Vector<RtFloat> const&);
template gman::Matrix4<RtFloat> gman::prjPersp<RtFloat>(RtFloat, RtFloat, RtFloat);
template gman::Matrix4<RtFloat> gman::prjOrtho<RtFloat>(RtFloat, RtFloat);

template gman::Matrix4<gman::PartnerReal> gman::persp<gman::PartnerReal>(gman::PartnerReal);
template gman::Matrix4<gman::PartnerReal> gman::trans<gman::PartnerReal>(gman::PartnerReal, gman::PartnerReal,
                                                                         gman::PartnerReal);
template gman::Matrix4<gman::PartnerReal> gman::rot<gman::PartnerReal>(gman::PartnerReal, gman::PartnerReal,
                                                                       gman::PartnerReal, gman::PartnerReal);
template gman::Matrix4<gman::PartnerReal> gman::scale<gman::PartnerReal>(gman::PartnerReal, gman::PartnerReal,
                                                                         gman::PartnerReal);
template gman::Matrix4<gman::PartnerReal> gman::skew<gman::PartnerReal>(gman::PartnerReal,
                                                                        gman::Vector<gman::PartnerReal> const&,
                                                                        gman::Vector<gman::PartnerReal> const&);
template gman::Matrix4<gman::PartnerReal> gman::prjPersp<gman::PartnerReal>(gman::PartnerReal, gman::PartnerReal,
                                                                            gman::PartnerReal);
template gman::Matrix4<gman::PartnerReal> gman::prjOrtho<gman::PartnerReal>(gman::PartnerReal, gman::PartnerReal);
