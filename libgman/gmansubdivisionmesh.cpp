/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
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

#include <algorithm>
#include <array>
#include <climits>
#include <cstddef>
#include <format>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "gmandictionary.h"
#include "gmanerror.h"
#include "gmanlog.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanpolygonmesh.h"
#include "gmanpolygonmeshfactory.h"
#include "gmanreal.h"
#include "gmansubdivision.h"
#include "gmansubdivisionmesh.h"
#include "gmansubdivisionscreen.h"
#include "gmantransform.h"
#include "gmanvector.h"
#include "gmanviewingsysteminputs.h"
#include "ri.h"

namespace gman {

namespace {

using Reals = std::vector<Real>;
using Ends = std::array<int, 2>;
using Quad = std::array<std::size_t, 4>; // the point at each corner of a quad

constexpr auto kScheme = std::string_view{"catmull-clark"};
constexpr std::size_t kPointWidth = 3;
constexpr std::size_t kColorWidth = 3;
constexpr std::size_t kTriangleCorners = 3;
// The corners of the two triangles of a quad, split from its first.
constexpr auto kQuadTriangles = std::array<std::size_t, 6>{0, 1, 2, 0, 2, 3};
// The most indices and points that pointsPolygonsMesh numbers.
constexpr std::size_t kMaximumCount = INT_MAX / 3;
// Why a tag is dropped.
constexpr auto kWrongArguments = std::string_view{"has the wrong number of arguments"};
constexpr auto kNoVertex = std::string_view{"names a vertex the mesh lacks"};
constexpr auto kNoFace = std::string_view{"names a face the mesh lacks"};
constexpr auto kUnknownTag = std::string_view{"is unknown"};

struct Cage {
  std::span<int const> faceSizes;
  std::span<int const> faceVertices;
  std::size_t vertexCount;
};

struct Tag {
  int number;
  std::string_view name;
  std::span<int const> integers;
  std::span<RtFloat const> floats;
};

// A value the mesh reads. Only a colour spreads by face or over the whole mesh.
struct ValueName {
  char const* name;
  std::size_t width;
  bool color;
};

constexpr auto kValueNames = std::array<ValueName, 5>{{
    {"Cs", kColorWidth, true},
    {"Os", kColorWidth, true},
    {"s", 1, false},
    {"t", 1, false},
    {"st", 2, false},
}};

struct Value {
  ValueName name;
  GMANTokenEntry::TokenClass storage;
  Reals values;
};

// One level of the mesh with its points, in object and camera space, and its values.
struct Surface {
  SubdivisionLevel level;
  Reals points;
  Reals cameraPoints;
  std::vector<Value> values;
  std::vector<std::size_t> cageFaces; // the cage face of each face of level
};

// The triangles of the polygon mesh and the row that each triangle and each point reads.
struct Layout {
  std::vector<int> triangles;         // three points each
  std::vector<std::size_t> cageFaces; // of each triangle
  std::vector<std::size_t> vertices;  // of each point
  std::vector<std::size_t> sides;     // of each point
  std::vector<std::size_t> corners;   // of each point, where each is a corner
};

struct Parameter {
  std::string token;
  std::vector<RtFloat> values;
};

std::optional<Cage> readCage(SubdivisionRequest const& request) {
  if (request.faceCount < 0) {
    warning("SubdivisionMesh: nfaces = {} is invalid; ignoring.", request.faceCount);
    return std::nullopt;
  }
  auto cornerCount = 0;
  auto vertexCount = 0;
  if (!validatePointsIndices("SubdivisionMesh", request.faceCount, request.faceSizes, request.faceVertices, cornerCount,
                             vertexCount)) {
    return std::nullopt;
  }
  return Cage{{request.faceSizes, static_cast<std::size_t>(request.faceCount)},
              {request.faceVertices, static_cast<std::size_t>(cornerCount)},
              static_cast<std::size_t>(vertexCount)};
}

std::optional<Reals> readPoints(GMANParameterList const& list, Cage const& cage) {
  if (!list.storageClass("P")) {
    warning("SubdivisionMesh: \"P\" is missing, so the mesh is left out.");
    return std::nullopt;
  }
  auto const points = list.floats("P");
  auto const expected = kPointWidth * cage.vertexCount;
  if (points.size() != expected) {
    warning("SubdivisionMesh: \"P\" holds {} numbers in place of {}, so the mesh is left out.", points.size(),
            expected);
    return std::nullopt;
  }
  return Reals(points.begin(), points.end());
}

bool isDrawnAs(GMANTokenEntry::TokenClass storage, bool color) {
  auto const byFace = storage == GMANTokenEntry::UNIFORM || storage == GMANTokenEntry::CONSTANT;
  return color || !byFace;
}

std::size_t elementCount(GMANTokenEntry::TokenClass storage, Cage const& cage) {
  switch (storage) {
  case GMANTokenEntry::VERTEX:
  case GMANTokenEntry::VARYING:
    return cage.vertexCount;
  case GMANTokenEntry::UNIFORM:
    return cage.faceSizes.size();
  case GMANTokenEntry::FACEVARYING:
    return cage.faceVertices.size();
  case GMANTokenEntry::CONSTANT:
    return 1;
  }
  return 0;
}

std::optional<Value> readValue(GMANParameterList const& list, ValueName const& name, Cage const& cage) {
  auto const storage = list.storageClass(name.name);
  if (!storage) {
    return std::nullopt;
  }
  if (!isDrawnAs(*storage, name.color)) {
    warningOnce("SubdivisionMesh: \"{}\" is {}, and the mesh draws without it.", name.name, storageClassName(*storage));
    return std::nullopt;
  }
  auto const values = list.floats(name.name);
  auto const expected = name.width * elementCount(*storage, cage);
  if (values.size() != expected) {
    warning("SubdivisionMesh: \"{}\" holds {} numbers in place of {}, and the mesh draws without it.", name.name,
            values.size(), expected);
    return std::nullopt;
  }
  return Value{name, *storage, Reals(values.begin(), values.end())};
}

std::vector<Value> readValues(GMANParameterList const& list, Cage const& cage) {
  if (list.storageClass("N")) {
    warningOnce("SubdivisionMesh: the surface sets its own normals in place of \"N\".");
  }
  auto values = std::vector<Value>();
  for (auto const& name : kValueNames) {
    if (auto value = readValue(list, name, cage)) {
      values.push_back(std::move(*value));
    }
  }
  return values;
}

// Every tag with its arguments, or empty when a count is negative.
std::optional<std::vector<Tag>> readTags(SubdivisionRequest const& request) {
  if (request.tagCount < 0) {
    warning("SubdivisionMesh: ntags = {} is invalid; ignoring.", request.tagCount);
    return std::nullopt;
  }
  auto tags = std::vector<Tag>();
  auto integers = std::size_t{0};
  auto floats = std::size_t{0};
  for (auto i = 0; i < request.tagCount; ++i) {
    auto const integerCount = request.tagArgumentCounts[2 * i];
    auto const floatCount = request.tagArgumentCounts[2 * i + 1];
    if (integerCount < 0 || floatCount < 0) {
      warning("SubdivisionMesh: tag {}, \"{}\", has a negative count, so the mesh is left out.", i, request.tags[i]);
      return std::nullopt;
    }
    tags.push_back({i,
                    request.tags[i],
                    {request.tagIntegers + integers, static_cast<std::size_t>(integerCount)},
                    {request.tagFloats + floats, static_cast<std::size_t>(floatCount)}});
    integers += static_cast<std::size_t>(integerCount);
    floats += static_cast<std::size_t>(floatCount);
  }
  return tags;
}

Ends ordered(Ends const& ends) { return {std::min(ends[0], ends[1]), std::max(ends[0], ends[1])}; }

// The edges of the faces, sorted.
std::vector<Ends> edgesOf(Cage const& cage) {
  auto edges = std::vector<Ends>();
  edges.reserve(cage.faceVertices.size());
  auto rest = cage.faceVertices;
  for (auto const size : cage.faceSizes) {
    auto const face = rest.first(static_cast<std::size_t>(size));
    for (auto k = std::size_t{0}; k < face.size(); ++k) {
      edges.push_back(ordered({face[k], face[(k + 1) % face.size()]}));
    }
    rest = rest.subspan(face.size());
  }
  std::ranges::sort(edges);
  return edges;
}

bool allBelow(std::span<int const> indices, std::size_t count) {
  return std::ranges::all_of(indices, [count](int i) { return i >= 0 && std::cmp_less(i, count); });
}

// Each addition returns why it drops its tag, or empty when it keeps it.
std::optional<std::string_view> addHoles(Tag const& tag, Cage const& cage, SubdivisionTags& tags) {
  if (!tag.floats.empty()) {
    return kWrongArguments;
  }
  if (!allBelow(tag.integers, cage.faceSizes.size())) {
    return kNoFace;
  }
  tags.holes.insert(tags.holes.end(), tag.integers.begin(), tag.integers.end());
  return std::nullopt;
}

std::optional<std::string_view> addCrease(Tag const& tag, Cage const& cage, std::span<Ends const> edges,
                                          SubdivisionTags& tags) {
  if (tag.integers.size() < 2 || tag.floats.size() != 1) {
    return kWrongArguments;
  }
  if (!allBelow(tag.integers, cage.vertexCount)) {
    return kNoVertex;
  }
  auto const sharpness = Real{tag.floats.front()};
  auto missing = std::optional<Ends>();
  for (auto k = std::size_t{1}; k < tag.integers.size(); ++k) {
    auto const step = Ends{tag.integers[k - 1], tag.integers[k]};
    if (std::ranges::binary_search(edges, ordered(step))) {
      tags.creases.push_back({step, sharpness});
    } else if (!missing) {
      missing = step;
    }
  }
  if (missing) {
    warning(
        "SubdivisionMesh: tag {}, \"{}\", joins vertices {} and {}, which share no edge, and the mesh draws without "
        "that step.",
        tag.number, tag.name, (*missing)[0], (*missing)[1]);
  }
  return std::nullopt;
}

std::optional<std::string_view> addCorners(Tag const& tag, Cage const& cage, SubdivisionTags& tags) {
  auto const shared = tag.floats.size() == 1;
  if (!shared && tag.floats.size() != tag.integers.size()) {
    return kWrongArguments;
  }
  if (!allBelow(tag.integers, cage.vertexCount)) {
    return kNoVertex;
  }
  for (auto k = std::size_t{0}; k < tag.integers.size(); ++k) {
    auto const sharpness = Real{tag.floats[shared ? 0 : k]};
    tags.corners.push_back({tag.integers[k], sharpness});
  }
  return std::nullopt;
}

std::optional<std::string_view> addTag(Tag const& tag, Cage const& cage, std::span<Ends const> edges,
                                       SubdivisionTags& tags) {
  if (tag.name == "hole") {
    return addHoles(tag, cage, tags);
  }
  if (tag.name == "crease") {
    return addCrease(tag, cage, edges, tags);
  }
  if (tag.name == "corner") {
    return addCorners(tag, cage, tags);
  }
  if (tag.name == "interpolateboundary") {
    tags.interpolateBoundary = tag.integers.empty() || tag.integers.front() != 0;
    return std::nullopt;
  }
  return kUnknownTag;
}

SubdivisionTags tagsOf(std::span<Tag const> tags, Cage const& cage) {
  auto const edges = edgesOf(cage);
  auto result = SubdivisionTags();
  for (auto const& tag : tags) {
    if (auto const fault = addTag(tag, cage, edges, result)) {
      warning("SubdivisionMesh: tag {}, \"{}\", {}, and the mesh draws without it.", tag.number, tag.name, *fault);
    }
  }
  return result;
}

std::size_t drawnFaceCount(SubdivisionLevel const& level) {
  auto count = std::size_t{0};
  for (auto f = std::size_t{0}; f < level.faceCount(); ++f) {
    count += level.isDrawn(f) ? 1 : 0;
  }
  return count;
}

Reals cameraPointsOf(std::span<Real const> points, GMANTransform const& toCamera) {
  auto camera = Reals();
  camera.reserve(points.size());
  for (auto v = std::size_t{0}; v < points.size(); v += kPointWidth) {
    auto const point = toCamera.apply(GMANPoint(points[v], points[v + 1], points[v + 2]));
    camera.insert(camera.end(), {point.getX(), point.getY(), point.getZ()});
  }
  return camera;
}

[[noreturn]] void refuseTooFine() {
  throw GMANError(
      RIE_LIMIT, RIE_ERROR,
      "SubdivisionMesh: a smooth surface needs more points here than gman can number. A smaller Format or a "
      "camera further away needs fewer.");
}

void requireNumberable(SubdivisionLevel const& level) {
  auto const indices = kQuadTriangles.size() * drawnFaceCount(level);
  if (indices > kMaximumCount || level.sideCount() > kMaximumCount) {
    refuseTooFine();
  }
}

std::vector<std::size_t> childCageFaces(SubdivisionLevel const& level, std::span<std::size_t const> cageFaces) {
  auto children = std::vector<std::size_t>();
  for (auto f = std::size_t{0}; f < level.faceCount(); ++f) {
    children.insert(children.end(), level.face(f).size(), cageFaces[f]);
  }
  return children;
}

void refineValue(SubdivisionLevel const& level, Value& value) {
  if (value.storage == GMANTokenEntry::VERTEX) {
    value.values = level.refineVertex(value.values, value.name.width);
  } else if (value.storage == GMANTokenEntry::VARYING) {
    value.values = level.refineVarying(value.values, value.name.width);
  } else if (value.storage == GMANTokenEntry::FACEVARYING) {
    value.values = level.refineFaceVarying(value.values, value.name.width);
  }
}

// Moves surface to the next level.
void refine(Surface& surface) {
  auto next = surface.level.refined();
  if (!next) {
    refuseTooFine();
  }
  surface.points = surface.level.refineVertex(surface.points, kPointWidth);
  surface.cameraPoints = surface.level.refineVertex(surface.cameraPoints, kPointWidth);
  for (auto& value : surface.values) {
    refineValue(surface.level, value);
  }
  surface.cageFaces = childCageFaces(surface.level, surface.cageFaces);
  surface.level = std::move(*next);
}

// Refines surface at least once and until it is smooth on screen, and returns the levels it took.
int refineUntilSmooth(Surface& surface, PixelScale const& scale) {
  auto levels = 0;
  do {
    refine(surface);
    requireNumberable(surface.level);
    ++levels;
  } while (!isSmoothOnScreen(surface.level.drawnArcs(surface.cameraPoints), scale));
  return levels;
}

Surface cageSurface(SubdivisionLevel level, Reals points, std::vector<Value> values, GMANTransform const& toCamera) {
  auto cameraPoints = cameraPointsOf(points, toCamera);
  auto cageFaces = std::vector<std::size_t>(level.faceCount());
  std::iota(cageFaces.begin(), cageFaces.end(), std::size_t{0});
  return {std::move(level), std::move(points), std::move(cameraPoints), std::move(values), std::move(cageFaces)};
}

bool hasFaceVarying(std::span<Value const> values) {
  return std::ranges::any_of(values, [](Value const& value) { return value.storage == GMANTokenEntry::FACEVARYING; });
}

// A point for each side, which the faces at it share.
void addSidePoints(SubdivisionLevel const& level, Layout& layout) {
  for (auto side = std::size_t{0}; side < level.sideCount(); ++side) {
    layout.vertices.push_back(level.sideVertex(side));
    layout.sides.push_back(side);
  }
}

// A point for each corner of face f, which no other face shares.
Quad addCornerPoints(SubdivisionLevel const& level, std::size_t f, Layout& layout) {
  auto const vertices = level.face(f);
  auto const sides = level.faceSides(f);
  auto points = Quad();
  for (auto k = std::size_t{0}; k < points.size(); ++k) {
    points[k] = layout.vertices.size();
    layout.vertices.push_back(static_cast<std::size_t>(vertices[k]));
    layout.sides.push_back(sides[k]);
    layout.corners.push_back(level.firstCorner(f) + k);
  }
  return points;
}

// Two triangles over the points of a quad, wound as the quad.
void addTriangles(std::span<std::size_t const> quad, std::size_t cageFace, Layout& layout) {
  for (auto const corner : kQuadTriangles) {
    layout.triangles.push_back(static_cast<int>(quad[corner]));
  }
  layout.cageFaces.insert(layout.cageFaces.end(), kQuadTriangles.size() / kTriangleCorners, cageFace);
}

// Room for the triangles of the drawn faces and for their points, one to a corner or one to a side.
void reserveRows(SubdivisionLevel const& level, bool byCorner, Layout& layout) {
  auto const quadCount = drawnFaceCount(level);
  auto const pointCount = byCorner ? Quad().size() * quadCount : level.sideCount();
  layout.triangles.reserve(kQuadTriangles.size() * quadCount);
  layout.cageFaces.reserve(kQuadTriangles.size() / kTriangleCorners * quadCount);
  layout.vertices.reserve(pointCount);
  layout.sides.reserve(pointCount);
  layout.corners.reserve(byCorner ? pointCount : 0);
}

// The drawn faces of surface. A facevarying value gives each of their corners a point, face by face. Without one each
// side is a point.
Layout layoutOf(Surface const& surface) {
  auto const& level = surface.level;
  auto const byCorner = hasFaceVarying(surface.values);
  auto layout = Layout();
  reserveRows(level, byCorner, layout);
  if (!byCorner) {
    addSidePoints(level, layout);
  }
  for (auto f = std::size_t{0}; f < level.faceCount(); ++f) {
    if (!level.isDrawn(f)) {
      continue;
    }
    if (byCorner) {
      auto const quad = addCornerPoints(level, f, layout);
      addTriangles(quad, surface.cageFaces[f], layout);
    } else {
      addTriangles(level.faceSides(f), surface.cageFaces[f], layout);
    }
  }
  return layout;
}

// The rows of values, width numbers each, that rows names, in its order.
std::vector<RtFloat> atRows(std::span<Real const> values, std::size_t width, std::span<std::size_t const> rows) {
  auto result = std::vector<RtFloat>();
  result.reserve(rows.size() * width);
  for (auto const row : rows) {
    auto const value = values.subspan(row * width, width);
    result.insert(result.end(), value.begin(), value.end());
  }
  return result;
}

// The limit normal of each side that sides names, zero where the side has none.
std::vector<RtFloat> normalsAt(SubdivisionLevel const& level, std::span<Real const> points,
                               std::span<std::size_t const> sides) {
  auto const normals = level.limitNormals(points);
  auto result = std::vector<RtFloat>();
  result.reserve(sides.size() * kPointWidth);
  for (auto const side : sides) {
    auto const n = normals[side].value_or(GMANVector());
    result.push_back(n.getX());
    result.push_back(n.getY());
    result.push_back(n.getZ());
  }
  return result;
}

Parameter parameterOf(Value const& value, SubdivisionLevel const& level, Layout const& layout) {
  auto const width = value.name.width;
  auto const name = std::string(value.name.name);
  switch (value.storage) {
  case GMANTokenEntry::VERTEX:
    return {name, atRows(level.limit(value.values, width), width, layout.vertices)};
  case GMANTokenEntry::VARYING:
    return {name, atRows(value.values, width, layout.vertices)};
  case GMANTokenEntry::UNIFORM:
    return {std::format("uniform color {}", name), atRows(value.values, width, layout.cageFaces)};
  case GMANTokenEntry::CONSTANT:
    return {std::format("constant color {}", name), std::vector<RtFloat>(value.values.begin(), value.values.end())};
  case GMANTokenEntry::FACEVARYING:
    return {name, atRows(value.values, width, layout.corners)};
  }
  return {};
}

std::vector<Parameter> parametersOf(Surface const& surface, Layout const& layout) {
  auto const& level = surface.level;
  auto const points = level.limit(surface.points, kPointWidth);
  auto parameters = std::vector<Parameter>();
  parameters.push_back({"P", atRows(points, kPointWidth, layout.vertices)});
  parameters.push_back({"N", normalsAt(level, surface.points, layout.sides)});
  for (auto const& value : surface.values) {
    parameters.push_back(parameterOf(value, level, layout));
  }
  return parameters;
}

std::optional<GMANPolygonMesh> trianglesMesh(Surface const& surface) {
  auto const layout = layoutOf(surface);
  auto parameters = parametersOf(surface, layout);
  auto tokens = std::vector<RtToken>();
  auto values = std::vector<RtPointer>();
  for (auto& parameter : parameters) {
    tokens.push_back(parameter.token.c_str());
    values.push_back(parameter.values.data());
  }
  auto const triangleCount = static_cast<int>(layout.cageFaces.size());
  auto const faceSizes = std::vector<int>(layout.cageFaces.size(), static_cast<int>(kTriangleCorners));
  auto dictionary = GMANDictionary();
  return pointsPolygonsMesh(triangleCount, faceSizes.data(), layout.triangles.data(), dictionary,
                            static_cast<int>(tokens.size()), tokens.data(), values.data(), nullptr);
}

} // namespace

std::optional<GMANPolygonMesh> subdivisionMesh(SubdivisionRequest const& request, GMANDictionary& dictionary,
                                               ViewingSystemInputs const& camera, GMANTransform const& toCamera) {
  if (request.scheme != kScheme) {
    warning("SubdivisionMesh: gman draws the scheme \"{}\", so this \"{}\" mesh is left out.", kScheme, request.scheme);
    return std::nullopt;
  }
  auto const cage = readCage(request);
  if (!cage) {
    return std::nullopt;
  }
  auto const faceCount = static_cast<int>(cage->faceSizes.size());
  auto const vertexCount = static_cast<int>(cage->vertexCount);
  auto const list = GMANParameterList(dictionary, request.parameterCount, request.parameterNames,
                                      request.parameterValues, vertexCount, vertexCount, faceCount,
                                      static_cast<int>(cage->faceVertices.size()), request.counts);
  auto points = readPoints(list, *cage);
  if (!points) {
    return std::nullopt;
  }
  auto const tags = readTags(request);
  if (!tags) {
    return std::nullopt;
  }
  auto level = SubdivisionLevel::of(cage->vertexCount, cage->faceSizes, cage->faceVertices, tagsOf(*tags, *cage));
  if (!level) {
    warning("SubdivisionMesh: a face has fewer than three corners or names a vertex twice, so the mesh is left out.");
    return std::nullopt;
  }
  if (drawnFaceCount(*level) == 0) {
    warning("SubdivisionMesh: every face is a hole or touches an open edge, so nothing is drawn. The tag "
            "\"interpolateboundary\" draws the faces at an open edge.");
    return std::nullopt;
  }
  auto surface = cageSurface(std::move(*level), std::move(*points), readValues(list, *cage), toCamera);
  auto const levels = refineUntilSmooth(surface, PixelScale(camera));
  auto mesh = trianglesMesh(surface);
  if (mesh) {
    verbose("SubdivisionMesh: level {}, {} triangles", levels, mesh->faceCount());
  }
  return mesh;
}

} // namespace gman
