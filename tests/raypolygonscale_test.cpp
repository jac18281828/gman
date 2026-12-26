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
 * A GMANRayPolygon hit holds the same u, v, Cs, Os and shading normal at
 * every scale of a scene about the eye, and its dPdu and dPdv grow with the
 * scale.
 */

#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmancolor.h"
#include "gmanpoint.h"
#include "gmanray.h"
#include "gmanraypolygon.h"
#include "gmanreal.h"
#include "gmanvector.h"

namespace {

using TexCoord = std::pair<gman::Real, gman::Real>;

constexpr auto kTolerance = gman::Real{1.0e-4};
constexpr auto kScales = std::array{gman::Real{1}, gman::Real{1.0e-2}, gman::Real{1.0e-4}, gman::Real{1.0e4}};
constexpr auto kColors =
    std::array{GMANColor(1, 0, 0), GMANColor(0, 1, 0), GMANColor(0, 0, 1), GMANColor(1, 1, 0), GMANColor(0, 1, 1)};
constexpr auto kOpacities =
    std::array{GMANColor(0.9F), GMANColor(0.8F), GMANColor(0.7F), GMANColor(0.6F), GMANColor(0.5F)};

struct Probe {
  std::array<std::size_t, 3> corners;
  std::array<gman::Real, 3> weights;
};

struct Shape {
  std::string name;
  std::vector<GMANPoint> outer;
  std::vector<TexCoord> texCoords;
  GMANPoint eye;
  GMANVector dPdu;
  GMANVector dPdv;
  std::vector<Probe> probes;
};

template <typename Values> auto blend(Values const& values, Probe const& probe) {
  return values[probe.corners[0]] * probe.weights[0] + values[probe.corners[1]] * probe.weights[1] +
         values[probe.corners[2]] * probe.weights[2];
}

TexCoord blendTexCoords(std::vector<TexCoord> const& texCoords, Probe const& probe) {
  auto blended = TexCoord{0, 0};
  for (auto i = std::size_t{0}; i < probe.corners.size(); ++i) {
    blended.first += texCoords[probe.corners[i]].first * probe.weights[i];
    blended.second += texCoords[probe.corners[i]].second * probe.weights[i];
  }
  return blended;
}

std::vector<GMANColor> leading(std::span<GMANColor const> colors, std::size_t count) {
  const auto first = colors.first(count);
  return std::vector<GMANColor>(first.begin(), first.end());
}

std::vector<GMANVector> cornerNormals(std::size_t count) {
  auto normals = std::vector<GMANVector>{GMANVector(0.25, 0, -1), GMANVector(0, 0.5, -1), GMANVector(-0.5, 0, -1),
                                         GMANVector(0, -0.25, -1), GMANVector(0.5, 0.5, -1)};
  normals.resize(count);
  return normals;
}

GMANRayPolygon polygonAt(Shape const& shape, gman::Real scale) {
  auto outer = std::vector<GMANPoint>();
  for (auto const& corner : shape.outer) {
    outer.push_back(corner * scale);
  }
  const auto count = outer.size();
  return GMANRayPolygon(std::move(outer), {}, shape.texCoords, cornerNormals(count), leading(kColors, count),
                        leading(kOpacities, count));
}

bool near(gman::Real a, gman::Real b) { return std::fabs(a - b) <= kTolerance; }

bool near(GMANColor const& a, GMANColor const& b) {
  return near(a.getRed(), b.getRed()) && near(a.getGreen(), b.getGreen()) && near(a.getBlue(), b.getBlue());
}

bool near(GMANVector const& a, GMANVector const& b, gman::Real tolerance) {
  return gman::magnitude(a - b) <= tolerance;
}

void checkAt(Shape const& shape, Probe const& probe, gman::Real scale) {
  const auto name = std::format("{} at scale {}: ", shape.name, scale);
  const auto ray = GMANRay(shape.eye * scale, GMANVector(shape.eye, blend(shape.outer, probe)));
  auto hit = GMANHit();
  const auto found = polygonAt(shape, scale).intersect(ray, hit);
  check(found, name + "the ray hits");
  if (!found) {
    return;
  }

  const auto [u, v] = blendTexCoords(shape.texCoords, probe);
  check(near(hit.u, u) && near(hit.v, v), name + "u and v");
  check(hit.Cs && near(*hit.Cs, blend(kColors, probe)), name + "Cs");
  check(hit.Os && near(*hit.Os, blend(kOpacities, probe)), name + "Os");

  const auto normal = gman::normalized(blend(cornerNormals(shape.outer.size()), probe)).value_or(GMANVector());
  check(hit.shadingNormal && near(*hit.shadingNormal, normal, kTolerance), name + "the shading normal");

  check(near(hit.dPdu, shape.dPdu * scale, kTolerance * scale), name + "dPdu grows with the scale");
  check(near(hit.dPdv, shape.dPdv * scale, kTolerance * scale), name + "dPdv grows with the scale");
}

void checkShape(Shape const& shape) {
  for (const auto scale : kScales) {
    for (auto const& probe : shape.probes) {
      checkAt(shape, probe, scale);
    }
  }
}

Shape tiltedTriangle() {
  return {"triangle",
          {GMANPoint(-1, -1, 4.25), GMANPoint(1, -1, 5.25), GMANPoint(0, 1, 5.25)},
          {{0, 0}, {1, 0}, {0, 1}},
          GMANPoint(0.25, 0.5, 0),
          GMANVector(2, 0, 1),
          GMANVector(1, 2, 1),
          {{{0, 1, 2}, {0.5, 0.25, 0.25}}}};
}

Shape tiltedQuad() {
  return {"quad",
          {GMANPoint(-1, -1, 4.25), GMANPoint(1, -1, 5.25), GMANPoint(1, 1, 5.75), GMANPoint(-1, 1, 4.75)},
          {{0, 0}, {1, 0}, {1, 1}, {0, 1}},
          GMANPoint(0.25, 0.5, 0),
          GMANVector(2, 0, 1),
          GMANVector(0, 2, 0.5),
          {{{0, 1, 2}, {0.25, 0.5, 0.25}}, {{0, 2, 3}, {0.25, 0.25, 0.5}}}};
}

// Corners 0, 1 and 2 lie on one tilted line and the ray strikes that line. In
// float the three miss it by a rounding residue, so the weights of the fan
// triangle they form are noise.
Shape pentagonWithThreeCornersOnALine() {
  return {"pentagon",
          {GMANPoint(-0.8, -0.9, 4.375), GMANPoint(-0.32, -0.6, 4.69), GMANPoint(0.8, 0.1, 5.425),
           GMANPoint(0.8, 1, 5.65), GMANPoint(-0.8, 1, 4.85)},
          {{0, 0}, {0.5, 0.5}, {1, 0}, {0, 1}, {1, 1}},
          GMANPoint(0.25, 0.5, 0),
          GMANVector(1.6, 1, 1.05),
          GMANVector(1.6, 1.9, 1.275),
          {{{0, 2, 3}, {0.75, 0.25, 0}}}};
}

// The long side runs from corner 0 and the height is 1.2e-6 of it, just
// above the least ratio isDegeneratePolygon admits.
Shape sliver() {
  return {"sliver",
          {GMANPoint(0, 0, 0), GMANPoint(1, 0, 0), GMANPoint(0.5, 1.2e-6, 0)},
          {{0, 0}, {1, 0}, {0, 1}},
          GMANPoint(0.375, 3.0e-7, -5),
          GMANVector(1, 0, 0),
          GMANVector(0.5, 1.2e-6, 0),
          {{{0, 1, 2}, {0.5, 0.25, 0.25}}}};
}

} // namespace

int main() {
  checkShape(tiltedTriangle());
  checkShape(tiltedQuad());
  checkShape(pentagonWithThreeCornersOnALine());
  checkShape(sliver());

  return checkSummary("a polygon face shades the same at every scale");
}
