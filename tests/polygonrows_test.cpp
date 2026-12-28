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
 * The z-buffer's polygon dicer makes facets by what the picture shows: their
 * number follows the pixels a polygon covers, whatever its size or shape, and
 * they cover it without gaps. This suite calls
 * GMANRasterPrimitiveFactory::getRSPolygonMesh directly and reads the facets
 * and vertices of the returned GMANObject. It counts facets, never bytes or
 * seconds, so the answers are the same on every machine.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanattributes.h"
#include "gmandictionary.h"
#include "gmanlightsourcemgr.h"
#include "gmanobject.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpolygonmesh.h"
#include "gmanpolygonmeshfactory.h"
#include "gmanprimitives.h"
#include "gmanrasterprimitivefactory.h"
#include "gmantexture.h"
#include "gmantransform.h"
#include "gradienttexture.h"

namespace {

constexpr RtFloat kFov = 60.0f;
constexpr int kWidth = 160;
constexpr int kHeight = 100;
constexpr int kPixels = kWidth * kHeight;

using Ring = std::vector<GMANPoint>;
using Vec = std::array<double, 3>;
using Position = std::array<RtFloat, 3>;
// A facet's corner positions in winding order: three or four.
using Facet = std::vector<Position>;

Vec vec(GMANPoint const& p) { return {p.getX(), p.getY(), p.getZ()}; }

Vec vec(Position const& p) { return {p[0], p[1], p[2]}; }

Vec minus(Vec const& a, Vec const& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }

Vec plus(Vec const& a, Vec const& b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }

Vec scaled(Vec const& a, double f) { return {a[0] * f, a[1] * f, a[2] * f}; }

double dot(Vec const& a, Vec const& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

Vec cross(Vec const& a, Vec const& b) {
  return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

double length(Vec const& a) { return std::sqrt(dot(a, a)); }

Vec unit(Vec const& a) { return scaled(a, 1.0 / length(a)); }

// The area vector of a flat ring: its length the area, its direction the side
// the winding faces.
template <typename Corners> Vec areaVector(Corners const& corners) {
  const auto a = vec(corners[0]);
  auto sum = Vec{0.0, 0.0, 0.0};
  for (auto k = std::size_t{1}; k + 1 < corners.size(); ++k) {
    sum = plus(sum, cross(minus(vec(corners[k]), a), minus(vec(corners[k + 1]), a)));
  }
  return scaled(sum, 0.5);
}

double distanceToSegment(Vec const& p, Vec const& a, Vec const& b) {
  const auto ab = minus(b, a);
  const auto along = std::clamp(dot(minus(p, a), ab) / dot(ab, ab), 0.0, 1.0);
  return length(minus(minus(p, a), scaled(ab, along)));
}

GMANOptions orthographicOptions(int xres, int yres) {
  auto options = GMANOptions();
  options.setFormat(xres, yres, 1);
  return options;
}

GMANOptions perspectiveOptions(int xres, int yres) {
  auto options = orthographicOptions(xres, yres);
  auto dictionary = GMANDictionary();
  RtToken tokens[1] = {RI_FOV};
  auto fov = kFov;
  RtPointer parms[1] = {&fov};
  auto pl = GMANParameterList(dictionary, 1, tokens, parms);
  options.setProjection("perspective", pl);
  return options;
}

// The camera of the scenes bounded by the picture.
GMANOptions pictureOptions() {
  auto options = perspectiveOptions(kWidth, kHeight);
  options.setClipping(0.05f, 1000.0f);
  return options;
}

GMANAttributes shadingRate(RtFloat rate) {
  auto attr = GMANAttributes();
  attr.setShadingRate(rate);
  return attr;
}

// Pixels per unit at depth 1 under perspectiveOptions, whose frame is square.
double pixelScale(int xres) { return (xres / 2.0) / std::tan(kFov / 2.0 * std::numbers::pi / 180.0); }

// The point of the plane z = depth + slopeX * x + slopeY * y that shows
// (right, up) pixels from the centre of a square perspective frame.
struct Plane {
  int xres;
  double depth;
  double slopeX;
  double slopeY;

  GMANPoint at(double right, double up) const {
    const auto x = right / pixelScale(xres);
    const auto y = up / pixelScale(xres);
    const auto z = depth / (1.0 - slopeX * x - slopeY * y);
    return GMANPoint((RtFloat)(x * z), (RtFloat)(y * z), (RtFloat)z);
  }
};

std::vector<RtFloat> flatten(std::vector<GMANPoint> const& points) {
  auto p = std::vector<RtFloat>();
  for (auto const& point : points) {
    p.push_back(point.getX());
    p.push_back(point.getY());
    p.push_back(point.getZ());
  }
  return p;
}

gman::Owned<GMANPrimitive> diceMesh(std::optional<GMANPolygonMesh> const& mesh, GMANOptions const& options,
                                    GMANAttributes const& attr) {
  check(mesh.has_value(), "the factory builds a mesh");
  if (!mesh.has_value()) {
    return nullptr;
  }
  const auto transform = GMANTransform();
  auto factory = GMANRasterPrimitiveFactory();
  return factory.getRSPolygonMesh(*mesh, options, attr, transform);
}

gman::Owned<GMANPrimitive> dice(Ring const& ring, GMANOptions const& options, GMANAttributes const& attr) {
  auto p = flatten(ring);
  auto dictionary = GMANDictionary();
  RtToken tokens[1] = {RI_P};
  RtPointer parms[1] = {p.data()};
  return diceMesh(gman::polygonMesh((int)ring.size(), dictionary, 1, tokens, parms, nullptr), options, attr);
}

GMANObject const* objectOf(gman::Owned<GMANPrimitive> const& primitive) {
  return dynamic_cast<GMANObject const*>(primitive.get());
}

Position positionOf(GMANVertex const& vertex) {
  auto const& p = vertex.getLocation();
  return {p.getX(), p.getY(), p.getZ()};
}

Facet facetOf(GMANFace const& face) {
  auto facet = Facet();
  for (auto k = 0; k < GMAN_NFACE_VERTS; ++k) {
    const auto corner = positionOf(*face.getVertex(k));
    if (facet.empty() || facet.back() != corner) {
      facet.push_back(corner);
    }
  }
  return facet;
}

std::vector<Facet> facetsOf(GMANBody const& body) {
  auto facets = std::vector<Facet>();
  for (auto const& surface : body.surfaces()) {
    for (auto const& face : surface.faces()) {
      facets.push_back(facetOf(face));
    }
  }
  return facets;
}

std::vector<Facet> facetsOf(GMANObject const* object) {
  auto facets = std::vector<Facet>();
  if (object == nullptr) {
    return facets;
  }
  for (auto const& body : object->bodies()) {
    const auto more = facetsOf(body);
    facets.insert(facets.end(), more.begin(), more.end());
  }
  return facets;
}

std::vector<Facet> dicedFacets(Ring const& ring, GMANOptions const& options, GMANAttributes const& attr) {
  const auto primitive = dice(ring, options, attr);
  return facetsOf(objectOf(primitive));
}

int facetCount(Ring const& ring, GMANOptions const& options, GMANAttributes const& attr = GMANAttributes()) {
  return (int)dicedFacets(ring, options, attr).size();
}

double summedArea(std::vector<Facet> const& facets) {
  auto area = 0.0;
  for (auto const& facet : facets) {
    area += length(areaVector(facet));
  }
  return area;
}

std::string counted(std::string const& label, int count) { return label + " (" + std::to_string(count) + " facets)"; }

Ring rectangle(RtFloat x0, RtFloat x1, RtFloat y0, RtFloat y1, RtFloat z) {
  return {GMANPoint(x0, y0, z), GMANPoint(x1, y0, z), GMANPoint(x1, y1, z), GMANPoint(x0, y1, z)};
}

Ring level(RtFloat x0, RtFloat x1, RtFloat y, RtFloat z0, RtFloat z1) {
  return {GMANPoint(x0, y, z0), GMANPoint(x1, y, z0), GMANPoint(x1, y, z1), GMANPoint(x0, y, z1)};
}

void checkFollowsPixels() {
  // Orthographic at 200 pixels per unit.
  const auto options = orthographicOptions(400, 400);

  const auto square = facetCount(rectangle(-0.75f, 0.75f, -0.75f, 0.75f, 5), options);
  check(square >= 0.7 * 90000 && square <= 2 * 90000,
        counted("a square of 300 pixels takes 0.7 to 2 facets a pixel", square));

  const auto strip = facetCount(rectangle(-0.0075f, 0.0075f, -0.75f, 0.75f, 5), options);
  check(strip > 0 && strip <= 3 * 900, counted("a strip 3 by 300 pixels takes at most 3 facets a pixel", strip));

  const auto flat = facetCount({GMANPoint(-0.75f, 0, 5), GMANPoint(0.75f, 0, 5), GMANPoint(0, 0.015f, 5)}, options);
  check(flat > 0 && flat <= 1500, counted("a triangle 300 pixels wide and 3 high takes at most 1500 facets", flat));
}

void checkBoundedByPicture() {
  const auto options = pictureOptions();
  for (const auto size : {1.0f, 1000.0f}) {
    const auto wall = facetCount(rectangle(-4 * size, 4 * size, -3 * size, 3 * size, 5), options);
    check(wall > 0 && wall <= 3 * kPixels, counted("a wall takes at most 3 facets a pixel of the picture", wall));

    const auto floor = facetCount(level(-4 * size, 4 * size, -1.6f, -6 * size, 10 * size), options);
    check(floor > 0 && floor <= 2 * kPixels, counted("a floor takes at most 2 facets a pixel of the picture", floor));
  }

  const auto huge = facetCount({GMANPoint(0, 0, 10), GMANPoint(1e8f, 0, 10), GMANPoint(0, 1e8f, 10)}, options);
  check(huge > 0 && huge <= 3 * kPixels, counted("edges past INT_MAX pixels are bounded by the picture", huge));

  const auto behind = facetCount({GMANPoint(0, 0, 10), GMANPoint(1, 0, 10), GMANPoint(0, 1, -1)}, options);
  check(behind > 0 && behind <= 3 * kPixels, counted("a corner behind the eye is bounded by the picture", behind));
}

using DirectedEdge = std::pair<Position, Position>;

// A tilted quadrilateral of four unequal sides of 60 to 120 pixels, wholly in a
// 200 by 200 frame.
Ring tiltedQuadrilateral() {
  const auto plane = Plane{200, 10.0, 0.6, 0.4};
  return {plane.at(-50, -40), plane.at(60, -30), plane.at(40, 45), plane.at(-30, 20)};
}

bool onOutline(Ring const& ring, DirectedEdge const& edge) {
  for (auto side = std::size_t{0}; side < ring.size(); ++side) {
    const auto a = vec(ring[side]);
    const auto b = vec(ring[(side + 1) % ring.size()]);
    const auto tolerance = 1e-5 * length(minus(b, a));
    if (distanceToSegment(vec(edge.first), a, b) <= tolerance &&
        distanceToSegment(vec(edge.second), a, b) <= tolerance) {
      return true;
    }
  }
  return false;
}

void checkClosed() {
  const auto ring = tiltedQuadrilateral();
  const auto facets = dicedFacets(ring, perspectiveOptions(200, 200), GMANAttributes());

  auto walks = std::map<DirectedEdge, int>();
  for (auto const& facet : facets) {
    for (auto k = std::size_t{0}; k < facet.size(); ++k) {
      ++walks[{facet[k], facet[(k + 1) % facet.size()]}];
    }
  }
  auto matched = true;
  for (auto const& [edge, count] : walks) {
    const auto back = walks.find({edge.second, edge.first});
    const auto partners = back == walks.end() ? 0 : back->second;
    matched = matched && count == 1 && (partners == 1 || (partners == 0 && onOutline(ring, edge)));
  }
  check(!facets.empty() && matched,
        "closed: every facet edge is walked back by one other facet or lies on the outline");

  const auto whole = areaVector(ring);
  auto oneWay = true;
  for (auto const& facet : facets) {
    oneWay = oneWay && dot(areaVector(facet), whole) > 0.0;
  }
  check(oneWay, "closed: every facet winds as the quadrilateral does");
  check(std::fabs(summedArea(facets) - length(whole)) <= 1e-4 * length(whole),
        "closed: the facets' areas sum to the quadrilateral's");
}

// A number in [0, 1) from the generator's raw output, which the standard fixes.
double fraction(std::mt19937& rng) { return rng() / 4294967296.0; }

Vec turned(Vec const& p, Vec const& axis, double angle) {
  const auto across = scaled(cross(axis, p), std::sin(angle));
  const auto along = scaled(axis, dot(axis, p) * (1.0 - std::cos(angle)));
  return plus(plus(scaled(p, std::cos(angle)), across), along);
}

// tiltedQuadrilateral's shape, flat, turned at random about its middle at depth
// 10.
Ring turnedQuadrilateral(std::mt19937& rng) {
  const auto axis = unit({fraction(rng) - 0.5, fraction(rng) - 0.5, fraction(rng) - 0.5});
  const auto angle = fraction(rng) * 2.0 * std::numbers::pi;
  const auto pixel = 10.0 / pixelScale(200);
  auto ring = Ring();
  for (auto const& [right, up] :
       {std::pair{-55.0, -35.0}, std::pair{55.0, -25.0}, std::pair{35.0, 50.0}, std::pair{-35.0, 25.0}}) {
    const auto p = turned({right * pixel, up * pixel, 0.0}, axis, angle);
    ring.emplace_back((RtFloat)p[0], (RtFloat)p[1], (RtFloat)(10.0 + p[2]));
  }
  return ring;
}

void checkNormals() {
  const auto options = perspectiveOptions(200, 200);
  const auto minimumCosine = std::cos(5.0 * std::numbers::pi / 180.0);
  auto rng = std::mt19937(0x5EED5EEDu);
  auto worst = 1.0;
  for (auto quad = 0; quad < 16; ++quad) {
    const auto ring = turnedQuadrilateral(rng);
    const auto whole = unit(areaVector(ring));
    const auto primitive = dice(ring, options, GMANAttributes());
    const auto* object = objectOf(primitive);
    check(object != nullptr, "normals: the quadrilateral dices");
    if (object == nullptr) {
      return;
    }
    for (auto const& face : object->bodies().front().surfaces().front().faces()) {
      auto const& n = face.getNormal();
      worst = std::min(worst, dot(whole, {n.getX(), n.getY(), n.getZ()}));
    }
  }
  check(worst >= minimumCosine,
        "normals: every facet's normal lies within 5 degrees of its polygon's (cosine " + std::to_string(worst) + ")");
}

// The positions on the facets' outline: the ends of the edges no facet walks
// back.
std::set<Position> outlineOf(std::vector<Facet> const& facets) {
  auto walked = std::set<DirectedEdge>();
  for (auto const& facet : facets) {
    for (auto k = std::size_t{0}; k < facet.size(); ++k) {
      walked.emplace(facet[k], facet[(k + 1) % facet.size()]);
    }
  }
  auto outline = std::set<Position>();
  for (auto const& [from, to] : walked) {
    if (!walked.contains({to, from})) {
      outline.insert(from);
      outline.insert(to);
    }
  }
  return outline;
}

// The outline's positions that lie on the segment a-b, in order from a.
std::vector<Position> onSegment(std::vector<Facet> const& facets, GMANPoint const& a, GMANPoint const& b) {
  const auto from = vec(a);
  const auto to = vec(b);
  const auto ab = minus(to, from);
  const auto tolerance = 1e-5 * length(ab);
  auto found = std::set<std::pair<double, Position>>();
  for (auto const& position : outlineOf(facets)) {
    if (distanceToSegment(vec(position), from, to) <= tolerance) {
      found.emplace(dot(minus(vec(position), from), ab), position);
    }
  }
  auto positions = std::vector<Position>();
  for (auto const& entry : found) {
    positions.push_back(entry.second);
  }
  return positions;
}

void checkSamePositions(std::string const& label, std::vector<Facet> const& one, std::vector<Facet> const& other,
                        GMANPoint const& a, GMANPoint const& b) {
  const auto first = onSegment(one, a, b);
  const auto second = onSegment(other, a, b);
  check(first.size() > 40 && first == second, label + ": both sides hold the same positions on the shared edge (" +
                                                  std::to_string(first.size()) + " and " +
                                                  std::to_string(second.size()) + ")");
}

void checkSharedEdge(std::string const& label, GMANPoint const& p, GMANPoint const& q, GMANPoint const& r,
                     GMANPoint const& s, GMANOptions const& options) {
  const auto attr = GMANAttributes();
  checkSamePositions(label + ", two requests", dicedFacets({p, q, r}, options, attr),
                     dicedFacets({q, p, s}, options, attr), p, q);

  auto points = flatten({p, q, r, s});
  auto dictionary = GMANDictionary();
  RtToken tokens[1] = {RI_P};
  RtPointer parms[1] = {points.data()};
  int nverts[2] = {3, 3};
  int verts[6] = {0, 1, 2, 1, 0, 3};
  const auto primitive =
      diceMesh(gman::pointsPolygonsMesh(2, nverts, verts, dictionary, 1, tokens, parms, nullptr), options, attr);
  const auto* object = objectOf(primitive);
  check(object != nullptr && object->bodies().size() == 2, label + ": the mesh has a body for each face");
  if (object == nullptr || object->bodies().size() != 2) {
    return;
  }
  checkSamePositions(label + ", two faces of a mesh", facetsOf(object->bodies()[0]), facetsOf(object->bodies()[1]), p,
                     q);
}

void checkSharedEdges() {
  const auto options = perspectiveOptions(400, 400);
  const auto p = Plane{400, 8, 0, 0}.at(-90, -35);
  const auto r = Plane{400, 9, 0, 0}.at(-20, 90);
  const auto s = Plane{400, 11, 0, 0}.at(35, -100);
  checkSharedEdge("shared edge in the picture", p, Plane{400, 14, 0, 0}.at(75, 30), r, s, options);
  checkSharedEdge("shared edge leaving the picture", p, Plane{400, 14, 0, 0}.at(530, 140), r, s, options);
}

void checkEvenOnScreen() {
  const auto a = Plane{400, 2, 0, 0}.at(-150, -100);
  const auto b = Plane{400, 20, 0, 0}.at(150, 120);
  const auto c = Plane{400, 5, 0, 0}.at(-140, 130);
  const auto facets = dicedFacets({a, b, c}, perspectiveOptions(400, 400), GMANAttributes());

  auto shown = std::vector<Vec>();
  for (auto const& p : onSegment(facets, a, b)) {
    shown.push_back({pixelScale(400) * p[0] / p[2], pixelScale(400) * p[1] / p[2], 0.0});
  }
  check(shown.size() > 300, "even: the edge of 372 pixels has a division a pixel");
  if (shown.size() <= 300) {
    return;
  }
  const auto spacing = length(minus(shown.back(), shown.front())) / (double)(shown.size() - 1);
  auto worst = 0.0;
  for (auto k = std::size_t{1}; k < shown.size(); ++k) {
    worst = std::max(worst, std::fabs(length(minus(shown[k], shown[k - 1])) - spacing) / spacing);
  }
  check(worst <= 0.01, "even: the divisions of an edge from depth 2 to 20 are alike on screen within 1% (worst " +
                           std::to_string(worst) + ")");
}

// Barycentric weights of p against the triangle a, b, c.
Vec barycentric(Vec const& a, Vec const& b, Vec const& c, Vec const& p) {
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

Vec blend(std::array<Vec, 3> const& values, Vec const& w) {
  return plus(plus(scaled(values[0], w[0]), scaled(values[1], w[1])), scaled(values[2], w[2]));
}

// writeGradientTexture's colour at (s, t): 64 texels a side, whose centres the
// lookup joins linearly.
Vec gradient(double s, double t) {
  const auto ramp = [](double x) { return (64.0 * x - 0.5) / 63.0; };
  return {ramp(s), ramp(t), 128.0 / 255.0};
}

// A large triangle facing the eye with "N", "Cs" and "st" at its corners, lit
// along +z, over a texture that shows st: each vertex shades as the blend of the
// corners' values at its place, each "N" of unit length.
void checkValues() {
  const auto texture = std::string("polygonrows_gradient.tif");
  check(writeGradientTexture(texture), "values: the gradient texture writes");

  auto dictionary = GMANDictionary();
  auto attr = GMANAttributes();
  RtToken surfaceTokens[3] = {RI_TEXTURENAME, RI_KD, RI_KS};
  char* names[1] = {const_cast<char*>(texture.c_str())};
  auto kd = 1.0f;
  auto ks = 0.0f;
  RtPointer surfaceParms[3] = {names, &kd, &ks};
  auto textures = gman::TextureRegistry();
  attr.setSurface(RI_PAINTEDPLASTIC, GMANParameterList(dictionary, 3, surfaceTokens, surfaceParms), textures);
  auto light = gman::make<GMANLight>(GMAN_LIGHT_DISTANT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(), GMANVector(0, 0, 1));
  attr.setIlluminate(gmanLightSourceMgr().add(std::move(light)), RI_TRUE);

  const auto corners =
      std::array<Vec, 3>{vec(Plane{400, 10, 0, 0}.at(-150, -110)), vec(Plane{400, 10, 0, 0}.at(160, -100)),
                         vec(Plane{400, 10, 0, 0}.at(-10, 140))};
  // Two of the normals nearly oppose each other and two nearly agree, so a blend
  // normalised part way differs from one normalised at the end.
  const auto normals = std::array<Vec, 3>{unit({-2.0, 0.0, -0.6}), unit({2.0, 0.0, -0.6}), unit({-1.5, 1.0, -0.6})};
  const auto colors = std::array<Vec, 3>{Vec{1.0, 0.2, 0.3}, Vec{0.3, 1.0, 0.2}, Vec{0.2, 0.4, 1.0}};
  const auto st = std::array<Vec, 3>{Vec{0.05, 0.1, 0.0}, Vec{0.95, 0.2, 0.0}, Vec{0.4, 0.9, 0.0}};

  auto p = std::vector<RtFloat>();
  auto n = std::vector<RtFloat>();
  auto cs = std::vector<RtFloat>();
  auto stValues = std::vector<RtFloat>();
  for (auto i = 0; i < 3; ++i) {
    for (auto k = 0; k < 3; ++k) {
      p.push_back((RtFloat)corners[i][k]);
      n.push_back((RtFloat)normals[i][k]);
      cs.push_back((RtFloat)colors[i][k]);
    }
    stValues.push_back((RtFloat)st[i][0]);
    stValues.push_back((RtFloat)st[i][1]);
  }
  RtToken tokens[4] = {RI_P, RI_N, RI_CS, const_cast<RtToken>("st")};
  RtPointer parms[4] = {p.data(), n.data(), cs.data(), stValues.data()};
  const auto primitive =
      diceMesh(gman::polygonMesh(3, dictionary, 4, tokens, parms, nullptr), perspectiveOptions(400, 400), attr);
  const auto* object = objectOf(primitive);
  check(object != nullptr, "values: the triangle dices");
  if (object == nullptr) {
    return;
  }

  auto checked = 0;
  auto worst = 0.0;
  for (auto const& vertex : object->vertices()) {
    const auto w = barycentric(corners[0], corners[1], corners[2], vec(vertex.getLocation()));
    const auto normal = unit(blend(normals, w));
    const auto where = blend(st, w);
    const auto texel = gradient(where[0], where[1]);
    const auto color = blend(colors, w);
    const auto lit = std::max(0.0, -normal[2]);
    const auto got = vertex.getColor();
    worst = std::max({worst, std::fabs(got.getRed() - color[0] * texel[0] * lit),
                      std::fabs(got.getGreen() - color[1] * texel[1] * lit),
                      std::fabs(got.getBlue() - color[2] * texel[2] * lit)});
    ++checked;
  }
  check(checked > 10000, "values: the triangle holds many vertices");
  check(worst <= 0.005, "values: every vertex shades as the blend of the corners' values at its place (worst " +
                            std::to_string(worst) + ")");
}

void checkArea(std::string const& label, Ring const& ring, GMANOptions const& options, double expected) {
  const auto area = summedArea(dicedFacets(ring, options, GMANAttributes()));
  check(std::fabs(area - expected) <= 1e-3 * expected,
        label + " (got area " + std::to_string(area) + ", expected " + std::to_string(expected) + ")");
}

// A 200 by 200 frame shows the screen window [-1, 1] grown by one pixel, a
// hundredth, on every side. The orthographic range 1 to 9 maps its far distance
// to a depth of exactly 1.
void checkFarPlane() {
  auto perspective = perspectiveOptions(200, 200);
  perspective.setClipping(0.1f, 10.0f);
  auto orthographic = orthographicOptions(200, 200);
  orthographic.setClipping(0.1f, 10.0f);
  auto exact = orthographicOptions(200, 200);
  exact.setClipping(1.0f, 9.0f);
  const auto tangent = std::tan(kFov / 2.0 * std::numbers::pi / 180.0);
  const auto halfWidth = 1.01 * 10.0 * tangent;

  checkArea("far plane: a card at the far distance stays whole in perspective", rectangle(-9, 9, -9, 9, 10),
            perspective, 4 * halfWidth * halfWidth);
  checkArea("far plane: a card at the far distance stays whole, orthographic", rectangle(-3, 3, -3, 3, 9), exact,
            2.02 * 2.02);
  // A level card one below the eye from depth 5 to 20 keeps depths 5 to 10.
  checkArea("far plane: a card that crosses it keeps what is before it", level(-100, 100, -1, 5, 20), perspective,
            1.01 * tangent * (100 - 25));
  // A card at z = 10 + y keeps y from -0.8 to 0.
  const auto slanted = Ring{GMANPoint(-5, -0.8f, 9.2f), GMANPoint(5, -0.8f, 9.2f), GMANPoint(5, 0.8f, 10.8f),
                            GMANPoint(-5, 0.8f, 10.8f)};
  checkArea("far plane: a card that crosses it keeps what is before it, orthographic", slanted, orthographic,
            2.02 * 0.8 * std::numbers::sqrt2);
}

Ring wall() { return rectangle(-4, 4, -3, 3, 5); }

void checkDials() {
  const auto options = pictureOptions();
  const auto full = facetCount(wall(), options);
  const auto coarse = facetCount(wall(), options, shadingRate(4));
  check(coarse > 0 && 3 * coarse < full, counted("dials: ShadingRate 4 makes under a third of the facets", coarse));

  const auto rates = {1e-6f, 0.0f, -1.0f, std::numeric_limits<RtFloat>::quiet_NaN()};
  auto counts = std::set<int>();
  for (const auto rate : rates) {
    counts.insert(facetCount(wall(), options, shadingRate(rate)));
  }
  const auto finest = *counts.begin();
  check(counts.size() == 1 && finest >= 3 * full && finest <= 5 * full,
        counted("dials: rates of 1e-6, 0, -1 and NaN take one facet a sample, 3 to 5 times rate 1", finest));

  auto oneSample = options;
  oneSample.setPixelSamples(1, 1);
  const auto atOne = facetCount(wall(), oneSample);
  for (const auto rate : rates) {
    check(facetCount(wall(), oneSample, shadingRate(rate)) == atOne,
          "dials: at one sample a pixel a tiny rate takes the facets of rate 1");
  }

  auto cropped = options;
  cropped.setCropWindow(0.2f, 0.7f, 0.3f, 0.8f);
  check(dicedFacets(wall(), cropped, GMANAttributes()) == dicedFacets(wall(), options, GMANAttributes()),
        "dials: a crop changes no facet");
}

void checkDrawsNothing(std::string const& label, Ring const& ring, GMANOptions const& options) {
  const auto primitive = dice(ring, options, GMANAttributes());
  const auto* object = objectOf(primitive);
  check(object != nullptr && object->bodies().size() == 1, label + ": the face keeps its body");
  check(facetsOf(object).empty(), label + ": no facet");
}

void checkNothingToSee() {
  const auto perspective = pictureOptions();
  checkDrawsNothing("a polygon behind the eye", rectangle(-100, 100, -100, 100, -5), perspective);
  checkDrawsNothing("a polygon beside the picture", rectangle(100, 200, -100, 100, 5), perspective);

  auto orthographic = orthographicOptions(200, 200);
  orthographic.setClipping(-2.0f, 100.0f);
  checkDrawsNothing("a card before a negative near plane", rectangle(-0.5f, 0.5f, -0.5f, 0.5f, -5), orthographic);
  checkArea("a card within a negative near plane is whole", rectangle(-0.5f, 0.5f, -0.5f, 0.5f, -1), orthographic, 1.0);
}

// A corner at the eye has no place on screen: each of its edges takes 16
// pieces, evenly in space. A near distance of 0 keeps the corner in the picture.
void checkCornerAtTheEye() {
  auto options = pictureOptions();
  options.setClipping(0.0f, RI_INFINITY);
  const auto eye = GMANPoint(0, 0, 0);
  const auto left = GMANPoint(-1, -0.4f, 2);
  const auto right = GMANPoint(1, -0.4f, 2);
  const auto facets = dicedFacets({eye, left, right}, options, GMANAttributes());
  for (auto const& end : {left, right}) {
    const auto positions = onSegment(facets, eye, end);
    check(positions.size() == 17,
          "eye corner: an edge from the eye takes 16 pieces (" + std::to_string(positions.size()) + " positions)");
    if (positions.size() != 17) {
      continue;
    }
    check(std::fabs(length(vec(positions[8])) - 0.5 * length(vec(end))) <= 1e-5,
          "eye corner: the pieces are even in space");
  }
}

// Without a Clipping request the near plane stands at the eye.
void checkEyeAtFloor() {
  const auto options = perspectiveOptions(kWidth, kHeight);
  const auto corner = facetCount(level(0, 100, 0, 0, 100), options);
  check(corner <= 5 * kPixels, counted("an eye at a floor's corner takes at most 5 facets a pixel", corner));

  for (const auto height : {0.0f, 1e-6f, 1e-4f, 0.01f, 1.6f}) {
    const auto facets = facetCount(level(-50, 50, -height, -50, 50), options);
    check(facets <= 5 * kPixels,
          counted("an eye " + std::to_string(height) + " above a floor takes at most 5 facets a pixel", facets));
    check(height == 0 || facets > kPixels / 4, counted("the floor below the eye is diced", facets));
  }
}

} // namespace

int main() {
  checkFollowsPixels();
  checkBoundedByPicture();
  checkClosed();
  checkNormals();
  checkSharedEdges();
  checkEvenOnScreen();
  checkValues();
  checkFarPlane();
  checkDials();
  checkNothingToSee();
  checkCornerAtTheEye();
  checkEyeAtFloor();
  return checkSummary("polygonrows holds");
}
