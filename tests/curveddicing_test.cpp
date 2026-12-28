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
 * A patch or quadric of any size and in any place is diced for the z-buffer
 * into facets that close it, lie on it, face one way and are bounded by the
 * picture, wherever the eye stands. Each case dices a shape through
 * GMANRasterPrimitiveFactory and reads the facets of the returned GMANObject.
 * It counts facets and shaded points, never bytes or seconds, so the answers
 * are the same on every machine.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <numbers>
#include <random>
#include <ranges>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "check.h"
#include "facetgeometry.h"
#include "gmanattributes.h"
#include "gmanbasis.h"
#include "gmandictionary.h"
#include "gmanface.h"
#include "gmaninvertiblematrix.h"
#include "gmanmatrix4.h"
#include "gmanobject.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanprimitives.h"
#include "gmanrasterprimitivefactory.h"
#include "gmanvector.h"
#include "gmanvertex.h"
#include "maketransform.h"
#include "ri.h"
#include "ringnet.h"

namespace {

using namespace facetgeometry;

constexpr int kFrame = 200;
constexpr RtFloat kFov = 40.0f;
constexpr RtFloat kDistance = 5.0f;
constexpr int kEyeWidth = 640;
constexpr int kEyeHeight = 400;
constexpr RtFloat kEyeFov = 60.0f;
constexpr std::size_t kGridFacets = 256;
constexpr std::size_t kGridVertices = 289;
constexpr double kMostFacetsAPixel = 5.0;
constexpr int kBoundarySamples = 4096;
constexpr double kOnBoundary = 1e-3;
constexpr double kSliverPixels = 1e-2;
constexpr double kMostNormalStrayCosine = 0.5;
constexpr double kUnitTolerance = 1e-4;

using Position = std::array<RtFloat, 3>;
using Shape = std::unique_ptr<GMANParametric>;

struct Factory : GMANRasterPrimitiveFactory {
  using GMANRasterPrimitiveFactory::createParametric;
};

struct Facet {
  std::vector<Position> corners;
  GMANVector normal;
};

// A side of the unit square of a surface's parameters.
enum class Side { uMin, uMax, vMin, vMax };

GMANOptions orthographicOptions(int width, int height) {
  auto options = GMANOptions();
  options.setFormat(width, height, 1);
  return options;
}

GMANOptions perspectiveOptions(int width, int height, RtFloat fov) {
  auto options = orthographicOptions(width, height);
  auto dictionary = GMANDictionary();
  RtToken tokens[1] = {RI_FOV};
  RtPointer parms[1] = {&fov};
  auto pl = GMANParameterList(dictionary, 1, tokens, parms);
  options.setProjection("perspective", pl);
  return options;
}

GMANOptions framedOptions() { return perspectiveOptions(kFrame, kFrame, kFov); }

GMANAttributes shadingRate(RtFloat rate) {
  auto attr = GMANAttributes();
  attr.setShadingRate(rate);
  return attr;
}

GMANBasis bSplineBasis() {
  auto attr = GMANAttributes();
  attr.setUVBasis(RiBSplineBasis, 1, RiBSplineBasis, 1);
  return attr.getUVBasis();
}

Shape sphere(RtFloat radius, RtFloat sweep = 360) {
  return std::make_unique<GMANSphere>(radius, -radius, radius, sweep, GMANParameterList());
}

Shape cone() { return std::make_unique<GMANCone>(1.4f, 0.9f, 360.0f, GMANParameterList()); }

Shape cylinder(RtFloat radius, RtFloat zmin, RtFloat zmax) {
  return std::make_unique<GMANCylinder>(radius, zmin, zmax, 360.0f, GMANParameterList());
}

Shape disk(RtFloat radius) { return std::make_unique<GMANDisk>(0.0f, radius, 360.0f, GMANParameterList()); }

Shape paraboloid() { return std::make_unique<GMANParaboloid>(1.0f, 0.0f, 1.0f, 360.0f, GMANParameterList()); }

Shape hyperboloid(std::array<RtFloat, 3> from, std::array<RtFloat, 3> to) {
  return std::make_unique<GMANHyperboloid>(from.data(), to.data(), 360.0f, GMANParameterList());
}

Shape torus(RtFloat major, RtFloat minor) {
  return std::make_unique<GMANTorus>(major, minor, 0.0f, 360.0f, 360.0f, GMANParameterList());
}

// A bicubic patch whose points stand on a 4 by 4 lattice over -1.5 to 1.5,
// shifted along x, its middle 3 away and bent toward the eye.
Shape bowlPatch(RtFloat shift) {
  auto points = std::vector<RtFloat>();
  for (auto j = 0; j < 4; j++) {
    for (auto i = 0; i < 4; i++) {
      const auto across = static_cast<RtFloat>(i) - 1.5f;
      const auto up = static_cast<RtFloat>(j) - 1.5f;
      points.push_back(shift + across);
      points.push_back(up);
      points.push_back(3.0f - 0.6f * (across * across + up * up));
    }
  }
  return std::make_unique<GMANPatch>(RI_BICUBIC, points.data(), GMANAttributes().getUVBasis(), GMANParameterList());
}

Shape bumpedPatch() {
  auto points = std::vector<RtFloat>();
  for (auto j = 0; j < 4; j++) {
    for (auto i = 0; i < 4; i++) {
      points.push_back(-0.9f + 0.6f * static_cast<RtFloat>(i));
      points.push_back(-0.9f + 0.6f * static_cast<RtFloat>(j));
      points.push_back((i + j) % 2 == 0 ? 0.5f : -0.4f);
    }
  }
  return std::make_unique<GMANPatch>(RI_BICUBIC, points.data(), GMANAttributes().getUVBasis(), GMANParameterList());
}

Shape periodicMesh() {
  auto net = ringnet::ringNet(4, 4);
  for (auto& value : net) {
    value *= 0.5f;
  }
  return std::make_unique<GMANPatchMesh>(RI_BICUBIC, net.data(), 4, RI_PERIODIC, 4, RI_PERIODIC, bSplineBasis(),
                                         GMANParameterList());
}

Shape nuPatch() {
  auto points = std::vector<RtFloat>();
  for (auto j = 0; j < 4; j++) {
    for (auto i = 0; i < 4; i++) {
      points.push_back(-0.9f + 0.6f * static_cast<RtFloat>(i));
      points.push_back(-0.9f + 0.6f * static_cast<RtFloat>(j));
      points.push_back(i == j ? -0.6f : 0.3f);
    }
  }
  RtFloat knots[8] = {0, 0, 0, 0, 1, 1, 1, 1};
  return std::make_unique<GMANNuPatch>(4, 4, knots, 0.0f, 1.0f, 4, 4, knots, 0.0f, 1.0f, points.data(), false,
                                       GMANParameterList());
}

// A uniform draw from a generator whose sequence the standard fixes.
RtFloat drawn(std::mt19937& generator, RtFloat low, RtFloat high) {
  const auto unit = static_cast<RtFloat>(generator() >> 8) / static_cast<RtFloat>(1U << 24);
  return low + (high - low) * unit;
}

// A patch mesh that counts the normals read from it, one for each point shaded.
struct CountedMesh : GMANPatchMesh {
  using GMANPatchMesh::GMANPatchMesh;

  GMANVector getNormal(double u, double v) const override {
    ++shaded;
    return GMANPatchMesh::getNormal(u, v);
  }

  mutable std::size_t shaded = 0;
};

// A patch mesh of 40 by 40 points on a square of 6 units around the eye, each
// point moved at random, so that it folds many times within a cell.
std::unique_ptr<CountedMesh> foldedMesh(std::mt19937::result_type seed) {
  constexpr auto lines = 40;
  constexpr auto moved = 2.0f;
  auto generator = std::mt19937(seed);
  auto points = std::vector<RtFloat>();
  for (auto j = 0; j < lines; j++) {
    for (auto i = 0; i < lines; i++) {
      points.push_back(-3.0f + 6.0f * static_cast<RtFloat>(i) / (lines - 1) + drawn(generator, -moved, moved));
      points.push_back(-3.0f + 6.0f * static_cast<RtFloat>(j) / (lines - 1) + drawn(generator, -moved, moved));
      points.push_back(1.0f + drawn(generator, -1.5f * moved, 1.5f * moved));
    }
  }
  return std::make_unique<CountedMesh>(RI_BICUBIC, points.data(), lines, RI_NONPERIODIC, lines, RI_NONPERIODIC,
                                       bSplineBasis(), GMANParameterList());
}

GMANMatrix4 moved(RtFloat x, RtFloat y, RtFloat z) { return gman::trans<RtFloat>(x, y, z); }

// The rotation Rotate gives, its angle in degrees.
GMANMatrix4 turned(RtFloat degrees, RtFloat x, RtFloat y, RtFloat z) {
  const auto axis = gman::normalized(GMANVector(x, y, z)).value();
  return gman::rot<RtFloat>(degrees * std::numbers::pi_v<RtFloat> / 180, axis.getX(), axis.getY(), axis.getZ());
}

gman::Owned<GMANObject> dice(GMANParametric& shape, GMANMatrix4 const& placement, GMANOptions const& options,
                             GMANAttributes const& attr = GMANAttributes()) {
  const auto corners = GMANTextureCoordinates{0, 0, 1, 0, 0, 1, 1, 1};
  auto factory = Factory();
  return factory.createParametric(&shape, makeTransform(placement), attr, corners, options);
}

std::size_t facetCount(GMANObject const& object) {
  return static_cast<std::size_t>(std::ranges::distance(object.bodies().front().surfaces().front().faces()));
}

std::size_t vertexCount(GMANObject const& object) {
  return static_cast<std::size_t>(std::ranges::distance(object.vertices()));
}

Position positionOf(GMANVertex const& vertex) {
  auto const& p = vertex.getLocation();
  return {p.getX(), p.getY(), p.getZ()};
}

std::vector<Facet> facetsOf(GMANObject const& object) {
  auto facets = std::vector<Facet>();
  for (auto const& face : object.bodies().front().surfaces().front().faces()) {
    auto facet = Facet{{}, face.getNormal()};
    for (auto const* corner : cornersOf(face)) {
      facet.corners.push_back(positionOf(*corner));
    }
    facets.push_back(std::move(facet));
  }
  return facets;
}

std::string counted(std::string const& label, std::size_t count) {
  return label + " (" + std::to_string(count) + " facets)";
}

// ---- closed ----

std::vector<Vec> boundaryCurve(GMANParametric const& shape, GMANMatrix4 const& placement, Side side) {
  const auto transform = makeTransform(placement);
  auto curve = std::vector<Vec>();
  for (auto k = 0; k <= kBoundarySamples; k++) {
    const auto along = static_cast<double>(k) / kBoundarySamples;
    const auto atEnd = side == Side::uMax || side == Side::vMax ? 1.0 : 0.0;
    const auto alongV = side == Side::uMin || side == Side::uMax;
    curve.push_back(vec(transform.apply(alongV ? shape.getLocation(atEnd, along) : shape.getLocation(along, atEnd))));
  }
  return curve;
}

bool liesOn(Vec const& p, std::vector<Vec> const& curve) {
  for (auto k = std::size_t{0}; k + 1 < curve.size(); k++) {
    const auto away =
        curve[k] == curve[k + 1] ? length(minus(p, curve[k])) : distanceToSegment(p, curve[k], curve[k + 1]);
    if (away < kOnBoundary) {
      return true;
    }
  }
  return false;
}

// The edges of the facets that no other facet walks the other way and that lie
// on no open side, and those walked twice the same way.
std::size_t looseEdges(std::vector<Facet> const& facets, std::vector<std::vector<Vec>> const& openSides) {
  auto walks = std::map<std::pair<Position, Position>, int>();
  for (auto const& facet : facets) {
    for (auto k = std::size_t{0}; k < facet.corners.size(); k++) {
      auto const& a = facet.corners[k];
      auto const& b = facet.corners[(k + 1) % facet.corners.size()];
      if (a != b) {
        ++walks[{a, b}];
      }
    }
  }
  auto loose = std::size_t{0};
  for (auto const& [edge, count] : walks) {
    const auto partner = walks.find({edge.second, edge.first});
    if (partner != walks.end()) {
      loose += count == 1 && partner->second == 1 ? 0 : 1;
      continue;
    }
    const auto onOpenSide = std::ranges::any_of(openSides, [&](std::vector<Vec> const& curve) {
      return liesOn(vec(edge.first), curve) && liesOn(vec(edge.second), curve);
    });
    loose += count == 1 && onOpenSide ? 0 : 1;
  }
  return loose;
}

void checkClosed(std::string const& label, GMANParametric& shape, std::vector<Side> const& open,
                 GMANMatrix4 const& placement, GMANOptions const& options) {
  auto curves = std::vector<std::vector<Vec>>();
  for (const auto side : open) {
    curves.push_back(boundaryCurve(shape, placement, side));
  }
  const auto facets = facetsOf(*dice(shape, placement, options));
  const auto loose = looseEdges(facets, curves);
  check(loose == 0 && facets.size() > kGridFacets,
        counted(label + ": every edge is shared or lies on an open side, " + std::to_string(loose) + " loose",
                facets.size()));
}

void checkClosedShapes() {
  const auto axis = gman::normalized(GMANVector(1.0, 1.0, 0.0)).value();
  const auto distorted = gman::scale<RtFloat>(1.0, 2.0, 0.5) *
                         gman::rot<RtFloat>(30.0, axis.getX(), axis.getY(), axis.getZ()) *
                         gman::trans<RtFloat>(0.3, -0.2, 1.5);
  const auto placements = std::array<std::pair<std::string, GMANMatrix4>, 2>{
      {{"identity", moved(0, 0, kDistance)}, {"transformed", distorted * moved(0, 0, kDistance)}}};
  const auto rims = std::vector<Side>{Side::vMin, Side::vMax};
  const auto every = std::vector<Side>{Side::uMin, Side::uMax, Side::vMin, Side::vMax};
  const auto none = std::vector<Side>{};
  const auto from = std::array<RtFloat, 3>{0.9f, 0.0f, -0.9f};
  const auto to = std::array<RtFloat, 3>{0.3f, 0.7f, 0.9f};
  auto shapes = std::vector<std::tuple<std::string, Shape, std::vector<Side>>>();
  shapes.emplace_back("sphere", sphere(1), none);
  shapes.emplace_back("sphere of 270 degrees", sphere(1, 270), std::vector<Side>{Side::uMin, Side::uMax});
  shapes.emplace_back("sphere of -360 degrees", sphere(1, -360), none);
  shapes.emplace_back("cone", cone(), std::vector<Side>{Side::vMin});
  shapes.emplace_back("cylinder", cylinder(0.7f, -0.9f, 0.9f), rims);
  shapes.emplace_back("disk", disk(1), std::vector<Side>{Side::vMin});
  shapes.emplace_back("paraboloid", paraboloid(), std::vector<Side>{Side::vMax});
  shapes.emplace_back("hyperboloid", hyperboloid(from, to), rims);
  shapes.emplace_back("torus", torus(0.7f, 0.25f), none);
  shapes.emplace_back("bicubic patch", bumpedPatch(), every);
  shapes.emplace_back("periodic patch mesh", periodicMesh(), none);
  shapes.emplace_back("NuPatch", nuPatch(), every);

  for (auto const& [placed, placement] : placements) {
    for (auto const& [name, shape, open] : shapes) {
      checkClosed(name + " (" + placed + ")", *shape, open, placement, framedOptions());
    }
  }
}

// ---- round, unfolded and bounded ----

// Pixels per unit at depth 1 under framedOptions, whose frame is square.
double pixelScale() { return (kFrame / 2.0) / std::tan(kFov / 2.0 * std::numbers::pi / 180.0); }

// The distance between a vertex's normal and the unit sphere's at the vertex.
double normalAstray(GMANVertex const& vertex, Vec const& centre) {
  const auto out = minus(vec(&vertex), centre);
  const auto normal = vertex.getNormal();
  return length(minus(Vec{normal.getX(), normal.getY(), normal.getZ()}, scaled(out, 1.0 / length(out))));
}

void checkRound() {
  const auto ball = sphere(1);
  const auto centre = Vec{0.0, 0.0, kDistance};
  const auto object = dice(*ball, moved(0, 0, kDistance), framedOptions());
  auto worst = 0.0;
  for (auto const& facet : facetsOf(*object)) {
    for (auto k = std::size_t{0}; k < facet.corners.size(); k++) {
      const auto middle = scaled(plus(vec(facet.corners[k]), vec(facet.corners[(k + 1) % facet.corners.size()])), 0.5);
      const auto astray = std::fabs(length(minus(middle, centre)) - 1.0) * pixelScale() / middle[2];
      worst = std::max(worst, astray);
    }
  }
  check(worst < 0.25,
        "round: the middle of each edge is within a quarter pixel of the sphere (worst " + std::to_string(worst) + ")");

  auto turnedAway = 0.0;
  for (auto const& vertex : object->vertices()) {
    turnedAway = std::max(turnedAway, normalAstray(vertex, centre));
  }
  check(turnedAway < kUnitTolerance,
        "round: each vertex has the sphere's own normal (worst " + std::to_string(turnedAway) + ")");
}

// The signed area in pixels of a facet as framedOptions shows it.
double areaOnScreen(Facet const& facet) {
  auto area = 0.0;
  for (auto k = std::size_t{0}; k < facet.corners.size(); k++) {
    auto const& a = facet.corners[k];
    auto const& b = facet.corners[(k + 1) % facet.corners.size()];
    area += (static_cast<double>(a[0]) / a[2]) * (static_cast<double>(b[1]) / b[2]) -
            (static_cast<double>(b[0]) / b[2]) * (static_cast<double>(a[1]) / a[2]);
  }
  return 0.5 * area * pixelScale() * pixelScale();
}

void checkUnfolded() {
  const auto narrow = std::array<RtFloat, 3>{1.0f, 0.0f, 1.0f};
  const auto wide = std::array<RtFloat, 3>{0.5f, 0.0f, 0.0f};
  auto shapes = std::vector<std::pair<std::string, Shape>>();
  shapes.emplace_back("paraboloid", paraboloid());
  shapes.emplace_back("cone", cone());
  shapes.emplace_back("disk", disk(1));
  shapes.emplace_back("hyperboloid", hyperboloid(narrow, wide));
  for (auto const& [name, shape] : shapes) {
    const auto facets = facetsOf(*dice(*shape, moved(0, 0, kDistance), framedOptions()));
    const auto ahead = std::ranges::count_if(facets, [](Facet const& f) { return areaOnScreen(f) > kSliverPixels; });
    const auto behind = std::ranges::count_if(facets, [](Facet const& f) { return areaOnScreen(f) < -kSliverPixels; });
    check(std::min(ahead, behind) == 0 && std::max(ahead, behind) > static_cast<long>(kGridFacets),
          "unfolded: a " + name + " seen down its axis has its facets wound one way (" + std::to_string(ahead) +
              " and " + std::to_string(behind) + ")");
  }
}

void checkSmallShapeStays() {
  const auto radius = static_cast<RtFloat>(2.0 * kDistance / pixelScale());
  const auto ball = sphere(radius);
  const auto object = dice(*ball, moved(0, 0, kDistance), framedOptions());
  check(vertexCount(*object) == kGridVertices && facetCount(*object) == kGridFacets,
        counted("small: a sphere 2 pixels in radius keeps its grid, " + std::to_string(vertexCount(*object)) +
                    " vertices",
                facetCount(*object)));
}

void checkBounded() {
  const auto ball = sphere(1);
  const auto radius = pixelScale() / std::sqrt(static_cast<double>(kDistance) * kDistance - 1.0);
  const auto covered = std::numbers::pi * radius * radius;
  const auto facets = facetCount(*dice(*ball, moved(0, 0, kDistance), framedOptions()));
  check(facets <= 4 * covered, counted("bounded: a sphere takes at most 4 facets a pixel it covers", facets));

  const auto wire = cylinder(0.01f, 0, 2);
  const auto upright = turned(-90, 1, 0, 0) * moved(0, -1, 2);
  const auto options = perspectiveOptions(kEyeWidth, kEyeHeight, kEyeFov);
  const auto along = facetCount(*dice(*wire, upright, options));
  check(along > kGridFacets && along <= 8000, counted("bounded: a long thin cylinder takes at most 8000", along));

  const auto behind = facetCount(*dice(*ball, moved(0, 0, -kDistance), framedOptions()));
  check(behind == 0, counted("bounded: a sphere behind the camera takes none", behind));
  const auto beside = facetCount(*dice(*ball, moved(10, 0, kDistance), framedOptions()));
  check(beside == 0, counted("bounded: a sphere beside the picture takes none", beside));
}

// A sphere wider than the picture enters it between two lines of its grid,
// whose points all stand beyond the side planes, a pixel outside the picture.
void checkBulgingRim() {
  const auto ball = sphere(3);
  const auto placement = turned(11.25f, 0, 0, 1) * moved(3.96f, 0, kDistance);
  const auto object = dice(*ball, placement, orthographicOptions(kFrame, kFrame));
  const auto beyond = 1.0f + 2.0f / kFrame;
  const auto outside =
      std::ranges::all_of(std::views::take(object->vertices(), kGridVertices),
                          [&](GMANVertex const& vertex) { return vertex.getLocation().getX() > beyond; });
  check(outside, "rim: every point of the grid stands beyond the picture");
  const auto facets = facetsOf(*object);
  const auto inside = std::ranges::count_if(facets, [](Facet const& facet) {
    return std::ranges::any_of(facet.corners, [](Position const& p) { return p[0] < 1.0f && std::fabs(p[1]) < 1.0f; });
  });
  check(inside > 0, "rim: a rim that bulges into the picture gets facets there (" + std::to_string(inside) + ")");
}

// A bicubic patch whose x is a parabola in u, at x = tip where u = 17/32. The
// cells between u = 1/2 and 9/16 have their ends 20 pixels apart, at
// x = tip - steepness / 1024.
Shape hairpin(RtFloat tip, RtFloat steepness) {
  constexpr auto middle = 17.0f / 32.0f;
  const auto constant = tip - steepness * middle * middle;
  const auto linear = 2.0f * steepness * middle;
  const auto across = std::array<RtFloat, 4>{constant, constant + linear / 3, constant + (2 * linear - steepness) / 3,
                                             constant + linear - steepness};
  auto points = std::vector<RtFloat>();
  for (auto j = 0; j < 4; j++) {
    for (auto i = 0; i < 4; i++) {
      const auto u = static_cast<RtFloat>(i) / 3;
      const auto v = static_cast<RtFloat>(j) / 3;
      points.push_back(across[static_cast<std::size_t>(i)]);
      points.push_back(3.2f * (u - middle) + 0.1f * (v - 0.5f));
      points.push_back(0.0f);
    }
  }
  return std::make_unique<GMANPatch>(RI_BICUBIC, points.data(), GMANAttributes().getUVBasis(), GMANParameterList());
}

// For each point at x = end, the shortest side, in pixels, from it to a point
// further out, under an orthographic camera of a square frame.
std::map<Position, double> finestSidesIntoTheBulge(std::vector<Facet> const& facets, RtFloat end) {
  const auto atAnEnd = [end](Position const& p) { return std::fabs(p[0] - end) < 1e-3f && std::fabs(p[1]) < 1.0f; };
  auto finest = std::map<Position, double>();
  for (auto const& facet : facets) {
    for (auto k = std::size_t{0}; k < facet.corners.size(); k++) {
      auto a = facet.corners[k];
      auto b = facet.corners[(k + 1) % facet.corners.size()];
      if (atAnEnd(b)) {
        std::swap(a, b);
      }
      if (atAnEnd(a) && b[0] > end + 1e-3f) {
        const auto side = length(minus(vec(a), vec(b))) * kFrame / 2;
        const auto [at, added] = finest.try_emplace(a, side);
        at->second = std::min(at->second, side);
      }
    }
  }
  return finest;
}

void checkHairpin(std::string const& edge, RtFloat tip, RtFloat steepness) {
  constexpr auto ends = std::size_t{2} * (gman::kParametricDiceCount + 1);
  const auto shape = hairpin(tip, steepness);
  const auto object = dice(*shape, moved(0, 0, kDistance), orthographicOptions(kFrame, kFrame));
  const auto finest = finestSidesIntoTheBulge(facetsOf(*object), tip - steepness / 1024);
  const auto coarse = std::ranges::count_if(finest, [](auto const& end) { return end.second > 4; });
  check(finest.size() >= ends && coarse == 0,
        "bend: each end of " + edge + " has a side of at most 4 pixels toward its bulge (" + std::to_string(coarse) +
            " of " + std::to_string(finest.size()) + " have none)");
}

// An edge whose ends show and whose bend does not is halved toward its ends, not
// divided by the pieces of the straight line between them. The bend is twice as
// far from that line as the surface's middle, so it can leave the picture while
// the middle shows.
void checkBends() {
  checkHairpin("an edge whose middle leaves the picture", 1.5f, 614.4f);
  checkHairpin("an edge whose bend alone leaves the picture", 0.8f, 819.2f);
}

// ---- the eye in, on and just off a shape ----

struct EyeCase {
  std::string name;
  std::function<Shape()> shape;
  GMANMatrix4 placement;
};

std::vector<EyeCase> ballCases() {
  const auto ball = [] { return sphere(2); };
  const auto away = 1000000.0f;
  return {{"ball, eye at its centre", ball, GMANMatrix4()},
          {"ball, eye off its centre", ball, moved(0.7f, 0.4f, 0.9f)},
          {"ball, eye on it, ahead", ball, moved(0, 0, 2)},
          {"ball, eye on it, sideways", ball, moved(2, 0, 0)},
          {"ball, eye just inside", ball, moved(1.99999f, 0, 0)},
          {"ball, eye just outside", ball, moved(2.00001f, 0, 0)},
          {"ball, turned and turned back a million away", ball,
           moved(away + 0.7f, 0, 0) * turned(-10, 1, 1, 0) * turned(10, 1, 1, 0) * moved(-away, 0, 0)}};
}

std::vector<EyeCase> pipeCases() {
  const auto pipe = [] { return cylinder(1, -20, 80); };
  const auto farPipe = [] { return cylinder(1, 999980, 1000080); };
  const auto across = turned(90, 0, 1, 0);
  const auto back = moved(0, 0, -1000000);
  const auto ahead = across * moved(0, 0, 1);
  return {{"pipe, eye inside", pipe, GMANMatrix4()},
          {"pipe, eye on it", pipe, moved(1, 0, 0)},
          {"pipe, eye just off it", pipe, moved(1.00001f, 0, 0)},
          {"pipe across, eye inside", pipe, across},
          {"pipe across, eye on it", pipe, ahead},
          {"pipe across, eye just off it", pipe, across * moved(0, 0, 1.00001f)},
          {"pipe far along its axis", farPipe, back},
          {"pipe far along its axis, across", farPipe, back * across}};
}

std::vector<EyeCase> otherCases() {
  const auto ring = [] { return torus(0.8f, 0.35f); };
  const auto plate = [] { return disk(5); };
  const auto level = turned(90, 1, 0, 0);
  return {{"torus, eye in its tube", ring, moved(0.8f, 0, 0)},
          {"torus, eye on it", ring, moved(1.15f, 0, 0)},
          {"torus, eye just off it", ring, moved(1.15001f, 0, 0)},
          {"torus, eye a hair off it", ring, moved(1.15f, 2.4e-7f, 0)},
          {"torus, eye in its hole", ring, level},
          {"disk, eye in its plane", plate, level},
          {"disk, eye just above", plate, level * moved(0, -0.00001f, 0)},
          {"bowl far from its origin", [] { return bowlPatch(100000); }, moved(-100000, 0, 0)}};
}

void checkEye(EyeCase const& eye, std::string const& clipped, GMANOptions const& options) {
  const auto shape = eye.shape();
  const auto facets = facetCount(*dice(*shape, eye.placement, options));
  check(facets > kGridFacets && facets <= kMostFacetsAPixel * kEyeWidth * kEyeHeight,
        counted("eye: " + eye.name + clipped + " is diced within 5 facets a pixel", facets));
}

void checkEyeCases() {
  const auto open = perspectiveOptions(kEyeWidth, kEyeHeight, kEyeFov);
  auto clipped = open;
  clipped.setClipping(0.05f, 1000.0f);
  for (auto const& cases : {ballCases(), pipeCases(), otherCases()}) {
    for (auto const& eye : cases) {
      checkEye(eye, "", open);
      checkEye(eye, " under Clipping", clipped);
    }
  }
}

// What overhangs a picture of a few pixels costs more than the picture does.
void checkVerySmallPictures() {
  const auto pipe = cylinder(1, -20, 80);
  const auto on = facetCount(*dice(*pipe, moved(1, 0, 0), perspectiveOptions(32, 32, kEyeFov)));
  check(on > kGridFacets, counted("small picture: the eye on a pipe, at 32 by 32, is diced", on));
  const auto inside = facetCount(*dice(*pipe, GMANMatrix4(), perspectiveOptions(16, 16, kEyeFov)));
  check(inside > kGridFacets, counted("small picture: the eye in a pipe, at 16 by 16, is diced", inside));
}

void checkSpentBudget() {
  const auto mesh = foldedMesh(1);
  const auto object = dice(*mesh, GMANMatrix4(), perspectiveOptions(160, 100, kEyeFov));
  check(vertexCount(*object) == kGridVertices && facetCount(*object) == kGridFacets,
        counted("budget: a mesh that spends it keeps its grid, " + std::to_string(vertexCount(*object)) + " vertices",
                facetCount(*object)));
}

// A row takes no point once its shape has spent the budget, 8 points for each
// pixel of the picture, grown by 16 pixels on every side. This mesh's rows are
// long enough to pass it several times over.
void checkRowStops() {
  constexpr auto budget = std::size_t{8} * (1 + 32) * (1000 + 32);
  const auto mesh = foldedMesh(3);
  dice(*mesh, GMANMatrix4(), perspectiveOptions(1, 1000, kEyeFov));
  check(mesh->shaded > budget && mesh->shaded < budget * 3 / 2,
        "budget: a shape that spends it shades under one and a half budgets, " + std::to_string(mesh->shaded) +
            " points of " + std::to_string(budget));
}

// ---- dials ----

void checkDials() {
  const auto ball = sphere(1);
  const auto count = [&](RtFloat rate) {
    return facetCount(*dice(*ball, moved(0, 0, kDistance), framedOptions(), shadingRate(rate)));
  };
  const auto whole = count(1);
  const auto coarse = count(4);
  check(coarse < 0.4 * static_cast<double>(whole), counted("dials: ShadingRate 4 takes under 40% of rate 1", coarse));
  const auto fine = count(1e-6f);
  check(fine == count(0) && fine == count(-1) && fine >= 3 * whole && fine <= 5 * whole,
        counted("dials: tiny, zero and negative rates take one number, 3 to 5 times that of rate 1", fine));
  const auto small = sphere(0.55f);
  checkClosed("orthographic sphere", *small, {}, moved(0, 0, kDistance), orthographicOptions(kFrame, kFrame));
}

// ---- normals ----

using Field = std::function<double(Vec const&)>;

Vec gradient(Field const& field, Vec const& p) {
  constexpr auto step = 1e-5;
  auto result = Vec{};
  for (auto k = std::size_t{0}; k < 3; k++) {
    auto ahead = p;
    auto behind = p;
    ahead[k] += step;
    behind[k] -= step;
    result[k] = (field(ahead) - field(behind)) / (2 * step);
  }
  return result;
}

GMANPoint middleOf(Facet const& facet) {
  auto sum = Vec{};
  for (auto const& corner : facet.corners) {
    sum = plus(sum, vec(corner));
  }
  const auto middle = scaled(sum, 1.0 / static_cast<double>(facet.corners.size()));
  return GMANPoint(static_cast<RtFloat>(middle[0]), static_cast<RtFloat>(middle[1]), static_cast<RtFloat>(middle[2]));
}

// The cosine of the angle between a facet's own normal and the normal of the
// surface field = 0 at the facet's middle.
double normalCosine(Facet const& facet, Field const& field, GMANMatrix4 const& cameraToObject) {
  const auto at = gman::transformPoint(cameraToObject, middleOf(facet));
  const auto slope = gradient(field, vec(at));
  const auto surface = gman::transformNormalByInverse(
      cameraToObject,
      GMANVector(static_cast<RtFloat>(slope[0]), static_cast<RtFloat>(slope[1]), static_cast<RtFloat>(slope[2])));
  const auto own = facet.normal;
  const auto a = Vec{own.getX(), own.getY(), own.getZ()};
  const auto b = Vec{surface.getX(), surface.getY(), surface.getZ()};
  return dot(a, b) / (length(a) * length(b));
}

bool hasUnitNormal(Facet const& facet) {
  const auto n = Vec{facet.normal.getX(), facet.normal.getY(), facet.normal.getZ()};
  return std::isfinite(length(n)) && std::fabs(length(n) - 1.0) < kUnitTolerance;
}

void checkNormalsOf(std::string const& label, GMANParametric& shape, Field const& field, GMANMatrix4 const& placement) {
  const auto facets = facetsOf(*dice(shape, placement, framedOptions()));
  const auto inverse = placement.inverted().value();
  const auto unit = static_cast<std::size_t>(std::ranges::count_if(facets, hasUnitNormal));
  auto along = std::size_t{0};
  auto against = std::size_t{0};
  for (auto const& facet : facets) {
    const auto cosine = hasUnitNormal(facet) ? normalCosine(facet, field, inverse) : 0.0;
    along += cosine > kMostNormalStrayCosine ? 1 : 0;
    against += cosine < -kMostNormalStrayCosine ? 1 : 0;
  }
  check(unit == facets.size() && std::max(along, against) == facets.size(),
        counted("normals: " + label + " holds unit normals near the surface's, " + std::to_string(unit) + " unit, " +
                    std::to_string(along) + " along, " + std::to_string(against) + " against",
                facets.size()));
}

void checkNormals() {
  const auto radius = [](Vec const& p) { return std::sqrt(p[0] * p[0] + p[1] * p[1]); };
  const auto from = std::array<RtFloat, 3>{0.9f, 0.0f, -0.9f};
  const auto to = std::array<RtFloat, 3>{0.3f, 0.7f, 0.9f};
  auto shapes = std::vector<std::tuple<std::string, Shape, Field>>();
  shapes.emplace_back("sphere", sphere(1), [](Vec const& p) { return dot(p, p); });
  shapes.emplace_back("torus", torus(0.8f, 0.35f),
                      [=](Vec const& p) { return std::pow(radius(p) - 0.8, 2) + p[2] * p[2]; });
  shapes.emplace_back("cylinder", cylinder(0.7f, -0.9f, 0.9f), radius);
  shapes.emplace_back("cone", cone(), [=](Vec const& p) { return radius(p) + 0.9 / 1.4 * p[2]; });
  shapes.emplace_back("disk", disk(1), [](Vec const& p) { return p[2]; });
  shapes.emplace_back("paraboloid", paraboloid(), [](Vec const& p) { return p[0] * p[0] + p[1] * p[1] - p[2]; });
  shapes.emplace_back("hyperboloid", hyperboloid(from, to), [](Vec const& p) {
    const auto v = (p[2] + 0.9) / 1.8;
    return p[0] * p[0] + p[1] * p[1] - std::pow(0.9 - 0.6 * v, 2) - std::pow(0.7 * v, 2);
  });

  const auto plain = moved(0.3f, -0.2f, kDistance);
  const auto placements = std::array<std::pair<std::string, GMANMatrix4>, 2>{
      {{"plain", plain}, {"turned", turned(20, 0, 1, 0) * turned(35, 1, 0, 0) * plain}}};
  for (auto const& [placed, placement] : placements) {
    for (auto const& [name, shape, field] : shapes) {
      checkNormalsOf(placed + " " + name, *shape, field, placement);
    }
  }
}

} // namespace

int main() {
  checkSpentBudget();
  checkClosedShapes();
  checkRound();
  checkUnfolded();
  checkSmallShapeStays();
  checkBounded();
  checkBulgingRim();
  checkBends();
  checkEyeCases();
  checkVerySmallPictures();
  checkRowStops();
  checkDials();
  checkNormals();
  return checkSummary("a curved shape is diced by what the picture shows of it");
}
