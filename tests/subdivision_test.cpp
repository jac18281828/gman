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
 * SubdivisionLevel against closed forms: the topology and order of the
 * Catmull-Clark step with its creases, corners, holes and boundaries, its
 * limit points, the normal of each side, the linear step of values on face
 * corners and the input it refuses.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <map>
#include <numbers>
#include <numeric>
#include <optional>
#include <random>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanpoint.h"
#include "gmanpolygon.h"
#include "gmanreal.h"
#include "gmansubdivision.h"
#include "gmanvector.h"

namespace {

using gman::Real;
using gman::SubdivisionArc;
using gman::SubdivisionLevel;
using gman::SubdivisionTags;
using Faces = std::vector<std::vector<int>>;
using Edges = std::vector<std::array<int, 2>>;
using Weights = std::array<Real, 4>;

constexpr auto kTolerance = Real{1e-5};
constexpr auto kDriftTolerance = Real{1e-4};
constexpr auto kPerturbation = Real{0.15};
constexpr auto kRefinements = 3;
constexpr auto kShift = Real{1000};
constexpr auto kInfinite = Real{10};
constexpr auto kCubeFaces = std::size_t{6};
constexpr auto kMapCoefficients = std::size_t{6};
constexpr auto kNormalWidth = std::size_t{3};
constexpr auto kWideWidth = std::size_t{5};
// The uniform cubic B-spline's weights at a knot, for the value and for the derivative.
constexpr auto kPoint = std::array{Real{1} / 6, Real{4} / 6, Real{1} / 6};
constexpr auto kDerivative = std::array{Real{-0.5}, Real{0}, Real{0.5}};

struct Cage {
  std::vector<Real> points;
  Faces faces;
};

std::vector<int> sizesOf(Faces const& faces) {
  auto sizes = std::vector<int>();
  for (auto const& face : faces) {
    sizes.push_back(static_cast<int>(face.size()));
  }
  return sizes;
}

std::vector<int> indicesOf(Faces const& faces) {
  auto indices = std::vector<int>();
  for (auto const& face : faces) {
    indices.insert(indices.end(), face.begin(), face.end());
  }
  return indices;
}

std::optional<SubdivisionLevel> levelOf(std::size_t vertexCount, Faces const& faces, SubdivisionTags const& tags = {}) {
  return SubdivisionLevel::of(vertexCount, sizesOf(faces), indicesOf(faces), tags);
}

std::optional<SubdivisionLevel> levelOf(Cage const& cage, SubdivisionTags const& tags = {}) {
  return levelOf(cage.points.size() / 3, cage.faces, tags);
}

Faces facesOf(SubdivisionLevel const& level) {
  auto faces = Faces();
  for (auto f = std::size_t{0}; f < level.faceCount(); ++f) {
    faces.emplace_back(level.face(f).begin(), level.face(f).end());
  }
  return faces;
}

// Every edge of the faces, once.
Edges edgesOf(Faces const& faces) {
  auto edges = std::set<std::array<int, 2>>();
  for (auto const& face : faces) {
    for (auto k = std::size_t{0}; k < face.size(); ++k) {
      auto const next = face[(k + 1) % face.size()];
      edges.insert({std::min(face[k], next), std::max(face[k], next)});
    }
  }
  return {edges.begin(), edges.end()};
}

SubdivisionTags creased(Edges const& edges, Real sharpness) {
  auto tags = SubdivisionTags();
  for (auto const& ends : edges) {
    tags.creases.push_back({ends, sharpness});
  }
  return tags;
}

SubdivisionTags cornered(int vertex, Real sharpness) {
  auto tags = SubdivisionTags();
  tags.corners.push_back({vertex, sharpness});
  return tags;
}

// Moves a level and its points to the next level.
bool advance(std::optional<SubdivisionLevel>& level, std::vector<Real>& points) {
  points = level->refineVertex(points, 3);
  level = level->refined();
  return level.has_value();
}

GMANVector vectorAt(std::span<Real const> values, std::size_t i) { return GMANVector(values.data() + 3 * i); }

bool near(std::span<Real const> a, std::span<Real const> b, Real tolerance) {
  return std::ranges::equal(a, b, [tolerance](Real x, Real y) { return std::abs(x - y) <= tolerance; });
}

bool near(GMANVector const& a, GMANVector const& b, Real tolerance) { return gman::magnitude(a - b) <= tolerance; }

bool near(std::optional<GMANVector> const& a, std::optional<GMANVector> const& b, Real tolerance) {
  return a && b && near(*a, *b, tolerance);
}

bool sameNormal(std::optional<GMANVector> const& a, std::optional<GMANVector> const& b, Real tolerance) {
  return a.has_value() == b.has_value() && (!a || near(*a, *b, tolerance));
}

std::optional<GMANVector> newellOf(std::span<Real const> points, std::span<int const> face) {
  auto ring = std::vector<GMANPoint>();
  for (auto const v : face) {
    ring.emplace_back(points.data() + 3 * v);
  }
  return gman::normalized(gman::newellNormal(ring));
}

// Whether the normal of each side of a face is the face's.
bool flatSides(SubdivisionLevel const& level, std::span<Real const> points, Real tolerance) {
  auto const normals = level.limitNormals(points);
  auto flat = true;
  for (auto f = std::size_t{0}; f < level.faceCount(); ++f) {
    auto const expected = newellOf(points, level.face(f));
    for (auto const side : level.faceSides(f)) {
      flat = flat && near(normals[side], expected, tolerance);
    }
  }
  return flat;
}

std::vector<int> sidesPerVertex(SubdivisionLevel const& level) {
  auto counts = std::vector<int>(level.vertexCount());
  for (auto side = std::size_t{0}; side < level.sideCount(); ++side) {
    ++counts[level.sideVertex(side)];
  }
  return counts;
}

// The normal of the side at vertex v of face f.
std::optional<GMANVector> normalAt(SubdivisionLevel const& level, std::vector<std::optional<GMANVector>> const& normals,
                                   std::size_t f, int v) {
  auto const face = level.face(f);
  auto const k = static_cast<std::size_t>(std::ranges::find(face, v) - face.begin());
  return normals[level.faceSides(f)[k]];
}

std::vector<Real> flatten(std::vector<std::array<Real, 3>> const& points) {
  auto values = std::vector<Real>();
  for (auto const& point : points) {
    values.insert(values.end(), point.begin(), point.end());
  }
  return values;
}

std::vector<Real> perturbed(std::vector<Real> values, Real amplitude, unsigned seed) {
  auto engine = std::minstd_rand(seed);
  for (auto& value : values) {
    auto const fraction = static_cast<Real>(engine() - engine.min()) / static_cast<Real>(engine.max() - engine.min());
    value += amplitude * (2 * fraction - 1);
  }
  return values;
}

// Vertex 4x + 2y + z has the coordinates +-1.
Cage cube() {
  auto points = std::vector<std::array<Real, 3>>();
  for (auto const x : {Real{-1}, Real{1}}) {
    for (auto const y : {Real{-1}, Real{1}}) {
      for (auto const z : {Real{-1}, Real{1}}) {
        points.push_back({x, y, z});
      }
    }
  }
  return {flatten(points), {{0, 1, 3, 2}, {4, 6, 7, 5}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 5, 7, 3}}};
}

std::vector<std::array<Real, 3>> ringOfPoints(int m, Real z) {
  auto points = std::vector<std::array<Real, 3>>();
  for (auto i = 0; i < m; ++i) {
    auto const angle = 2 * std::numbers::pi_v<Real> * static_cast<Real>(i) / static_cast<Real>(m);
    points.push_back({std::cos(angle), std::sin(angle), z});
  }
  return points;
}

// Faces of 4 and m corners, every vertex of 3 faces.
Cage prism(int m) {
  auto points = ringOfPoints(m, Real{-1});
  auto const top = ringOfPoints(m, Real{1});
  points.insert(points.end(), top.begin(), top.end());
  auto faces = Faces(2);
  for (auto i = 0; i < m; ++i) {
    faces[0].push_back(m - 1 - i);
    faces[1].push_back(m + i);
    auto const next = (i + 1) % m;
    faces.push_back({i, next, m + next, m + i});
  }
  return {flatten(points), faces};
}

// Triangles, poles of m faces and rim vertices of 4.
Cage doublePyramid(int m) {
  auto points = ringOfPoints(m, Real{0});
  points.push_back({Real{0}, Real{0}, Real{1}});
  points.push_back({Real{0}, Real{0}, Real{-1}});
  auto faces = Faces();
  for (auto i = 0; i < m; ++i) {
    auto const next = (i + 1) % m;
    faces.push_back({i, next, m});
    faces.push_back({next, i, m + 1});
  }
  return {flatten(points), faces};
}

void checkCubeLimit(Cage const& cage, Real shift, Real tolerance, std::string const& what) {
  auto const level = levelOf(cage);
  check(level.has_value(), what + ": the cage builds");
  if (!level) {
    return;
  }
  auto const points = level->limit(cage.points, 3);
  auto const normals = level->limitNormals(cage.points);
  for (auto v = std::size_t{0}; v < 8; ++v) {
    auto const corner = vectorAt(cube().points, v);
    auto const expected = corner * Real{0.5} + shift;
    check(near(vectorAt(points, v), expected, tolerance), what + ": corner " + std::to_string(v) + " limit");
    check(near(normals[v], gman::normalized(corner), kTolerance), what + ": corner " + std::to_string(v) + " normal");
  }
}

void checkCube() { checkCubeLimit(cube(), Real{0}, kTolerance, "cube"); }

void checkTranslatedCube() {
  auto cage = cube();
  for (auto& value : cage.points) {
    value += kShift;
  }
  checkCubeLimit(cage, kShift, kDriftTolerance, "translated cube");
}

struct Lattice {
  int rows;
  int columns;

  int at(int i, int j) const { return (i + rows) % rows * columns + (j + columns) % columns; }
};

Cage torus(Lattice lattice) {
  auto points = std::vector<std::array<Real, 3>>();
  for (auto i = 0; i < lattice.rows; ++i) {
    auto const u = 2 * std::numbers::pi_v<Real> * static_cast<Real>(i) / static_cast<Real>(lattice.rows);
    for (auto j = 0; j < lattice.columns; ++j) {
      auto const v = 2 * std::numbers::pi_v<Real> * static_cast<Real>(j) / static_cast<Real>(lattice.columns);
      auto const radius = 3 + std::cos(v);
      points.push_back({radius * std::cos(u), radius * std::sin(u), std::sin(v)});
    }
  }
  auto faces = Faces();
  for (auto i = 0; i < lattice.rows; ++i) {
    for (auto j = 0; j < lattice.columns; ++j) {
      faces.push_back({lattice.at(i, j), lattice.at(i + 1, j), lattice.at(i + 1, j + 1), lattice.at(i, j + 1)});
    }
  }
  return {perturbed(flatten(points), 2 * kPerturbation, 1), faces};
}

using Patch = std::array<std::array<GMANVector, 3>, 3>;

Patch patchAt(Cage const& cage, Lattice lattice, std::pair<int, int> centre) {
  auto patch = Patch();
  auto i = centre.first - 1;
  for (auto& row : patch) {
    auto j = centre.second - 1;
    for (auto& point : row) {
      point = vectorAt(cage.points, static_cast<std::size_t>(lattice.at(i, j++)));
    }
    ++i;
  }
  return patch;
}

// The bicubic patch weighted by u along the rows and v along the columns.
GMANVector spline(Patch const& patch, std::array<Real, 3> const& u, std::array<Real, 3> const& v) {
  auto sum = GMANVector();
  for (auto a = std::size_t{0}; a < 3; ++a) {
    for (auto b = std::size_t{0}; b < 3; ++b) {
      sum = sum + patch[a][b] * (u[a] * v[b]);
    }
  }
  return sum;
}

void checkLattice() {
  auto const lattice = Lattice{5, 6};
  auto const cage = torus(lattice);
  auto const level = levelOf(cage);
  check(level.has_value(), "lattice: the cage builds");
  if (!level) {
    return;
  }
  auto const points = level->limit(cage.points, 3);
  auto const normals = level->limitNormals(cage.points);
  for (auto i = 0; i < lattice.rows; ++i) {
    for (auto j = 0; j < lattice.columns; ++j) {
      auto const v = static_cast<std::size_t>(lattice.at(i, j));
      auto const what = "lattice vertex " + std::to_string(v);
      auto const patch = patchAt(cage, lattice, {i, j});
      check(near(vectorAt(points, v), spline(patch, kPoint, kPoint), kTolerance), what + " limit");
      auto const du = spline(patch, kDerivative, kPoint);
      auto const dv = spline(patch, kPoint, kDerivative);
      check(near(normals[v], gman::normalized(du.cross(dv)), kTolerance), what + " normal");
    }
  }
}

void checkChildOrder(SubdivisionLevel const& next) {
  // Children of the cube's first three faces: corner, edge point after, face point, edge point before.
  auto const expected =
      Faces{{0, 8, 20, 11},  {1, 9, 20, 8},   {3, 10, 20, 9}, {2, 11, 20, 10}, {4, 12, 21, 15}, {6, 13, 21, 12},
            {7, 14, 21, 13}, {5, 15, 21, 14}, {0, 16, 22, 8}, {4, 15, 22, 16}, {5, 17, 22, 15}, {1, 8, 22, 17}};
  for (auto f = std::size_t{0}; f < expected.size(); ++f) {
    check(std::ranges::equal(next.face(f), expected[f]), "cube child " + std::to_string(f) + " order");
  }
}

void checkNextLevel() {
  auto const cage = cube();
  auto const level = levelOf(cage);
  auto const next = level ? level->refined() : std::nullopt;
  check(next.has_value(), "next level builds");
  if (!next) {
    return;
  }
  check(next->vertexCount() == 26 && next->faceCount() == 24, "next level of the cube: 26 vertices and 24 faces");
  checkChildOrder(*next);
  auto const points = level->refineVertex(cage.points, 3);
  auto const vertex = GMANVector(Real{-5} / 9, Real{-5} / 9, Real{-5} / 9);
  check(near(vectorAt(points, 0), vertex, kTolerance), "cube vertex point");
  check(near(vectorAt(points, 8), GMANVector(Real{-0.75}, Real{-0.75}, Real{0}), kTolerance), "cube edge point");
  check(near(vectorAt(points, 20), GMANVector(Real{-1}, Real{0}, Real{0}), kTolerance), "cube face point");
}

std::vector<Real> interleave(std::span<Real const> a, std::span<Real const> b) {
  auto values = std::vector<Real>();
  for (auto row = std::size_t{0}; row < a.size(); row += 3) {
    values.insert(values.end(), a.begin() + row, a.begin() + row + 3);
    values.insert(values.end(), b.begin() + row, b.begin() + row + 3);
  }
  return values;
}

void checkWidth(Cage const& cage, std::string const& what) {
  auto const level = levelOf(cage);
  check(level.has_value(), what + ": the cage builds");
  if (!level) {
    return;
  }
  auto const other = perturbed(cage.points, 2 * kPerturbation, 3);
  auto const both = interleave(cage.points, other);
  auto const refined = interleave(level->refineVertex(cage.points, 3), level->refineVertex(other, 3));
  check(near(level->refineVertex(both, 6), refined, kTolerance), what + ": refineVertex of width 6");
  auto const limits = interleave(level->limit(cage.points, 3), level->limit(other, 3));
  check(near(level->limit(both, 6), limits, kTolerance), what + ": limit of width 6");
}

void checkWidths() {
  checkWidth(cube(), "cube");
  checkWidth(prism(5), "pentagonal prism");
}

void checkVarying() {
  auto const cage = cube();
  auto const level = levelOf(cage);
  auto const next = level ? level->refined() : std::nullopt;
  check(next.has_value(), "varying: the cage builds");
  if (!next) {
    return;
  }
  auto const values = std::vector<Real>{1, 2, 4, 8, 16, 32, 64, 128};
  auto const result = level->refineVarying(values, 1);
  check(result.size() == 26, "varying: one value per vertex of the next level");
  check(near(std::span(result).first(values.size()), values, kTolerance), "varying: corners stay");
  for (auto f = std::size_t{0}; f < cage.faces.size(); ++f) {
    auto const& face = cage.faces[f];
    auto mean = Real{0};
    for (auto const v : face) {
      mean += values[static_cast<std::size_t>(v)] / 4;
    }
    for (auto k = std::size_t{0}; k < face.size(); ++k) {
      auto const child = next->face(4 * f + k);
      auto const a = values[static_cast<std::size_t>(face[k])];
      auto const b = values[static_cast<std::size_t>(face[(k + 1) % 4])];
      auto const what = "varying: face " + std::to_string(f) + " corner " + std::to_string(k);
      check(std::abs(result[static_cast<std::size_t>(child[1])] - (a + b) / 2) <= kTolerance, what + " edge mean");
      check(std::abs(result[static_cast<std::size_t>(child[2])] - mean) <= kTolerance, what + " face mean");
    }
  }
}

void checkUnusedVertex() {
  auto cage = cube();
  auto const unused = std::array{Real{5}, Real{6}, Real{7}};
  cage.points.insert(cage.points.end(), unused.begin(), unused.end());
  auto const level = levelOf(cage);
  check(level.has_value(), "unused vertex: the cage builds");
  if (!level) {
    return;
  }
  auto const refined = level->refineVertex(cage.points, 3);
  check(near(std::span(refined).subspan(24, 3), unused, kTolerance), "unused vertex: refineVertex keeps its value");
  auto const limit = level->limit(cage.points, 3);
  check(near(std::span(limit).subspan(24, 3), unused, kTolerance), "unused vertex: limit keeps its value");
  auto const normals = level->limitNormals(cage.points);
  check(level->sideCount() == 8 && normals.size() == 8, "unused vertex: a normal per side");
  check(normals[0].has_value() && sidesPerVertex(*level)[8] == 0, "unused vertex: no side");
}

void checkBackToBack() {
  auto const cage =
      Cage{flatten({{0, 0, 0}, {1, 0, Real{0.3}}, {1, 1, 0}, {0, 1, Real{0.7}}}), {{0, 1, 2, 3}, {3, 2, 1, 0}}};
  auto const level = levelOf(cage);
  check(level.has_value(), "two quads back to back: the cage builds");
  if (!level) {
    return;
  }
  for (auto const& normal : level->limitNormals(cage.points)) {
    check(!normal.has_value(), "two quads back to back: no normal");
  }
  // Each point is sharp and the sum over its two faces cancels. Perturbed points give its products rounding errors.
  auto tags = SubdivisionTags();
  tags.corners = {{0, kInfinite}, {1, kInfinite}, {2, kInfinite}, {3, kInfinite}};
  auto const sharp = levelOf(cage, tags);
  check(sharp.has_value(), "sharp points back to back: the cage builds");
  if (!sharp) {
    return;
  }
  for (auto const& normal : sharp->limitNormals(perturbed(cage.points, kPerturbation, 7))) {
    check(!normal.has_value(), "sharp points back to back: no normal");
  }
}

// Two cubes whose only common vertex is the first's vertex 7.
Faces twinCubes() {
  auto faces = cube().faces;
  for (auto const& face : cube().faces) {
    auto other = std::vector<int>();
    for (auto const v : face) {
      other.push_back(v == 0 ? 7 : 7 + v);
    }
    faces.push_back(other);
  }
  return faces;
}

// Three cones on the rim 0 1 2, the middle one winding the other way.
Faces threeCones() {
  return {{0, 1, 3}, {1, 2, 3}, {2, 0, 3}, {1, 0, 4}, {2, 1, 4}, {0, 2, 4}, {0, 1, 5}, {1, 2, 5}, {2, 0, 5}};
}

void checkRefused(std::size_t vertexCount, Faces const& faces, std::string const& what) {
  check(!levelOf(vertexCount, faces).has_value(), "refused: " + what);
}

void checkBrokenFaces() {
  checkRefused(7, cube().faces, "an index past the vertices");
  auto negative = cube().faces;
  for (auto& face : negative) {
    std::ranges::replace(face, 0, -1);
  }
  checkRefused(8, negative, "a negative index");
  checkRefused(3, {{0, 1, 0, 2}}, "an index twice in a face");
  checkRefused(2, {{0, 1}}, "a face of two corners");
  auto const faces = cube().faces;
  auto indices = indicesOf(faces);
  indices.push_back(0);
  check(!SubdivisionLevel::of(8, sizesOf(faces), indices).has_value(), "refused: indices left over");
  indices.resize(indices.size() - 2);
  check(!SubdivisionLevel::of(8, sizesOf(faces), indices).has_value(), "refused: too few indices");
}

void checkCreasedCube() {
  auto const cage = cube();
  auto level = levelOf(cage, creased(edgesOf(cage.faces), kInfinite));
  check(level.has_value(), "creased cube: the cage builds");
  if (!level) {
    return;
  }
  auto byVertex = level->sideCount() == 24;
  for (auto side = std::size_t{0}; byVertex && side < level->sideCount(); ++side) {
    byVertex = level->sideVertex(side) == side / 3;
  }
  check(byVertex, "creased cube: sides numbered by vertex");
  check(level->faceSides(0)[0] == 0 && level->faceSides(2)[0] == 1 && level->faceSides(4)[0] == 2,
        "creased cube: a vertex's sides numbered in face order");
  auto points = cage.points;
  for (auto step = 0; step < kRefinements; ++step) {
    check(advance(level, points), "creased cube: refinement builds");
    if (!level) {
      return;
    }
  }
  auto const limit = level->limit(points, 3);
  auto const sides = sidesPerVertex(*level);
  auto onCube = true;
  auto counted = true;
  for (auto v = std::size_t{0}; v < level->vertexCount(); ++v) {
    auto reach = Real{0};
    auto onFaces = 0;
    for (auto const value : std::span(limit).subspan(3 * v, 3)) {
      reach = std::max(reach, std::abs(value));
      onFaces += std::abs(std::abs(value) - 1) <= kTolerance ? 1 : 0;
    }
    onCube = onCube && std::abs(reach - 1) <= kTolerance;
    counted = counted && sides[v] == onFaces;
  }
  check(onCube, "creased cube: three refinements stay on the cube");
  check(counted, "creased cube: a corner has three sides, an edge point two and a face point one");
  check(flatSides(*level, points, kTolerance), "creased cube: each side's normal is its face's");
}

void checkCreasedPrism() {
  constexpr auto kSides = 5;
  auto const cage = prism(kSides);
  auto rims = Edges();
  for (auto i = 0; i < kSides; ++i) {
    auto const next = (i + 1) % kSides;
    rims.push_back({i, next});
    rims.push_back({kSides + i, kSides + next});
  }
  auto const level = levelOf(cage, creased(rims, kInfinite));
  check(level.has_value(), "creased prism: the cage builds");
  if (!level) {
    return;
  }
  auto const radius = (2 + std::cos(2 * std::numbers::pi_v<Real> / kSides)) / 3;
  auto const limit = level->limit(cage.points, 3);
  auto const sides = sidesPerVertex(*level);
  for (auto v = std::size_t{0}; v < level->vertexCount(); ++v) {
    auto const at = vectorAt(cage.points, v);
    auto const expected = GMANVector(radius * at.getX(), radius * at.getY(), at.getZ());
    auto const what = "creased prism: rim vertex " + std::to_string(v);
    check(near(vectorAt(limit, v), expected, kTolerance), what + " limit");
    check(sides[v] == 2, what + " has two sides");
  }
  auto const normals = level->limitNormals(cage.points);
  auto axial = true;
  auto radial = true;
  for (auto f = std::size_t{0}; f < cage.faces.size(); ++f) {
    for (auto const v : cage.faces[f]) {
      auto const at = vectorAt(cage.points, static_cast<std::size_t>(v));
      auto const normal = normalAt(*level, normals, f, v);
      if (f < 2) {
        axial = axial && near(normal, GMANVector(0, 0, at.getZ()), kTolerance);
      } else {
        radial = radial && near(normal, gman::normalized(GMANVector(at.getX(), at.getY(), 0)), kTolerance);
      }
    }
  }
  check(axial, "creased prism: the caps' normals run along z");
  check(radial, "creased prism: the walls' normals run along the radius");
}

// Quads on rows by columns points, perturbed from a flat grid. Face i * (columns - 1) + j starts at point i, j.
Cage grid(int rows, int columns) {
  auto points = std::vector<std::array<Real, 3>>();
  for (auto i = 0; i < rows; ++i) {
    for (auto j = 0; j < columns; ++j) {
      points.push_back({static_cast<Real>(i), static_cast<Real>(j), Real{0}});
    }
  }
  auto faces = Faces();
  for (auto i = 0; i + 1 < rows; ++i) {
    for (auto j = 0; j + 1 < columns; ++j) {
      auto const at = i * columns + j;
      faces.push_back({at, at + columns, at + columns + 1, at + 1});
    }
  }
  return {perturbed(flatten(points), 2 * kPerturbation, 11), faces};
}

std::size_t drawnCount(SubdivisionLevel const& level) {
  auto count = std::size_t{0};
  for (auto f = std::size_t{0}; f < level.faceCount(); ++f) {
    count += level.isDrawn(f) ? 1 : 0;
  }
  return count;
}

// The uniform cubic B-spline's weights at t, for the value and for the derivative.
Weights splineWeights(Real t) {
  auto const s = 1 - t;
  return {s * s * s / 6, (3 * t * t * t - 6 * t * t + 4) / 6, (-3 * t * t * t + 3 * t * t + 3 * t + 1) / 6,
          t * t * t / 6};
}

Weights slopeWeights(Real t) {
  auto const s = 1 - t;
  return {-s * s / 2, (9 * t * t - 12 * t) / 6, (-9 * t * t + 6 * t + 3) / 6, t * t / 2};
}

// The bicubic patch of a 4 by 4 cage, weighted by u along the rows and v along the columns.
GMANVector bicubic(Cage const& cage, Weights const& u, Weights const& v) {
  auto sum = GMANVector();
  for (auto i = std::size_t{0}; i < 4; ++i) {
    for (auto j = std::size_t{0}; j < 4; ++j) {
      sum = sum + vectorAt(cage.points, 4 * i + j) * (u[i] * v[j]);
    }
  }
  return sum;
}

// Whether the drawn faces' limits and normals are the patch's, at the parameters uv gives their vertices.
void checkOnPatch(SubdivisionLevel const& level, std::span<Real const> points, std::span<Real const> uv,
                  Cage const& cage, std::string const& what) {
  auto const limit = level.limit(points, 3);
  auto const normals = level.limitNormals(points);
  auto onPatch = true;
  auto aligned = true;
  for (auto f = std::size_t{0}; f < level.faceCount(); ++f) {
    if (!level.isDrawn(f)) {
      continue;
    }
    for (auto const v : level.face(f)) {
      auto const at = static_cast<std::size_t>(v);
      auto const u = uv[2 * at];
      auto const w = uv[2 * at + 1];
      auto const du = bicubic(cage, slopeWeights(u), splineWeights(w));
      auto const dv = bicubic(cage, splineWeights(u), slopeWeights(w));
      onPatch = onPatch && near(vectorAt(limit, at), bicubic(cage, splineWeights(u), splineWeights(w)), kTolerance);
      aligned = aligned && near(normalAt(level, normals, f, v), gman::normalized(du.cross(dv)), kDriftTolerance);
    }
  }
  check(onPatch, what + " limits on the patch");
  check(aligned, what + " normals of the patch");
}

void checkOpenGrid() {
  constexpr auto kDrawn = std::array{std::size_t{1}, std::size_t{4}, std::size_t{16}};
  auto const cage = grid(4, 4);
  auto level = levelOf(cage);
  check(level.has_value() && level->isDrawn(4) && drawnCount(*level) == 1, "open grid: the middle face alone");
  if (!level) {
    return;
  }
  auto points = cage.points;
  // Face 4 runs from vertex 5 along the rows to 9, then 10 and 6.
  auto uv = std::vector<Real>(2 * 16);
  uv[2 * 9] = 1;
  uv[2 * 10] = 1;
  uv[2 * 10 + 1] = 1;
  uv[2 * 6 + 1] = 1;
  for (auto step = std::size_t{0}; step < kDrawn.size(); ++step) {
    auto const what = "open grid level " + std::to_string(step) + ":";
    check(drawnCount(*level) == kDrawn[step], what + " drawn faces");
    checkOnPatch(*level, points, uv, cage, what);
    uv = level->refineVarying(uv, 2);
    check(advance(level, points), what + " refines");
    if (!level) {
      return;
    }
  }
}

void checkInterpolatedBoundary() {
  // Each rim vertex that is not a corner between its two neighbours along the rim.
  constexpr auto kRim = std::array<std::array<std::size_t, 3>, 8>{
      {{0, 1, 2}, {1, 2, 3}, {12, 13, 14}, {13, 14, 15}, {0, 4, 8}, {4, 8, 12}, {3, 7, 11}, {7, 11, 15}}};
  auto const cage = grid(4, 4);
  auto tags = SubdivisionTags();
  tags.interpolateBoundary = true;
  auto const level = levelOf(cage, tags);
  auto const hidden = levelOf(cage);
  check(level && hidden && drawnCount(*level) == 9, "interpolated boundary: every face is drawn");
  if (!level || !hidden) {
    return;
  }
  auto const limit = level->limit(cage.points, 3);
  check(near(limit, hidden->limit(cage.points, 3), kTolerance), "interpolated boundary: the shape is the same");
  for (auto const v : {std::size_t{0}, std::size_t{3}, std::size_t{12}, std::size_t{15}}) {
    check(near(vectorAt(limit, v), vectorAt(cage.points, v), kTolerance),
          "interpolated boundary: corner " + std::to_string(v) + " stays");
  }
  for (auto const& [before, v, after] : kRim) {
    auto const expected = vectorAt(cage.points, before) * kPoint[0] + vectorAt(cage.points, v) * kPoint[1] +
                          vectorAt(cage.points, after) * kPoint[2];
    check(near(vectorAt(limit, v), expected, kTolerance),
          "interpolated boundary: rim vertex " + std::to_string(v) + " on the curve");
  }
}

void checkNotchedGrid() {
  auto cage = grid(5, 5);
  cage.faces.erase(cage.faces.begin());
  auto const level = levelOf(cage);
  check(level.has_value(), "notched grid: the cage builds");
  if (!level) {
    return;
  }
  // The inner faces are 4, 5, 8 and 9; face 4 touches the boundary at one vertex.
  check(!level->isDrawn(4), "notched grid: a face that touches the boundary at a vertex is not drawn");
  check(level->isDrawn(5) && level->isDrawn(8) && level->isDrawn(9) && drawnCount(*level) == 3,
        "notched grid: the other three inner faces are drawn");
}

// k quads round vertex 0 in a half plane, whose two boundary edges at it run in a line.
Cage fan(int k) {
  auto points = std::vector<std::array<Real, 3>>{{0, 0, 0}};
  for (auto i = 0; i <= k; ++i) {
    auto const angle = std::numbers::pi_v<Real> * static_cast<Real>(i) / static_cast<Real>(k);
    points.push_back({std::cos(angle), std::sin(angle), Real{0}});
  }
  auto faces = Faces();
  for (auto i = 0; i < k; ++i) {
    auto const angle = std::numbers::pi_v<Real> * (static_cast<Real>(i) + Real{0.5}) / static_cast<Real>(k);
    points.push_back({Real{1.5} * std::cos(angle), Real{1.5} * std::sin(angle), Real{0}});
    faces.push_back({0, 1 + i, 2 + k + i, 2 + i});
  }
  return {flatten(points), faces};
}

// Each corner of the cage on a side of two faces or more, with that side.
std::vector<std::pair<std::size_t, std::size_t>> wideCorners(SubdivisionLevel const& level) {
  auto faces = std::vector<int>(level.sideCount());
  for (auto f = std::size_t{0}; f < level.faceCount(); ++f) {
    for (auto const side : level.faceSides(f)) {
      ++faces[side];
    }
  }
  auto wide = std::vector<std::pair<std::size_t, std::size_t>>();
  auto corner = std::size_t{0};
  for (auto f = std::size_t{0}; f < level.faceCount(); ++f) {
    for (auto const side : level.faceSides(f)) {
      if (faces[side] > 1) {
        wide.emplace_back(corner, side);
      }
      ++corner;
    }
  }
  return wide;
}

// A side of one face closes in on its limit; the limits and the other sides' normals stay put.
void checkStaysPut(Cage const& base, SubdivisionTags const& tags, std::string const& what) {
  auto const cage = Cage{perturbed(base.points, kPerturbation, 7), base.faces};
  auto level = levelOf(cage, tags);
  check(level.has_value(), what + ": the cage builds");
  if (!level) {
    return;
  }
  auto points = cage.points;
  auto const firstLimit = level->limit(points, 3);
  auto const firstNormals = level->limitNormals(points);
  auto const wide = wideCorners(*level);
  // Corner c of the cage is face c of level 1 and, at each level after it, child 0 of its face.
  auto stride = std::size_t{1};
  for (auto step = 1; step <= kRefinements; ++step) {
    check(advance(level, points), what + ": refinement " + std::to_string(step) + " builds");
    if (!level) {
      return;
    }
    auto const limit = level->limit(points, 3);
    check(near(std::span(limit).first(firstLimit.size()), firstLimit, kDriftTolerance),
          what + ": limits after refinement " + std::to_string(step));
    auto const normals = level->limitNormals(points);
    auto same = !wide.empty();
    for (auto const& [corner, side] : wide) {
      same = same && near(normals[level->faceSides(corner * stride)[0]], firstNormals[side], kDriftTolerance);
    }
    check(same, what + ": normals after refinement " + std::to_string(step));
    stride *= 4;
  }
}

void checkExtraordinary() {
  checkStaysPut(cube(), {}, "cube");
  checkStaysPut(prism(5), {}, "pentagonal prism");
  checkStaysPut(doublePyramid(7), {}, "heptagonal double pyramid");
}

void checkCreasesStayPut() {
  auto rim = Edges();
  for (auto i = 0; i < 7; ++i) {
    rim.push_back({i, (i + 1) % 7});
  }
  checkStaysPut(doublePyramid(7), creased(rim, kInfinite), "double pyramid creased round its rim");
  // Through both poles, the crease leaves sides of 3 and of 4 faces.
  auto const poles = Edges{{0, 7}, {7, 3}, {3, 8}, {8, 0}};
  checkStaysPut(doublePyramid(7), creased(poles, kInfinite), "double pyramid creased through its poles");
  auto open = SubdivisionTags();
  open.interpolateBoundary = true;
  checkStaysPut(fan(3), open, "open fan");
}

std::vector<Real> mean(std::span<Real const> a, std::span<Real const> b) {
  auto values = std::vector<Real>();
  std::ranges::transform(a, b, std::back_inserter(values), [](Real x, Real y) { return (x + y) / 2; });
  return values;
}

// The halves of the cube's edges on its next level, whose first 8 vertices are the corners and next 12 the edge points.
Edges cubeEdgeHalves(Faces const& faces) {
  auto halves = Edges();
  for (auto const& [a, b] : edgesOf(faces)) {
    if (a < 8 && b >= 8 && b < 20) {
      halves.push_back({a, b});
    }
  }
  return halves;
}

void checkFractionalSharpness() {
  auto const cage = cube();
  auto const edges = edgesOf(cage.faces);
  auto const smooth = levelOf(cage);
  auto const sharp = levelOf(cage, creased(edges, kInfinite));
  auto const half = levelOf(cage, creased(edges, Real{0.5}));
  auto const one = levelOf(cage, creased(edges, Real{1}));
  auto const more = levelOf(cage, creased(edges, Real{1.5}));
  auto const next = more ? more->refined() : std::nullopt;
  check(smooth && sharp && half && one && next, "fractional sharpness: the cages build");
  if (!smooth || !sharp || !half || !one || !next) {
    return;
  }
  auto const soft = smooth->refineVertex(cage.points, 3);
  auto const hard = sharp->refineVertex(cage.points, 3);
  check(near(half->refineVertex(cage.points, 3), mean(soft, hard), kTolerance),
        "cube at 0.5: the mean of the smooth and the creased step");
  check(near(one->refineVertex(cage.points, 3), hard, kTolerance), "cube at 1: the creased step");
  auto const first = more->refineVertex(cage.points, 3);
  check(near(first, hard, kTolerance), "cube at 1.5: the first step is the creased one");
  auto const faces = facesOf(*next);
  auto const smoothNext = levelOf(26, faces);
  auto const sharpNext = levelOf(26, faces, creased(cubeEdgeHalves(faces), kInfinite));
  check(smoothNext && sharpNext, "cube at 1.5: the next level's cages build");
  if (!smoothNext || !sharpNext) {
    return;
  }
  auto const second = mean(smoothNext->refineVertex(first, 3), sharpNext->refineVertex(first, 3));
  check(near(next->refineVertex(first, 3), second, kTolerance), "cube at 1.5: the second step is that mean");
}

void checkVertexPoint(SubdivisionTags const& tags, GMANVector const& expected, std::string const& what) {
  auto const cage = cube();
  auto const level = levelOf(cage, tags);
  check(level && near(vectorAt(level->refineVertex(cage.points, 3), 0), expected, kTolerance), what);
}

// Vertex 0 of the cube and its neighbours along y and x, vertices 2 and 4.
void checkBlends() {
  auto const points = cube().points;
  auto const corner = vectorAt(points, 0);
  auto const ends = vectorAt(points, 2) + vectorAt(points, 4);
  auto const smooth = GMANVector(Real{-5} / 9, Real{-5} / 9, Real{-5} / 9);
  checkVertexPoint(cornered(0, Real{0.5}), (corner + smooth) * Real{0.5}, "a corner at 0.5 blends halfway");
  auto steep = creased({{0, 2}, {0, 4}}, Real{9});
  steep.creases.push_back({{0, 1}, Real{0.5}});
  checkVertexPoint(steep, corner * Real{0.5} + (corner * Real{6} + ends) * (Real{1} / 16),
                   "edges of 0.5, 9 and 9 blend a corner and a crease");
  auto spent = creased({{0, 2}, {0, 4}}, Real{1});
  spent.creases.push_back({{0, 1}, Real{0.5}});
  checkVertexPoint(spent, corner * (Real{5} / 6) + smooth * (Real{1} / 6),
                   "edges of 0.5, 1 and 1 weigh the corner by 5/6");
}

void checkLeftoverSharpness() {
  auto const cage = Cage{perturbed(prism(5).points, kPerturbation, 9), prism(5).faces};
  auto const edges = Edges{{0, 1}, {1, 2}, {0, 5}};
  auto const soft = levelOf(cage, creased(edges, Real{0.5}));
  auto const hard = levelOf(cage, creased(edges, kInfinite));
  check(soft && hard, "leftover sharpness: the cages build");
  if (!soft || !hard) {
    return;
  }
  check(near(soft->limit(cage.points, 3), hard->limit(cage.points, 3), kTolerance),
        "leftover sharpness: the limits of an infinite crease");
  auto const softNormals = soft->limitNormals(cage.points);
  auto const hardNormals = hard->limitNormals(cage.points);
  auto same = true;
  for (auto f = std::size_t{0}; f < cage.faces.size(); ++f) {
    for (auto const v : cage.faces[f]) {
      same = same && sameNormal(normalAt(*soft, softNormals, f, v), normalAt(*hard, hardNormals, f, v), kTolerance);
    }
  }
  check(same, "leftover sharpness: the normals of an infinite crease");
}

// The point turned by a about x and then by b about z.
std::array<Real, 3> turnedPoint(std::array<Real, 3> const& p, Real a, Real b) {
  auto const y = p[1] * std::cos(a) - p[2] * std::sin(a);
  auto const z = p[1] * std::sin(a) + p[2] * std::cos(a);
  return {p[0] * std::cos(b) - y * std::sin(b), p[0] * std::sin(b) + y * std::cos(b), z};
}

// A 3 by 2 by 1.7 box whose top an edge splits between the middles of two opposite sides, vertices 8 and 9.
Cage cutBox(Real a, Real b) {
  auto points = std::vector<std::array<Real, 3>>();
  for (auto const z : {Real{0}, Real{1.7}}) {
    for (auto const& [x, y] : {std::pair{0, 0}, std::pair{3, 0}, std::pair{3, 2}, std::pair{0, 2}}) {
      points.push_back({static_cast<Real>(x), static_cast<Real>(y), z});
    }
  }
  points.push_back({Real{1.5}, Real{0}, Real{1.7}});
  points.push_back({Real{1.5}, Real{2}, Real{1.7}});
  for (auto& point : points) {
    point = turnedPoint(point, a, b);
  }
  return {flatten(points),
          {{3, 2, 1, 0}, {0, 1, 5, 8, 4}, {1, 2, 6, 5}, {2, 3, 7, 9, 6}, {3, 0, 4, 7}, {4, 8, 9, 7}, {8, 5, 6, 9}}};
}

void checkCutBox(Real a, Real b) {
  auto const cage = cutBox(a, b);
  auto hard = edgesOf(cage.faces);
  std::erase(hard, std::array{8, 9});
  auto level = levelOf(cage, creased(hard, kInfinite));
  check(level.has_value(), "cut box: the cage builds");
  auto points = cage.points;
  for (auto step = 0; level && step <= 2; ++step) {
    check(flatSides(*level, points, kDriftTolerance),
          "cut box level " + std::to_string(step) + ": each side's normal is its face's");
    advance(level, points);
  }
}

// An L of height 1 with its cap (0, 0), (3, 0), (3, 2), (2, 2), (2, 3), (0, 3), whose vertex 3 is a reflex corner.
void checkExtrudedL() {
  auto points = std::vector<std::array<Real, 3>>();
  for (auto const z : {Real{0}, Real{1}}) {
    for (auto const& [x, y] :
         {std::pair{0, 0}, std::pair{3, 0}, std::pair{3, 2}, std::pair{2, 2}, std::pair{2, 3}, std::pair{0, 3}}) {
      points.push_back({static_cast<Real>(x), static_cast<Real>(y), z});
    }
  }
  auto faces = Faces{{5, 4, 3, 2, 1, 0}, {6, 7, 8, 9, 10, 11}};
  for (auto i = 0; i < 6; ++i) {
    auto const next = (i + 1) % 6;
    faces.push_back({i, next, 6 + next, 6 + i});
  }
  auto const cage = Cage{flatten(points), faces};
  auto const level = levelOf(cage, creased(edgesOf(faces), kInfinite));
  check(level.has_value(), "extruded L: the cage builds");
  if (!level) {
    return;
  }
  auto const normals = level->limitNormals(cage.points);
  check(near(normalAt(*level, normals, 0, 3), GMANVector(0, 0, -1), kTolerance), "extruded L: reflex corner below");
  check(near(normalAt(*level, normals, 1, 9), GMANVector(0, 0, 1), kTolerance), "extruded L: reflex corner above");
}

void checkHole() {
  auto const cage = Cage{perturbed(cube().points, kPerturbation, 5), cube().faces};
  auto tags = SubdivisionTags();
  tags.holes = {2};
  auto const holed = levelOf(cage, tags);
  auto const whole = levelOf(cage);
  auto const next = holed ? holed->refined() : std::nullopt;
  auto const after = next ? next->refined() : std::nullopt;
  check(whole && after, "hole: the cages build");
  if (!whole || !after) {
    return;
  }
  check(near(holed->refineVertex(cage.points, 3), whole->refineVertex(cage.points, 3), kTolerance),
        "hole: the step is as it was");
  check(near(holed->limit(cage.points, 3), whole->limit(cage.points, 3), kTolerance),
        "hole: the limits are as they were");
  auto drawn = true;
  // The children of the cube's face f are faces 4f to 4f + 3 and theirs 16f to 16f + 15.
  for (auto f = std::size_t{0}; f < holed->faceCount(); ++f) {
    drawn = drawn && holed->isDrawn(f) == (f != 2);
  }
  for (auto f = std::size_t{0}; f < next->faceCount(); ++f) {
    drawn = drawn && next->isDrawn(f) == (f / 4 != 2);
  }
  for (auto f = std::size_t{0}; f < after->faceCount(); ++f) {
    drawn = drawn && after->isDrawn(f) == (f / 16 != 2);
  }
  check(drawn, "hole: the hole and its children alone are not drawn");
}

void checkTwoCubes() {
  auto points = cube().points;
  for (auto v = std::size_t{1}; v < 8; ++v) {
    for (auto axis = std::size_t{0}; axis < 3; ++axis) {
      points.push_back(cube().points[3 * v + axis] + 2);
    }
  }
  auto const cage = Cage{perturbed(points, kPerturbation, 13), twinCubes()};
  auto const level = levelOf(cage);
  check(level.has_value(), "two cubes on one vertex: the cage builds");
  if (!level) {
    return;
  }
  auto const shared = vectorAt(cage.points, 7);
  check(near(vectorAt(level->limit(cage.points, 3), 7), shared, kTolerance), "two cubes: the vertex's limit stays put");
  check(near(vectorAt(level->refineVertex(cage.points, 3), 7), shared, kTolerance),
        "two cubes: the vertex's step stays put");
  check(sidesPerVertex(*level)[7] == 2, "two cubes: the vertex has two sides");
}

// Three strips of two quads on the line 0 1 2.
Cage strips() {
  auto points = std::vector<std::array<Real, 3>>{{-1, 0, 0}, {0, 0, 0}, {1, 0, 0}};
  auto faces = Faces();
  for (auto i = 0; i < 3; ++i) {
    auto const angle = 2 * std::numbers::pi_v<Real> * static_cast<Real>(i) / 3;
    auto const b = static_cast<int>(points.size());
    for (auto const x : {Real{-1}, Real{0}, Real{1}}) {
      points.push_back({x, std::cos(angle), std::sin(angle)});
    }
    faces.push_back({0, 1, b + 1, b});
    faces.push_back({1, 2, b + 2, b + 1});
  }
  return {perturbed(flatten(points), kPerturbation, 17), faces};
}

void checkStrips() {
  auto const cage = strips();
  auto const level = levelOf(cage);
  check(level.has_value(), "three strips on a line: the cage builds");
  if (!level) {
    return;
  }
  auto const middle = vectorAt(cage.points, 1);
  auto const ends = vectorAt(cage.points, 0) + vectorAt(cage.points, 2);
  check(near(vectorAt(level->limit(cage.points, 3), 1), (middle * Real{4} + ends) * (Real{1} / 6), kTolerance),
        "three strips: the middle's limit is on the crease curve");
  check(near(vectorAt(level->refineVertex(cage.points, 3), 1), (middle * Real{6} + ends) * (Real{1} / 8), kTolerance),
        "three strips: the middle takes the crease step");
  check(sidesPerVertex(*level)[1] == 3, "three strips: the middle has three sides");
}

void checkOtherIrregular() {
  auto reversed = cube();
  std::ranges::reverse(reversed.faces[0]);
  auto const alike = levelOf(reversed);
  check(alike.has_value(), "a cube with a face reversed builds");
  if (alike) {
    auto const sides = sidesPerVertex(*alike);
    for (auto v = 0; v < 8; ++v) {
      auto const onFace = std::ranges::find(reversed.faces[0], v) != reversed.faces[0].end();
      check(sides[static_cast<std::size_t>(v)] == (onFace ? 2 : 1),
            "a face reversed: vertex " + std::to_string(v) + " sides");
    }
  }
  auto const cones = levelOf(6, threeCones());
  check(cones.has_value(), "three cones on one rim build");
  if (cones) {
    auto const sides = sidesPerVertex(*cones);
    check(sides[0] == 3 && sides[1] == 3 && sides[2] == 3, "three cones: each rim vertex has three sides");
  }
}

std::vector<Real> stepOf(Cage const& cage, SubdivisionTags const& tags) {
  auto const level = levelOf(cage, tags);
  return level ? level->refineVertex(cage.points, 3) : std::vector<Real>();
}

void checkTags() {
  auto const cage = Cage{perturbed(cube().points, kPerturbation, 19), cube().faces};
  auto const plain = stepOf(cage, {});
  auto const creasedStep = stepOf(cage, creased({{0, 1}}, kInfinite));
  check(!near(creasedStep, plain, kTolerance), "tags: a crease moves the step");
  check(near(stepOf(cage, creased({{1, 0}}, kInfinite)), creasedStep, kTolerance), "tags: a crease named backwards");
  auto sharpFirst = creased({{0, 1}}, kInfinite);
  sharpFirst.creases.push_back({{1, 0}, Real{0.5}});
  auto sharpLast = creased({{1, 0}}, Real{0.5});
  sharpLast.creases.push_back({{0, 1}, kInfinite});
  check(near(stepOf(cage, sharpFirst), creasedStep, kTolerance), "tags: the sharper crease wins, named first");
  check(near(stepOf(cage, sharpLast), creasedStep, kTolerance), "tags: the sharper crease wins, named last");
  auto const pointed = stepOf(cage, cornered(0, kInfinite));
  auto doubled = cornered(0, kInfinite);
  doubled.corners.push_back({0, Real{0.5}});
  auto reversed = cornered(0, Real{0.5});
  reversed.corners.push_back({0, kInfinite});
  check(!near(pointed, plain, kTolerance), "tags: a corner moves the step");
  check(near(stepOf(cage, doubled), pointed, kTolerance) && near(stepOf(cage, reversed), pointed, kTolerance),
        "tags: the sharper corner wins");
  check(near(stepOf(cage, creased({{0, 7}, {3, 3}}, kInfinite)), plain, kTolerance), "tags: a pair with no edge");
  auto none = creased({{0, 1}}, Real{0});
  none.creases.push_back({{0, 2}, Real{-1}});
  none.corners.push_back({0, Real{-1}});
  check(near(stepOf(cage, none), plain, kTolerance), "tags: sharpness of zero or less is smooth");
}

// An edge point of refineVarying is the mean of its edge's ends, whatever the count of faces on the edge.
void checkVaryingEdges() {
  auto const cage = strips();
  auto const level = levelOf(cage);
  auto const next = level ? level->refined() : std::nullopt;
  check(next.has_value(), "varying on three strips: the cage builds");
  if (!next) {
    return;
  }
  auto values = std::vector<Real>();
  for (auto v = std::size_t{0}; v < level->vertexCount(); ++v) {
    values.push_back(static_cast<Real>(v * v));
  }
  auto const result = level->refineVarying(values, 1);
  auto means = true;
  for (auto f = std::size_t{0}; f < cage.faces.size(); ++f) {
    for (auto k = std::size_t{0}; k < 4; ++k) {
      auto const a = values[static_cast<std::size_t>(cage.faces[f][k])];
      auto const b = values[static_cast<std::size_t>(cage.faces[f][(k + 1) % 4])];
      auto const at = static_cast<std::size_t>(next->face(4 * f + k)[1]);
      means = means && std::abs(result[at] - (a + b) / 2) <= kTolerance;
    }
  }
  check(means, "varying on three strips: edge means");
}

// One step of refineFaceVarying against the rule written out, with a different value at each corner.
void checkFaceVaryingStep(Cage const& cage, std::string const& what) {
  auto const level = levelOf(cage);
  auto const next = level ? level->refined() : std::nullopt;
  check(next.has_value(), what + ": the cage builds");
  if (!next) {
    return;
  }
  auto const count = indicesOf(cage.faces).size();
  check(level->cornerCount() == count && next->cornerCount() == 4 * count, what + ": corner counts");
  auto const values = perturbed(std::vector<Real>(count), Real{1}, 23);
  auto const result = level->refineFaceVarying(values, 1);
  check(result.size() == 4 * count, what + ": a value per corner of the next level");
  if (result.size() != 4 * count) {
    return;
  }
  auto first = std::size_t{0};
  for (auto f = std::size_t{0}; f < cage.faces.size(); ++f) {
    auto const size = cage.faces[f].size();
    auto const face = what + ": face " + std::to_string(f);
    check(level->firstCorner(f) == first, face + " first corner");
    auto const own = std::span(values).subspan(first, size);
    auto const mean = std::reduce(own.begin(), own.end()) / static_cast<Real>(size);
    for (auto k = std::size_t{0}; k < size; ++k) {
      auto const after = (own[k] + own[(k + 1) % size]) / 2;
      auto const before = (own[k] + own[(k + size - 1) % size]) / 2;
      auto const expected = std::array{own[k], after, mean, before};
      auto const child = std::span(result).subspan(4 * (first + k), 4);
      check(near(child, expected, kTolerance), face + " child " + std::to_string(k));
    }
    first += size;
  }
}

void checkFaceVaryingSteps() {
  checkFaceVaryingStep(cube(), "facevarying cube");
  checkFaceVaryingStep(prism(5), "facevarying pentagonal prism");
  checkFaceVaryingStep(doublePyramid(7), "facevarying heptagonal double pyramid");
  checkFaceVaryingStep(strips(), "facevarying three strips");
}

// The value of each corner's vertex, in corner order.
std::vector<Real> atCorners(SubdivisionLevel const& level, std::span<Real const> values) {
  auto result = std::vector<Real>();
  for (auto f = std::size_t{0}; f < level.faceCount(); ++f) {
    for (auto const v : level.face(f)) {
      result.push_back(values[static_cast<std::size_t>(v)]);
    }
  }
  return result;
}

void checkSeamless(Cage const& cage, std::string const& what) {
  auto level = levelOf(cage);
  check(level.has_value(), what + ": the cage builds");
  if (!level) {
    return;
  }
  auto atVertices = perturbed(std::vector<Real>(level->vertexCount()), Real{1}, 29);
  auto values = atCorners(*level, atVertices);
  for (auto step = 1; level && step <= kRefinements; ++step) {
    atVertices = level->refineVarying(atVertices, 1);
    values = level->refineFaceVarying(values, 1);
    level = level->refined();
    check(level && near(values, atCorners(*level, atVertices), kTolerance),
          what + ": no seam at step " + std::to_string(step));
  }
}

void checkSeamlessCages() {
  checkSeamless(cube(), "seamless cube");
  checkSeamless(prism(5), "seamless pentagonal prism");
  checkSeamless(doublePyramid(7), "seamless heptagonal double pyramid");
  checkSeamless(strips(), "seamless three strips");
  checkSeamless(grid(4, 4), "seamless open grid");
}

void checkSeamOnSmoothCube() {
  auto level = levelOf(cube());
  check(level.has_value(), "smooth seam: the cage builds");
  if (!level) {
    return;
  }
  auto cornersPerCageFace = std::size_t{4};
  auto values = std::vector<Real>();
  for (auto c = std::size_t{0}; c < level->cornerCount(); ++c) {
    values.push_back(static_cast<Real>(c / cornersPerCageFace));
  }
  for (auto step = 1; level && step <= kRefinements; ++step) {
    values = level->refineFaceVarying(values, 1);
    level = level->refined();
    cornersPerCageFace *= 4;
    auto const what = "smooth seam step " + std::to_string(step) + ":";
    auto kept = level && values.size() == level->cornerCount();
    for (auto c = std::size_t{0}; kept && c < values.size(); ++c) {
      auto const cageFace = static_cast<Real>(c / cornersPerCageFace);
      kept = std::abs(values[c] - cageFace) <= kTolerance;
    }
    check(kept, what + " each corner holds its cage face's number");
    check(level && std::ranges::count(sidesPerVertex(*level), 1) == std::ssize(sidesPerVertex(*level)),
          what + " one side per vertex");
  }
}

// The st of point p under the affine map of cage face f, whose offset keeps it apart from the other faces' maps.
std::array<Real, 2> faceMap(std::size_t f, GMANVector const& p) {
  auto const maps = perturbed(std::vector<Real>(kCubeFaces * kMapCoefficients), Real{0.25}, 31);
  auto const rows = std::span(maps).subspan(kMapCoefficients * f, kMapCoefficients);
  auto const offset = 2 * static_cast<Real>(f);
  return {offset + rows[0] * p.getX() + rows[1] * p.getY() + rows[2] * p.getZ(),
          offset + rows[3] * p.getX() + rows[4] * p.getY() + rows[5] * p.getZ()};
}

// With every edge an infinite crease, points and values take the same blend of a cage face's corners.
void checkExactMap(Cage const& cage, std::string const& what) {
  auto level = levelOf(cage, creased(edgesOf(cage.faces), kInfinite));
  check(level.has_value(), what + ": the cage builds");
  if (!level) {
    return;
  }
  auto values = std::vector<Real>();
  for (auto f = std::size_t{0}; f < cage.faces.size(); ++f) {
    for (auto const v : cage.faces[f]) {
      auto const st = faceMap(f, vectorAt(cage.points, static_cast<std::size_t>(v)));
      values.insert(values.end(), st.begin(), st.end());
    }
  }
  auto points = cage.points;
  auto facesPerCageFace = std::size_t{1};
  for (auto step = 1; step <= kRefinements; ++step) {
    values = level->refineFaceVarying(values, 2);
    check(advance(level, points), what + ": refinement " + std::to_string(step) + " builds");
    if (!level || values.size() != 2 * level->cornerCount()) {
      check(false, what + ": two Reals per corner at step " + std::to_string(step));
      return;
    }
    facesPerCageFace *= 4;
    auto const limit = level->limit(points, 3);
    auto mapped = true;
    for (auto f = std::size_t{0}; f < level->faceCount(); ++f) {
      auto const face = level->face(f);
      for (auto k = std::size_t{0}; k < face.size(); ++k) {
        auto const st = faceMap(f / facesPerCageFace, vectorAt(limit, static_cast<std::size_t>(face[k])));
        auto const value = std::span(values).subspan(2 * (level->firstCorner(f) + k), 2);
        mapped = mapped && near(value, st, kTolerance);
      }
    }
    check(mapped, what + ": the map of the limit at step " + std::to_string(step));
  }
}

void checkExactMaps() {
  checkExactMap(cube(), "exact map");
  checkExactMap({perturbed(cube().points, kPerturbation, 37), cube().faces}, "exact map of a perturbed cube");
}

// Tags shape points alone and a face that is not drawn refines as one that is.
void checkFaceVaryingTags() {
  auto tags = creased({{0, 1}}, Real{0.5});
  tags.corners.push_back({2, kInfinite});
  tags.holes = {3};
  auto const tagged = levelOf(cube(), tags);
  auto const plain = levelOf(cube());
  check(tagged && plain, "facevarying tags: the cages build");
  if (!tagged || !plain) {
    return;
  }
  auto const values = perturbed(std::vector<Real>(plain->cornerCount()), Real{1}, 41);
  check(near(tagged->refineFaceVarying(values, 1), plain->refineFaceVarying(values, 1), kTolerance),
        "facevarying tags: a crease, a corner and a hole leave the values");
  auto const open = levelOf(grid(4, 4));
  check(open && drawnCount(*open) == 1, "facevarying open grid: one face is drawn");
  checkFaceVaryingStep(grid(4, 4), "facevarying open grid");
}

std::vector<Real> channelOf(std::span<Real const> values, std::size_t channel, std::size_t width) {
  auto result = std::vector<Real>();
  for (auto i = channel; i < values.size(); i += width) {
    result.push_back(values[i]);
  }
  return result;
}

void checkFaceVaryingWidth(std::size_t width) {
  auto const what = "facevarying width " + std::to_string(width) + ":";
  auto const level = levelOf(prism(5));
  check(level.has_value(), what + " the cage builds");
  if (!level) {
    return;
  }
  auto const values = perturbed(std::vector<Real>(width * level->cornerCount()), Real{1}, 43);
  auto const result = level->refineFaceVarying(values, width);
  for (auto channel = std::size_t{0}; channel < width; ++channel) {
    auto const alone = level->refineFaceVarying(channelOf(values, channel, width), 1);
    check(near(channelOf(result, channel, width), alone, kTolerance), what + " Real " + std::to_string(channel));
  }
}

// A crease that ends at a vertex leaves the vertex to the smooth rule.
void checkDart() {
  auto const smooth = GMANVector(Real{-5} / 9, Real{-5} / 9, Real{-5} / 9);
  checkVertexPoint(creased({{0, 1}}, kInfinite), smooth, "one sharp edge leaves a vertex smooth");
}

void checkSharpCorner() {
  auto const cage = cube();
  auto level = levelOf(cage, cornered(0, kInfinite));
  check(level.has_value(), "sharp corner: the cage builds");
  if (!level) {
    return;
  }
  auto const corner = vectorAt(cage.points, 0);
  auto const normals = level->limitNormals(cage.points);
  check(near(normalAt(*level, normals, 0, 0), gman::normalized(corner), kTolerance),
        "sharp corner: the normal runs along the diagonal");
  auto points = cage.points;
  for (auto step = 0; level && step < kRefinements; ++step) {
    advance(level, points);
  }
  check(near(vectorAt(points, 0), corner, kTolerance), "sharp corner: it stays put at every level");
}

// A prism on a pentagon takes a refinement before its limit.
void checkLeftoverCorner() {
  auto const cage = prism(5);
  auto const level = levelOf(cage, cornered(0, Real{0.5}));
  check(level && near(vectorAt(level->limit(cage.points, 3), 0), vectorAt(cage.points, 0), kTolerance),
        "leftover sharpness: a corner stays in the limit");
}

// A boundary edge has one face, so every face of these cages is drawn.
void checkDrawnWithoutBoundary() {
  auto reversed = cube();
  std::ranges::reverse(reversed.faces[0]);
  auto const alike = levelOf(reversed);
  check(alike && drawnCount(*alike) == reversed.faces.size(), "an edge of two alike faces is no boundary");
  auto const cones = levelOf(6, threeCones());
  check(cones && drawnCount(*cones) == threeCones().size(), "an edge of three faces is no boundary");
}

// A cube and two quads that share its vertex 0, where a closed side and an open one meet.
Cage cubeAndFan() {
  auto faces = cube().faces;
  faces.push_back({0, 8, 9, 10});
  faces.push_back({0, 10, 11, 12});
  return {perturbed(std::vector<Real>(3 * 13), kPerturbation, 3), faces};
}

// Two sharp edges make a crease only where every side runs from one to the other.
void checkRingBesideFan() {
  auto const cage = cubeAndFan();
  auto const level = levelOf(cage);
  check(level && near(vectorAt(level->refineVertex(cage.points, 3), 0), vectorAt(cage.points, 0), kTolerance),
        "a ring beside an open fan: their vertex stays put");
}

void checkBrokenTags() {
  auto const faces = cube().faces;
  auto const refused = [&faces](SubdivisionTags const& tags, std::string const& what) {
    check(!levelOf(8, faces, tags).has_value(), "refused: " + what);
  };
  refused(creased({{0, 8}}, Real{1}), "a crease past the vertices");
  refused(creased({{-1, 0}}, Real{1}), "a crease before the vertices");
  refused(cornered(8, Real{1}), "a corner past the vertices");
  refused(cornered(-1, Real{1}), "a negative corner");
  for (auto const face : {6, -1}) {
    auto tags = SubdivisionTags();
    tags.holes = {face};
    refused(tags, "a hole in face " + std::to_string(face));
  }
}

// A level's edge, by the ends of the first half edge on it.
struct LevelEdge {
  int start;
  int end;
  bool drawn;
};

// The edges of a level by the vertex refined() gives each.
std::map<int, LevelEdge> edgesByPoint(SubdivisionLevel const& level, SubdivisionLevel const& next) {
  auto edges = std::map<int, LevelEdge>();
  auto child = std::size_t{0};
  for (auto f = std::size_t{0}; f < level.faceCount(); ++f) {
    auto const face = level.face(f);
    for (auto k = std::size_t{0}; k < face.size(); ++k) {
      auto const point = next.face(child++)[1];
      auto& edge = edges.try_emplace(point, LevelEdge{face[k], face[(k + 1) % face.size()], false}).first->second;
      edge.drawn = edge.drawn || level.isDrawn(f);
    }
  }
  return edges;
}

// The limit points of the next level's vertices once every finite crease has ended. finite says that every tag of the
// cage is finite, and otherwise each is infinite.
std::vector<Real> endedLimit(SubdivisionLevel const& next, std::span<Real const> points, bool finite) {
  if (!finite) {
    return next.limit(points, 3);
  }
  auto const bare = levelOf(next.vertexCount(), facesOf(next));
  return bare ? bare->limit(points, 3) : std::vector<Real>(points.size());
}

void checkArcsOfLevel(SubdivisionLevel const& level, SubdivisionLevel const& next, std::span<Real const> points,
                      bool finite, std::string const& what) {
  auto const arcs = level.drawnArcs(points);
  auto const ends = level.limit(points, 3);
  auto const middles = endedLimit(next, level.refineVertex(points, 3), finite);
  auto count = std::size_t{0};
  auto endsMatch = true;
  auto middlesMatch = true;
  for (auto const& [point, edge] : edgesByPoint(level, next)) {
    if (!edge.drawn) {
      continue;
    }
    if (count < arcs.size()) {
      auto const& arc = arcs[count];
      endsMatch = endsMatch && near(arc.start, vectorAt(ends, static_cast<std::size_t>(edge.start)), kTolerance) &&
                  near(arc.end, vectorAt(ends, static_cast<std::size_t>(edge.end)), kTolerance);
      middlesMatch = middlesMatch && near(arc.middle, vectorAt(middles, static_cast<std::size_t>(point)), kTolerance);
    }
    ++count;
  }
  check(arcs.size() == count, what + ": an arc for each edge of a drawn face");
  check(endsMatch, what + ": each arc ends at the limit points");
  check(middlesMatch, what + ": each arc's middle is on the surface");
}

struct ArcCage {
  std::string name;
  Cage cage;
  SubdivisionTags tags;
  bool finite = false;
};

void checkArcsOfCage(ArcCage const& arcCage) {
  auto level = levelOf(arcCage.cage, arcCage.tags);
  auto points = arcCage.cage.points;
  for (auto step = 0; level && step <= 2; ++step) {
    auto const what = arcCage.name + " level " + std::to_string(step);
    auto next = level->refined();
    check(next.has_value(), what + ": refines");
    if (!next) {
      return;
    }
    checkArcsOfLevel(*level, *next, points, arcCage.finite, what);
    points = level->refineVertex(points, 3);
    level = std::move(next);
  }
  check(level.has_value(), arcCage.name + ": the cage builds");
}

// A pentagonal prism with one wall cut into two triangles.
Cage splitWallPrism() {
  auto cage = prism(5);
  cage.faces[2] = {0, 1, 6};
  cage.faces.push_back({0, 6, 5});
  return {perturbed(cage.points, kPerturbation, 23), cage.faces};
}

void checkArcs() {
  auto const box = Cage{perturbed(cube().points, kPerturbation, 29), cube().faces};
  auto fading = cornered(6, Real{3});
  fading.creases = {{{0, 1}, Real{0.5}}, {{1, 3}, Real{3}}, {{3, 2}, Real{7}}};
  auto holes = SubdivisionTags();
  holes.holes = {0, 2};
  auto open = SubdivisionTags();
  open.interpolateBoundary = true;
  auto const cages = std::array{
      ArcCage{"arcs of a split wall prism", splitWallPrism(), {}},
      ArcCage{"arcs of a cube with fading tags", box, fading, true},
      ArcCage{"arcs of a cube with infinite creases", box, creased({{0, 1}, {1, 3}}, kInfinite)},
      ArcCage{"arcs of an open grid", grid(4, 4), {}},
      ArcCage{"arcs of three strips on a line", strips(), open},
      ArcCage{"arcs of a cube with two holes", box, holes},
  };
  for (auto const& arcCage : cages) {
    checkArcsOfCage(arcCage);
  }
  auto const holed = levelOf(box, holes);
  check(holed && holed->drawnArcs(box.points).size() == 11, "two holes side by side: their shared edge gives no arc");
}

} // namespace

int main() {
  checkCube();
  checkTranslatedCube();
  checkLattice();
  checkExtraordinary();
  checkNextLevel();
  checkWidths();
  checkVarying();
  checkVaryingEdges();
  checkFaceVaryingSteps();
  checkSeamlessCages();
  checkSeamOnSmoothCube();
  checkExactMaps();
  checkFaceVaryingTags();
  checkFaceVaryingWidth(kNormalWidth);
  checkFaceVaryingWidth(kWideWidth);
  checkCreasedCube();
  checkCreasedPrism();
  checkOpenGrid();
  checkInterpolatedBoundary();
  checkNotchedGrid();
  checkCreasesStayPut();
  checkFractionalSharpness();
  checkBlends();
  checkLeftoverSharpness();
  checkCutBox(Real{0.3}, Real{0.5});
  checkExtrudedL();
  checkHole();
  checkTwoCubes();
  checkStrips();
  checkOtherIrregular();
  checkTags();
  checkDart();
  checkSharpCorner();
  checkLeftoverCorner();
  checkDrawnWithoutBoundary();
  checkRingBesideFan();
  checkUnusedVertex();
  checkBackToBack();
  checkBrokenFaces();
  checkBrokenTags();
  checkArcs();
  return checkSummary("subdivision: all assertions passed");
}
