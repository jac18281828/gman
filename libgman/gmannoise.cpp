/* SPDX-License-Identifier: LGPL-2.1-or-later */

/*----------------------------------------------------------
  Copyright (C) Lionel Joseph Lacour 2001, 2002
  February 2001 First release
  ----------------------------------------------------------
  This code based on Ken Perlin gradient noise function.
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
#include <limits>

#include "gmanmath.h"
#include "gmannoise.h"
#include "gmanpoint.h"
#include "gmanvector.h"
#include "gmanvector4.h"
#include "ri.h"

namespace gman {

namespace {

constexpr RtFloat kNaN = std::numeric_limits<RtFloat>::quiet_NaN();
constexpr RtFloat kLatticeLimit = 0x1p30f;

bool wrapLattice(RtFloat& coordinate, RtInt lattice) {
  if (!std::isfinite(coordinate)) {
    return false;
  }
  if (std::fabs(coordinate) >= kLatticeLimit) {
    coordinate = std::fmod(coordinate, static_cast<RtFloat>(lattice));
  }
  return true;
}

bool wrapPeriodic(RtFloat& coordinate, RtFloat period, RtInt lattice) {
  if (!std::isfinite(period)) {
    return false;
  }
  coordinate = GMANMod(coordinate, period);
  return wrapLattice(coordinate, lattice);
}

} // namespace

RtFloat Noise::rn() { return 1.0 - 2.0 * (rng() / (rng.max() + 0.0)); }

Noise::Noise() : rng(808) {
  prn = prn1;
  cprn = cprn1;

  RtInt i, t, u;
  for (i = 0; i < kN; i++) {
    prn1[i] = i;
    prn2[i] = i;
    prn3[i] = i;
  }
  for (i = 0; i < kN; i++) {
    t = prn1[i];
    u = (RtInt)(kN * (rng() / (rng.max() + 1.0)));
    prn1[i] = prn1[u];
    prn1[u] = t;
  }

  for (i = 0; i < kN; i++) {
    t = prn2[i];
    u = (RtInt)(kN * (rng() / (rng.max() + 1.0)));
    prn2[i] = prn2[u];
    prn2[u] = t;
  }

  for (i = 0; i < kN; i++) {
    t = prn3[i];
    u = (RtInt)(kN * (rng() / (rng.max() + 1.0)));
    prn3[i] = prn3[u];
    prn3[u] = t;
  }

  i = 0;
  while (i != kN * 4) {
    GMANVector4 a(rn(), rn(), rn(), rn());
    if (gman::magnitude(a) > 1.0 || gman::magnitude(a) < 0.1)
      continue;
    a = gman::normalized(a).value_or(a);
    vect[i + 0] = a.getX();
    vect[i + 1] = a.getY();
    vect[i + 2] = a.getZ();
    vect[i + 3] = a.getW();
    i += 4;
  }

  for (i = 0; i < CN; i++) {
    cprn1[i] = i;
    cprn2[i] = i;
    cprn3[i] = i;
  }
  for (i = 0; i < CN; i++) {
    t = cprn1[i];
    u = (RtInt)(CN * (rng() / (rng.max() + 1.0)));
    cprn1[i] = cprn1[u];
    cprn1[u] = t;
  }

  for (i = 0; i < CN; i++) {
    t = cprn2[i];
    u = (RtInt)(CN * (rng() / (rng.max() + 1.0)));
    cprn2[i] = cprn2[u];
    cprn2[u] = t;
  }

  for (i = 0; i < CN; i++) {
    t = cprn3[i];
    u = (RtInt)(CN * (rng() / (rng.max() + 1.0)));
    cprn3[i] = cprn3[u];
    cprn3[u] = t;
  }

  for (i = 0; i < CN; i++) {
    cvect[i] = rn();
  }
}

#define SMOOTH(x) (x * x * (3.0 - 2.0 * x))
#define LERP(x, a, b) (a + x * (b - a))
#define RND1(x) prn[(x) & kMask]
#define RND2(x, y) prn[(prn[(x) & kMask] + y) & kMask]
#define RND3(x, y, z) prn[(prn[(prn[(x) & kMask] + y) & kMask] + z) & kMask]
#define RND4(x, y, z, w) prn[(prn[(prn[(prn[(x) & kMask] + y) & kMask] + z) & kMask] + w) & kMask]

/* 1D noise */
RtFloat Noise::noise(RtFloat v) {
  if (!wrapLattice(v, kN)) {
    return kNaN;
  }
  RtInt i = (RtInt)floor(v);

  RtFloat f0, f1, st;
  f0 = v - i;
  f1 = f0 - 1.0;
  st = SMOOTH(f0);

  f0 *= vect[4 * RND1(i)];
  f1 *= vect[4 * RND1(i + 1)];
  return 0.5 + 0.5 * LERP(st, f0, f1);
}

/* 2D noise */
RtFloat Noise::noise(RtFloat u, RtFloat v) {
  if (!(wrapLattice(u, kN) && wrapLattice(v, kN))) {
    return kNaN;
  }
  RtInt i = (RtInt)floor(u);
  RtInt j = (RtInt)floor(v);

  RtFloat fu0, fu1, stu;
  fu0 = u - i;
  fu1 = fu0 - 1.0;
  stu = SMOOTH(fu0);

  RtFloat fv0, fv1, stv;
  fv0 = v - j;
  fv1 = fv0 - 1.0;
  stv = SMOOTH(fv0);

  RtInt id0 = 4 * RND2(i, j);
  RtInt id1 = 4 * RND2(i + 1, j);
  RtInt id2 = 4 * RND2(i, j + 1);
  RtInt id3 = 4 * RND2(i + 1, j + 1);

  RtFloat t1, t2, t3, t4;
  t1 = fu0 * vect[id0] + fv0 * vect[id0 + 1];
  t2 = fu1 * vect[id1] + fv0 * vect[id1 + 1];
  t3 = fu0 * vect[id2] + fv1 * vect[id2 + 1];
  t4 = fu1 * vect[id3] + fv1 * vect[id3 + 1];

  RtFloat a, b;
  a = LERP(stu, t1, t2);
  b = LERP(stu, t3, t4);
  return 0.5 + 0.5 * LERP(stv, a, b);
}

/* 3D noise */
RtFloat Noise::noise(GMANPoint const& p) {
  RtFloat u = p.getX();
  RtFloat v = p.getY();
  RtFloat w = p.getZ();

  if (!(wrapLattice(u, kN) && wrapLattice(v, kN) && wrapLattice(w, kN))) {
    return kNaN;
  }
  RtInt i = (RtInt)floor(u);
  RtInt j = (RtInt)floor(v);
  RtInt k = (RtInt)floor(w);

  RtFloat fu0, fu1, stu;
  fu0 = u - i;
  fu1 = fu0 - 1.0;
  stu = SMOOTH(fu0);

  RtFloat fv0, fv1, stv;
  fv0 = v - j;
  fv1 = fv0 - 1.0;
  stv = SMOOTH(fv0);

  RtFloat fw0, fw1, stw;
  fw0 = w - k;
  fw1 = fw0 - 1.0;
  stw = SMOOTH(fw0);

  RtInt id0 = 4 * RND3(i, j, k);
  RtInt id1 = 4 * RND3(i + 1, j, k);
  RtInt id2 = 4 * RND3(i, j + 1, k);
  RtInt id3 = 4 * RND3(i + 1, j + 1, k);
  RtInt id4 = 4 * RND3(i, j, k + 1);
  RtInt id5 = 4 * RND3(i + 1, j, k + 1);
  RtInt id6 = 4 * RND3(i, j + 1, k + 1);
  RtInt id7 = 4 * RND3(i + 1, j + 1, k + 1);

  RtFloat t1, t2, t3, t4, t5, t6, t7, t8;
  t1 = fu0 * vect[id0] + fv0 * vect[id0 + 1] + fw0 * vect[id0 + 2];
  t2 = fu1 * vect[id1] + fv0 * vect[id1 + 1] + fw0 * vect[id1 + 2];
  t3 = fu0 * vect[id2] + fv1 * vect[id2 + 1] + fw0 * vect[id2 + 2];
  t4 = fu1 * vect[id3] + fv1 * vect[id3 + 1] + fw0 * vect[id3 + 2];

  t5 = fu0 * vect[id4] + fv0 * vect[id4 + 1] + fw1 * vect[id4 + 2];
  t6 = fu1 * vect[id5] + fv0 * vect[id5 + 1] + fw1 * vect[id5 + 2];
  t7 = fu0 * vect[id6] + fv1 * vect[id6 + 1] + fw1 * vect[id6 + 2];
  t8 = fu1 * vect[id7] + fv1 * vect[id7 + 1] + fw1 * vect[id7 + 2];

  RtFloat a, b, c, d, e, f;
  a = LERP(stu, t1, t2);
  b = LERP(stu, t3, t4);
  c = LERP(stu, t5, t6);
  d = LERP(stu, t7, t8);

  e = LERP(stv, a, b);
  f = LERP(stv, c, d);
  return 0.5 + 0.5 * LERP(stw, e, f);
}

/* 4D noise */
RtFloat Noise::noise(GMANPoint const& p, RtFloat t) {
  RtFloat u = p.getX();
  RtFloat v = p.getY();
  RtFloat w = p.getZ();

  if (!(wrapLattice(u, kN) && wrapLattice(v, kN) && wrapLattice(w, kN) && wrapLattice(t, kN))) {
    return kNaN;
  }
  RtInt i = (RtInt)floor(u);
  RtInt j = (RtInt)floor(v);
  RtInt k = (RtInt)floor(w);
  RtInt l = (RtInt)floor(t);

  RtFloat fu0, fu1, stu;
  fu0 = u - i;
  fu1 = fu0 - 1.0;
  stu = SMOOTH(fu0);

  RtFloat fv0, fv1, stv;
  fv0 = v - j;
  fv1 = fv0 - 1.0;
  stv = SMOOTH(fv0);

  RtFloat fw0, fw1, stw;
  fw0 = w - k;
  fw1 = fw0 - 1.0;
  stw = SMOOTH(fw0);

  RtFloat ft0, ft1, stt;
  ft0 = t - l;
  ft1 = ft0 - 1.0;
  stt = SMOOTH(ft0);

  RtInt id0 = 4 * RND4(i, j, k, l);
  RtInt id1 = 4 * RND4(i + 1, j, k, l);
  RtInt id2 = 4 * RND4(i, j + 1, k, l);
  RtInt id3 = 4 * RND4(i + 1, j + 1, k, l);
  RtInt id4 = 4 * RND4(i, j, k + 1, l);
  RtInt id5 = 4 * RND4(i + 1, j, k + 1, l);
  RtInt id6 = 4 * RND4(i, j + 1, k + 1, l);
  RtInt id7 = 4 * RND4(i + 1, j + 1, k + 1, l);

  RtInt id8 = 4 * RND4(i, j, k, l + 1);
  RtInt id9 = 4 * RND4(i + 1, j, k, l + 1);
  RtInt id10 = 4 * RND4(i, j + 1, k, l + 1);
  RtInt id11 = 4 * RND4(i + 1, j + 1, k, l + 1);
  RtInt id12 = 4 * RND4(i, j, k + 1, l + 1);
  RtInt id13 = 4 * RND4(i + 1, j, k + 1, l + 1);
  RtInt id14 = 4 * RND4(i, j + 1, k + 1, l + 1);
  RtInt id15 = 4 * RND4(i + 1, j + 1, k + 1, l + 1);

  RtFloat t1, t2, t3, t4, t5, t6, t7, t8;
  RtFloat t9, t10, t11, t12, t13, t14, t15, t16;

  t1 = fu0 * vect[id0] + fv0 * vect[id0 + 1] + fw0 * vect[id0 + 2] + ft0 * vect[id0 + 3];
  t2 = fu1 * vect[id1] + fv0 * vect[id1 + 1] + fw0 * vect[id1 + 2] + ft0 * vect[id1 + 3];
  t3 = fu0 * vect[id2] + fv1 * vect[id2 + 1] + fw0 * vect[id2 + 2] + ft0 * vect[id2 + 3];
  t4 = fu1 * vect[id3] + fv1 * vect[id3 + 1] + fw0 * vect[id3 + 2] + ft0 * vect[id3 + 3];

  t5 = fu0 * vect[id4] + fv0 * vect[id4 + 1] + fw1 * vect[id4 + 2] + ft0 * vect[id4 + 3];
  t6 = fu1 * vect[id5] + fv0 * vect[id5 + 1] + fw1 * vect[id5 + 2] + ft0 * vect[id5 + 3];
  t7 = fu0 * vect[id6] + fv1 * vect[id6 + 1] + fw1 * vect[id6 + 2] + ft0 * vect[id6 + 3];
  t8 = fu1 * vect[id7] + fv1 * vect[id7 + 1] + fw1 * vect[id7 + 2] + ft0 * vect[id7 + 3];

  t9 = fu0 * vect[id8] + fv0 * vect[id8 + 1] + fw0 * vect[id8 + 2] + ft1 * vect[id8 + 3];
  t10 = fu1 * vect[id9] + fv0 * vect[id9 + 1] + fw0 * vect[id9 + 2] + ft1 * vect[id9 + 3];
  t11 = fu0 * vect[id10] + fv1 * vect[id10 + 1] + fw0 * vect[id10 + 2] + ft1 * vect[id10 + 3];
  t12 = fu1 * vect[id11] + fv1 * vect[id11 + 1] + fw0 * vect[id11 + 2] + ft1 * vect[id11 + 3];

  t13 = fu0 * vect[id12] + fv0 * vect[id12 + 1] + fw1 * vect[id12 + 2] + ft1 * vect[id12 + 3];
  t14 = fu1 * vect[id13] + fv0 * vect[id13 + 1] + fw1 * vect[id13 + 2] + ft1 * vect[id13 + 3];
  t15 = fu0 * vect[id14] + fv1 * vect[id14 + 1] + fw1 * vect[id14 + 2] + ft1 * vect[id14 + 3];
  t16 = fu1 * vect[id15] + fv1 * vect[id15 + 1] + fw1 * vect[id15 + 2] + ft1 * vect[id15 + 3];

  RtFloat a, b, c, d, e, f;
  RtFloat aa, bb, cc, dd, ee, ff;
  a = LERP(stu, t1, t2);
  b = LERP(stu, t3, t4);
  c = LERP(stu, t5, t6);
  d = LERP(stu, t7, t8);

  e = LERP(stv, a, b);
  f = LERP(stv, c, d);
  RtFloat g = LERP(stw, e, f);

  aa = LERP(stu, t9, t10);
  bb = LERP(stu, t11, t12);
  cc = LERP(stu, t13, t14);
  dd = LERP(stu, t15, t16);

  ee = LERP(stv, aa, bb);
  ff = LERP(stv, cc, dd);
  RtFloat h = LERP(stw, ee, ff);
  return 0.5 + 0.5 * LERP(stt, g, h);
}

/****************************************/
/* Point, vector, color noise functions */
/****************************************/
/* I just change the prn table to get a */
/* different value in x,y and z         */
/****************************************/
RtVoid Noise::noise(RtFloat v, RtFloat& a, RtFloat& b, RtFloat& c) {
  a = noise(v);
  prn = prn2;
  b = noise(v);
  prn = prn3;
  c = noise(v);
  prn = prn1;
}

RtVoid Noise::noise(RtFloat u, RtFloat v, RtFloat& a, RtFloat& b, RtFloat& c) {
  a = noise(u, v);
  prn = prn2;
  b = noise(u, v);
  prn = prn3;
  c = noise(u, v);
  prn = prn1;
}

RtVoid Noise::noise(GMANPoint const& p, RtFloat& a, RtFloat& b, RtFloat& c) {
  a = noise(p);
  prn = prn2;
  b = noise(p);
  prn = prn3;
  c = noise(p);
  prn = prn1;
}

RtVoid Noise::noise(GMANPoint const& p, RtFloat t, RtFloat& a, RtFloat& b, RtFloat& c) {
  a = noise(p, t);
  prn = prn2;
  b = noise(p, t);
  prn = prn3;
  c = noise(p, t);
  prn = prn1;
}

/****************************/
/* Periodic noise functions */
/****************************/
RtFloat Noise::periodic(RtFloat v, RtFloat pv) {
  if (!wrapPeriodic(v, pv, kN)) {
    return kNaN;
  }
  RtInt i = (RtInt)floor(v);

  RtFloat f0, f1, st;
  f0 = v - i;
  f1 = f0 - 1.0;
  st = SMOOTH(f0);

  f0 *= vect[4 * RND1(i)];
  if (i == (pv - 1))
    i = 0;
  else
    i++;
  f1 *= vect[4 * RND1(i)];
  return 0.5 + 0.5 * LERP(st, f0, f1);
}
RtFloat Noise::periodic(RtFloat u, RtFloat v, RtFloat pu, RtFloat pv) {
  if (!(wrapPeriodic(u, pu, kN) && wrapPeriodic(v, pv, kN))) {
    return kNaN;
  }
  RtInt i = (RtInt)floor(u);
  RtInt j = (RtInt)floor(v);

  RtFloat fu0, fu1, stu;
  fu0 = u - i;
  fu1 = fu0 - 1.0;
  stu = SMOOTH(fu0);

  RtFloat fv0, fv1, stv;
  fv0 = v - j;
  fv1 = fv0 - 1.0;
  stv = SMOOTH(fv0);

  RtInt wi, wj;
  if (i == (pu - 1))
    wi = 0;
  else
    wi = i + 1;
  if (j == (pv - 1))
    wj = 0;
  else
    wj = j + 1;
  RtInt id0 = 4 * RND2(i, j);
  RtInt id1 = 4 * RND2(wi, j);
  RtInt id2 = 4 * RND2(i, wj);
  RtInt id3 = 4 * RND2(wi, wj);

  RtFloat t1, t2, t3, t4;
  t1 = fu0 * vect[id0] + fv0 * vect[id0 + 1];
  t2 = fu1 * vect[id1] + fv0 * vect[id1 + 1];
  t3 = fu0 * vect[id2] + fv1 * vect[id2 + 1];
  t4 = fu1 * vect[id3] + fv1 * vect[id3 + 1];

  RtFloat a, b;
  a = LERP(stu, t1, t2);
  b = LERP(stu, t3, t4);
  return 0.5 + 0.5 * LERP(stv, a, b);
}
RtFloat Noise::periodic(GMANPoint const& p, GMANPoint const& pp) {
  RtFloat pu = pp.getX();
  RtFloat pv = pp.getY();
  RtFloat pw = pp.getZ();
  RtFloat u = p.getX();
  RtFloat v = p.getY();
  RtFloat w = p.getZ();
  if (!(wrapPeriodic(u, pu, kN) && wrapPeriodic(v, pv, kN) && wrapPeriodic(w, pw, kN))) {
    return kNaN;
  }

  RtInt i = (RtInt)floor(u);
  RtInt j = (RtInt)floor(v);
  RtInt k = (RtInt)floor(w);

  RtFloat fu0, fu1, stu;
  fu0 = u - i;
  fu1 = fu0 - 1.0;
  stu = SMOOTH(fu0);

  RtFloat fv0, fv1, stv;
  fv0 = v - j;
  fv1 = fv0 - 1.0;
  stv = SMOOTH(fv0);

  RtFloat fw0, fw1, stw;
  fw0 = w - k;
  fw1 = fw0 - 1.0;
  stw = SMOOTH(fw0);

  RtInt wi, wj, wk;
  if (i == (pu - 1))
    wi = 0;
  else
    wi = i + 1;
  if (j == (pv - 1))
    wj = 0;
  else
    wj = j + 1;
  if (k == (pw - 1))
    wk = 0;
  else
    wk = k + 1;
  RtInt id0 = 4 * RND3(i, j, k);
  RtInt id1 = 4 * RND3(wi, j, k);
  RtInt id2 = 4 * RND3(i, wj, k);
  RtInt id3 = 4 * RND3(wi, wj, k);
  RtInt id4 = 4 * RND3(i, j, wk);
  RtInt id5 = 4 * RND3(wi, j, wk);
  RtInt id6 = 4 * RND3(i, wj, wk);
  RtInt id7 = 4 * RND3(wi, wj, wk);

  RtFloat t1, t2, t3, t4, t5, t6, t7, t8;
  t1 = fu0 * vect[id0] + fv0 * vect[id0 + 1] + fw0 * vect[id0 + 2];
  t2 = fu1 * vect[id1] + fv0 * vect[id1 + 1] + fw0 * vect[id1 + 2];
  t3 = fu0 * vect[id2] + fv1 * vect[id2 + 1] + fw0 * vect[id2 + 2];
  t4 = fu1 * vect[id3] + fv1 * vect[id3 + 1] + fw0 * vect[id3 + 2];

  t5 = fu0 * vect[id4] + fv0 * vect[id4 + 1] + fw1 * vect[id4 + 2];
  t6 = fu1 * vect[id5] + fv0 * vect[id5 + 1] + fw1 * vect[id5 + 2];
  t7 = fu0 * vect[id6] + fv1 * vect[id6 + 1] + fw1 * vect[id6 + 2];
  t8 = fu1 * vect[id7] + fv1 * vect[id7 + 1] + fw1 * vect[id7 + 2];

  RtFloat a, b, c, d, e, f;
  a = LERP(stu, t1, t2);
  b = LERP(stu, t3, t4);
  c = LERP(stu, t5, t6);
  d = LERP(stu, t7, t8);

  e = LERP(stv, a, b);
  f = LERP(stv, c, d);
  return 0.5 + 0.5 * LERP(stw, e, f);
}
RtFloat Noise::periodic(GMANPoint const& p, RtFloat t, GMANPoint const& pp, RtFloat pt) {
  RtFloat pu = pp.getX();
  RtFloat pv = pp.getY();
  RtFloat pw = pp.getZ();
  RtFloat u = p.getX();
  RtFloat v = p.getY();
  RtFloat w = p.getZ();
  if (!(wrapPeriodic(u, pu, kN) && wrapPeriodic(v, pv, kN) && wrapPeriodic(w, pw, kN) && wrapPeriodic(t, pt, kN))) {
    return kNaN;
  }

  RtInt i = (RtInt)floor(u);
  RtInt j = (RtInt)floor(v);
  RtInt k = (RtInt)floor(w);
  RtInt l = (RtInt)floor(t);

  RtFloat fu0, fu1, stu;
  fu0 = u - i;
  fu1 = fu0 - 1.0;
  stu = SMOOTH(fu0);

  RtFloat fv0, fv1, stv;
  fv0 = v - j;
  fv1 = fv0 - 1.0;
  stv = SMOOTH(fv0);

  RtFloat fw0, fw1, stw;
  fw0 = w - k;
  fw1 = fw0 - 1.0;
  stw = SMOOTH(fw0);

  RtFloat ft0, ft1, stt;
  ft0 = t - l;
  ft1 = ft0 - 1.0;
  stt = SMOOTH(ft0);

  RtInt wi, wj, wk, wl;
  if (i == (pu - 1))
    wi = 0;
  else
    wi = i + 1;
  if (j == (pv - 1))
    wj = 0;
  else
    wj = j + 1;
  if (k == (pw - 1))
    wk = 0;
  else
    wk = k + 1;
  if (l == (pt - 1))
    wl = 0;
  else
    wl = l + 1;
  RtInt id0 = 4 * RND4(i, j, k, l);
  RtInt id1 = 4 * RND4(wi, j, k, l);
  RtInt id2 = 4 * RND4(i, wj, k, l);
  RtInt id3 = 4 * RND4(wi, wj, k, l);
  RtInt id4 = 4 * RND4(i, j, wk, l);
  RtInt id5 = 4 * RND4(wi, j, wk, l);
  RtInt id6 = 4 * RND4(i, wj, wk, l);
  RtInt id7 = 4 * RND4(wi, wj, wk, l);

  RtInt id8 = 4 * RND4(i, j, k, wl);
  RtInt id9 = 4 * RND4(wi, j, k, wl);
  RtInt id10 = 4 * RND4(i, wj, k, wl);
  RtInt id11 = 4 * RND4(wi, wj, k, wl);
  RtInt id12 = 4 * RND4(i, j, wk, wl);
  RtInt id13 = 4 * RND4(wi, j, wk, wl);
  RtInt id14 = 4 * RND4(i, wj, wk, wl);
  RtInt id15 = 4 * RND4(wi, wj, wk, wl);

  RtFloat t1, t2, t3, t4, t5, t6, t7, t8;
  RtFloat t9, t10, t11, t12, t13, t14, t15, t16;

  t1 = fu0 * vect[id0] + fv0 * vect[id0 + 1] + fw0 * vect[id0 + 2] + ft0 * vect[id0 + 3];
  t2 = fu1 * vect[id1] + fv0 * vect[id1 + 1] + fw0 * vect[id1 + 2] + ft0 * vect[id1 + 3];
  t3 = fu0 * vect[id2] + fv1 * vect[id2 + 1] + fw0 * vect[id2 + 2] + ft0 * vect[id2 + 3];
  t4 = fu1 * vect[id3] + fv1 * vect[id3 + 1] + fw0 * vect[id3 + 2] + ft0 * vect[id3 + 3];

  t5 = fu0 * vect[id4] + fv0 * vect[id4 + 1] + fw1 * vect[id4 + 2] + ft0 * vect[id4 + 3];
  t6 = fu1 * vect[id5] + fv0 * vect[id5 + 1] + fw1 * vect[id5 + 2] + ft0 * vect[id5 + 3];
  t7 = fu0 * vect[id6] + fv1 * vect[id6 + 1] + fw1 * vect[id6 + 2] + ft0 * vect[id6 + 3];
  t8 = fu1 * vect[id7] + fv1 * vect[id7 + 1] + fw1 * vect[id7 + 2] + ft0 * vect[id7 + 3];

  t9 = fu0 * vect[id8] + fv0 * vect[id8 + 1] + fw0 * vect[id8 + 2] + ft1 * vect[id8 + 3];
  t10 = fu1 * vect[id9] + fv0 * vect[id9 + 1] + fw0 * vect[id9 + 2] + ft1 * vect[id9 + 3];
  t11 = fu0 * vect[id10] + fv1 * vect[id10 + 1] + fw0 * vect[id10 + 2] + ft1 * vect[id10 + 3];
  t12 = fu1 * vect[id11] + fv1 * vect[id11 + 1] + fw0 * vect[id11 + 2] + ft1 * vect[id11 + 3];

  t13 = fu0 * vect[id12] + fv0 * vect[id12 + 1] + fw1 * vect[id12 + 2] + ft1 * vect[id12 + 3];
  t14 = fu1 * vect[id13] + fv0 * vect[id13 + 1] + fw1 * vect[id13 + 2] + ft1 * vect[id13 + 3];
  t15 = fu0 * vect[id14] + fv1 * vect[id14 + 1] + fw1 * vect[id14 + 2] + ft1 * vect[id14 + 3];
  t16 = fu1 * vect[id15] + fv1 * vect[id15 + 1] + fw1 * vect[id15 + 2] + ft1 * vect[id15 + 3];

  RtFloat a, b, c, d, e, f;
  RtFloat aa, bb, cc, dd, ee, ff;
  a = LERP(stu, t1, t2);
  b = LERP(stu, t3, t4);
  c = LERP(stu, t5, t6);
  d = LERP(stu, t7, t8);

  e = LERP(stv, a, b);
  f = LERP(stv, c, d);
  RtFloat g = LERP(stw, e, f);

  aa = LERP(stu, t9, t10);
  bb = LERP(stu, t11, t12);
  cc = LERP(stu, t13, t14);
  dd = LERP(stu, t15, t16);

  ee = LERP(stv, aa, bb);
  ff = LERP(stv, cc, dd);
  RtFloat h = LERP(stw, ee, ff);
  return 0.5 + 0.5 * LERP(stt, g, h);
}

RtVoid Noise::periodic(RtFloat v, RtFloat pv, RtFloat& a, RtFloat& b, RtFloat& c) {
  a = periodic(v, pv);
  prn = prn2;
  b = periodic(v, pv);
  prn = prn3;
  c = periodic(v, pv);
  prn = prn1;
}
RtVoid Noise::periodic(RtFloat u, RtFloat v, RtFloat pu, RtFloat pv, RtFloat& a, RtFloat& b, RtFloat& c) {
  a = periodic(u, v, pu, pv);
  prn = prn2;
  b = periodic(u, v, pu, pv);
  prn = prn3;
  c = periodic(u, v, pu, pv);
  prn = prn1;
}
RtVoid Noise::periodic(GMANPoint const& p, GMANPoint const& pp, RtFloat& a, RtFloat& b, RtFloat& c) {
  a = periodic(p, pp);
  prn = prn2;
  b = periodic(p, pp);
  prn = prn3;
  c = periodic(p, pp);
  prn = prn1;
}
RtVoid Noise::periodic(GMANPoint const& p, RtFloat t, GMANPoint const& pp, RtFloat pt, RtFloat& a, RtFloat& b,
                       RtFloat& c) {
  a = periodic(p, t, pp, pt);
  prn = prn2;
  b = periodic(p, t, pp, pt);
  prn = prn3;
  c = periodic(p, t, pp, pt);
  prn = prn1;
}

/***********************/
/* CellNoise Functions */
/***********************/
#undef RND1
#undef RND2
#undef RND3
#undef RND4

#define RND1(x) cprn[(x) & CMASK]
#define RND2(x, y) cprn[(cprn[(x) & CMASK] + y) & CMASK]
#define RND3(x, y, z) cprn[(cprn[(cprn[(x) & CMASK] + y) & CMASK] + z) & CMASK]
#define RND4(x, y, z, w) cprn[(cprn[(cprn[(cprn[(x) & CMASK] + y) & CMASK] + z) & CMASK] + w) & CMASK]

RtFloat Noise::cellnoise(RtFloat v) {
  if (!wrapLattice(v, CN)) {
    return kNaN;
  }
  RtInt a = (RtInt)floor(v);
  return cvect[RND1(a)];
}
RtFloat Noise::cellnoise(RtFloat u, RtFloat v) {
  if (!(wrapLattice(u, CN) && wrapLattice(v, CN))) {
    return kNaN;
  }
  RtInt a = (RtInt)floor(u);
  RtInt b = (RtInt)floor(v);
  return cvect[RND2(a, b)];
}
RtFloat Noise::cellnoise(GMANPoint const& p) {
  RtFloat u = p.getX();
  RtFloat v = p.getY();
  RtFloat w = p.getZ();
  if (!(wrapLattice(u, CN) && wrapLattice(v, CN) && wrapLattice(w, CN))) {
    return kNaN;
  }
  RtInt a = (RtInt)floor(u);
  RtInt b = (RtInt)floor(v);
  RtInt c = (RtInt)floor(w);
  return cvect[RND3(a, b, c)];
}
RtFloat Noise::cellnoise(GMANPoint const& p, RtFloat t) {
  RtFloat u = p.getX();
  RtFloat v = p.getY();
  RtFloat w = p.getZ();
  if (!(wrapLattice(u, CN) && wrapLattice(v, CN) && wrapLattice(w, CN) && wrapLattice(t, CN))) {
    return kNaN;
  }
  RtInt a = (RtInt)floor(u);
  RtInt b = (RtInt)floor(v);
  RtInt c = (RtInt)floor(w);
  RtInt d = (RtInt)floor(t);
  return cvect[RND4(a, b, c, d)];
}

RtVoid Noise::cellnoise(RtFloat v, RtFloat& a, RtFloat& b, RtFloat& c) {
  a = cellnoise(v);
  cprn = cprn2;
  b = cellnoise(v);
  cprn = cprn3;
  c = cellnoise(v);
  cprn = cprn1;
}
RtVoid Noise::cellnoise(RtFloat u, RtFloat v, RtFloat& a, RtFloat& b, RtFloat& c) {
  a = cellnoise(u, v);
  cprn = cprn2;
  b = cellnoise(u, v);
  cprn = cprn3;
  c = cellnoise(u, v);
  cprn = cprn1;
}
RtVoid Noise::cellnoise(GMANPoint const& p, RtFloat& a, RtFloat& b, RtFloat& c) {
  a = cellnoise(p);
  cprn = cprn2;
  b = cellnoise(p);
  cprn = cprn3;
  c = cellnoise(p);
  cprn = cprn1;
}
RtVoid Noise::cellnoise(GMANPoint const& p, RtFloat t, RtFloat& a, RtFloat& b, RtFloat& c) {
  a = cellnoise(p, t);
  cprn = cprn2;
  b = cellnoise(p, t);
  cprn = cprn3;
  c = cellnoise(p, t);
  cprn = cprn1;
}

} // namespace gman
