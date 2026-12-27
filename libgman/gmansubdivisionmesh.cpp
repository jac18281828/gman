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

enum class Spread { vertex, varying, uniform, constant };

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
  Spread spread;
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

struct Triangles {
  std::vector<int> points;
  std::vector<std::size_t> cageFaces;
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

std::string_view className(GMANTokenEntry::TokenClass storage) {
  switch (storage) {
  case GMANTokenEntry::CONSTANT:
    return "constant";
  case GMANTokenEntry::UNIFORM:
    return "uniform";
  case GMANTokenEntry::VARYING:
    return "varying";
  case GMANTokenEntry::VERTEX:
    return "vertex";
  case GMANTokenEntry::FACEVARYING:
    return "facevarying";
  }
  return "unknown";
}

std::optional<Spread> spreadOf(GMANTokenEntry::TokenClass storage, bool color) {
  switch (storage) {
  case GMANTokenEntry::VERTEX:
    return Spread::vertex;
  case GMANTokenEntry::VARYING:
    return Spread::varying;
  case GMANTokenEntry::UNIFORM:
    return color ? std::optional(Spread::uniform) : std::nullopt;
  case GMANTokenEntry::CONSTANT:
    return color ? std::optional(Spread::constant) : std::nullopt;
  case GMANTokenEntry::FACEVARYING:
    return std::nullopt;
  }
  return std::nullopt;
}

std::size_t elementCount(Spread spread, Cage const& cage) {
  switch (spread) {
  case Spread::vertex:
  case Spread::varying:
    return cage.vertexCount;
  case Spread::uniform:
    return cage.faceSizes.size();
  case Spread::constant:
    return 1;
  }
  return 0;
}

std::optional<Value> readValue(GMANParameterList const& list, ValueName const& name, Cage const& cage) {
  auto const storage = list.storageClass(name.name);
  if (!storage) {
    return std::nullopt;
  }
  auto const spread = spreadOf(*storage, name.color);
  if (!spread) {
    warningOnce("SubdivisionMesh: \"{}\" is {}, and the mesh draws without it.", name.name, className(*storage));
    return std::nullopt;
  }
  auto const values = list.floats(name.name);
  auto const expected = name.width * elementCount(*spread, cage);
  if (values.size() != expected) {
    warning("SubdivisionMesh: \"{}\" holds {} numbers in place of {}, and the mesh draws without it.", name.name,
            values.size(), expected);
    return std::nullopt;
  }
  return Value{name, *spread, Reals(values.begin(), values.end())};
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

bool hasDrawnFace(SubdivisionLevel const& level) {
  for (auto f = std::size_t{0}; f < level.faceCount(); ++f) {
    if (level.isDrawn(f)) {
      return true;
    }
  }
  return false;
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
  if (value.spread == Spread::vertex) {
    value.values = level.refineVertex(value.values, value.name.width);
  } else if (value.spread == Spread::varying) {
    value.values = level.refineVarying(value.values, value.name.width);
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
  for (auto f = std::size_t{0}; f < cageFaces.size(); ++f) {
    cageFaces[f] = f;
  }
  return {std::move(level), std::move(points), std::move(cameraPoints), std::move(values), std::move(cageFaces)};
}

// Two triangles for each drawn quad, wound as the quad, over one point per side.
Triangles trianglesOf(Surface const& surface) {
  auto triangles = Triangles();
  for (auto f = std::size_t{0}; f < surface.level.faceCount(); ++f) {
    if (!surface.level.isDrawn(f)) {
      continue;
    }
    auto const sides = surface.level.faceSides(f);
    for (auto const corner : kQuadTriangles) {
      triangles.points.push_back(static_cast<int>(sides[corner]));
    }
    triangles.cageFaces.insert(triangles.cageFaces.end(), kQuadTriangles.size() / kTriangleCorners,
                               surface.cageFaces[f]);
  }
  return triangles;
}

// The value of each side's vertex, width numbers a vertex.
std::vector<RtFloat> atSides(SubdivisionLevel const& level, std::span<Real const> values, std::size_t width) {
  auto result = std::vector<RtFloat>();
  result.reserve(level.sideCount() * width);
  for (auto side = std::size_t{0}; side < level.sideCount(); ++side) {
    auto const value = values.subspan(level.sideVertex(side) * width, width);
    result.insert(result.end(), value.begin(), value.end());
  }
  return result;
}

std::vector<RtFloat> atTriangles(std::span<Real const> values, std::size_t width,
                                 std::span<std::size_t const> cageFaces) {
  auto result = std::vector<RtFloat>();
  result.reserve(cageFaces.size() * width);
  for (auto const cageFace : cageFaces) {
    auto const value = values.subspan(cageFace * width, width);
    result.insert(result.end(), value.begin(), value.end());
  }
  return result;
}

// The limit normal of each side, zero where the side has none.
std::vector<RtFloat> sideNormals(SubdivisionLevel const& level, std::span<Real const> points) {
  auto result = std::vector<RtFloat>();
  result.reserve(level.sideCount() * kPointWidth);
  for (auto const& normal : level.limitNormals(points)) {
    auto const n = normal.value_or(GMANVector());
    result.push_back(n.getX());
    result.push_back(n.getY());
    result.push_back(n.getZ());
  }
  return result;
}

Parameter parameterOf(Value const& value, SubdivisionLevel const& level, std::span<std::size_t const> cageFaces) {
  auto const width = value.name.width;
  auto const name = std::string(value.name.name);
  switch (value.spread) {
  case Spread::vertex:
    return {name, atSides(level, level.limit(value.values, width), width)};
  case Spread::varying:
    return {name, atSides(level, value.values, width)};
  case Spread::uniform:
    return {std::format("uniform color {}", name), atTriangles(value.values, width, cageFaces)};
  case Spread::constant:
    return {std::format("constant color {}", name), std::vector<RtFloat>(value.values.begin(), value.values.end())};
  }
  return {};
}

std::vector<Parameter> parametersOf(Surface const& surface, std::span<std::size_t const> cageFaces) {
  auto const& level = surface.level;
  auto parameters = std::vector<Parameter>();
  parameters.push_back({"P", atSides(level, level.limit(surface.points, kPointWidth), kPointWidth)});
  parameters.push_back({"N", sideNormals(level, surface.points)});
  for (auto const& value : surface.values) {
    parameters.push_back(parameterOf(value, level, cageFaces));
  }
  return parameters;
}

std::optional<GMANPolygonMesh> trianglesMesh(Surface const& surface) {
  auto const triangles = trianglesOf(surface);
  auto parameters = parametersOf(surface, triangles.cageFaces);
  auto tokens = std::vector<RtToken>();
  auto values = std::vector<RtPointer>();
  for (auto& parameter : parameters) {
    tokens.push_back(parameter.token.c_str());
    values.push_back(parameter.values.data());
  }
  auto const triangleCount = static_cast<int>(triangles.cageFaces.size());
  auto const faceSizes = std::vector<int>(triangles.cageFaces.size(), static_cast<int>(kTriangleCorners));
  auto dictionary = GMANDictionary();
  return pointsPolygonsMesh(triangleCount, faceSizes.data(), triangles.points.data(), dictionary,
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
  if (!hasDrawnFace(*level)) {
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
