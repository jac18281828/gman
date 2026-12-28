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
 * Shared across the tests that read a diced polygon's facets: vector arithmetic
 * in double precision, apart from the RtFloat arithmetic under test, and the
 * corners of a facet.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

#include "gmanface.h"
#include "gmanpoint.h"
#include "gmanvertex.h"
#include "ri.h"

namespace facetgeometry {

using Vec = std::array<double, 3>;

inline Vec vec(GMANPoint const& p) { return {p.getX(), p.getY(), p.getZ()}; }

inline Vec vec(std::array<RtFloat, 3> const& p) { return {p[0], p[1], p[2]}; }

inline Vec vec(GMANVertex const* v) { return vec(v->getLocation()); }

inline Vec minus(Vec const& a, Vec const& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }

inline Vec plus(Vec const& a, Vec const& b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }

inline Vec scaled(Vec const& a, double f) { return {a[0] * f, a[1] * f, a[2] * f}; }

inline double dot(Vec const& a, Vec const& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

inline Vec cross(Vec const& a, Vec const& b) {
  return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

inline double length(Vec const& a) { return std::sqrt(dot(a, a)); }

// The area vector of a flat ring: its length the area, its direction the side
// the winding faces.
template <typename Ring> Vec areaVector(Ring const& ring) {
  const auto a = vec(ring[0]);
  auto sum = Vec{0.0, 0.0, 0.0};
  for (auto k = std::size_t{1}; k + 1 < ring.size(); ++k) {
    sum = plus(sum, cross(minus(vec(ring[k]), a), minus(vec(ring[k + 1]), a)));
  }
  return scaled(sum, 0.5);
}

inline double distanceToSegment(Vec const& p, Vec const& a, Vec const& b) {
  const auto ab = minus(b, a);
  const auto along = std::clamp(dot(minus(p, a), ab) / dot(ab, ab), 0.0, 1.0);
  return length(minus(minus(p, a), scaled(ab, along)));
}

// Barycentric weights (w0, w1, w2) of p against the triangle a, b, c.
inline Vec barycentric(Vec const& a, Vec const& b, Vec const& c, Vec const& p) {
  const auto v0 = minus(b, a);
  const auto v1 = minus(c, a);
  const auto v2 = minus(p, a);
  const auto d00 = dot(v0, v0);
  const auto d01 = dot(v0, v1);
  const auto d11 = dot(v1, v1);
  const auto d20 = dot(v2, v0);
  const auto d21 = dot(v2, v1);
  const auto denominator = d00 * d11 - d01 * d01;
  const auto w1 = (d11 * d20 - d01 * d21) / denominator;
  const auto w2 = (d00 * d21 - d01 * d20) / denominator;
  return {1.0 - w1 - w2, w1, w2};
}

// A facet's distinct corners in winding order: three or four.
inline std::vector<GMANVertex const*> cornersOf(GMANFace const& face) {
  auto corners = std::vector<GMANVertex const*>();
  for (auto k = 0; k < GMAN_NFACE_VERTS; ++k) {
    auto const* corner = face.getVertex(k);
    if (corners.empty() || corners.back() != corner) {
      corners.push_back(corner);
    }
  }
  return corners;
}

} // namespace facetgeometry
