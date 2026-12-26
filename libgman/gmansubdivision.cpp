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
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <optional>
#include <span>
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
constexpr auto kLimitEdgeWeight = Real{4};

struct HalfEdge {
  std::pair<int, int> ends;
  std::size_t corner = 0;
};

// A face's two neighbours of a vertex, relative to the vertex.
struct Spoke {
  GMANVector edge;
  GMANVector diagonal;
};

bool isFace(std::span<int const> indices, std::size_t vertexCount) {
  auto sorted = std::vector<int>(indices.begin(), indices.end());
  std::ranges::sort(sorted);
  return sorted.front() >= 0 && std::cmp_less(sorted.back(), vertexCount) &&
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

void scale(std::span<Real> values, Real factor) {
  std::ranges::transform(values, values.begin(), [factor](Real value) { return value * factor; });
}

GMANVector pointAt(std::span<Real const> points, std::size_t i) {
  return GMANVector(row(points, i, kPointWidth).data());
}

// A limit tangent of a ring of n faces: the sum over i of A c_i E_i + (c_i + c_(i+1)) D_i, with c_i = cos(2 pi i / n).
// A phase of -1 turns the weights one step round the ring and gives the second tangent.
GMANVector tangent(std::span<Spoke const> spokes, Real phase) {
  auto const step = 2 * std::numbers::pi_v<Real> / static_cast<Real>(spokes.size());
  auto const first = std::cos(step);
  auto const edgeWeight = 1 + first + std::cos(step / 2) * std::sqrt(2 * (9 + first));
  auto sum = GMANVector();
  for (auto i = std::size_t{0}; i < spokes.size(); ++i) {
    auto const turn = static_cast<Real>(i) + phase;
    auto const here = std::cos(step * turn);
    auto const after = std::cos(step * (turn + 1));
    sum = sum + spokes[i].edge * (edgeWeight * here) + spokes[i].diagonal * (here + after);
  }
  return sum;
}

std::optional<GMANVector> surfaceNormal(std::span<Spoke const> spokes) {
  return normalized(tangent(spokes, Real{0}).cross(tangent(spokes, Real{-1})));
}

} // namespace

std::optional<SubdivisionLevel> SubdivisionLevel::of(std::size_t vertexCount, std::span<int const> faceSizes,
                                                     std::span<int const> faceVertices) {
  auto level = SubdivisionLevel();
  level.fans.resize(vertexCount);
  if (!level.addFaces(faceSizes, faceVertices) || !level.joinTwins()) {
    return std::nullopt;
  }
  level.numberEdges();
  level.gatherFans();
  for (auto const& fan : level.fans) {
    if (fan && !level.isOneRing(*fan)) {
      return std::nullopt;
    }
  }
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

// Every half edge needs one that runs back along it. Half edges that run the same way get the same twin, so two corners
// at their far end turn to one corner and isOneRing is false there.
bool SubdivisionLevel::joinTwins() {
  auto halves = std::vector<HalfEdge>();
  halves.reserve(corners.size());
  for (auto c = std::size_t{0}; c < corners.size(); ++c) {
    halves.push_back({{faceVertices[c], faceVertices[corners[c].next]}, c});
  }
  std::ranges::sort(halves, {}, &HalfEdge::ends);
  for (auto const& half : halves) {
    auto const back = std::pair(half.ends.second, half.ends.first);
    auto const found = std::ranges::lower_bound(halves, back, {}, &HalfEdge::ends);
    if (found == halves.end() || found->ends != back) {
      return false;
    }
    corners[half.corner].twin = found->corner;
  }
  return true;
}

void SubdivisionLevel::numberEdges() {
  for (auto c = std::size_t{0}; c < corners.size(); ++c) {
    auto const twin = corners[c].twin;
    corners[c].edge = c < twin ? edgeCount++ : corners[twin].edge;
  }
}

void SubdivisionLevel::gatherFans() {
  for (auto c = std::size_t{0}; c < corners.size(); ++c) {
    auto& fan = fans[vertexOf(c)];
    if (!fan) {
      fan = Fan{.corner = c};
    }
    ++fan->faces;
  }
}

bool SubdivisionLevel::isOneRing(Fan const& fan) const {
  auto corner = fan.corner;
  for (auto i = std::size_t{1}; i < fan.faces; ++i) {
    corner = turned(corner);
    if (corner == fan.corner) {
      return false;
    }
  }
  return turned(corner) == fan.corner;
}

std::size_t SubdivisionLevel::turned(std::size_t corner) const { return corners[corners[corner].previous].twin; }

std::size_t SubdivisionLevel::vertexCount() const { return fans.size(); }

std::size_t SubdivisionLevel::faceCount() const { return faceStarts.size() - 1; }

std::span<int const> SubdivisionLevel::face(std::size_t i) const {
  return std::span(faceVertices).subspan(faceStarts[i], faceStarts[i + 1] - faceStarts[i]);
}

std::size_t SubdivisionLevel::vertexOf(std::size_t corner) const {
  return static_cast<std::size_t>(faceVertices[corner]);
}

std::size_t SubdivisionLevel::edgePoint(std::size_t corner) const { return vertexCount() + corners[corner].edge; }

std::size_t SubdivisionLevel::facePoint(std::size_t corner) const {
  return vertexCount() + edgeCount + corners[corner].face;
}

std::size_t SubdivisionLevel::refinedVertexCount() const { return vertexCount() + edgeCount + faceCount(); }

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
  return of(refinedVertexCount(), sizes, childFaces());
}

// Each edge has two corners, one at either end, so half of each corner's value sums to the edge's midpoint.
std::vector<Real> SubdivisionLevel::refineVarying(std::span<Real const> values, std::size_t width) const {
  auto next = std::vector<Real>(refinedVertexCount() * width);
  std::ranges::copy(values, next.begin());
  for (auto c = std::size_t{0}; c < corners.size(); ++c) {
    auto const corner = row(values, vertexOf(c), width);
    addScaled(row(next, edgePoint(c), width), corner, Real{0.5});
    addScaled(row(next, facePoint(c), width), corner, Real{1} / static_cast<Real>(face(corners[c].face).size()));
  }
  return next;
}

std::vector<Real> SubdivisionLevel::refineVertex(std::span<Real const> values, std::size_t width) const {
  auto next = refineVarying(values, width);
  smoothVertices(next, width);
  smoothEdges(next, width);
  return next;
}

// The vertex point is (Q + 2R + (n - 3)V) / n, with Q the mean of the n face points and R the mean of the n edge
// midpoints.
void SubdivisionLevel::smoothVertices(std::vector<Real>& next, std::size_t width) const {
  for (auto v = std::size_t{0}; v < vertexCount(); ++v) {
    if (fans[v]) {
      auto const n = static_cast<Real>(fans[v]->faces);
      scale(row(next, v, width), (n - 3) / n);
    }
  }
  for (auto c = std::size_t{0}; c < corners.size(); ++c) {
    auto const n = static_cast<Real>(fans[vertexOf(c)]->faces);
    auto const vertex = row(next, vertexOf(c), width);
    addScaled(vertex, row(next, facePoint(c), width), 1 / (n * n));
    addScaled(vertex, row(next, edgePoint(c), width), 2 / (n * n));
  }
}

// The edge point is the mean of the edge's two ends and two face points.
void SubdivisionLevel::smoothEdges(std::vector<Real>& next, std::size_t width) const {
  for (auto e = std::size_t{0}; e < edgeCount; ++e) {
    scale(row(next, vertexCount() + e, width), Real{0.5});
  }
  for (auto c = std::size_t{0}; c < corners.size(); ++c) {
    addScaled(row(next, edgePoint(c), width), row(next, facePoint(c), width), Real{0.25});
  }
}

// The limit masks are for quads. A level with another face applies them to the values of one refinement, whose first
// rows are this level's vertices.
std::vector<Real> SubdivisionLevel::maskValues(std::span<Real const> values, std::size_t width) const {
  if (allQuads) {
    return std::vector<Real>(values.begin(), values.end());
  }
  return refineVertex(values, width);
}

std::vector<SubdivisionLevel::Neighbours> SubdivisionLevel::ring(Fan const& fan) const {
  auto around = std::vector<Neighbours>();
  around.reserve(fan.faces);
  auto corner = fan.corner;
  for (auto i = std::size_t{0}; i < fan.faces; ++i) {
    auto const next = corners[corner].next;
    around.push_back(allQuads ? Neighbours{vertexOf(next), vertexOf(corners[next].next)}
                              : Neighbours{edgePoint(corner), facePoint(corner)});
    corner = turned(corner);
  }
  return around;
}

// The limit point is (n^2 V + 4 sum E_i + sum D_i) / (n (n + 5)).
std::vector<Real> SubdivisionLevel::limit(std::span<Real const> values, std::size_t width) const {
  auto const source = maskValues(values, width);
  auto result = std::vector<Real>(values.begin(), values.end());
  for (auto v = std::size_t{0}; v < vertexCount(); ++v) {
    if (!fans[v]) {
      continue;
    }
    auto const n = static_cast<Real>(fans[v]->faces);
    auto const point = row(result, v, width);
    std::ranges::copy(row(source, v, width), point.begin());
    scale(point, n * n);
    for (auto const& at : ring(*fans[v])) {
      addScaled(point, row(source, at.edge, width), kLimitEdgeWeight);
      addScaled(point, row(source, at.diagonal, width), Real{1});
    }
    scale(point, 1 / (n * (n + 5)));
  }
  return result;
}

// The weights of each tangent sum to zero, so every neighbour is taken relative to the vertex.
std::vector<std::optional<GMANVector>> SubdivisionLevel::limitNormals(std::span<Real const> points) const {
  auto const source = maskValues(points, kPointWidth);
  auto normals = std::vector<std::optional<GMANVector>>(vertexCount());
  for (auto v = std::size_t{0}; v < vertexCount(); ++v) {
    if (!fans[v] || fans[v]->faces < kMinimumNormalFaces) {
      continue;
    }
    auto const centre = pointAt(source, v);
    auto spokes = std::vector<Spoke>();
    spokes.reserve(fans[v]->faces);
    for (auto const& at : ring(*fans[v])) {
      spokes.push_back({pointAt(source, at.edge) - centre, pointAt(source, at.diagonal) - centre});
    }
    normals[v] = surfaceNormal(spokes);
  }
  return normals;
}

} // namespace gman
