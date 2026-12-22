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
 * A quad that faces the camera, well inside the side planes, clips whole
 * through the yon plane. Each trial clips the quad at one distance w from
 * the camera; w runs over 100 random mantissas at each power of two from
 * 2^-6 to 2^59, from the raw output of a fixed-seed std::mt19937. The window
 * is +-1, so a perspective camera of fov 90 sees +-w at distance w.
 *
 * Yon, finite: perspective from RI_EPSILON to 1e30 projects every vertex to
 * clip z equal to w, a vertex on the yon plane, and the plane keeps it.
 * A yon test that scales the plane's normal rounds each product and keeps a
 * vertex only where the roundings cancel.
 */

#include <cmath>
#include <cstddef>
#include <format>
#include <random>
#include <vector>

#include "check.h"
#include "gmanface.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanoutputpolygon.h"
#include "gmanpoint.h"
#include "gmanpolygonclipper.h"
#include "gmanreal.h"
#include "gmanvector4.h"
#include "gmanvertex.h"
#include "gmanviewingsystem.h"
#include "gmanvsperspective.h"
#include "ri.h"

namespace {

constexpr int firstExponent = -6;
constexpr int lastExponent = 59;
constexpr int mantissasPerExponent = 100;
constexpr std::mt19937::result_type seed = 144;
constexpr double halfSize = 0.25;
constexpr double finiteYon = 1e30;
constexpr double fieldOfView = 90.0;

std::vector<double> distances() {
  auto engine = std::mt19937(seed);
  auto all = std::vector<double>();
  for (auto exponent = firstExponent; exponent <= lastExponent; ++exponent) {
    for (auto i = 0; i < mantissasPerExponent; ++i) {
      const auto mantissa = 1.0 + static_cast<double>(engine()) / (static_cast<double>(std::mt19937::max()) + 1.0);
      all.push_back(std::ldexp(mantissa, exponent));
    }
  }
  return all;
}

GMANOptions::ScreenWindowStruct squareWindow() {
  auto sw = GMANOptions::ScreenWindowStruct();
  sw.left = -1.0;
  sw.right = 1.0;
  sw.bottom = -1.0;
  sw.top = 1.0;
  return sw;
}

int verticesKeptAt(GMANViewingSystem const& vs, double distance) {
  const auto half = static_cast<gman::Real>(halfSize * distance);
  const auto z = static_cast<gman::Real>(distance);
  const auto corners = std::vector<GMANPoint>{GMANPoint(-half, -half, z), GMANPoint(half, -half, z),
                                              GMANPoint(half, half, z), GMANPoint(-half, half, z)};

  auto vertices = std::vector<GMANVertex>(corners.size());
  auto pointers = std::vector<GMANVertex*>();
  for (auto i = std::size_t{0}; i < corners.size(); ++i) {
    vertices[i].setLocation(corners[i]);
    pointers.push_back(&vertices[i]);
  }
  const auto face = GMANFace(pointers.data(), nullptr);

  auto clipper = GMANPolygonClipper();
  auto out = GMANOutputPolygon();
  return clipper.clip(&face, out, &vs);
}

void testYonFinite() {
  const auto vs = gman::VSPerspective(100, 100, squareWindow(), GMANMatrix4(), fieldOfView, RI_EPSILON, finiteYon);
  auto offPlane = 0;
  auto notWhole = 0;
  auto trials = 0;
  for (auto const distance : distances()) {
    const auto projected =
        GMANVector4::projTransform(GMANPoint(0, 0, static_cast<gman::Real>(distance)), vs.getProjMatrix());
    if (projected.getZ() != projected.getW()) {
      ++offPlane;
    }
    if (verticesKeptAt(vs, distance) != 4) {
      ++notWhole;
    }
    ++trials;
  }
  check(offPlane == 0,
        std::format("yon, finite: every vertex projects to z == w ({} of {} trials do not)", offPlane, trials));
  check(notWhole == 0,
        std::format("yon, finite: every quad keeps its four vertices ({} of {} trials do not)", notWhole, trials));
}

} // namespace

int main() {
  testYonFinite();

  return checkSummary("clip far plane holds");
}
