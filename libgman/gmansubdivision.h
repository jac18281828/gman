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

#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

#include "gmanreal.h"
#include "gmanvector.h"

namespace gman {

/// The topology of one level of a closed Catmull-Clark cage. A cage is closed when every edge has exactly two faces,
/// which wind opposite ways along it, and the faces around each vertex form one ring.
///
/// Values, such as points or colours, are flat lists of `width` Reals per vertex, held apart from the topology, so one
/// level refines every list. Every list must hold exactly width * vertexCount() Reals; no call checks it.
class SubdivisionLevel {
public:
  /// The level of vertexCount vertices whose face i takes the next faceSizes[i] indices of faceVertices. Empty when
  /// the cage is not closed, a face has fewer than three corners, the sizes do not sum to the count of faceVertices or
  /// an index is out of range or repeats within a face.
  static std::optional<SubdivisionLevel> of(std::size_t vertexCount, std::span<int const> faceSizes,
                                            std::span<int const> faceVertices);

  std::size_t vertexCount() const;
  std::size_t faceCount() const;

  /// The vertices of face i in winding order, i < faceCount().
  std::span<int const> face(std::size_t i) const;

  /// The next level, all quads. Its vertices are this level's, then one per edge in the order a walk of the faces
  /// first meets them, then one per face. The children of face f follow those of face f - 1, and child k runs from
  /// corner k to the edge point after it, the face point and the edge point before it. Empty when it would have more
  /// vertices than an int can count.
  std::optional<SubdivisionLevel> refined() const;

  /// The Catmull-Clark values of the vertices of refined(). A vertex that no face uses keeps its value.
  std::vector<Real> refineVertex(std::span<Real const> values, std::size_t width) const;

  /// The linear values of the vertices of refined(): corners stay, an edge gets the mean of its ends and a face the
  /// mean of its corners.
  std::vector<Real> refineVarying(std::span<Real const> values, std::size_t width) const;

  /// The value of each vertex on the limit surface. A vertex that no face uses keeps its value.
  std::vector<Real> limit(std::span<Real const> values, std::size_t width) const;

  /// The unit normal of the limit surface at each vertex, on the side that newellNormal gives for the faces around it.
  /// Empty where a vertex has fewer than three faces or the normal vanishes. points holds three Reals per vertex.
  std::vector<std::optional<GMANVector>> limitNormals(std::span<Real const> points) const;

private:
  // A corner of a face and the half edge from it to the next corner.
  struct Corner {
    std::size_t face = 0;
    std::size_t previous = 0;
    std::size_t next = 0;
    std::size_t twin = 0; // the corner whose half edge runs back along this one
    std::size_t edge = 0;
  };

  // The corners at one vertex: how many there are and one of them.
  struct Fan {
    std::size_t faces = 0;
    std::size_t corner = 0;
  };

  // A vertex's two neighbours in one face of its ring, as rows of maskValues().
  struct Neighbours {
    std::size_t edge = 0;
    std::size_t diagonal = 0;
  };

  SubdivisionLevel() = default;

  bool addFaces(std::span<int const> faceSizes, std::span<int const> indices);
  void addFace(std::span<int const> indices);
  bool joinTwins();
  void numberEdges();
  void gatherFans();
  bool isOneRing(Fan const& fan) const;

  // The two passes of refineVertex over the linear values, the vertex pass first as it takes the edge midpoints.
  void smoothVertices(std::vector<Real>& next, std::size_t width) const;
  void smoothEdges(std::vector<Real>& next, std::size_t width) const;

  // The corner at the same vertex in the next face of its ring.
  std::size_t turned(std::size_t corner) const;

  std::size_t vertexOf(std::size_t corner) const;

  // The vertices of refined() on a corner's edge and in its face.
  std::size_t edgePoint(std::size_t corner) const;
  std::size_t facePoint(std::size_t corner) const;
  std::size_t refinedVertexCount() const;
  std::vector<int> childFaces() const;

  std::vector<Real> maskValues(std::span<Real const> values, std::size_t width) const;
  std::vector<Neighbours> ring(Fan const& fan) const;

  std::vector<std::size_t> faceStarts{0}; // face i holds corners faceStarts[i] to faceStarts[i + 1]
  std::vector<int> faceVertices;          // the vertex of each corner
  std::vector<Corner> corners;
  std::vector<std::optional<Fan>> fans; // one per vertex, empty where no face uses it
  std::size_t edgeCount = 0;
  bool allQuads = true;
};

} // namespace gman
