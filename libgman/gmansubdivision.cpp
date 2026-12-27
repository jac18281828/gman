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
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <numeric>
#include <optional>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

#include "gmanreal.h"
#include "gmansubdivision.h"
#include "gmanvector.h"

namespace gman {

namespace {

constexpr int kMinimumCorners = 3;
constexpr std::size_t kQuadCorners = 4;
constexpr std::size_t kMinimumNormalFaces = 3;
constexpr std::size_t kPointWidth = 3;
constexpr auto kSharpnessFall = Real{1};
constexpr auto kInfiniteSharpness = Real{10};
// An edge or a vertex is sharp on a level above kSharpNow and stays sharp on the next above kSharpNextLevel.
constexpr auto kSharpNow = Real{0};
constexpr auto kSharpNextLevel = kSharpnessFall;
// A crease vertex is (w V + X + Y) / (w + 2). The limit takes w = 4 with the far ends of the sharp edges as X and Y.
// A step takes w = 2 with their midpoints, which is (6V + E + E') / 8 in the far ends E and E'.
constexpr auto kCreaseStepWeight = Real{2};
constexpr auto kCreaseLimitWeight = Real{4};
constexpr auto kLimitEdgeWeight = Real{4};
// The smooth limit of an edge point V, whose four faces give it the edge ends A and B, the face points F1 and F2 and
// the edge points E1 to E4 beside them: (16V + 4(A + B + F1 + F2) + E1 + E2 + E3 + E4) / 36.
constexpr auto kEdgeLimitWeight = Real{16};
constexpr auto kEdgeLimitDivisor = Real{36};

struct HalfEdge {
  std::pair<int, int> ends; // the lower vertex first
  std::size_t corner = 0;
};

bool isIndex(int i, std::size_t count) { return i >= 0 && std::cmp_less(i, count); }

bool isFace(std::span<int const> indices, std::size_t vertexCount) {
  auto sorted = std::vector<int>(indices.begin(), indices.end());
  std::ranges::sort(sorted);
  return isIndex(sorted.front(), vertexCount) && isIndex(sorted.back(), vertexCount) &&
         std::ranges::adjacent_find(sorted) == sorted.end();
}

std::span<Real const> row(std::span<Real const> values, std::size_t i, std::size_t width) {
  return values.subspan(i * width, width);
}

std::span<Real> row(std::vector<Real>& values, std::size_t i, std::size_t width) {
  return std::span(values).subspan(i * width, width);
}

void addScaled(std::span<Real> sum, std::span<Real const> values, Real weight) {
  std::ranges::transform(sum, values, sum.begin(), [weight](Real total, Real value) { return total + weight * value; });
}

void setMidpoint(std::span<Real> middle, std::span<Real const> one, std::span<Real const> other) {
  std::ranges::transform(one, other, middle.begin(), [](Real a, Real b) { return std::midpoint(a, b); });
}

void scale(std::span<Real> values, Real factor) {
  std::ranges::transform(values, values.begin(), [factor](Real value) { return value * factor; });
}

// point = (weight point + the two rows of source at ends) / (weight + 2).
void blendCrease(std::span<Real> point, std::span<Real const> source, std::array<std::size_t, 2> const& ends,
                 Real weight) {
  scale(point, weight);
  for (auto const end : ends) {
    addScaled(point, row(source, end, point.size()), Real{1});
  }
  scale(point, 1 / (weight + 2));
}

Real fallen(Real sharpness) {
  return sharpness >= kInfiniteSharpness ? sharpness : std::max(sharpness - kSharpnessFall, Real{0});
}

Real hardened(Real sharpness) { return sharpness > 0 ? kInfiniteSharpness : Real{0}; }

GMANVector pointAt(std::span<Real const> points, std::size_t i) {
  return GMANVector(row(points, i, kPointWidth).data());
}

// The weight A = 1 + cos t + cos(t / 2) sqrt(2 (9 + cos t)) of an edge end in a limit tangent with a turn of t a face.
Real tangentWeight(Real turn) {
  auto const cosine = std::cos(turn);
  return 1 + cosine + std::cos(turn / 2) * std::sqrt(2 * (9 + cosine));
}

// A limit tangent of a ring of n faces: the sum over i of A c_i E_i + (c_i + c_(i+1)) D_i, with c_i = cos(2 pi i / n).
// A phase of -1 turns the weights one step round the ring and gives the second tangent.
GMANVector ringTangent(std::span<SubdivisionSpoke const> spokes, Real phase) {
  auto const step = 2 * std::numbers::pi_v<Real> / static_cast<Real>(spokes.size());
  auto const edgeWeight = tangentWeight(step);
  auto sum = GMANVector();
  for (auto i = std::size_t{0}; i < spokes.size(); ++i) {
    auto const turn = static_cast<Real>(i) + phase;
    auto const here = std::cos(step * turn);
    auto const after = std::cos(step * (turn + 1));
    sum = sum + spokes[i].edge * (edgeWeight * here) + spokes[i].diagonal * (here + after);
  }
  return sum;
}

std::optional<GMANVector> smoothNormal(std::span<SubdivisionSpoke const> spokes) {
  if (spokes.size() < kMinimumNormalFaces) {
    return std::nullopt;
  }
  return normalized(ringTangent(spokes, Real{0}).cross(ringTangent(spokes, Real{-1})));
}

// The tangent into a side of k >= 2 faces between two sharp edges, with t = pi / k and R = (1 + cos t) / sin t:
// B (E_0 + E_k) + A sum sin(i t) E_i + sum (sin(i t) + sin((i + 1) t)) D_i, B = (sin t (A + 4) - 2R (A + 2)) / A.
GMANVector creaseTangent(std::span<SubdivisionSpoke const> spokes) {
  auto const step = std::numbers::pi_v<Real> / static_cast<Real>(spokes.size());
  auto const edgeWeight = tangentWeight(step);
  auto const ratio = (1 + std::cos(step)) / std::sin(step);
  auto const endWeight = (std::sin(step) * (edgeWeight + 4) - 2 * ratio * (edgeWeight + 2)) / edgeWeight;
  auto sum = (spokes.front().edge + spokes.back().back) * endWeight;
  for (auto i = std::size_t{0}; i < spokes.size(); ++i) {
    auto const turn = static_cast<Real>(i);
    auto const here = std::sin(step * turn);
    auto const after = std::sin(step * (turn + 1));
    sum = sum + spokes[i].edge * (edgeWeight * here) + spokes[i].diagonal * (here + after);
  }
  return sum;
}

std::optional<GMANVector> creaseNormal(std::span<SubdivisionSpoke const> spokes) {
  auto const along = spokes.front().edge - spokes.back().back;
  return normalized(along.cross(creaseTangent(spokes)));
}

// The face's own normal, from its diagonals, which cross even where the two edges run in a straight line.
std::optional<GMANVector> oneFaceNormal(SubdivisionSpoke const& spoke) {
  return normalized((spoke.edge - spoke.back).cross(spoke.diagonal));
}

std::optional<GMANVector> cornerNormal(std::span<SubdivisionSpoke const> spokes) {
  auto sum = GMANVector();
  for (auto const& spoke : spokes) {
    sum = sum + spoke.edge.cross(spoke.back);
  }
  return normalized(sum);
}

} // namespace

std::optional<SubdivisionLevel> SubdivisionLevel::of(std::size_t vertexCount, std::span<int const> faceSizes,
                                                     std::span<int const> faceVertices, SubdivisionTags const& tags) {
  auto level = SubdivisionLevel();
  level.vertices.resize(vertexCount);
  if (!level.addFaces(faceSizes, faceVertices) || !level.tagsInRange(tags)) {
    return std::nullopt;
  }
  level.joinEdges();
  level.sharpen(tags);
  level.hideFaces(tags);
  level.gatherSides();
  level.chooseRules();
  return level;
}

bool SubdivisionLevel::addFaces(std::span<int const> faceSizes, std::span<int const> indices) {
  corners.reserve(indices.size());
  faceVertices.reserve(indices.size());
  faceStarts.reserve(faceSizes.size() + 1);
  for (auto const size : faceSizes) {
    auto const first = faceVertices.size();
    if (size < kMinimumCorners || std::cmp_greater(size, indices.size() - first)) {
      return false;
    }
    auto const face = indices.subspan(first, static_cast<std::size_t>(size));
    if (!isFace(face, vertexCount())) {
      return false;
    }
    addFace(face);
  }
  return faceVertices.size() == indices.size();
}

void SubdivisionLevel::addFace(std::span<int const> indices) {
  auto const first = faceVertices.size();
  auto const size = indices.size();
  for (auto k = std::size_t{0}; k < size; ++k) {
    corners.push_back({.face = faceCount(), .previous = first + (k + size - 1) % size, .next = first + (k + 1) % size});
  }
  faceVertices.insert(faceVertices.end(), indices.begin(), indices.end());
  faceStarts.push_back(faceVertices.size());
  allQuads = allQuads && size == kQuadCorners;
}

bool SubdivisionLevel::tagsInRange(SubdivisionTags const& tags) const {
  auto const isVertex = [this](int v) { return isIndex(v, vertexCount()); };
  return std::ranges::all_of(tags.creases,
                             [&](auto const& crease) { return std::ranges::all_of(crease.ends, isVertex); }) &&
         std::ranges::all_of(tags.corners, isVertex, &SubdivisionTags::SharpVertex::vertex) &&
         std::ranges::all_of(tags.holes, [this](int f) { return isIndex(f, faceCount()); });
}

void SubdivisionLevel::joinEdges() {
  auto halves = std::vector<HalfEdge>();
  halves.reserve(corners.size());
  for (auto c = std::size_t{0}; c < corners.size(); ++c) {
    halves.push_back({std::minmax(faceVertices[c], faceVertices[corners[c].next]), c});
  }
  std::ranges::sort(halves, {}, [](HalfEdge const& half) { return std::tie(half.ends, half.corner); });
  auto firstCorners = std::vector<std::size_t>(corners.size()); // the first corner on each corner's edge
  auto count = std::size_t{0};
  for (auto first = halves.begin(); first != halves.end(); ++count) {
    auto const ends = first->ends;
    auto const last = std::ranges::find_if(first, halves.end(), [ends](auto const& half) { return half.ends != ends; });
    for (auto const& half : std::span(first, last)) {
      firstCorners[half.corner] = first->corner;
    }
    if (last - first == 2) {
      join(first->corner, first[1].corner);
    }
    first = last;
  }
  numberEdges(firstCorners, count);
}

void SubdivisionLevel::join(std::size_t one, std::size_t other) {
  if (vertexOf(one) != vertexOf(other)) {
    corners[one].twin = other;
    corners[other].twin = one;
  }
}

void SubdivisionLevel::numberEdges(std::span<std::size_t const> firstCorners, std::size_t count) {
  edges.reserve(count);
  for (auto c = std::size_t{0}; c < corners.size(); ++c) {
    auto const first = firstCorners[c];
    if (first == c) {
      corners[c].edge = edges.size();
      edges.push_back({.corner = c, .sharpness = corners[c].twin ? Real{0} : kInfiniteSharpness});
    } else {
      corners[c].edge = corners[first].edge;
    }
    ++edges[corners[c].edge].faces;
  }
}

void SubdivisionLevel::sharpen(SubdivisionTags const& tags) {
  sharpenEdges(tags.creases);
  for (auto const& [vertex, sharpness] : tags.corners) {
    auto& own = vertices[static_cast<std::size_t>(vertex)].sharpness;
    own = std::max(own, sharpness);
  }
}

void SubdivisionLevel::sharpenEdges(std::vector<SubdivisionTags::SharpEdge> creases) {
  for (auto& crease : creases) {
    std::ranges::sort(crease.ends);
  }
  std::ranges::sort(creases, {}, &SubdivisionTags::SharpEdge::ends);
  for (auto& edge : edges) {
    auto ends = std::array{faceVertices[edge.corner], faceVertices[corners[edge.corner].next]};
    std::ranges::sort(ends);
    for (auto const& crease : std::ranges::equal_range(creases, ends, {}, &SubdivisionTags::SharpEdge::ends)) {
      edge.sharpness = std::max(edge.sharpness, crease.sharpness);
    }
  }
}

void SubdivisionLevel::hideFaces(SubdivisionTags const& tags) {
  drawn.assign(faceCount(), true);
  for (auto const f : tags.holes) {
    drawn[static_cast<std::size_t>(f)] = false;
  }
  if (tags.interpolateBoundary) {
    return;
  }
  auto onBoundary = std::vector<bool>(vertexCount());
  for (auto const& edge : edges) {
    if (edge.faces == 1) {
      onBoundary[vertexOf(edge.corner)] = true;
      onBoundary[vertexOf(corners[edge.corner].next)] = true;
    }
  }
  for (auto c = std::size_t{0}; c < corners.size(); ++c) {
    if (onBoundary[vertexOf(c)]) {
      drawn[corners[c].face] = false;
    }
  }
}

// Child face c runs from corner c of the parent and its first edge takes the sharpness of the half edge there. The
// twin's child does the same for the other half of a joined edge. An edge that joins no faces is infinite already.
void SubdivisionLevel::inherit(SubdivisionLevel const& parent) {
  drawn.reserve(faceCount());
  for (auto c = std::size_t{0}; c < parent.corners.size(); ++c) {
    auto const& corner = parent.corners[c];
    auto const first = kQuadCorners * c;
    edges[corners[first].edge].sharpness = fallen(parent.edges[corner.edge].sharpness);
    drawn.push_back(parent.drawn[corner.face]);
  }
  for (auto v = std::size_t{0}; v < parent.vertexCount(); ++v) {
    vertices[v].sharpness = fallen(parent.vertices[v].sharpness);
  }
}

void SubdivisionLevel::harden() {
  for (auto& edge : edges) {
    edge.sharpness = hardened(edge.sharpness);
  }
  for (auto& vertex : vertices) {
    vertex.sharpness = hardened(vertex.sharpness);
  }
}

void SubdivisionLevel::gatherSides() {
  auto order = std::vector<std::size_t>(corners.size());
  std::iota(order.begin(), order.end(), std::size_t{0});
  std::ranges::stable_sort(order, {}, [this](std::size_t c) { return vertexOf(c); });
  auto met = std::vector<bool>(corners.size());
  cornerSides.resize(corners.size());
  ringCorners.reserve(corners.size());
  for (auto const c : order) {
    if (met[c]) {
      continue;
    }
    // Fills vertexSides up to this vertex, so it and each unused vertex before it start at the next side. A vertex
    // already entered keeps its first side.
    vertexSides.resize(vertexOf(c) + 1, sideCount());
    auto const first = ringCorners.size();
    appendSide(sideStart(c), kSharpNow, ringCorners);
    for (auto const corner : std::span(ringCorners).subspan(first)) {
      met[corner] = true;
      cornerSides[corner] = sideCount();
    }
    sideStarts.push_back(ringCorners.size());
  }
  // The end of the last vertex's sides and an empty range for each unused vertex after it.
  vertexSides.resize(vertexCount() + 1, sideCount());
}

void SubdivisionLevel::chooseRules() {
  for (auto v = std::size_t{0}; v < vertexCount(); ++v) {
    if (!cornersAt(v).empty()) {
      vertices[v].rule = ruleAt(v, kSharpNow);
    }
  }
}

// The first corner in ring order of the side that holds corner: back across smooth edges as far as they go.
std::size_t SubdivisionLevel::sideStart(std::size_t corner) const {
  auto start = corner;
  while (!isSharp(corners[start].edge, kSharpNow)) {
    start = corners[*corners[start].twin].next;
    if (start == corner) {
      break;
    }
  }
  return start;
}

// Appends the corners from start in ring order, up to an edge sharper than floor or until the ring closes.
void SubdivisionLevel::appendSide(std::size_t start, Real floor, std::vector<std::size_t>& run) const {
  auto corner = start;
  do {
    run.push_back(corner);
    if (isSharp(backEdge(corner), floor)) {
      break;
    }
    corner = *turned(corner);
  } while (corner != start);
}

std::span<std::size_t const> SubdivisionLevel::sideCorners(std::size_t side) const {
  return std::span(ringCorners).subspan(sideStarts[side], sideStarts[side + 1] - sideStarts[side]);
}

std::span<std::size_t const> SubdivisionLevel::cornersAt(std::size_t v) const {
  auto const first = sideStarts[vertexSides[v]];
  return std::span(ringCorners).subspan(first, sideStarts[vertexSides[v + 1]] - first);
}

bool SubdivisionLevel::isSharp(std::size_t edge, Real floor) const { return edges[edge].sharpness > floor; }

std::vector<std::size_t> SubdivisionLevel::sharpEdges(std::size_t v, Real floor) const {
  auto sharp = std::vector<std::size_t>();
  for (auto const corner : cornersAt(v)) {
    for (auto const half : std::array{corner, corners[corner].previous}) {
      auto const e = corners[half].edge;
      if (edges[e].corner == half && isSharp(e, floor)) {
        sharp.push_back(e);
      }
    }
  }
  return sharp;
}

bool SubdivisionLevel::isOneRing(std::size_t v) const {
  auto const faces = cornersAt(v);
  auto corner = turned(faces.front());
  for (auto i = std::size_t{1}; i < faces.size(); ++i) {
    if (!corner || corner == faces.front()) {
      return false;
    }
    corner = turned(*corner);
  }
  return corner == faces.front();
}

// Whether the sides that start at a sharp edge hold every face and each ends on another sharp edge.
bool SubdivisionLevel::runsBetweenCreases(std::size_t v, Real floor) const {
  auto run = std::vector<std::size_t>();
  for (auto const start : cornersAt(v)) {
    if (!isSharp(corners[start].edge, floor)) {
      continue;
    }
    appendSide(start, floor, run);
    if (backEdge(run.back()) == corners[start].edge) {
      return false;
    }
  }
  return run.size() == cornersAt(v).size();
}

SubdivisionLevel::Rule SubdivisionLevel::ruleAt(std::size_t v, Real floor) const {
  if (vertices[v].sharpness > floor || cornersAt(v).size() == 1) {
    return {.kind = Rule::Kind::Corner};
  }
  auto const sharp = sharpEdges(v, floor);
  if (sharp.size() <= 1 && isOneRing(v)) {
    return {.kind = Rule::Kind::Smooth};
  }
  if (sharp.size() == 2 && runsBetweenCreases(v, floor)) {
    return {.kind = Rule::Kind::Crease, .edges = {sharp[0], sharp[1]}};
  }
  return {.kind = Rule::Kind::Corner};
}

// The mean of the sharpnesses at vertex v that this step takes to 0, the vertex's own among them.
std::optional<Real> SubdivisionLevel::fallingSharpness(std::size_t v) const {
  auto falling = std::vector<Real>();
  auto const take = [&falling](Real sharpness) {
    if (sharpness > kSharpNow && sharpness <= kSharpNextLevel) {
      falling.push_back(sharpness);
    }
  };
  take(vertices[v].sharpness);
  for (auto const e : sharpEdges(v, kSharpNow)) {
    take(edges[e].sharpness);
  }
  if (falling.empty()) {
    return std::nullopt;
  }
  return std::reduce(falling.begin(), falling.end()) / static_cast<Real>(falling.size());
}

std::optional<std::size_t> SubdivisionLevel::turned(std::size_t corner) const {
  return corners[corners[corner].previous].twin;
}

std::size_t SubdivisionLevel::vertexCount() const { return vertices.size(); }

std::size_t SubdivisionLevel::faceCount() const { return faceStarts.size() - 1; }

std::span<int const> SubdivisionLevel::face(std::size_t i) const {
  return std::span(faceVertices).subspan(faceStarts[i], faceStarts[i + 1] - faceStarts[i]);
}

bool SubdivisionLevel::isDrawn(std::size_t i) const { return drawn[i]; }

std::size_t SubdivisionLevel::sideCount() const { return sideStarts.size() - 1; }

std::size_t SubdivisionLevel::sideVertex(std::size_t side) const { return vertexOf(sideCorners(side).front()); }

std::span<std::size_t const> SubdivisionLevel::faceSides(std::size_t i) const {
  return std::span(cornerSides).subspan(faceStarts[i], faceStarts[i + 1] - faceStarts[i]);
}

std::size_t SubdivisionLevel::cornerCount() const { return corners.size(); }

std::size_t SubdivisionLevel::firstCorner(std::size_t i) const { return faceStarts[i]; }

std::size_t SubdivisionLevel::vertexOf(std::size_t corner) const {
  return static_cast<std::size_t>(faceVertices[corner]);
}

std::size_t SubdivisionLevel::backEdge(std::size_t corner) const { return corners[corners[corner].previous].edge; }

std::size_t SubdivisionLevel::edgeRow(std::size_t edge) const { return vertexCount() + edge; }

std::size_t SubdivisionLevel::edgePoint(std::size_t corner) const { return edgeRow(corners[corner].edge); }

std::size_t SubdivisionLevel::facePoint(std::size_t corner) const {
  return vertexCount() + edges.size() + corners[corner].face;
}

std::size_t SubdivisionLevel::refinedVertexCount() const { return vertexCount() + edges.size() + faceCount(); }

std::vector<int> SubdivisionLevel::childFaces() const {
  auto children = std::vector<int>();
  children.reserve(kQuadCorners * corners.size());
  for (auto c = std::size_t{0}; c < corners.size(); ++c) {
    children.insert(children.end(), {faceVertices[c], static_cast<int>(edgePoint(c)), static_cast<int>(facePoint(c)),
                                     static_cast<int>(edgePoint(corners[c].previous))});
  }
  return children;
}

std::optional<SubdivisionLevel> SubdivisionLevel::refined() const {
  if (std::cmp_greater(refinedVertexCount(), std::numeric_limits<int>::max())) {
    return std::nullopt;
  }
  auto const sizes = std::vector<int>(corners.size(), static_cast<int>(kQuadCorners));
  auto next = SubdivisionLevel();
  next.vertices.resize(refinedVertexCount());
  if (!next.addFaces(sizes, childFaces())) {
    return std::nullopt;
  }
  next.joinEdges();
  next.inherit(*this);
  next.gatherSides();
  next.chooseRules();
  return next;
}

std::vector<Real> SubdivisionLevel::refineVarying(std::span<Real const> values, std::size_t width) const {
  auto next = std::vector<Real>(refinedVertexCount() * width);
  std::ranges::copy(values, next.begin());
  for (auto e = std::size_t{0}; e < edges.size(); ++e) {
    auto const first = edges[e].corner;
    for (auto const end : std::array{vertexOf(first), vertexOf(corners[first].next)}) {
      addScaled(row(next, edgeRow(e), width), row(values, end, width), Real{0.5});
    }
  }
  for (auto c = std::size_t{0}; c < corners.size(); ++c) {
    addScaled(row(next, facePoint(c), width), row(values, vertexOf(c), width),
              Real{1} / static_cast<Real>(face(corners[c].face).size()));
  }
  return next;
}

std::vector<Real> SubdivisionLevel::refineFaceVarying(std::span<Real const> values, std::size_t width) const {
  auto means = std::vector<Real>(faceCount() * width);
  for (auto c = std::size_t{0}; c < corners.size(); ++c) {
    addScaled(row(means, corners[c].face, width), row(values, c, width),
              Real{1} / static_cast<Real>(face(corners[c].face).size()));
  }
  auto next = std::vector<Real>(kQuadCorners * corners.size() * width);
  for (auto c = std::size_t{0}; c < corners.size(); ++c) {
    auto const first = kQuadCorners * c;
    auto const own = row(values, c, width);
    std::ranges::copy(own, row(next, first, width).begin());
    setMidpoint(row(next, first + 1, width), own, row(values, corners[c].next, width));
    std::ranges::copy(row(means, corners[c].face, width), row(next, first + 2, width).begin());
    setMidpoint(row(next, first + 3, width), own, row(values, corners[c].previous, width));
  }
  return next;
}

std::vector<Real> SubdivisionLevel::refineVertex(std::span<Real const> values, std::size_t width) const {
  auto next = refineVarying(values, width);
  for (auto v = std::size_t{0}; v < vertexCount(); ++v) {
    if (!cornersAt(v).empty()) {
      moveVertex(v, row(next, v, width), next);
    }
  }
  moveEdges(next, width);
  return next;
}

// point holds V on entry. Where the rule changes as sharpness falls, the result blends the old rule's and the new
// one's, weighted w and 1 - w with w the mean of the sharpnesses that reach 0.
void SubdivisionLevel::moveVertex(std::size_t v, std::span<Real> point, std::span<Real const> next) const {
  auto const weight = fallingSharpness(v);
  if (!weight) {
    applyRule(point, v, vertices[v].rule, next);
    return;
  }
  auto later = std::vector<Real>(point.begin(), point.end());
  applyRule(later, v, ruleAt(v, kSharpNextLevel), next);
  applyRule(point, v, vertices[v].rule, next);
  scale(point, *weight);
  addScaled(point, later, 1 - *weight);
}

// point holds V on entry. A corner stays.
void SubdivisionLevel::applyRule(std::span<Real> point, std::size_t v, Rule const& rule,
                                 std::span<Real const> next) const {
  if (rule.kind == Rule::Kind::Smooth) {
    smoothPoint(point, v, next);
  } else if (rule.kind == Rule::Kind::Crease) {
    blendCrease(point, next, {edgeRow(rule.edges[0]), edgeRow(rule.edges[1])}, kCreaseStepWeight);
  }
}

// The vertex point is (Q + 2R + (n - 3)V) / n, with Q the mean of the n face points and R the mean of the n edge
// midpoints.
void SubdivisionLevel::smoothPoint(std::span<Real> point, std::size_t v, std::span<Real const> next) const {
  auto const faces = cornersAt(v);
  auto const n = static_cast<Real>(faces.size());
  scale(point, (n - 3) / n);
  for (auto const corner : faces) {
    addScaled(point, row(next, facePoint(corner), point.size()), 1 / (n * n));
    addScaled(point, row(next, edgePoint(corner), point.size()), 2 / (n * n));
  }
}

// The edge point is the mean of the edge's two ends and two face points. Sharpness s moves it to
// s midpoint + (1 - s) smooth, the midpoint itself from 1 up.
void SubdivisionLevel::moveEdges(std::vector<Real>& next, std::size_t width) const {
  auto const midpointWeight = [this](std::size_t edge) { return std::min(edges[edge].sharpness, Real{1}); };
  for (auto e = std::size_t{0}; e < edges.size(); ++e) {
    scale(row(next, edgeRow(e), width), (1 + midpointWeight(e)) / 2);
  }
  for (auto c = std::size_t{0}; c < corners.size(); ++c) {
    addScaled(row(next, edgePoint(c), width), row(next, facePoint(c), width),
              (1 - midpointWeight(corners[c].edge)) / 4);
  }
}

// The limit masks are for quads. A level with another face applies them to the values of one refinement, whose first
// rows are this level's vertices. Sharpness left on the level counts as infinite there.
std::vector<Real> SubdivisionLevel::maskValues(std::span<Real const> values, std::size_t width) const {
  if (allQuads) {
    return std::vector<Real>(values.begin(), values.end());
  }
  auto hard = *this;
  hard.harden();
  return hard.refineVertex(values, width);
}

SubdivisionLevel::Neighbours SubdivisionLevel::neighbours(std::size_t corner) const {
  auto const previous = corners[corner].previous;
  if (!allQuads) {
    return {edgePoint(corner), facePoint(corner), edgePoint(previous)};
  }
  auto const next = corners[corner].next;
  return {vertexOf(next), vertexOf(corners[next].next), vertexOf(previous)};
}

// The row of maskValues() at the far end of an edge from vertex v.
std::size_t SubdivisionLevel::farRow(std::size_t edge, std::size_t v) const {
  if (!allQuads) {
    return edgeRow(edge);
  }
  auto const first = edges[edge].corner;
  auto const start = vertexOf(first);
  return start == v ? vertexOf(corners[first].next) : start;
}

// The limit point of a smooth vertex is (n^2 V + 4 sum E_i + sum D_i) / (n (n + 5)).
void SubdivisionLevel::smoothLimit(std::span<Real> point, std::size_t v, std::span<Real const> source) const {
  auto const faces = cornersAt(v);
  auto const n = static_cast<Real>(faces.size());
  scale(point, n * n);
  for (auto const corner : faces) {
    auto const at = neighbours(corner);
    addScaled(point, row(source, at.edge, point.size()), kLimitEdgeWeight);
    addScaled(point, row(source, at.diagonal, point.size()), Real{1});
  }
  scale(point, 1 / (n * (n + 5)));
}

std::vector<Real> SubdivisionLevel::limit(std::span<Real const> values, std::size_t width) const {
  auto const source = maskValues(values, width);
  auto result = std::vector<Real>(values.begin(), values.end());
  for (auto v = std::size_t{0}; v < vertexCount(); ++v) {
    if (cornersAt(v).empty()) {
      continue;
    }
    auto const point = row(result, v, width);
    std::ranges::copy(row(source, v, width), point.begin());
    auto const& rule = vertices[v].rule;
    if (rule.kind == Rule::Kind::Smooth) {
      smoothLimit(point, v, source);
    } else if (rule.kind == Rule::Kind::Crease) {
      blendCrease(point, source, {farRow(rule.edges[0], v), farRow(rule.edges[1], v)}, kCreaseLimitWeight);
    }
  }
  return result;
}

std::vector<std::optional<GMANVector>> SubdivisionLevel::limitNormals(std::span<Real const> points) const {
  auto const source = maskValues(points, kPointWidth);
  auto normals = std::vector<std::optional<GMANVector>>();
  normals.reserve(sideCount());
  auto spokes = std::vector<SubdivisionSpoke>();
  for (auto side = std::size_t{0}; side < sideCount(); ++side) {
    auto const centre = pointAt(source, sideVertex(side));
    spokes.clear();
    for (auto const corner : sideCorners(side)) {
      auto const at = neighbours(corner);
      spokes.push_back({pointAt(source, at.edge) - centre, pointAt(source, at.diagonal) - centre,
                        pointAt(source, at.back) - centre});
    }
    normals.push_back(sideNormal(side, spokes));
  }
  return normals;
}

std::optional<GMANVector> SubdivisionLevel::sideNormal(std::size_t side,
                                                       std::span<SubdivisionSpoke const> spokes) const {
  auto const kind = vertices[sideVertex(side)].rule.kind;
  if (kind == Rule::Kind::Smooth) {
    return smoothNormal(spokes);
  }
  if (spokes.size() == 1) {
    return oneFaceNormal(spokes.front());
  }
  if (kind == Rule::Kind::Crease) {
    return creaseNormal(spokes);
  }
  if (isTwoFaceRing(side)) {
    return std::nullopt;
  }
  return cornerNormal(spokes);
}

// The two products of a ring of two faces cancel. Their sum is zero by this test, where fused multiply-adds would leave
// noise.
bool SubdivisionLevel::isTwoFaceRing(std::size_t side) const {
  auto const faces = sideCorners(side);
  return faces.size() == 2 && backEdge(faces.back()) == corners[faces.front()].edge;
}

std::vector<SubdivisionArc> SubdivisionLevel::drawnArcs(std::span<Real const> points) const {
  auto const ends = limit(points, kPointWidth);
  auto const next = refineVertex(points, kPointWidth);
  auto const onSurface = drawnEdges();
  auto arcs = std::vector<SubdivisionArc>();
  arcs.reserve(edges.size());
  for (auto e = std::size_t{0}; e < edges.size(); ++e) {
    if (!onSurface[e]) {
      continue;
    }
    auto const first = edges[e].corner;
    auto const start = pointAt(ends, vertexOf(first));
    auto const end = pointAt(ends, vertexOf(corners[first].next));
    arcs.push_back({start, arcMiddle(e, next), end});
  }
  return arcs;
}

std::vector<bool> SubdivisionLevel::drawnEdges() const {
  auto onSurface = std::vector<bool>(edges.size());
  for (auto const& corner : corners) {
    if (drawn[corner.face]) {
      onSurface[corner.edge] = true;
    }
  }
  return onSurface;
}

// An infinite crease runs on through its edge point, whose limit is (4V + A + B) / 6. Any other edge joins two faces
// and is smooth once its sharpness has ended.
GMANVector SubdivisionLevel::arcMiddle(std::size_t edge, std::span<Real const> next) const {
  auto const first = edges[edge].corner;
  auto const centre = pointAt(next, edgeRow(edge));
  auto const ends = pointAt(next, vertexOf(first)) + pointAt(next, vertexOf(corners[first].next));
  if (edges[edge].sharpness >= kInfiniteSharpness) {
    return (centre * kCreaseLimitWeight + ends) / (kCreaseLimitWeight + 2);
  }
  auto const second = *corners[first].twin;
  auto const faces = pointAt(next, facePoint(first)) + pointAt(next, facePoint(second));
  auto const beside = adjacentEdgePoints(first, next) + adjacentEdgePoints(second, next);
  return (centre * kEdgeLimitWeight + (ends + faces) * kLimitEdgeWeight + beside) / kEdgeLimitDivisor;
}

// The edge points before and after the corner's edge round its face.
GMANVector SubdivisionLevel::adjacentEdgePoints(std::size_t corner, std::span<Real const> next) const {
  auto const before = edgePoint(corners[corner].previous);
  auto const after = edgePoint(corners[corner].next);
  return pointAt(next, before) + pointAt(next, after);
}

} // namespace gman
