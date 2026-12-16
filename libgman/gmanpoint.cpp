/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* LJL February 2001 */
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

#include "gman/export.h"
#include "gmanhpoint.h"
#include "gmanmatrix4.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanvector4.h"
#include "ri.h"

namespace gman {

template <typename T> Point<T>::Point(HPoint<T> const& p) {
  const auto h = p.wToOne();
  x = h.getX();
  y = h.getY();
  z = h.getZ();
}

/* operators */
//--------------------------------------------------
// == !=
template <typename T> bool Point<T>::operator==(Point const& v) const { return x == v.x && y == v.y && z == v.z; }
template <typename T> bool Point<T>::operator!=(Point const& v) const { return !(*this == v); }

template <typename T> Point<T> Point<T>::operator*(Matrix4<T> const& m) const {
  constexpr T one = 1;
  constexpr T zero = 0;
  const auto h = Vector4<T>(x, y, z, one) * m;
  const auto w = h.getW();
  if (w == one || w == zero) {
    return Point(h.getX(), h.getY(), h.getZ());
  }
  const auto invw = T(1.0 / w);
  return Point(h.getX() * invw, h.getY() * invw, h.getZ() * invw);
}

} // namespace gman

template class GMAN_TEMPLATE_EXPORT gman::Point<RtFloat>;
template class GMAN_TEMPLATE_EXPORT gman::Point<gman::PartnerReal>;
