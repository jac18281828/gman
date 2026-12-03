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
 * Shared across the tests that dice a polygon face and read its ear-clipped
 * triangles back out of the facet chain: an oracle for one polygon edge's
 * division count and for the facets one triangle of three edge counts dices
 * to, neither calling the factory, and the recovery of each ear's facets and
 * corners from a diced GMANObject.
 *
 * Edge counts follow GMANOptions' own default projection: this oracle calls no
 * RiProjectionV, so raster x, y pass straight through a camera-space point's
 * own x, y, unaffected by z, and the perspective behind-the-eye fallback does
 * not arise.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <map>
#include <utility>
#include <vector>

#include "gmanobject.h"
#include "gmanoptions.h"
#include "gmanpoint.h"
#include "ri.h"

namespace earrecovery {

inline constexpr int kEdgeDiceCap = 16;

// The division count of one polygon edge: clamp(ceil(L / sqrt(ShadingRate)),
// 1, 16), L the edge's own raster-space length. An edge whose length is not
// finite, or a ShadingRate not above 0, takes the cap.
inline int expectedEdgeDiceN(GMANPoint const& p0, GMANPoint const& p1, GMANOptions const& options,
                             RtFloat shadingRate) {
  const auto sw = options.getScreenWindow();
  const auto ri = options.getRasterInfo();
  const auto raster = [&](GMANPoint const& p) {
    return std::pair<double, double>(ri.xres * (p.getX() - sw.left) / (sw.right - sw.left),
                                     ri.yres - ri.yres * (p.getY() - sw.bottom) / (sw.top - sw.bottom));
  };

  const auto r0 = raster(p0);
  const auto r1 = raster(p1);
  const auto dx = r0.first - r1.first;
  const auto dy = r0.second - r1.second;
  const auto length = std::sqrt(dx * dx + dy * dy);
  if (!(shadingRate > static_cast<RtFloat>(0.0)) || !std::isfinite(length)) {
    return kEdgeDiceCap;
  }
  return static_cast<int>(std::clamp(std::ceil(length / std::sqrt(static_cast<double>(shadingRate))), 1.0,
                                     static_cast<double>(kEdgeDiceCap)));
}

// The three edge counts of one ear-clipped triangle from its distinct
// corners. Two distinct corners are a triangle with a zero-length edge, whose
// other two edges are the same edge twice.
inline std::array<int, 3> expectedEarCounts(std::vector<GMANPoint> const& corners, GMANOptions const& options,
                                            RtFloat shadingRate) {
  if (corners.size() == 2) {
    const auto c = expectedEdgeDiceN(corners[0], corners[1], options, shadingRate);
    return {1, c, c};
  }
  return {expectedEdgeDiceN(corners[0], corners[1], options, shadingRate),
          expectedEdgeDiceN(corners[1], corners[2], options, shadingRate),
          expectedEdgeDiceN(corners[2], corners[0], options, shadingRate)};
}

// The facets a triangle of edge counts (a, b, c) dices to, n the largest:
// n * n when the three agree. Otherwise the stitched construction's
// (n - 3)^2 inner facets plus one per boundary step and per inner step of
// each band, (n - 3)^2 + 3 * (n - 3) + a + b + c, and for n of 2 the boundary
// ring's vertex count less two.
inline int expectedEarFacets(std::array<int, 3> const& counts) {
  const auto n = std::max({counts[0], counts[1], counts[2]});
  const auto boundary = counts[0] + counts[1] + counts[2];
  if (counts[0] == counts[1] && counts[1] == counts[2]) {
    return n * n;
  }
  if (n == 2) {
    return boundary - 2;
  }
  const auto inner = n - 3;
  return inner * inner + 3 * inner + boundary;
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

// One ear-clipped triangle's facets: how many there are and the distinct
// chain vertices among their corners, keyed by chain index (so sorted) with
// their locations.
struct Ear {
  int faces = 0;
  std::map<int, GMANPoint> corners;
};

// Groups a diced face's facets by the ear-clipped triangle they came from.
// Each triangle owns every vertex it creates beyond its own corners, so
// facets that share such a vertex belong to one triangle, and a facet of
// corners alone is a triangle of its own. Ears come out in the order their
// first facet appears; index maps each pre-dicing chain vertex to its chain
// position.
inline std::vector<Ear> recoverEars(GMANObject* object, std::map<GMANVertex const*, int> const& index) {
  const auto faces = firstBodyFaces(*object);

  auto parent = std::vector<std::size_t>(faces.size());
  for (auto f = std::size_t{0}; f < faces.size(); ++f) {
    parent[f] = f;
  }
  const auto root = [&parent](std::size_t f) {
    while (parent[f] != f) {
      parent[f] = parent[parent[f]];
      f = parent[f];
    }
    return f;
  };
  auto firstFaceOf = std::map<GMANVertex const*, std::size_t>();
  for (auto f = std::size_t{0}; f < faces.size(); ++f) {
    for (auto k = 0; k < 3; ++k) {
      const auto v = faces[f]->getVertex(k);
      if (index.find(v) != index.end()) {
        continue;
      }
      const auto placed = firstFaceOf.emplace(v, f);
      if (!placed.second) {
        parent[root(f)] = root(placed.first->second);
      }
    }
  }

  auto earOfRoot = std::map<std::size_t, std::size_t>();
  auto ears = std::vector<Ear>();
  for (auto f = std::size_t{0}; f < faces.size(); ++f) {
    const auto placed = earOfRoot.emplace(root(f), ears.size());
    if (placed.second) {
      ears.emplace_back();
    }
    auto& ear = ears[placed.first->second];
    ++ear.faces;
    for (auto k = 0; k < 3; ++k) {
      const auto it = index.find(faces[f]->getVertex(k));
      if (it != index.end()) {
        ear.corners.emplace(it->second, faces[f]->getVertex(k)->getLocation());
      }
    }
  }
  return ears;
}

// Whether an ear holds exactly the facets its three edges' own counts give
// (expectedEarFacets).
inline bool earHoldsExpectedFacets(Ear const& ear, GMANOptions const& options, RtFloat shadingRate) {
  if (ear.corners.size() < 2 || ear.corners.size() > 3) {
    return false;
  }
  auto locations = std::vector<GMANPoint>();
  for (auto const& corner : ear.corners) {
    locations.push_back(corner.second);
  }
  return ear.faces == expectedEarFacets(expectedEarCounts(locations, options, shadingRate));
}

} // namespace earrecovery
