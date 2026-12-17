/* SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Copyright (c) 2026 John Cairns <john@2ad.com>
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

/*
 * The parameter list of a textured quad, shared by the tests that render one.
 */

#pragma once

#include <array>
#include <cstddef>

#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanpolygon.h"
#include "ri.h"

// "P" and "st" for a quad whose texture coordinates span the unit square, the
// parameter list RiPolygonV builds, so a hit samples the texture at its place on
// the quad.
inline GMANParameterList quadWithTextureCoordinates(std::array<GMANPoint, 4> const& corners) {
  RtFloat p[12];
  for (auto i = std::size_t{0}; i < corners.size(); ++i) {
    p[3 * i + 0] = corners[i].getX();
    p[3 * i + 1] = corners[i].getY();
    p[3 * i + 2] = corners[i].getZ();
  }
  RtFloat st[8] = {0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f};
  RtToken tokens[2] = {RI_P, RI_ST};
  RtPointer parms[2] = {p, st};
  return GMANParameterList(gman::standardDictionary(), 2, tokens, parms, 4, 4, 1, 1);
}
