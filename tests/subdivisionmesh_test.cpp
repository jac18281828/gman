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
 * gman::subdivisionMesh: the surface of a 4 by 4 cage against the bicubic
 * B-spline patch of its points, a creased cube, each storage class of each
 * value, the points and values of a mesh with facevarying values, each tag,
 * the level the camera asks for and each request that gives no mesh.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmandictionary.h"
#include "gmanmatrix4.h"
#include "gmanpolygonmesh.h"
#include "gmanreal.h"
#include "gmansubdivisionmesh.h"
#include "gmantransform.h"
#include "gmanvector.h"
#include "gmanviewingsysteminputs.h"

namespace {

using gman::Real;

constexpr auto kTolerance = Real{1e-4};
constexpr auto kNear = Real{4};
constexpr auto kFar = Real{1000};
constexpr auto kSharp = 10.0f;
constexpr auto kQuadTriangles = std::size_t{2};
constexpr auto kCubeTriangles = std::size_t{48};
constexpr auto kGridSide = 4;
constexpr auto kGridFaces = 9;
constexpr auto kMiddleFace = std::size_t{4};
constexpr auto kMiddleFaceCorners = std::array{5, 6, 10, 9};
constexpr auto kQuadPoints = std::size_t{4};
// The sides of a cube refined once: 26 vertices, of which a crease splits each on an edge of the cage.
constexpr auto kSmoothCubeSides = std::size_t{26};
constexpr auto kCreasedCubeSides = std::size_t{54};

using Parameter = std::pair<std::string, std::vector<float>>;

struct Request {
  std::string scheme = "catmull-clark";
  std::vector<int> faceSizes;
  std::vector<int> faceVertices;
  std::vector<std::string> tags;
  std::vector<int> argumentCounts;
  std::vector<int> integers;
  std::vector<float> floats;
  std::vector<Parameter> parameters;
  std::optional<int> faceCount;
  std::optional<int> tagCount;
};

using Faces = std::vector<std::vector<int>>;

Request cage(Faces const& faces, std::vector<float> const& points) {
  auto request = Request();
  for (auto const& face : faces) {
    request.faceSizes.push_back(static_cast<int>(face.size()));
    request.faceVertices.insert(request.faceVertices.end(), face.begin(), face.end());
  }
  request.parameters.push_back({"P", points});
  return request;
}

void addTag(Request& request, std::string const& name, std::vector<int> const& integers,
            std::vector<float> const& floats) {
  request.tags.push_back(name);
  request.argumentCounts.push_back(static_cast<int>(integers.size()));
  request.argumentCounts.push_back(static_cast<int>(floats.size()));
  request.integers.insert(request.integers.end(), integers.begin(), integers.end());
  request.floats.insert(request.floats.end(), floats.begin(), floats.end());
}

gman::ViewingSystemInputs camera() {
  return {.projectionName = "perspective",
          .fov = Real{30},
          .fovDefaulted = false,
          .screenWindow = {Real{-1}, Real{1}, Real{-1}, Real{1}},
          .clipping = {},
          .xres = 200,
          .yres = 200};
}

std::optional<GMANPolygonMesh> meshOf(Request request, Real depth = kFar, GMANDictionary dictionary = {}) {
  auto tags = std::vector<RtToken>();
  for (auto const& tag : request.tags) {
    tags.push_back(tag.c_str());
  }
  auto names = std::vector<RtToken>();
  auto values = std::vector<RtPointer>();
  for (auto& [name, numbers] : request.parameters) {
    names.push_back(name.c_str());
    values.push_back(numbers.data());
  }
  auto const borrowed = gman::SubdivisionRequest{
      .scheme = request.scheme.c_str(),
      .faceCount = request.faceCount.value_or(static_cast<int>(request.faceSizes.size())),
      .faceSizes = request.faceSizes.data(),
      .faceVertices = request.faceVertices.data(),
      .tagCount = request.tagCount.value_or(static_cast<int>(request.tags.size())),
      .tags = tags.data(),
      .tagArgumentCounts = request.argumentCounts.data(),
      .tagIntegers = request.integers.data(),
      .tagFloats = request.floats.data(),
      .parameterCount = static_cast<int>(names.size()),
      .parameterNames = names.data(),
      .parameterValues = values.data(),
      .counts = nullptr,
  };
  auto placement = GMANOneMatrix(gman::trans<Real>(0, 0, depth));
  auto const toCamera = GMANTransform(placement);
  return gman::subdivisionMesh(borrowed, dictionary, camera(), toCamera);
}

GMANVector vectorAt(std::span<Real const> values, int i) { return GMANVector(values.data() + 3 * i); }

struct Triangle {
  std::array<int, 3> points;
  std::array<GMANVector, 3> positions;
};

std::vector<Triangle> trianglesOf(GMANPolygonMesh const& mesh) {
  auto triangles = std::vector<Triangle>();
  for (auto f = std::size_t{0}; f < mesh.faceCount(); ++f) {
    auto const loop = mesh.loop(f, 0);
    auto triangle = Triangle();
    for (auto k = std::size_t{0}; k < triangle.points.size(); ++k) {
      triangle.points[k] = loop[k];
      triangle.positions[k] = vectorAt(mesh.points(), loop[k]);
    }
    triangles.push_back(triangle);
  }
  return triangles;
}

bool allTriangles(GMANPolygonMesh const& mesh) {
  for (auto f = std::size_t{0}; f < mesh.faceCount(); ++f) {
    if (mesh.face(f).size() != 1 || mesh.face(f)[0] != 3) {
      return false;
    }
  }
  return true;
}

GMANVector faceNormalOf(Triangle const& triangle) {
  return (triangle.positions[1] - triangle.positions[0]).cross(triangle.positions[2] - triangle.positions[0]);
}

bool near(GMANVector const& a, GMANVector const& b) { return gman::magnitude(a - b) <= kTolerance; }

bool hasPoint(GMANPolygonMesh const& mesh, GMANVector const& position) {
  return std::ranges::any_of(trianglesOf(mesh), [&](Triangle const& triangle) {
    return std::ranges::any_of(triangle.positions, [&](GMANVector const& p) { return near(p, position); });
  });
}

bool sameTriangle(Triangle const& a, Triangle const& b) {
  return near(a.positions[0], b.positions[0]) && near(a.positions[1], b.positions[1]) &&
         near(a.positions[2], b.positions[2]);
}

bool sameMesh(GMANPolygonMesh const& a, GMANPolygonMesh const& b) {
  auto const first = trianglesOf(a);
  auto const second = trianglesOf(b);
  auto const normals = a.parameters().floats("N");
  auto const others = b.parameters().floats("N");
  return std::ranges::equal(first, second, sameTriangle) &&
         std::ranges::equal(normals, others, [](Real x, Real y) { return std::abs(x - y) <= kTolerance; });
}

// Points of a 4 by 4 grid at (i, j), raised by a saddle that no cubic B-spline draws as a plane.
std::vector<float> gridPoints() {
  auto points = std::vector<float>();
  for (auto j = 0; j < kGridSide; ++j) {
    for (auto i = 0; i < kGridSide; ++i) {
      auto const x = static_cast<float>(i);
      auto const y = static_cast<float>(j);
      points.insert(points.end(), {x, y, 0.2f * (x * x - y * y) + 0.1f * x * y * y});
    }
  }
  return points;
}

Faces gridFaces() {
  auto faces = Faces();
  for (auto j = 0; j + 1 < kGridSide; ++j) {
    for (auto i = 0; i + 1 < kGridSide; ++i) {
      auto const corner = j * kGridSide + i;
      faces.push_back({corner, corner + 1, corner + kGridSide + 1, corner + kGridSide});
    }
  }
  return faces;
}

Request grid() { return cage(gridFaces(), gridPoints()); }

std::vector<float> cubePoints() {
  return {-1, -1, -1, 1, -1, -1, 1, 1, -1, -1, 1, -1, -1, -1, 1, 1, -1, 1, 1, 1, 1, -1, 1, 1};
}

// Faces wound outward, in the order of kCubeNormals.
Faces cubeFaces() { return {{0, 3, 2, 1}, {4, 5, 6, 7}, {0, 1, 5, 4}, {3, 7, 6, 2}, {0, 4, 7, 3}, {1, 2, 6, 5}}; }

std::array<GMANVector, 6> const kCubeNormals = {GMANVector(0, 0, -1), GMANVector(0, 0, 1),  GMANVector(0, -1, 0),
                                                GMANVector(0, 1, 0),  GMANVector(-1, 0, 0), GMANVector(1, 0, 0)};

Request cube() { return cage(cubeFaces(), cubePoints()); }

void addCubeCreases(Request& request) {
  for (auto const& chain :
       std::vector<std::vector<int>>{{0, 1, 2, 3, 0}, {4, 5, 6, 7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}}) {
    addTag(request, "crease", chain, {kSharp});
  }
}

Request creasedCube() {
  auto request = cube();
  addCubeCreases(request);
  return request;
}

// The face of the cube that holds all three corners.
std::optional<std::size_t> cubeFaceOf(Triangle const& triangle) {
  for (auto f = std::size_t{0}; f < kCubeNormals.size(); ++f) {
    auto const onFace = std::ranges::all_of(
        triangle.positions, [&](GMANVector const& p) { return std::abs(p.dot(kCubeNormals[f]) - 1) <= kTolerance; });
    if (onFace) {
      return f;
    }
  }
  return std::nullopt;
}

std::size_t trianglesOnCubeFace(GMANPolygonMesh const& mesh, std::size_t face) {
  return static_cast<std::size_t>(
      std::ranges::count_if(trianglesOf(mesh), [&](Triangle const& t) { return cubeFaceOf(t) == face; }));
}

// The uniform cubic B-spline's weights and their derivatives at t.
std::array<double, 4> weights(double t) {
  return {(1 - t) * (1 - t) * (1 - t) / 6, (3 * t * t * t - 6 * t * t + 4) / 6,
          (-3 * t * t * t + 3 * t * t + 3 * t + 1) / 6, t * t * t / 6};
}

std::array<double, 4> slopes(double t) {
  return {-(1 - t) * (1 - t) / 2, (9 * t * t - 12 * t) / 6, (-9 * t * t + 6 * t + 3) / 6, t * t / 2};
}

double spline(std::span<float const> values, std::size_t width, std::size_t channel,
              std::array<double, 4> const& across, std::array<double, 4> const& up) {
  auto sum = 0.0;
  for (auto j = std::size_t{0}; j < kGridSide; ++j) {
    for (auto i = std::size_t{0}; i < kGridSide; ++i) {
      sum += across[i] * up[j] * values[(j * kGridSide + i) * width + channel];
    }
  }
  return sum;
}

GMANVector splinePoint(std::span<float const> points, double u, double v) {
  return GMANVector(static_cast<Real>(spline(points, 3, 0, weights(u), weights(v))),
                    static_cast<Real>(spline(points, 3, 1, weights(u), weights(v))),
                    static_cast<Real>(spline(points, 3, 2, weights(u), weights(v))));
}

GMANVector splineNormal(std::span<float const> points, double u, double v) {
  auto const along = [&](std::array<double, 4> const& across, std::array<double, 4> const& up) {
    return GMANVector(static_cast<Real>(spline(points, 3, 0, across, up)),
                      static_cast<Real>(spline(points, 3, 1, across, up)),
                      static_cast<Real>(spline(points, 3, 2, across, up)));
  };
  auto const normal = along(slopes(u), weights(v)).cross(along(weights(u), slopes(v)));
  return normal / gman::magnitude(normal);
}

// The linear blend of the values at the middle face's corners.
double bilinear(std::span<float const> values, std::size_t width, std::size_t channel, double u, double v) {
  auto const at = [&](int corner) { return static_cast<double>(values[corner * width + channel]); };
  auto const [lowLeft, lowRight, highRight, highLeft] = kMiddleFaceCorners;
  return (1 - v) * ((1 - u) * at(lowLeft) + u * at(lowRight)) + v * ((1 - u) * at(highLeft) + u * at(highRight));
}

// The grid's x and y are linear in its parameters, so a point's place gives them.
std::pair<double, double> parametersAt(GMANVector const& position) {
  return {position.getX() - 1.0, position.getY() - 1.0};
}

void checkGridSurface() {
  auto const mesh = meshOf(grid());
  check(mesh.has_value(), "grid: a mesh");
  if (!mesh) {
    return;
  }
  auto const points = gridPoints();
  auto const normals = mesh->parameters().floats("N");
  check(normals.size() == mesh->points().size(), "grid: a normal for each point");
  auto onPatch = true;
  auto normal = true;
  auto area = 0.0;
  for (auto const& triangle : trianglesOf(*mesh)) {
    for (auto k = std::size_t{0}; k < triangle.points.size(); ++k) {
      auto const& position = triangle.positions[k];
      auto const [u, v] = parametersAt(position);
      onPatch =
          onPatch && u > -0.001 && u < 1.001 && v > -0.001 && v < 1.001 && near(position, splinePoint(points, u, v));
      normal = normal && normals.size() > 0 && near(vectorAt(normals, triangle.points[k]), splineNormal(points, u, v));
    }
    area += faceNormalOf(triangle).getZ() / 2;
  }
  check(onPatch, "grid: each point is the B-spline patch's");
  check(normal, "grid: each normal is the B-spline patch's");
  check(std::abs(area - 1) < 1e-3, "grid: only the middle face is drawn, wound as its cage");
  check(allTriangles(*mesh), "grid: triangles alone");
}

void checkCreasedCube() {
  auto const mesh = meshOf(creasedCube());
  check(mesh.has_value(), "creased cube: a mesh");
  if (!mesh) {
    return;
  }
  check(mesh->faceCount() == kCubeTriangles, "creased cube: 48 triangles at level 1");
  auto const normals = mesh->parameters().floats("N");
  auto onCube = true;
  auto flat = true;
  auto outward = true;
  for (auto const& triangle : trianglesOf(*mesh)) {
    auto const face = cubeFaceOf(triangle);
    if (!face) {
      onCube = false;
      continue;
    }
    outward = outward && faceNormalOf(triangle).dot(kCubeNormals[*face]) > 0;
    for (auto const point : triangle.points) {
      flat = flat && normals.size() == mesh->points().size() && near(vectorAt(normals, point), kCubeNormals[*face]);
    }
    for (auto const& position : triangle.positions) {
      auto const largest = std::max({std::abs(position.getX()), std::abs(position.getY()), std::abs(position.getZ())});
      onCube = onCube && std::abs(largest - 1) <= kTolerance;
    }
  }
  check(onCube, "creased cube: each triangle lies on a face of the cube");
  check(flat, "creased cube: each corner's normal is its face's");
  check(outward, "creased cube: each triangle is wound as its face");
}

enum class Kind { vertex, varying, facevarying };

struct GridValue {
  std::string name;
  std::size_t width;
  Kind kind;
};

std::vector<float> gridValues(std::size_t width) {
  auto values = std::vector<float>();
  for (auto j = 0; j < kGridSide; ++j) {
    for (auto i = 0; i < kGridSide; ++i) {
      for (auto c = std::size_t{0}; c < width; ++c) {
        values.push_back(0.05f * static_cast<float>(i * i + j * j * j) + 0.1f * static_cast<float>(c));
      }
    }
  }
  return values;
}

std::string storageName(Kind kind) {
  if (kind == Kind::facevarying) {
    return "facevarying ";
  }
  return kind == Kind::vertex ? "vertex " : "varying ";
}

std::string declaration(GridValue const& value) {
  auto const storage = storageName(value.kind);
  if (value.width == 3) {
    return storage + "color " + value.name;
  }
  if (value.width == 2) {
    return storage + "float[2] " + value.name;
  }
  return storage + "float " + value.name;
}

bool follows(GMANPolygonMesh const& mesh, GridValue const& value) {
  auto const cageValues = gridValues(value.width);
  auto const refined = mesh.parameters().floats(value.name);
  if (refined.size() != mesh.points().size() / 3 * value.width) {
    return false;
  }
  for (auto const& triangle : trianglesOf(mesh)) {
    for (auto k = std::size_t{0}; k < triangle.points.size(); ++k) {
      auto const [u, v] = parametersAt(triangle.positions[k]);
      for (auto c = std::size_t{0}; c < value.width; ++c) {
        auto const expected = value.kind == Kind::vertex ? spline(cageValues, value.width, c, weights(u), weights(v))
                                                         : bilinear(cageValues, value.width, c, u, v);
        auto const at = static_cast<std::size_t>(triangle.points[k]) * value.width + c;
        if (std::abs(refined[at] - expected) > kTolerance) {
          return false;
        }
      }
    }
  }
  return true;
}

void checkPointValues() {
  auto const sets = std::vector<std::vector<GridValue>>{
      {{"Cs", 3, Kind::vertex},
       {"Os", 3, Kind::varying},
       {"s", 1, Kind::vertex},
       {"t", 1, Kind::varying},
       {"st", 2, Kind::vertex}},
      {{"Cs", 3, Kind::varying},
       {"Os", 3, Kind::vertex},
       {"s", 1, Kind::varying},
       {"t", 1, Kind::vertex},
       {"st", 2, Kind::varying}},
  };
  for (auto const& set : sets) {
    auto request = grid();
    for (auto const& value : set) {
      request.parameters.push_back({declaration(value), gridValues(value.width)});
    }
    auto const mesh = meshOf(request);
    check(mesh.has_value(), "values: a mesh");
    for (auto const& value : set) {
      check(mesh && follows(*mesh, value), "values: " + declaration(value) + " follows its class");
    }
  }
}

std::vector<float> faceColors(int faceCount = 6) {
  auto colors = std::vector<float>();
  for (auto f = 0; f < faceCount; ++f) {
    colors.insert(colors.end(), {0.1f * static_cast<float>(f), 0.5f, 1.0f - 0.1f * static_cast<float>(f)});
  }
  return colors;
}

void checkUniformColor() {
  auto request = creasedCube();
  request.parameters.push_back({"uniform color Cs", faceColors()});
  request.parameters.push_back({"uniform color Os", faceColors()});
  auto const mesh = meshOf(request);
  check(mesh.has_value(), "uniform: a mesh");
  if (!mesh) {
    return;
  }
  auto const colors = faceColors();
  for (auto const* const name : {"Cs", "Os"}) {
    auto const refined = mesh->parameters().floats(name);
    auto right =
        refined.size() == 3 * mesh->faceCount() && mesh->parameters().storageClass(name) == GMANTokenEntry::UNIFORM;
    auto const triangles = trianglesOf(*mesh);
    for (auto t = std::size_t{0}; right && t < triangles.size(); ++t) {
      auto const face = cubeFaceOf(triangles[t]);
      right = face && std::equal(refined.begin() + 3 * t, refined.begin() + 3 * t + 3, colors.begin() + 3 * *face);
    }
    check(right, std::string("uniform ") + name + ": each triangle takes its cage face's colour");
  }
}

void checkConstantColor() {
  auto request = cube();
  request.parameters.push_back({"constant color Cs", {0.25f, 0.5f, 0.75f}});
  request.parameters.push_back({"constant color Os", {1, 0.5f, 0}});
  auto const mesh = meshOf(request);
  check(mesh && mesh->parameters().storageClass("Cs") == GMANTokenEntry::CONSTANT &&
            std::ranges::equal(mesh->parameters().floats("Cs"), std::array{Real{0.25f}, Real{0.5f}, Real{0.75f}}),
        "constant Cs: as it is");
  check(mesh && mesh->parameters().storageClass("Os") == GMANTokenEntry::CONSTANT &&
            std::ranges::equal(mesh->parameters().floats("Os"), std::array{Real{1}, Real{0.5f}, Real{0}}),
        "constant Os: as it is");
}

void checkLeftOutValues() {
  auto const cases = std::vector<std::pair<std::string, Parameter>>{
      {"s", {"uniform float s", std::vector<float>(6, 1)}},
      {"t", {"constant float t", {1}}},
      {"Os", {"varying float Os", std::vector<float>(8, 1)}},
      {"Os", {"facevarying float Os", std::vector<float>(24, 1)}},
  };
  for (auto const& [name, parameter] : cases) {
    auto request = creasedCube();
    request.parameters.push_back(parameter);
    auto const mesh = meshOf(request);
    check(mesh && !mesh->parameters().storageClass(name), "left out: " + parameter.first);
  }
  auto request = creasedCube();
  request.parameters.push_back({"N", std::vector<float>(24, 1)});
  auto const mesh = meshOf(request);
  auto const plain = meshOf(creasedCube());
  check(mesh && plain && sameMesh(*mesh, *plain), "left out: the surface's own normals stand in place of \"N\"");
}

void checkInlinePoints() {
  auto request = creasedCube();
  request.parameters = {{"vertex point P", cubePoints()}};
  auto const mesh = meshOf(request);
  auto const plain = meshOf(creasedCube());
  check(mesh && plain && sameMesh(*mesh, *plain), "an inline \"vertex point P\" is \"P\"");
}

void checkRedeclaredName() {
  auto request = grid();
  request.parameters.push_back({"varying color Cs", gridValues(3)});
  auto scene = GMANDictionary();
  scene.addToken("Cs", GMANTokenEntry::UNIFORM, GMANTokenEntry::COLOR);
  auto const redeclared = meshOf(request, kFar, scene);
  auto const plain = meshOf(request);
  check(redeclared && plain && redeclared->parameters().storageClass("Cs") == plain->parameters().storageClass("Cs") &&
            std::ranges::equal(redeclared->parameters().floats("Cs"), plain->parameters().floats("Cs")),
        "a scene's Declare leaves the mesh's colour as it is");
}

void checkHole() {
  auto request = cube();
  addTag(request, "bogus", {2, 3}, {7});
  addTag(request, "hole", {0}, {});
  auto const holed = meshOf(request);
  auto const full = meshOf(cube());
  check(holed && full && full->faceCount() == kCubeTriangles && holed->faceCount() == kCubeTriangles - 8,
        "hole: the face's triangles go");
  if (!holed || !full) {
    return;
  }
  auto const before = trianglesOf(*full);
  auto const moved = std::ranges::any_of(trianglesOf(*holed), [&](Triangle const& triangle) {
    return std::ranges::none_of(before, [&](Triangle const& other) { return sameTriangle(triangle, other); });
  });
  check(!moved, "hole: the neighbours' points stay");

  auto creased = creasedCube();
  addTag(creased, "hole", {0}, {});
  auto const open = meshOf(creased);
  check(open && trianglesOnCubeFace(*open, 0) == 0 && trianglesOnCubeFace(*open, 1) == 8, "hole: face 0 alone");
}

void checkDroppedTags() {
  auto request = cube();
  addTag(request, "crease", {0, 1}, {kSharp, kSharp});
  addTag(request, "crease", {0}, {kSharp});
  addTag(request, "crease", {0, 8}, {kSharp});
  addTag(request, "hole", {6}, {});
  addTag(request, "hole", {0}, {1});
  addTag(request, "corner", {8}, {kSharp});
  addTag(request, "corner", {0, 1}, {kSharp, kSharp, kSharp});
  addTag(request, "nonsense", {0}, {kSharp});
  addTag(request, "crease", {4, 5}, {kSharp});
  auto alone = cube();
  addTag(alone, "crease", {4, 5}, {kSharp});
  auto const mesh = meshOf(request);
  auto const expected = meshOf(alone);
  check(mesh && expected && sameMesh(*mesh, *expected), "a dropped tag costs itself alone");
}

void checkCorners() {
  auto const first = GMANVector(-1, -1, -1);
  auto const last = GMANVector(1, 1, 1);
  auto shared = cube();
  addTag(shared, "corner", {8}, {kSharp});
  addTag(shared, "corner", {0, 6}, {kSharp});
  auto const both = meshOf(shared);
  check(both && hasPoint(*both, first) && hasPoint(*both, last), "corner: one float for every vertex");

  auto each = cube();
  addTag(each, "corner", {0, 6}, {kSharp, 0});
  auto const one = meshOf(each);
  check(one && hasPoint(*one, first) && !hasPoint(*one, last), "corner: one float for each vertex");
}

void checkInterpolateBoundary() {
  auto const drawn = [](std::vector<int> const& integers) {
    auto request = grid();
    addTag(request, "hole", {9}, {});
    addTag(request, "interpolateboundary", integers, {});
    auto const mesh = meshOf(request);
    return mesh ? mesh->faceCount() : 0;
  };
  auto const all = gridFaces().size() * 4 * kQuadTriangles;
  check(drawn({}) == all, "interpolateboundary: every face is drawn");
  check(drawn({1}) == all, "interpolateboundary 1: every face is drawn");
  check(drawn({0}) == 4 * kQuadTriangles, "interpolateboundary 0: the middle face alone");
}

void checkCreaseWithoutEdge() {
  auto chained = cube();
  addTag(chained, "crease", {0, 1, 6, 5}, {kSharp});
  auto apart = cube();
  addTag(apart, "crease", {0, 1}, {kSharp});
  addTag(apart, "crease", {6, 5}, {kSharp});
  auto const mesh = meshOf(chained);
  auto const expected = meshOf(apart);
  auto const smooth = meshOf(cube());
  check(mesh && expected && sameMesh(*mesh, *expected), "a step with no edge is lost alone");
  check(mesh && smooth && !sameMesh(*mesh, *smooth), "the other steps stay sharp");
}

Request pyramid() {
  return cage({{0, 1, 2, 3, 4}, {1, 0, 5}, {2, 1, 5}, {3, 2, 5}, {4, 3, 5}, {0, 4, 5}},
              {1, 0, 0, 0.3f, 0, 1, -0.8f, 0, 0.6f, -0.8f, 0, -0.6f, 0.3f, 0, -1, 0, -1, 0});
}

void checkLevels() {
  auto const closeUp = meshOf(cube(), kNear);
  auto const distant = meshOf(cube(), kFar);
  check(closeUp && distant && closeUp->faceCount() > distant->faceCount(), "a cage near the camera is finer");

  auto const mesh = meshOf(pyramid());
  check(mesh && mesh->faceCount() == (5 + 5 * 3) * kQuadTriangles && allTriangles(*mesh),
        "triangles and pentagons far away refine once");
}

// Each cage face's triangles follow those of the face before it, one quad for each of its corners.
void checkUniformColorAcrossSizes() {
  auto request = pyramid();
  request.parameters.push_back({"uniform color Cs", faceColors()});
  auto const mesh = meshOf(request);
  auto const colors = faceColors();
  auto expected = std::vector<Real>();
  for (auto f = std::size_t{0}; f < request.faceSizes.size(); ++f) {
    for (auto t = std::size_t{0}; t < request.faceSizes[f] * kQuadTriangles; ++t) {
      expected.insert(expected.end(), colors.begin() + 3 * f, colors.begin() + 3 * f + 3);
    }
  }
  check(mesh && std::ranges::equal(mesh->parameters().floats("Cs"), expected),
        "uniform Cs: faces of five and three corners keep their colours");
}

std::size_t pointCount(GMANPolygonMesh const& mesh) { return mesh.points().size() / 3; }

// An affine map of a place on a cube, another on each face and channel.
Real cubeValue(std::size_t face, std::size_t channel, GMANVector const& position) {
  auto const offset = static_cast<Real>(8 * face + channel);
  return offset + position.getX() + Real{0.5f} * position.getY() + Real{0.25f} * position.getZ();
}

// The facevarying values of a cube: at each corner of each face, that face's map of the corner's place.
std::vector<float> cubeCornerValues(std::size_t width) {
  auto const points = cubePoints();
  auto const faces = cubeFaces();
  auto values = std::vector<float>();
  for (auto f = std::size_t{0}; f < faces.size(); ++f) {
    for (auto const vertex : faces[f]) {
      auto const position = vectorAt(points, vertex);
      for (auto c = std::size_t{0}; c < width; ++c) {
        values.push_back(cubeValue(f, c, position));
      }
    }
  }
  return values;
}

// The first face's map of each vertex's place.
std::vector<float> cubeVertexValues(std::size_t width) {
  auto const points = cubePoints();
  auto values = std::vector<float>();
  for (auto v = 0; v < 8; ++v) {
    for (auto c = std::size_t{0}; c < width; ++c) {
      values.push_back(cubeValue(0, c, vectorAt(points, v)));
    }
  }
  return values;
}

// Whether each point of each triangle holds what the first face's map gives at its place.
bool holdsVertexValues(GMANPolygonMesh const& mesh, std::string const& name, std::size_t width) {
  auto const values = mesh.parameters().floats(name);
  if (values.size() != pointCount(mesh) * width) {
    return false;
  }
  for (auto const& triangle : trianglesOf(mesh)) {
    for (auto k = std::size_t{0}; k < triangle.points.size(); ++k) {
      for (auto c = std::size_t{0}; c < width; ++c) {
        auto const at = static_cast<std::size_t>(triangle.points[k]) * width + c;
        if (std::abs(values[at] - cubeValue(0, c, triangle.positions[k])) > kTolerance) {
          return false;
        }
      }
    }
  }
  return true;
}

// Whether each point of each triangle holds what the map of its face gives at its place.
bool holdsCubeValues(GMANPolygonMesh const& mesh, std::string const& name, std::size_t width) {
  auto const values = mesh.parameters().floats(name);
  if (values.size() != pointCount(mesh) * width) {
    return false;
  }
  for (auto const& triangle : trianglesOf(mesh)) {
    auto const face = cubeFaceOf(triangle);
    if (!face) {
      return false;
    }
    for (auto k = std::size_t{0}; k < triangle.points.size(); ++k) {
      for (auto c = std::size_t{0}; c < width; ++c) {
        auto const at = static_cast<std::size_t>(triangle.points[k]) * width + c;
        if (std::abs(values[at] - cubeValue(*face, c, triangle.positions[k])) > kTolerance) {
          return false;
        }
      }
    }
  }
  return true;
}

// The place and the normal of each corner of each triangle.
std::vector<Real> shapeOf(GMANPolygonMesh const& mesh) {
  auto const normals = mesh.parameters().floats("N");
  auto shape = std::vector<Real>();
  for (auto const& triangle : trianglesOf(mesh)) {
    for (auto k = std::size_t{0}; k < triangle.points.size(); ++k) {
      auto const& position = triangle.positions[k];
      auto const normal = vectorAt(normals, triangle.points[k]);
      shape.insert(shape.end(), {position.getX(), position.getY(), position.getZ()});
      shape.insert(shape.end(), {normal.getX(), normal.getY(), normal.getZ()});
    }
  }
  return shape;
}

void checkSurfaceWithCorners() {
  auto request = cube();
  request.parameters.push_back({"facevarying float[2] st", cubeCornerValues(2)});
  auto const mesh = meshOf(request);
  auto const plain = meshOf(cube());
  check(mesh && plain, "corners: a mesh with st and one without");
  if (!mesh || !plain) {
    return;
  }
  check(shapeOf(*mesh) == shapeOf(*plain), "corners: the surface is the one without st");
  check(pointCount(*mesh) == kQuadPoints * mesh->faceCount() / kQuadTriangles, "corners: four points to a quad");
  check(pointCount(*plain) == kSmoothCubeSides, "without facevarying: a point for each side of the smooth cube");

  auto const creased = meshOf(creasedCube());
  check(creased && pointCount(*creased) == kCreasedCubeSides,
        "without facevarying: a point for each side of the creased cube");

  auto wrong = cube();
  wrong.parameters.push_back({"facevarying float Os", std::vector<float>(24, 1)});
  auto const left = meshOf(wrong);
  check(left && pointCount(*left) == kSmoothCubeSides, "facevarying left out: a point for each side");
}

// A value per corner of the grid: its vertex's on the middle face and far from any of those on its neighbours.
std::vector<float> gridCornerValues() {
  auto const faces = gridFaces();
  auto const vertexValues = gridValues(1);
  auto values = std::vector<float>();
  for (auto f = std::size_t{0}; f < faces.size(); ++f) {
    for (auto k = std::size_t{0}; k < faces[f].size(); ++k) {
      auto const far = 100.0f + static_cast<float>(4 * f + k);
      values.push_back(f == kMiddleFace ? vertexValues[faces[f][k]] : far);
    }
  }
  return values;
}

void checkGridCorners() {
  auto request = grid();
  request.parameters.push_back({"facevarying float s", gridCornerValues()});
  auto const mesh = meshOf(request);
  check(mesh.has_value(), "grid corners: a mesh");
  if (!mesh) {
    return;
  }
  auto const values = mesh->parameters().floats("s");
  auto const middle = gridValues(1);
  auto right = values.size() == pointCount(*mesh);
  for (auto const& triangle : trianglesOf(*mesh)) {
    for (auto k = std::size_t{0}; right && k < triangle.points.size(); ++k) {
      auto const [u, v] = parametersAt(triangle.positions[k]);
      right = std::abs(values[triangle.points[k]] - bilinear(middle, 1, 0, u, v)) <= kTolerance;
    }
  }
  check(right, "grid corners: the middle face's own blend and nothing of its neighbours'");
}

// Each face of the pyramid holds its number at all its corners.
void checkCornersAcrossSizes() {
  auto request = pyramid();
  auto numbers = std::vector<float>();
  for (auto f = std::size_t{0}; f < request.faceSizes.size(); ++f) {
    numbers.insert(numbers.end(), request.faceSizes[f], static_cast<float>(f + 1));
  }
  request.parameters.push_back({"facevarying float s", numbers});
  auto const mesh = meshOf(request);
  check(mesh.has_value(), "pyramid corners: a mesh");
  if (!mesh) {
    return;
  }
  auto const values = mesh->parameters().floats("s");
  auto const triangles = trianglesOf(*mesh);
  auto right = values.size() == pointCount(*mesh);
  auto t = std::size_t{0};
  for (auto f = std::size_t{0}; f < request.faceSizes.size(); ++f) {
    for (auto i = std::size_t{0}; right && i < request.faceSizes[f] * kQuadTriangles; ++i, ++t) {
      right = std::ranges::all_of(triangles[t].points, [&](int point) { return values[point] == f + 1; });
    }
  }
  check(right, "pyramid corners: every triangle of a face holds its number");
}

void declare(GMANDictionary& scene, GridValue const& value) {
  auto const color = value.width == 3;
  auto const type = color ? GMANTokenEntry::COLOR : GMANTokenEntry::FLOAT;
  auto const quantity = color ? 1 : static_cast<int>(value.width);
  scene.addToken(value.name, GMANTokenEntry::FACEVARYING, type, quantity);
}

void checkEachCornerName() {
  auto const names = std::vector<GridValue>{{"st", 2, Kind::facevarying},
                                            {"s", 1, Kind::facevarying},
                                            {"t", 1, Kind::facevarying},
                                            {"Cs", 3, Kind::facevarying},
                                            {"Os", 3, Kind::facevarying}};
  for (auto const& value : names) {
    auto const numbers = cubeCornerValues(value.width);
    auto request = creasedCube();
    request.parameters.push_back({declaration(value), numbers});
    auto const mesh = meshOf(request);
    check(mesh && holdsCubeValues(*mesh, value.name, value.width), "corners: " + declaration(value));

    auto bare = creasedCube();
    bare.parameters.push_back({value.name, numbers});
    auto scene = GMANDictionary();
    declare(scene, value);
    auto const declared = meshOf(bare, kFar, scene);
    check(declared && holdsCubeValues(*declared, value.name, value.width), "corners: a declared " + value.name);
  }
}

// On the grid a value that is not affine tells the classes apart.
void checkClassesBesideCornersOnGrid() {
  auto request = grid();
  request.parameters.push_back({"vertex float s", gridValues(1)});
  request.parameters.push_back({"varying float t", gridValues(1)});
  request.parameters.push_back({"uniform color Cs", faceColors(kGridFaces)});
  request.parameters.push_back({"constant color Os", {1, 0.5f, 0}});
  request.parameters.push_back({"facevarying float[2] st", std::vector<float>(2 * kGridFaces * kQuadPoints, 1)});
  auto const mesh = meshOf(request);
  check(mesh && follows(*mesh, {"s", 1, Kind::vertex}), "beside corners: a vertex value follows its class");
  check(mesh && follows(*mesh, {"t", 1, Kind::varying}), "beside corners: a varying value follows its class");
  auto const colors = faceColors(kGridFaces);
  auto const middle = std::vector<Real>(colors.begin() + 3 * kMiddleFace, colors.begin() + 3 * kMiddleFace + 3);
  auto uniform = mesh && mesh->parameters().floats("Cs").size() == 3 * mesh->faceCount();
  for (auto i = std::size_t{0}; uniform && i < mesh->faceCount(); ++i) {
    uniform = std::ranges::equal(mesh->parameters().floats("Cs").subspan(3 * i, 3), middle);
  }
  check(uniform, "beside corners: a uniform colour follows its class");
  check(mesh && mesh->parameters().storageClass("Os") == GMANTokenEntry::CONSTANT &&
            std::ranges::equal(mesh->parameters().floats("Os"), std::array{Real{1}, Real{0.5f}, Real{0}}),
        "beside corners: a constant colour follows its class");
}

// On the creased cube, whose sides outnumber its vertices, an affine value tells a vertex's row from a side's.
void checkClassesBesideCornersOnCube() {
  auto request = creasedCube();
  request.parameters.push_back({"vertex float s", cubeVertexValues(1)});
  request.parameters.push_back({"varying float t", cubeVertexValues(1)});
  request.parameters.push_back({"facevarying float[2] st", cubeCornerValues(2)});
  auto const mesh = meshOf(request);
  check(mesh && holdsVertexValues(*mesh, "s", 1), "beside corners: s follows the vertex of each point");
  check(mesh && holdsVertexValues(*mesh, "t", 1), "beside corners: t follows the vertex of each point");
}

// A facevarying value keeps its corners when a value of another class follows it.
void checkCornersBeforeVarying() {
  auto request = creasedCube();
  request.parameters.push_back({"facevarying color Cs", cubeCornerValues(3)});
  request.parameters.push_back({"varying float[2] st", cubeVertexValues(2)});
  auto const mesh = meshOf(request);
  check(mesh && holdsCubeValues(*mesh, "Cs", 3), "beside corners: facevarying Cs ahead of varying st");
  check(mesh && holdsVertexValues(*mesh, "st", 2), "beside corners: varying st behind facevarying Cs");
}

void checkHoleCorners() {
  auto request = creasedCube();
  addTag(request, "hole", {0}, {});
  request.parameters.push_back({"facevarying float[2] st", cubeCornerValues(2)});
  auto const mesh = meshOf(request);
  check(mesh && trianglesOnCubeFace(*mesh, 0) == 0 && trianglesOnCubeFace(*mesh, 1) == 8,
        "hole corners: face 0 alone is out");
  check(mesh && pointCount(*mesh) == kQuadPoints * mesh->faceCount() / kQuadTriangles,
        "hole corners: the drawn quads alone have points");
  check(mesh && holdsCubeValues(*mesh, "st", 2), "hole corners: the other faces keep their values");
}

void checkReflexCorner() {
  auto request = cage({{0, 1, 2, 3, 4, 5}}, {0, 0, 0, 3, 0, 0, 3, 2.5f, 0, 2.5f, 2.5f, 0, 2.5f, 3, 0, 0, 3, 0});
  addTag(request, "crease", {0, 1, 2, 3, 4, 5, 0}, {kSharp});
  addTag(request, "interpolateboundary", {}, {});
  auto const mesh = meshOf(request);
  check(mesh && mesh->faceCount() == 6 * kQuadTriangles, "flat L: level 1");
  check(mesh && std::ranges::all_of(trianglesOf(*mesh), [](Triangle const& t) { return faceNormalOf(t).getZ() > 0; }),
        "flat L: no triangle is reversed");
}

void checkNoMesh(std::string const& what, Request const& request) {
  check(!meshOf(request).has_value(), what + ": no mesh");
}

void checkRequestsWithoutMesh() {
  auto loop = cube();
  loop.scheme = "loop";
  checkNoMesh("scheme loop", loop);
  auto faces = cube();
  faces.faceCount = -1;
  checkNoMesh("negative face count", faces);
  auto tags = cube();
  tags.tagCount = -1;
  checkNoMesh("negative tag count", tags);
  auto arguments = cube();
  addTag(arguments, "crease", {0, 1}, {kSharp});
  arguments.argumentCounts = {-1, 1};
  checkNoMesh("negative argument count", arguments);
  auto size = cube();
  size.faceSizes[0] = -4;
  checkNoMesh("negative face size", size);
  auto index = cube();
  index.faceVertices[0] = -1;
  checkNoMesh("negative vertex", index);
  checkNoMesh("two corners", cage({{0, 1}}, {0, 0, 0, 1, 0, 0}));
  checkNoMesh("a vertex twice", cage({{0, 1, 2, 1}}, {0, 0, 0, 1, 0, 0, 1, 1, 0}));
  auto missing = cube();
  missing.parameters.clear();
  checkNoMesh("no P", missing);
  auto wrong = cube();
  wrong.parameters = {{"varying float P", std::vector<float>(8, 1)}};
  checkNoMesh("P of the wrong length", wrong);
  auto holes = cube();
  addTag(holes, "hole", {0, 1, 2, 3, 4, 5}, {});
  checkNoMesh("every face a hole", holes);
  checkNoMesh("an open face", cage({{0, 1, 2, 3}}, {0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0}));
}

} // namespace

int main() {
  checkGridSurface();
  checkCreasedCube();
  checkPointValues();
  checkUniformColor();
  checkUniformColorAcrossSizes();
  checkConstantColor();
  checkLeftOutValues();
  checkInlinePoints();
  checkRedeclaredName();
  checkSurfaceWithCorners();
  checkGridCorners();
  checkCornersAcrossSizes();
  checkEachCornerName();
  checkClassesBesideCornersOnGrid();
  checkClassesBesideCornersOnCube();
  checkCornersBeforeVarying();
  checkHole();
  checkHoleCorners();
  checkDroppedTags();
  checkCorners();
  checkInterpolateBoundary();
  checkCreaseWithoutEdge();
  checkLevels();
  checkReflexCorner();
  checkRequestsWithoutMesh();
  return checkSummary("SubdivisionMesh requests give the RISpec's surface");
}
