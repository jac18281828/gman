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

#include <climits>
#include <cstddef>
#include <numeric>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "gmandictionary.h"
#include "gmanlog.h"
#include "gmanparameterlist.h"
#include "gmanpolygon.h"
#include "gmanpolygonmesh.h"
#include "gmanpolygonmeshfactory.h"
#include "gmanreal.h"
#include "ri.h"

namespace {

// loopOffsets[k] is where loop k's own run of point indices starts in
// loopIndices, k counting sequentially across every face's own loops in
// (face, loop) order; the last entry is the total point-index count.
std::vector<std::size_t> loopOffsetsFrom(std::vector<int> const& faceLoopCounts) {
  std::vector<std::size_t> offsets;
  offsets.reserve(faceLoopCounts.size() + 1);
  offsets.push_back(0);
  for (int const count : faceLoopCounts) {
    offsets.push_back(offsets.back() + (std::size_t)count);
  }
  return offsets;
}

// The first negative nverts[i] in nverts[0, count), then an nverts sum
// above INT_MAX / 3: the rule pair Polygon, GeneralPolygon and the two
// Points requests each apply to their own nverts. Warns once naming
// request and the broken rule and returns std::nullopt on failure; on
// success returns the validated sum.
std::optional<long long> validateNvertsSum(char const* request, int count, int const* nverts) {
  long long total = 0;
  for (int i = 0; i < count; i++) {
    if (nverts[i] < 0) {
      warning("{}: nverts[{}] = {} is negative; ignoring.", request, i, nverts[i]);
      return std::nullopt;
    }
    total += nverts[i];
  }
  if (total > (long long)INT_MAX / 3) {
    warning("{}: nverts sums to {}, times 3 overflows RtInt; ignoring.", request, total);
    return std::nullopt;
  }
  return total;
}

} // namespace

namespace gman {

// PointsPolygons, PointsGeneralPolygons and SubdivisionMesh's shared rules,
// applied to nverts[0, nvertsLen) and the verts it indexes: the first negative
// nverts[i], an nverts sum above INT_MAX / 3, the first negative verts[i],
// then a vertex count (1 + max(verts)) whose triple overflows RtInt. On
// success, sets facevarying (sum nverts) and vertex and returns true; on
// failure, warns once naming request and the broken rule and returns
// false.
bool validatePointsIndices(char const* request, int nvertsLen, int const* nverts, int const* verts, int& facevarying,
                           int& vertex) {
  std::optional<long long> const total = validateNvertsSum(request, nvertsLen, nverts);
  if (!total) {
    return false;
  }

  long long maxVert = -1;
  for (long long i = 0; i < *total; i++) {
    if (verts[i] < 0) {
      warning("{}: verts[{}] = {} is negative; ignoring.", request, i, verts[i]);
      return false;
    }
    if (verts[i] > maxVert) {
      maxVert = verts[i];
    }
  }
  long long const vertexCount = maxVert + 1;
  if (vertexCount * 3 > (long long)INT_MAX) {
    warning("{}: vertex count {} (1 + max(verts)), times 3 overflows "
            "RtInt; ignoring.",
            request, vertexCount);
    return false;
  }

  facevarying = (int)*total;
  vertex = (int)vertexCount;
  return true;
}

} // namespace gman

GMANPolygonMesh::GMANPolygonMesh(GMANParameterList parameterList, std::size_t pointCount,
                                 std::vector<int> faceLoopCounts, std::vector<std::size_t> faceOffsets,
                                 std::vector<int> loopIndices)
    : parameterList(std::move(parameterList)), pointCount(pointCount), faceLoopCounts(std::move(faceLoopCounts)),
      faceOffsets(std::move(faceOffsets)), loopIndices(std::move(loopIndices)),
      loopOffsets(loopOffsetsFrom(this->faceLoopCounts)) {}

std::span<gman::Real const> GMANPolygonMesh::points() const {
  gman::Real const* const p = gman::floatArray(parameterList, RI_P);
  if (p == nullptr) {
    return {};
  }
  return std::span<gman::Real const>(p, 3 * pointCount);
}

std::size_t GMANPolygonMesh::faceCount() const { return faceOffsets.empty() ? 0 : faceOffsets.size() - 1; }

std::span<int const> GMANPolygonMesh::face(std::size_t i) const {
  return std::span<int const>(faceLoopCounts.data() + faceOffsets[i], faceOffsets[i + 1] - faceOffsets[i]);
}

std::span<int const> GMANPolygonMesh::loop(std::size_t i, std::size_t j) const {
  std::size_t const k = faceOffsets[i] + j;
  return std::span<int const>(loopIndices.data() + loopOffsets[k], loopOffsets[k + 1] - loopOffsets[k]);
}

GMANParameterList const& GMANPolygonMesh::parameters() const { return parameterList; }

namespace gman {

std::optional<GMANPolygonMesh> polygonMesh(int nverts, GMANDictionary& dictionary, int n, RtToken tokens[],
                                           RtPointer parms[], int const* counts) {
  if (!validateNvertsSum("Polygon", 1, &nverts)) {
    return std::nullopt;
  }

  GMANParameterList list(dictionary, n, tokens, parms, nverts, nverts, 1, 1, counts);
  if (floatArray(list, RI_P) == nullptr) {
    return std::nullopt;
  }

  std::vector<int> faceLoopCounts{nverts};
  std::vector<std::size_t> faceOffsets{0, 1};
  std::vector<int> loopIndices((std::size_t)nverts);
  std::iota(loopIndices.begin(), loopIndices.end(), int{0});

  return GMANPolygonMesh(std::move(list), (std::size_t)nverts, std::move(faceLoopCounts), std::move(faceOffsets),
                         std::move(loopIndices));
}

std::optional<GMANPolygonMesh> generalPolygonMesh(int nloops, int const nverts[], GMANDictionary& dictionary, int n,
                                                  RtToken tokens[], RtPointer parms[], int const* counts) {
  if (nloops < 1) {
    warning("GeneralPolygon: nloops = {} is invalid; ignoring.", nloops);
    return std::nullopt;
  }

  std::optional<long long> const total = validateNvertsSum("GeneralPolygon", nloops, nverts);
  if (!total) {
    return std::nullopt;
  }
  int const vertex = (int)*total;

  GMANParameterList list(dictionary, n, tokens, parms, vertex, vertex, 1, vertex, counts);
  if (floatArray(list, RI_P) == nullptr) {
    return std::nullopt;
  }

  std::vector<int> faceLoopCounts(nverts, nverts + nloops);
  std::vector<std::size_t> faceOffsets{0, (std::size_t)nloops};
  std::vector<int> loopIndices((std::size_t)vertex);
  std::iota(loopIndices.begin(), loopIndices.end(), int{0});

  return GMANPolygonMesh(std::move(list), (std::size_t)vertex, std::move(faceLoopCounts), std::move(faceOffsets),
                         std::move(loopIndices));
}

std::optional<GMANPolygonMesh> pointsPolygonsMesh(int npolys, int const nverts[], int const verts[],
                                                  GMANDictionary& dictionary, int n, RtToken tokens[],
                                                  RtPointer parms[], int const* counts) {
  if (npolys < 0) {
    warning("PointsPolygons: npolys = {} is invalid; ignoring.", npolys);
    return std::nullopt;
  }

  int facevarying = 0, vertex = 0;
  if (!validatePointsIndices("PointsPolygons", npolys, nverts, verts, facevarying, vertex)) {
    return std::nullopt;
  }

  GMANParameterList list(dictionary, n, tokens, parms, vertex, vertex, npolys, facevarying, counts);
  if (floatArray(list, RI_P) == nullptr) {
    return std::nullopt;
  }

  std::vector<int> faceLoopCounts(nverts, nverts + npolys);
  std::vector<std::size_t> faceOffsets((std::size_t)npolys + 1);
  std::iota(faceOffsets.begin(), faceOffsets.end(), std::size_t{0});
  std::vector<int> loopIndices(verts, verts + facevarying);

  return GMANPolygonMesh(std::move(list), (std::size_t)vertex, std::move(faceLoopCounts), std::move(faceOffsets),
                         std::move(loopIndices));
}

std::optional<GMANPolygonMesh> pointsGeneralPolygonsMesh(int npolys, int const nloops[], int const nverts[],
                                                         int const verts[], GMANDictionary& dictionary, int n,
                                                         RtToken tokens[], RtPointer parms[], int const* counts) {
  if (npolys < 0) {
    warning("PointsGeneralPolygons: npolys = {} is invalid; ignoring.", npolys);
    return std::nullopt;
  }

  long long totalLoops = 0;
  for (int i = 0; i < npolys; i++) {
    if (nloops[i] < 1) {
      warning("PointsGeneralPolygons: nloops[{}] = {} is invalid; ignoring.", i, nloops[i]);
      return std::nullopt;
    }
    totalLoops += nloops[i];
  }
  if (totalLoops > (long long)INT_MAX) {
    warning("PointsGeneralPolygons: nloops sums to {}, overflows RtInt; ignoring.", totalLoops);
    return std::nullopt;
  }

  int facevarying = 0, vertex = 0;
  if (!validatePointsIndices("PointsGeneralPolygons", (int)totalLoops, nverts, verts, facevarying, vertex)) {
    return std::nullopt;
  }

  GMANParameterList list(dictionary, n, tokens, parms, vertex, vertex, npolys, facevarying, counts);
  if (floatArray(list, RI_P) == nullptr) {
    return std::nullopt;
  }

  std::vector<int> faceLoopCounts(nverts, nverts + totalLoops);
  std::vector<std::size_t> faceOffsets((std::size_t)npolys + 1);
  faceOffsets[0] = 0;
  for (int i = 0; i < npolys; i++) {
    faceOffsets[(std::size_t)i + 1] = faceOffsets[(std::size_t)i] + (std::size_t)nloops[i];
  }
  std::vector<int> loopIndices(verts, verts + facevarying);

  return GMANPolygonMesh(std::move(list), (std::size_t)vertex, std::move(faceLoopCounts), std::move(faceOffsets),
                         std::move(loopIndices));
}

} // namespace gman
