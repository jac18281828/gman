/* SPDX-License-Identifier: LGPL-2.1-or-later */

/*---------------------------------------------------------
  Copyright (C) Lionel Joseph Lacour 2000, 2001
  2000/07/31  datas storage
  ---------------------------------------------------------
  Trim curves data storage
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

#include <vector>

#include "gman/export.h"
#include "gmanreal.h"

class GMAN_EXPORT GMANTrimCurve {
private:
  std::vector<int> ncurves;
  std::vector<int> order;
  std::vector<gman::Real> knot;
  std::vector<gman::Real> min;
  std::vector<gman::Real> max;
  std::vector<int> n;
  std::vector<gman::Real> u, v, w;

public:
  GMANTrimCurve();
  GMANTrimCurve(int nl, int* nc, int* ord, gman::Real* kn, gman::Real* mn, gman::Real* mx, int* n, gman::Real* uu,
                gman::Real* vv, gman::Real* ww);
};
