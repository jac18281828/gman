/* SPDX-License-Identifier: LGPL-2.1-or-later */

/*----------------------------------------------------------
  Copyright (C) Lionel Joseph Lacour 2000, 2001
  2000/08/02  First release
  2001/02     Added bicubic Patch and PatchMesh tools
  ----------------------------------------------------------
  Handle basis storage.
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

#include "gmanbasis.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "gmanvector4.h"
#include "ri.h"

RtBasis RiBezierBasis = {{-1, 3, -3, 1}, {3, -6, 3, 0}, {-3, 3, 0, 0}, {1, 0, 0, 0}};

RtBasis RiBSplineBasis = {{-1.0 / 6, 3.0 / 6, -3.0 / 6, 1.0 / 6},
                          {3.0 / 6, -6.0 / 6, 3.0 / 6, 0.0 / 6},
                          {-3.0 / 6, 0.0 / 6, 3.0 / 6, 0.0 / 6},
                          {1.0 / 6, 4.0 / 6, 1.0 / 6, 0.0 / 6}};

RtBasis RiCatmullRomBasis = {{-1.0 / 2, 3.0 / 2, -3.0 / 2, 1.0 / 2},
                             {2.0 / 2, -5.0 / 2, 4.0 / 2, -1.0 / 2},
                             {-1.0 / 2, 0.0 / 2, 1.0 / 2, 0.0 / 2},
                             {0.0 / 2, 2.0 / 2, 0.0 / 2, 0.0 / 2}};

RtBasis RiHermiteBasis = {{2, 1, -2, 1}, {-3, -2, 3, -1}, {0, 1, 0, 0}, {1, 0, 0, 0}};

RtBasis RiPowerBasis = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};

GMANBasis::GMANBasis() {
  uBasis = GMANMatrix4(RiBezierBasis);
  vBasis = GMANMatrix4(RiBezierBasis);
  uStep = vStep = RI_BEZIERSTEP;
}

GMANBasis::GMANBasis(const GMANBasis& basis) {
  uBasis = basis.uBasis;
  vBasis = basis.vBasis;
  uStep = basis.uStep;
  vStep = basis.vStep;
};

// dtor
GMANBasis::~GMANBasis() = default;

/*----------------------------------------------------------
 * Bicubic Patch tools
 */
GMANPoint GMANBasis::bicubic(gman::Real u, gman::Real v, gman::Real const* pts) const {
  GMANVector4 q[4];
  auto pa = GMANVector4(u * u * u, u * u, u, 1.0);
  auto pb = GMANVector4(v * v * v, v * v, v, 1.0);
  pa = pa * uBasis;
  pb = pb * vBasis;

  for (auto i = 0; i < 4; i++) {
    auto p1 = GMANVector4(&pts[0 + i * 12]);
    auto p2 = GMANVector4(&pts[3 + i * 12]);
    auto p3 = GMANVector4(&pts[6 + i * 12]);
    auto p4 = GMANVector4(&pts[9 + i * 12]);
    q[i] = p1 * pa.getX() + p2 * pa.getY() + p3 * pa.getZ() + p4 * pa.getW();
  }
  auto res = GMANVector4(q[0] * pb.getX() + q[1] * pb.getY() + q[2] * pb.getZ() + q[3] * pb.getW());
  return (GMANVector)res;
}

GMANPoint GMANBasis::bicubicZ(gman::Real u, gman::Real v, gman::Real const* pts) const {
  GMANVector4 q[4];
  auto pa = GMANVector4(u * u * u, u * u, u, 1.0);
  auto pb = GMANVector4(v * v * v, v * v, v, 1.0);
  pa = pa * uBasis;
  pb = pb * vBasis;

  for (auto i = 0; i < 4; i++) {
    auto p1 = GMANVector(0.000, (1.0 / 3) * i, pts[0 + i * 4]);
    auto p2 = GMANVector(1.0 / 3, (1.0 / 3) * i, pts[1 + i * 4]);
    auto p3 = GMANVector(2.0 / 3, (1.0 / 3) * i, pts[2 + i * 4]);
    auto p4 = GMANVector(1.000, (1.0 / 3) * i, pts[3 + i * 4]);
    q[i] = p1 * pa.getX() + p2 * pa.getY() + p3 * pa.getZ() + p4 * pa.getW();
  }
  auto res = GMANVector4(q[0] * pb.getX() + q[1] * pb.getY() + q[2] * pb.getZ() + q[3] * pb.getW());
  return res;
}

GMANPoint GMANBasis::bicubicW(gman::Real u, gman::Real v, gman::Real const* pts) const {
  GMANVector4 q[4];
  auto pa = GMANVector4(u * u * u, u * u, u, 1.0);
  auto pb = GMANVector4(v * v * v, v * v, v, 1.0);
  pa = pa * uBasis;
  pb = pb * vBasis;

  for (auto i = 0; i < 4; i++) {
    auto p1 = GMANVector4(&pts[0 + i * 16]);
    auto p2 = GMANVector4(&pts[4 + i * 16]);
    auto p3 = GMANVector4(&pts[8 + i * 16]);
    auto p4 = GMANVector4(&pts[12 + i * 16]);
    q[i] = p1 * pa.getX() + p2 * pa.getY() + p3 * pa.getZ() + p4 * pa.getW();
  }
  auto res = GMANVector(q[0] * pb.getX() + q[1] * pb.getY() + q[2] * pb.getZ() + q[3] * pb.getW());
  return res;
}

/*----------------------------------------------------------
 * Bicubic PatchMesh tools
 */
// astart/bstart run over valid point indices [0,nu) and [0,nv); a and b
// add up to a sub-patch's own 4x4 extent. A periodic axis's last sub-patch
// starts at nu-uStep (or nv-vStep) and can reach i==nu exactly, the index
// that closes the loop back onto point 0 -- wrapping only when i is
// strictly greater than nu leaves that exact index unwrapped and one past
// the valid range.
int GMANBasis::offset(int astart, int bstart, int a, int b, int nu, int nv, int pntSize) const {
  int i, j;
  i = astart + a;
  j = bstart + b;
  if (i >= nu)
    i -= nu;
  if (j >= nv)
    j -= nv;
  return pntSize * (i + nu * j);
}

GMANPoint GMANBasis::bicubicMesh(gman::Real u, gman::Real v, int nu, bool uwrap, int nv, bool vwrap,
                                 gman::Real const* pts) const {
  // number of patchs in u and v direction
  int nbupatch, nbvpatch;
  if (uwrap == true) {
    nbupatch = nu / uStep;
  } else {
    nbupatch = 1 + (nu - 4) / uStep;
  }
  if (vwrap == true) {
    nbvpatch = nv / vStep;
  } else {
    nbvpatch = 1 + (nv - 4) / vStep;
  }

  // find which patch to draw
  //
  // floor(u*nbupatch) reaches nbupatch itself at u==1.0 exactly, one past
  // the last valid sub-patch (nbupatch-1) -- and getNormal's finite
  // difference samples slightly beyond both ends of [0,1] besides. Clamp
  // to the valid sub-patch range and let newU/newV carry the overshoot:
  // at u==1.0 that puts newU at the trailing edge (1.0) of the last
  // sub-patch rather than the leading edge of one that does not exist,
  // and on a periodic axis it lands exactly on the sub-patch offset()
  // wraps back onto index 0, closing the loop onto u==0.0.
  auto patchUStart = (int)floor(u * nbupatch);
  if (patchUStart < 0) {
    patchUStart = 0;
  } else if (patchUStart >= nbupatch) {
    patchUStart = nbupatch - 1;
  }
  auto patchVStart = (int)floor(v * nbvpatch);
  if (patchVStart < 0) {
    patchVStart = 0;
  } else if (patchVStart >= nbvpatch) {
    patchVStart = nbvpatch - 1;
  }
  auto newU = u * nbupatch - patchUStart;
  auto newV = v * nbvpatch - patchVStart;
  patchUStart *= uStep;
  patchVStart *= vStep;

  // Calculate Point coords at u,v
  GMANVector q[4];
  auto pa = GMANVector4(newU * newU * newU, newU * newU, newU, 1.0);
  auto pb = GMANVector4(newV * newV * newV, newV * newV, newV, 1.0);
  pa = pa * uBasis;
  pb = pb * vBasis;

  int ofst;
  for (auto i = 0; i < 4; i++) {
    ofst = offset(patchUStart, patchVStart, 0, i, nu, nv, 3);
    auto p1 = GMANVector(&pts[ofst]);

    ofst = offset(patchUStart, patchVStart, 1, i, nu, nv, 3);
    auto p2 = GMANVector(&pts[ofst]);

    ofst = offset(patchUStart, patchVStart, 2, i, nu, nv, 3);
    auto p3 = GMANVector(&pts[ofst]);

    ofst = offset(patchUStart, patchVStart, 3, i, nu, nv, 3);
    auto p4 = GMANVector(&pts[ofst]);

    q[i] = p1 * pa.getX() + p2 * pa.getY() + p3 * pa.getZ() + p4 * pa.getW();
  }
  auto res = GMANVector(q[0] * pb.getX() + q[1] * pb.getY() + q[2] * pb.getZ() + q[3] * pb.getW());
  return res;
}

GMANPoint GMANBasis::bicubicMeshZ(gman::Real u, gman::Real v, int nu, int nv, gman::Real const* pts) const {
  // number of patchs in u and v direction
  auto nbupatch = 1 + (nu - 4) / uStep;
  auto nbvpatch = 1 + (nv - 4) / vStep;

  // find which patch to draw
  auto scustart = (int)floor(u * nbupatch);
  auto scvstart = (int)floor(v * nbvpatch);
  auto newU = u * nbupatch - scustart;
  auto newV = v * nbvpatch - scvstart;
  auto patchUStart = scustart * uStep;
  auto patchVStart = scvstart * vStep;

  // Calculate Point coords at u,v
  GMANVector q[4];
  auto pa = GMANVector4(newU * newU * newU, newU * newU, newU, 1.0);
  auto pb = GMANVector4(newV * newV * newV, newV * newV, newV, 1.0);
  pa = pa * uBasis;
  pb = pb * vBasis;

  auto scu = static_cast<gman::Real>(1.0 / (nu - 1));
  auto scv = static_cast<gman::Real>(1.0 / (nv - 1));

  int ofst;
  for (auto i = 0; i < 4; i++) {
    ofst = patchUStart + 0 + (patchVStart + i) * nu;
    auto p1 = GMANVector(scustart * scu, (scvstart + i) * scv, pts[ofst]);

    ofst = patchUStart + 1 + (patchVStart + i) * nu;
    auto p2 = GMANVector((scustart + 1) * scu, (scvstart + i) * scv, pts[ofst]);

    ofst = patchUStart + 2 + (patchVStart + i) * nu;
    auto p3 = GMANVector((scustart + 2) * scu, (scvstart + i) * scv, pts[ofst]);

    ofst = patchUStart + 3 + (patchVStart + i) * nu;
    auto p4 = GMANVector((scustart + 3) * scu, (scvstart + i) * scv, pts[ofst]);

    q[i] = p1 * pa.getX() + p2 * pa.getY() + p3 * pa.getZ() + p4 * pa.getW();
  }
  auto res = GMANVector(q[0] * pb.getX() + q[1] * pb.getY() + q[2] * pb.getZ() + q[3] * pb.getW());
  return res;
}

GMANPoint GMANBasis::bicubicMeshW(gman::Real u, gman::Real v, int nu, bool uwrap, int nv, bool vwrap,
                                  gman::Real const* pts) const {
  // number of patchs in u and v direction
  int nbupatch, nbvpatch;
  if (uwrap == true) {
    nbupatch = nu / uStep;
  } else {
    nbupatch = 1 + (nu - 4) / uStep;
  }
  if (vwrap == true) {
    nbvpatch = nv / vStep;
  } else {
    nbvpatch = 1 + (nv - 4) / vStep;
  }

  // find which patch to draw
  auto patchUStart = (int)floor(u * nbupatch);
  auto patchVStart = (int)floor(v * nbvpatch);
  auto newU = u * nbupatch - patchUStart;
  auto newV = v * nbvpatch - patchVStart;
  patchUStart *= uStep;
  patchVStart *= vStep;

  // Calculate Point coords at u,v
  GMANVector4 q[4];
  auto pa = GMANVector4(newU * newU * newU, newU * newU, newU, 1.0);
  auto pb = GMANVector4(newV * newV * newV, newV * newV, newV, 1.0);
  pa = pa * uBasis;
  pb = pb * vBasis;

  int ofst;
  for (auto i = 0; i < 4; i++) {
    ofst = offset(patchUStart, patchVStart, 0, i, nu, nv, 4);
    auto p1 = GMANVector4(&pts[ofst]);

    ofst = offset(patchUStart, patchVStart, 1, i, nu, nv, 4);
    auto p2 = GMANVector4(&pts[ofst]);

    ofst = offset(patchUStart, patchVStart, 2, i, nu, nv, 4);
    auto p3 = GMANVector4(&pts[ofst]);

    ofst = offset(patchUStart, patchVStart, 3, i, nu, nv, 4);
    auto p4 = GMANVector4(&pts[ofst]);

    q[i] = p1 * pa.getX() + p2 * pa.getY() + p3 * pa.getZ() + p4 * pa.getW();
  }
  auto res = GMANVector(q[0] * pb.getX() + q[1] * pb.getY() + q[2] * pb.getZ() + q[3] * pb.getW());
  return res;
}
