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

#pragma once

/*
 * Shared across the tests that triangulate a polygon face and read its
 * ear-clipped triangles back out of the facet chain: a camera and a
 * ShadingRate under which each triangle dices to one facet, and the recovery
 * of each facet's corners from a diced GMANObject.
 */

#include <algorithm>
#include <cmath>
#include <map>
#include <vector>

#include "gmanattributes.h"
#include "gmanobject.h"
#include "gmanoptions.h"
#include "gmanpoint.h"
#include "ri.h"

namespace earrecovery {

// A piece of a million pixels a side, far longer than any picture's diagonal,
// so every edge takes one piece.
inline constexpr RtFloat kOneFacetShadingRate = 1e12f;

// GMANOptions' own default, orthographic, camera with a screen window and a
// clipping range that hold every point, so nothing is cut away.
inline GMANOptions optionsHolding(std::vector<GMANPoint> const& points) {
  auto reach = RtFloat{0};
  for (auto const& p : points) {
    reach = std::max({reach, std::fabs(p.getX()), std::fabs(p.getY()), std::fabs(p.getZ())});
  }
  reach *= 2;
  auto options = GMANOptions();
  options.setScreenWindow(-reach, reach, -reach, reach);
  options.setClipping(-reach, reach);
  return options;
}

inline GMANAttributes oneFacetPerEar() {
  auto attr = GMANAttributes();
  attr.setShadingRate(kOneFacetShadingRate);
  return attr;
}

// The facets of the object's first body, in order; none when the object holds
// no body.
inline std::vector<GMANFace const*> firstBodyFaces(GMANObject const& object) {
  auto faces = std::vector<GMANFace const*>();
  const auto bodies = object.bodies();
  if (bodies.empty()) {
    return faces;
  }
  for (auto const& face : bodies.front().surfaces().front().faces()) {
    faces.push_back(&face);
  }
  return faces;
}

// The pre-dicing chain vertices among one facet's corners, keyed by chain index
// (so sorted) with their locations.
using Ear = std::map<int, GMANPoint>;

// One Ear for each facet of the object's first body, in order. index maps each
// pre-dicing chain vertex to its chain position.
inline std::vector<Ear> recoverEars(GMANObject const& object, std::map<GMANVertex const*, int> const& index) {
  auto ears = std::vector<Ear>();
  for (auto const* face : firstBodyFaces(object)) {
    auto& ear = ears.emplace_back();
    for (auto k = 0; k < 3; ++k) {
      const auto it = index.find(face->getVertex(k));
      if (it != index.end()) {
        ear.emplace(it->second, face->getVertex(k)->getLocation());
      }
    }
  }
  return ears;
}

} // namespace earrecovery
