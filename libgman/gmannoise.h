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

#pragma once

#include <random>

#include "gmanpoint.h"
#include "gmanreal.h"

/* CellNoise */
#define CN 2048
#define CMASK 0x7ff

namespace gman {

// Every function answers NaN for a NaN or infinite coordinate, and every
// periodic function answers NaN for a NaN, infinite or zero period. A finite
// coordinate of any magnitude answers the lattice's periodic value: the
// lattice repeats every 256 cells for noise and periodic, every 2048 for
// cellnoise.
class Noise {
private:
  /* Noise and pnoise */
  static constexpr int kN = 256;
  static constexpr int kMask = 0xff;

  // Seeded (808) once per instance, so every instance's noise field is
  // pinned to the same values independent of any other instance or of
  // whatever else in the process draws random numbers. Draws come from
  // mt19937's operator() alone, whose sequence the standard fully
  // specifies; the uniform_*_distribution outputs vary by standard
  // library, so through them a fixed seed would draw different values.
  std::mt19937 rng;

  int* prn;
  int prn1[kN]; /* 0 to kN in random order*/
  int prn2[kN];
  int prn3[kN];
  Real vect[4 * kN]; /* kN 4D random unit vectors */

  int* cprn;
  int cprn1[CN];
  int cprn2[CN];
  int cprn3[CN];
  Real cvect[CN];

  Real rn();

public:
  Noise();

  Real noise(Real v);
  Real noise(Real u, Real v);
  Real noise(GMANPoint const& p);
  Real noise(GMANPoint const& p, Real t);

  void noise(Real v, Real& a, Real& b, Real& c);
  void noise(Real u, Real v, Real& a, Real& b, Real& c);
  void noise(GMANPoint const& p, Real& a, Real& b, Real& c);
  void noise(GMANPoint const& p, Real t, Real& a, Real& b, Real& c);

  Real periodic(Real v, Real pv);
  Real periodic(Real u, Real v, Real pu, Real pv);
  Real periodic(GMANPoint const& p, GMANPoint const& pp);
  Real periodic(GMANPoint const& p, Real t, GMANPoint const& pp, Real pt);

  void periodic(Real v, Real pv, Real& a, Real& b, Real& c);
  void periodic(Real u, Real v, Real pu, Real pv, Real& a, Real& b, Real& c);
  void periodic(GMANPoint const& p, GMANPoint const& pp, Real& a, Real& b, Real& c);
  void periodic(GMANPoint const& p, Real t, GMANPoint const& pp, Real pt, Real& a, Real& b, Real& c);

  Real cellnoise(Real v);
  Real cellnoise(Real u, Real v);
  Real cellnoise(GMANPoint const& p);
  Real cellnoise(GMANPoint const& p, Real t);

  void cellnoise(Real v, Real& a, Real& b, Real& c);
  void cellnoise(Real u, Real v, Real& a, Real& b, Real& c);
  void cellnoise(GMANPoint const& p, Real& a, Real& b, Real& c);
  void cellnoise(GMANPoint const& p, Real t, Real& a, Real& b, Real& c);
};

} // namespace gman
