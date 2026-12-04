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
 * gmanrasterprimitivefactory.cpp's diceCountFor sizes each polygon edge on
 * its own: clamp(ceil(L / sqrt(ShadingRate)), 1, 16), L the edge's
 * raster-space length. This suite builds a single triangle through the
 * factory (GMANRasterPrimitiveFactory::getRSPolygonMesh, called directly) and
 * counts the vertices that lie on each of its three edges, corners included:
 * an edge of count m carries m + 1. A triangle of counts (a, b, c) emits at
 * most max(a, b, c)^2 facets, exactly that many when the three counts agree.
 *
 * The oracle never calls diceCountFor. Perspective cases are right triangles
 * at a fixed camera-space depth (z=10), legs along x and y, so the projection
 * is exactly affine across them: raster L = (xres / (right-left)) * (1 /
 * tan(fov/2)) * length / z, with fov 60 rather than 90 so a stray hardcoded 90
 * fails loudly. Each case picks its legs so every edge lands at a target
 * pixel count half a pixel or so off an integer, then reads the expected
 * counts back from the legs as RtFloat stores them. One orthographic case at
 * 64 pixels per world unit puts a leg on an exact integer.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <limits>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

#include "check.h"
#include "gmanattributes.h"
#include "gmandictionary.h"
#include "gmanobject.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpolygonmesh.h"
#include "gmanpolygonmeshfactory.h"
#include "gmanprimitives.h"
#include "gmanrasterprimitivefactory.h"
#include "gmantransform.h"

namespace {

const RtFloat kFov = 60.0f;
const RtInt kXres = 200;
const RtInt kYres = 200;
const RtFloat kDepth = 10.0f;
constexpr RtInt kOrthographicRes = 128;
constexpr RtFloat kOrthographicScale = 64.0;
constexpr int kDiceCap = 16;
constexpr RtFloat kEdgeTolerance = 1e-4;

using Corners = std::array<GMANPoint, 3>;
using Counts = std::array<int, 3>;

GMANOptions makeOptions(bool nonDefaultScreenWindow) {
  auto options = GMANOptions();
  options.setFormat(kXres, kYres, 1);

  auto dictionary = GMANDictionary();
  RtToken tokens[1] = {RI_FOV};
  auto fovValue = kFov;
  RtPointer parms[1] = {&fovValue};
  auto pl = GMANParameterList(dictionary, 1, tokens, parms);
  options.setProjection("perspective", pl);

  if (nonDefaultScreenWindow) {
    // Halves the default screen window without touching the raster
    // resolution GMANOptions::getRasterInfo derives from format alone, which
    // doubles the raster scale below: a caller that ignored ScreenWindow
    // would size every edge at half what this suite expects.
    options.setScreenWindow(-0.5f, 0.5f, -0.5f, 0.5f);
  }
  return options;
}

GMANOptions makeOrthographicOptions() {
  auto options = GMANOptions();
  options.setFormat(kOrthographicRes, kOrthographicRes, 1);
  return options;
}

// Pixels per world unit at kDepth under the perspective options.
double rasterScale(bool nonDefaultScreenWindow) {
  const auto windowWidth = nonDefaultScreenWindow ? 1.0 : 2.0;
  const auto invT = 1.0 / std::tan((kFov / 2.0) * std::numbers::pi / 180.0);
  return (kXres / windowWidth) * invT / kDepth;
}

RtFloat legFor(double targetPixels, bool nonDefaultScreenWindow) {
  return (RtFloat)(targetPixels / rasterScale(nonDefaultScreenWindow));
}

int oracleCount(double pixels, double shadingRate) {
  const auto divisions = std::ceil(pixels / std::sqrt(shadingRate));
  return (int)std::clamp(divisions, 1.0, (double)kDiceCap);
}

Corners rightTriangle(RtFloat legX, RtFloat legY, RtFloat z) {
  return {GMANPoint(0, 0, z), GMANPoint(legX, 0, z), GMANPoint(0, legY, z)};
}

// Counts of the edges corner0-corner1, corner1-corner2, corner2-corner0 of
// rightTriangle(legX, legY, ...) at pixelsPerUnit raster pixels per world unit.
Counts rightTriangleCounts(RtFloat legX, RtFloat legY, double pixelsPerUnit, double shadingRate) {
  const auto x = (double)legX * pixelsPerUnit;
  const auto y = (double)legY * pixelsPerUnit;
  return {oracleCount(x, shadingRate), oracleCount(std::hypot(x, y), shadingRate), oracleCount(y, shadingRate)};
}

gman::Owned<GMANPrimitive> runTriangle(Corners const& corners, GMANOptions const& options, GMANAttributes const& attr) {
  auto p = std::vector<RtFloat>();
  for (auto const& corner : corners) {
    p.push_back(corner.getX());
    p.push_back(corner.getY());
    p.push_back(corner.getZ());
  }

  auto dictionary = GMANDictionary();
  RtToken tokens[1] = {RI_P};
  RtPointer parms[1] = {p.data()};
  const auto mesh = gman::polygonMesh(3, dictionary, 1, tokens, parms, nullptr);
  auto transform = GMANTransform();
  auto factory = GMANRasterPrimitiveFactory();
  auto optionsCopy = options;
  auto attrCopy = attr;
  check(mesh.has_value(), "runTriangle: the factory builds a mesh");
  if (!mesh.has_value()) {
    return nullptr;
  }
  return factory.getRSPolygonMesh(*mesh, optionsCopy, attrCopy, transform);
}

int countFaces(GMANObject* object) {
  if (object == nullptr || object->bodies().empty()) {
    return 0;
  }
  return (int)std::ranges::distance(object->bodies().front().surfaces().front().faces());
}

std::vector<GMANVertex const*> vertexChain(GMANObject* object) {
  auto chain = std::vector<GMANVertex const*>();
  for (auto const& v : object->vertices()) {
    chain.push_back(&v);
  }
  return chain;
}

double distanceToSegment(GMANPoint const& p, GMANPoint const& a, GMANPoint const& b) {
  const auto abx = (double)b.getX() - a.getX();
  const auto aby = (double)b.getY() - a.getY();
  const auto abz = (double)b.getZ() - a.getZ();
  const auto apx = (double)p.getX() - a.getX();
  const auto apy = (double)p.getY() - a.getY();
  const auto apz = (double)p.getZ() - a.getZ();
  const auto lengthSquared = abx * abx + aby * aby + abz * abz;
  const auto along = std::clamp((apx * abx + apy * aby + apz * abz) / lengthSquared, 0.0, 1.0);
  const auto dx = apx - along * abx;
  const auto dy = apy - along * aby;
  const auto dz = apz - along * abz;
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}

double edgeLength(GMANPoint const& a, GMANPoint const& b) {
  const auto dx = (double)b.getX() - a.getX();
  const auto dy = (double)b.getY() - a.getY();
  const auto dz = (double)b.getZ() - a.getZ();
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}

int verticesOnEdge(std::vector<GMANVertex const*> const& chain, GMANPoint const& a, GMANPoint const& b) {
  const auto tolerance = kEdgeTolerance * edgeLength(a, b);
  auto count = 0;
  for (auto const* v : chain) {
    if (distanceToSegment(v->getLocation(), a, b) <= tolerance) {
      ++count;
    }
  }
  return count;
}

// One triangle diced under options and attr: each edge whose endpoints are
// finite carries counts[edge] + 1 vertices, and the facet count sits within
// [a + b + c - 2, max^2], at max^2 exactly when the counts agree.
void checkTriangle(std::string const& label, Corners const& corners, GMANOptions const& options,
                   GMANAttributes const& attr, Counts const& counts) {
  auto prim = runTriangle(corners, options, attr);
  auto* object = dynamic_cast<GMANObject*>(prim.get());
  check(object != nullptr, label + ": getRSPolygonMesh returns an object");
  if (object == nullptr) {
    return;
  }

  const auto chain = vertexChain(object);
  for (auto edge = 0; edge < 3; ++edge) {
    auto const& a = corners[edge];
    auto const& b = corners[(edge + 1) % 3];
    const auto finite = std::isfinite(edgeLength(a, b));
    if (!finite) {
      continue;
    }
    const auto onEdge = verticesOnEdge(chain, a, b);
    check(onEdge == counts[edge] + 1, label + ": edge " + std::to_string(edge) + " carries " +
                                          std::to_string(counts[edge] + 1) + " vertices (got " +
                                          std::to_string(onEdge) + ")");
  }

  const auto largest = *std::max_element(counts.begin(), counts.end());
  const auto boundary = counts[0] + counts[1] + counts[2];
  const auto faces = countFaces(object);
  const auto equalCounts = counts[0] == counts[1] && counts[1] == counts[2];
  check(faces <= largest * largest,
        label + ": at most " + std::to_string(largest * largest) + " facets (got " + std::to_string(faces) + ")");
  check(faces >= boundary - 2,
        label + ": at least " + std::to_string(boundary - 2) + " facets (got " + std::to_string(faces) + ")");
  if (equalCounts) {
    check(faces == largest * largest, label + ": equal counts dice to " + std::to_string(largest * largest) +
                                          " facets (got " + std::to_string(faces) + ")");
  }
}

} // namespace

int main() {
  const auto options = makeOptions(/*nonDefaultScreenWindow=*/false);
  const auto defaultAttr = GMANAttributes(); // ShadingRate = 1
  const auto scale = rasterScale(false);

  // Legs and hypotenuse under one pixel: every edge one division, one facet.
  {
    const auto legX = legFor(0.4, false);
    const auto legY = legFor(0.3, false);
    checkTriangle("edges under 1px, count 1", rightTriangle(legX, legY, kDepth), options, defaultAttr,
                  rightTriangleCounts(legX, legY, scale, 1.0));
  }

  // 7.2px legs sit just past an integer: ceil(7.2) = 8, and the 10.18px
  // hypotenuse takes 11.
  {
    const auto leg = legFor(7.2, false);
    checkTriangle("7.2px legs, just past an integer", rightTriangle(leg, leg, kDepth), options, defaultAttr,
                  rightTriangleCounts(leg, leg, scale, 1.0));
  }

  // 20px legs: every edge capped at 16, the equal-counts grid.
  {
    const auto leg = legFor(20.0, false);
    checkTriangle("20px legs, capped at 16", rightTriangle(leg, leg, kDepth), options, defaultAttr,
                  rightTriangleCounts(leg, leg, scale, 1.0));
  }

  // The three edges of one triangle each divide on their own: 5.4px, 10.75px
  // and 9.3px edges take 6, 11 and 10.
  const auto legX = legFor(5.4, false);
  const auto legY = legFor(9.3, false);
  checkTriangle("three different counts", rightTriangle(legX, legY, kDepth), options, defaultAttr,
                rightTriangleCounts(legX, legY, scale, 1.0));

  // The same triangle under ShadingRate 4: each count halves, rounded up.
  auto shadingRate4 = GMANAttributes();
  shadingRate4.setShadingRate(4.0f);
  checkTriangle("three different counts, ShadingRate 4", rightTriangle(legX, legY, kDepth), options, shadingRate4,
                rightTriangleCounts(legX, legY, scale, 4.0));

  // A halved ScreenWindow doubles the raster scale. These legs and hypotenuse
  // take 5, 9 and 10 divisions under it and 3, 5 and 5 at the default window,
  // so a window that went unread fails each edge.
  {
    const auto windowedOptions = makeOptions(/*nonDefaultScreenWindow=*/true);
    const auto windowedLegX = legFor(4.6, true);
    const auto windowedLegY = legFor(8.3, true);
    checkTriangle("halved ScreenWindow", rightTriangle(windowedLegX, windowedLegY, kDepth), windowedOptions,
                  defaultAttr, rightTriangleCounts(windowedLegX, windowedLegY, rasterScale(true), 1.0));
  }

  // Orthographic at 64 pixels per world unit puts a leg of 0.125 units on
  // exactly 8 pixels: the count is 8, not 9, and the 11.3px hypotenuse takes 12.
  {
    const auto orthographicOptions = makeOrthographicOptions();
    checkTriangle("orthographic leg on exactly 8px", rightTriangle(0.125f, 0.125f, kDepth), orthographicOptions,
                  defaultAttr, rightTriangleCounts(0.125f, 0.125f, kOrthographicScale, 1.0));
  }

  // One corner behind the eye: the two edges at it fall back to 16 and the
  // third keeps the count its own length gives.
  {
    const auto leg = legFor(5.4, false);
    auto corners = rightTriangle(leg, leg, kDepth);
    corners[2] = GMANPoint(0, leg, -1.0f);
    const auto counts = Counts{oracleCount((double)leg * scale, 1.0), kDiceCap, kDiceCap};
    checkTriangle("corner behind the eye", corners, options, defaultAttr, counts);
  }

  // A non-positive ShadingRate sizes every edge at the cap.
  {
    const auto leg = legFor(1.5, false);
    auto shadingRate0 = GMANAttributes();
    shadingRate0.setShadingRate(0.0f);
    checkTriangle("ShadingRate 0", rightTriangle(leg, leg, kDepth), options, shadingRate0,
                  {kDiceCap, kDiceCap, kDiceCap});
    auto shadingRateNeg1 = GMANAttributes();
    shadingRateNeg1.setShadingRate(-1.0f);
    checkTriangle("ShadingRate -1", rightTriangle(leg, leg, kDepth), options, shadingRateNeg1,
                  {kDiceCap, kDiceCap, kDiceCap});
  }

  // Edges finite and past INT_MAX pixels (a huge but legitimate triangle): the
  // clamp to [1, 16] happens before the ceil'd ratio becomes an RtInt, or
  // the conversion is undefined behaviour that only a sanitizer catches.
  {
    const auto leg = legFor(3.0e9, false);
    checkTriangle("edges past INT_MAX pixels, capped at 16", rightTriangle(leg, leg, kDepth), options, defaultAttr,
                  {kDiceCap, kDiceCap, kDiceCap});
  }

  // A corner whose y and z are infinite projects to a NaN raster point, as
  // does every edge at it: those edges take the fallback of 16, and the edge
  // between the finite corners keeps its own count.
  {
    const auto leg = legFor(5.4, false);
    const auto inf = std::numeric_limits<RtFloat>::infinity();
    const auto corners = Corners{GMANPoint(0, 0, kDepth), GMANPoint(leg, 0, kDepth), GMANPoint(0, inf, inf)};
    const auto counts = Counts{oracleCount((double)leg * scale, 1.0), kDiceCap, kDiceCap};
    checkTriangle("an endpoint projecting to NaN", corners, options, defaultAttr, counts);
  }

  return checkSummary("polygondicecount holds");
}
