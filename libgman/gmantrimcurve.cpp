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

#include <numeric>
#include <vector>

#include "gmanreal.h"
#include "gmantrimcurve.h"

GMANTrimCurve::GMANTrimCurve() = default;

GMANTrimCurve::GMANTrimCurve(int nl, int* nc, int* ord, gman::Real* kn, gman::Real* mn, gman::Real* mx, int* nn,
                             gman::Real* uu, gman::Real* vv, gman::Real* ww)
    : ncurves(nc, nc + nl) {
  const auto nbcrvs = std::accumulate(ncurves.begin(), ncurves.end(), int{0});
  order.assign(ord, ord + nbcrvs);
  min.assign(mn, mn + nbcrvs);
  max.assign(mx, mx + nbcrvs);
  n.assign(nn, nn + nbcrvs);

  const auto nbcoords = std::accumulate(n.begin(), n.end(), int{0});
  u.assign(uu, uu + nbcoords);
  v.assign(vv, vv + nbcoords);
  w.assign(ww, ww + nbcoords);

  const auto knotsize = std::accumulate(order.begin(), order.end(), int{0}) + nbcoords;
  knot.assign(kn, kn + knotsize);
}
