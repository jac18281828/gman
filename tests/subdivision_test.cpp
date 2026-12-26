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
 * Catmull-Clark step, its limit points and normals, and the cages it
 * refuses.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <optional>
#include <random>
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
using gman::SubdivisionLevel;
using Faces = std::vector<std::vector<int>>;

constexpr auto kTolerance = Real{1e-5};
constexpr auto kDriftTolerance = Real{1e-4};
constexpr auto kPerturbation = Real{0.15};
constexpr auto kRefinements = 3;
constexpr auto kShift = Real{1000};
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

std::optional<SubdivisionLevel> levelOf(std::size_t vertexCount, Faces const& faces) {
  return SubdivisionLevel::of(vertexCount, sizesOf(faces), indicesOf(faces));
}

std::optional<SubdivisionLevel> levelOf(Cage const& cage) { return levelOf(cage.points.size() / 3, cage.faces); }

GMANVector vectorAt(std::span<Real const> values, std::size_t i) { return GMANVector(values.data() + 3 * i); }

bool near(std::span<Real const> a, std::span<Real const> b, Real tolerance) {
  return std::ranges::equal(a, b, [tolerance](Real x, Real y) { return std::abs(x - y) <= tolerance; });
}

bool near(GMANVector const& a, GMANVector const& b, Real tolerance) { return gman::magnitude(a - b) <= tolerance; }

bool near(std::optional<GMANVector> const& a, std::optional<GMANVector> const& b, Real tolerance) {
  return a && b && near(*a, *b, tolerance);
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

void checkCubeLimit(Cage const& cage, Real shift, std::string const& what) {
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
    check(near(vectorAt(points, v), expected, kTolerance), what + ": corner " + std::to_string(v) + " limit");
    check(near(normals[v], gman::normalized(corner), kTolerance), what + ": corner " + std::to_string(v) + " normal");
  }
}

void checkCube() { checkCubeLimit(cube(), Real{0}, "cube"); }

void checkTranslatedCube() {
  auto cage = cube();
  for (auto& value : cage.points) {
    value += kShift;
  }
  checkCubeLimit(cage, kShift, "translated cube");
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

void checkStaysPut(Cage const& base, std::string const& what) {
  auto const cage = Cage{perturbed(base.points, kPerturbation, 7), base.faces};
  auto level = levelOf(cage);
  check(level.has_value(), what + ": the cage builds");
  if (!level) {
    return;
  }
  auto points = cage.points;
  auto const firstLimit = level->limit(points, 3);
  auto const firstNormals = level->limitNormals(points);
  for (auto step = 1; step <= kRefinements; ++step) {
    points = level->refineVertex(points, 3);
    level = level->refined();
    check(level.has_value(), what + ": refinement " + std::to_string(step) + " builds");
    if (!level) {
      return;
    }
    auto const limit = level->limit(points, 3);
    auto const normals = level->limitNormals(points);
    check(near(std::span(limit).first(firstLimit.size()), firstLimit, kDriftTolerance),
          what + ": limits after refinement " + std::to_string(step));
    for (auto v = std::size_t{0}; v < firstNormals.size(); ++v) {
      check(near(normals[v], firstNormals[v], kDriftTolerance),
            what + ": normal " + std::to_string(v) + " after refinement " + std::to_string(step));
    }
  }
}

void checkExtraordinary() {
  checkStaysPut(cube(), "cube");
  checkStaysPut(prism(5), "pentagonal prism");
  checkStaysPut(doublePyramid(7), "heptagonal double pyramid");
  checkStaysPut(doublePyramid(3), "triangular double pyramid");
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

void checkOutward(SubdivisionLevel const& next, std::span<Real const> points) {
  for (auto f = std::size_t{0}; f < next.faceCount(); ++f) {
    auto corners = std::vector<GMANPoint>();
    auto centre = GMANVector();
    for (auto const v : next.face(f)) {
      auto const at = vectorAt(points, static_cast<std::size_t>(v));
      corners.push_back(at);
      centre = centre + at;
    }
    check(gman::newellNormal(corners).dot(centre) > 0, "cube child " + std::to_string(f) + " winds outward");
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
  for (auto f = std::size_t{0}; f < next->faceCount(); ++f) {
    check(next->face(f).size() == 4, "next level face " + std::to_string(f) + " is a quad");
  }
  checkChildOrder(*next);
  auto const points = level->refineVertex(cage.points, 3);
  auto const vertex = GMANVector(Real{-5} / 9, Real{-5} / 9, Real{-5} / 9);
  check(near(vectorAt(points, 0), vertex, kTolerance), "cube vertex point");
  check(near(vectorAt(points, 8), GMANVector(Real{-0.75}, Real{-0.75}, Real{0}), kTolerance), "cube edge point");
  check(near(vectorAt(points, 20), GMANVector(Real{-1}, Real{0}, Real{0}), kTolerance), "cube face point");
  checkOutward(*next, points);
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
  check(normals[0].has_value() && !normals[8].has_value(), "unused vertex: no normal");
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

void checkBrokenCages() {
  check(levelOf(cube()).has_value(), "the cube builds");
  auto open = cube().faces;
  open.pop_back();
  checkRefused(8, open, "an open cage");
  auto finned = cube().faces;
  finned.push_back({0, 1, 8});
  checkRefused(9, finned, "an edge of three faces");
  auto alike = cube().faces;
  std::ranges::reverse(alike[0]);
  checkRefused(8, alike, "two neighbours that wind alike");
  checkRefused(15, twinCubes(), "two cubes that share one vertex");
  checkRefused(6, threeCones(), "three cones on one rim");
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

} // namespace

int main() {
  checkCube();
  checkTranslatedCube();
  checkLattice();
  checkExtraordinary();
  checkNextLevel();
  checkWidths();
  checkVarying();
  checkUnusedVertex();
  checkBackToBack();
  checkBrokenCages();
  checkBrokenFaces();
  return checkSummary("subdivision: all assertions passed");
}
