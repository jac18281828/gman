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

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

#include "gmanreal.h"
#include "gmanvector.h"

namespace gman {

/// The RISpec tags of a Catmull-Clark cage. A sharpness of zero or less is smooth, one of 10 or more is infinite and
/// any other falls by 1 at each level. Where tags name an edge or a vertex twice, the sharpest wins.
struct SubdivisionTags {
  struct SharpEdge {
    std::array<int, 2> ends; // in either order
    Real sharpness;
  };
  struct SharpVertex {
    int vertex;
    Real sharpness;
  };
  std::vector<SharpEdge> creases; // a pair with no edge between them has no effect
  std::vector<SharpVertex> corners;
  std::vector<int> holes;           // faces
  bool interpolateBoundary = false; // draws the faces that touch a boundary edge
};

// A face of a side, relative to the side's vertex: the far ends of its two edges and the corner opposite.
struct SubdivisionSpoke {
  GMANVector edge;
  GMANVector diagonal;
  GMANVector back;
};

// An edge of a level: the limit points of its two ends, and the point the surface passes midway if every finite crease
// ends on this level.
struct SubdivisionArc {
  GMANVector start;
  GMANVector middle;
  GMANVector end;
};

/// The topology of one level of a Catmull-Clark cage with its creases, corners, holes and boundaries.
///
/// Two faces join across an edge when they wind opposite ways along it. Every other edge is an infinite crease: a
/// boundary, an edge of three or more faces and an edge of two faces that wind alike.
///
/// A side is the faces at a vertex that join across its smooth edges. A crease splits them, so a point has one normal
/// for each side and one position.
///
/// Values, such as points or colours, are flat lists of `width` Reals per vertex or, for refineFaceVarying, per face
/// corner, held apart from the topology, so one level refines every list. Every list must hold exactly `width` Reals
/// for each of the vertexCount() vertices or cornerCount() corners; no call checks it.
class SubdivisionLevel {
public:
  /// The level of vertexCount vertices whose face i takes the next faceSizes[i] indices of faceVertices. Empty when a
  /// face has fewer than three corners, the sizes do not sum to the count of faceVertices or an index, in the faces or
  /// the tags, is out of range or repeats within a face.
  static std::optional<SubdivisionLevel> of(std::size_t vertexCount, std::span<int const> faceSizes,
                                            std::span<int const> faceVertices, SubdivisionTags const& tags = {});

  std::size_t vertexCount() const;
  std::size_t faceCount() const;

  /// The vertices of face i in winding order, i < faceCount().
  std::span<int const> face(std::size_t i) const;

  /// Whether face i is part of the surface. A hole is not and, without interpolateBoundary, neither is a face with a
  /// vertex on a boundary edge. A face that is not still shapes its neighbours.
  bool isDrawn(std::size_t i) const;

  /// Sides are numbered by vertex, then in the order a walk of the faces first meets them.
  std::size_t sideCount() const;
  std::size_t sideVertex(std::size_t side) const;
  std::span<std::size_t const> faceSides(std::size_t i) const; // the side at each corner of face(i)

  /// Corners are numbered through the faces in order: corner k of face(i) is firstCorner(i) + k, i < faceCount(). On a
  /// level that of() builds, the corners follow faceVertices, the order in which a facevarying parameter lists its
  /// values.
  std::size_t cornerCount() const;
  std::size_t firstCorner(std::size_t i) const;

  /// The next level, all quads. Its vertices are this level's, then one per edge in the order a walk of the faces
  /// first meets them, then one per face. The children of face f follow those of face f - 1, and child k runs from
  /// corner k to the edge point after it, the face point and the edge point before it. A child is drawn when its parent
  /// is. Empty when it would have more vertices than an int can count.
  std::optional<SubdivisionLevel> refined() const;

  /// The Catmull-Clark values of the vertices of refined(). A vertex that no face uses keeps its value.
  std::vector<Real> refineVertex(std::span<Real const> values, std::size_t width) const;

  /// The linear values of the vertices of refined(): corners stay, an edge gets the mean of its ends and a face the
  /// mean of its corners.
  std::vector<Real> refineVarying(std::span<Real const> values, std::size_t width) const;

  /// The linear values of the corners of refined(). values holds `width` Reals per corner of this level and the result
  /// holds them per corner of refined(). A corner keeps its value, an edge point gets the mean of the edge's two ends
  /// and a face point the mean of the face's corners, all read from that one face. Faces that are not drawn hold values
  /// too. Two faces may hold different values at one vertex, which moves no point and splits no side. A value is final
  /// at any level and needs no limit. Each Real is averaged on its own, so a caller that passes normals normalizes what
  /// it reads.
  std::vector<Real> refineFaceVarying(std::span<Real const> values, std::size_t width) const;

  /// The value of each vertex on the limit surface, where sharpness left on the level counts as infinite. A vertex that
  /// no face uses keeps its value.
  std::vector<Real> limit(std::span<Real const> values, std::size_t width) const;

  /// One unit normal of the limit surface per side, pointing as newellNormal does for the side's faces. Sharpness left
  /// on the level counts as infinite. A side of one face at a crease or a corner takes that face's normal and a sharp
  /// point on a side of several faces takes the sum of theirs. Empty where a smooth vertex has fewer than three faces
  /// or the normal is zero. points holds three Reals per vertex.
  std::vector<std::optional<GMANVector>> limitNormals(std::span<Real const> points) const;

  /// An arc for each edge of a drawn face, in the order refined() numbers the edge points. points holds three Reals per
  /// vertex.
  std::vector<SubdivisionArc> drawnArcs(std::span<Real const> points) const;

private:
  // A corner of a face and the half edge from it to the next corner.
  struct Corner {
    std::size_t face = 0;
    std::size_t previous = 0;
    std::size_t next = 0;
    // The corner whose half edge runs back along this one, where two faces join.
    std::optional<std::size_t> twin = std::nullopt;
    std::size_t edge = 0;
  };

  struct Edge {
    std::size_t corner = 0; // the first whose half edge lies on it
    std::size_t faces = 0;
    Real sharpness = 0;
  };

  // How a vertex is placed. A crease also holds its two sharp edges.
  struct Rule {
    enum class Kind { Smooth, Crease, Corner };
    Kind kind = Kind::Smooth;
    std::array<std::size_t, 2> edges{};
  };

  struct Vertex {
    Real sharpness = 0;
    Rule rule;
  };

  // The rows of maskValues() around a corner: the far ends of its two edges and the point opposite it.
  struct Neighbours {
    std::size_t edge = 0;
    std::size_t diagonal = 0;
    std::size_t back = 0;
  };

  SubdivisionLevel() = default;

  bool addFaces(std::span<int const> faceSizes, std::span<int const> indices);
  void addFace(std::span<int const> indices);
  bool tagsInRange(SubdivisionTags const& tags) const;

  // Numbers the edges and makes twins of the two half edges on an edge that run opposite ways. Every other edge is an
  // infinite crease.
  void joinEdges();
  void join(std::size_t one, std::size_t other);
  void numberEdges(std::span<std::size_t const> firstCorners, std::size_t count);

  void sharpen(SubdivisionTags const& tags);
  void sharpenEdges(std::vector<SubdivisionTags::SharpEdge> creases);
  void hideFaces(SubdivisionTags const& tags);
  void inherit(SubdivisionLevel const& parent);
  void harden();

  void gatherSides();
  void chooseRules();
  std::size_t sideStart(std::size_t corner) const;
  void appendSide(std::size_t start, Real floor, std::vector<std::size_t>& run) const;
  std::span<std::size_t const> sideCorners(std::size_t side) const;
  std::span<std::size_t const> cornersAt(std::size_t v) const;

  // An edge is sharp above a floor of 0 on this level and above one of 1 on the next, as sharpness falls by 1.
  bool isSharp(std::size_t edge, Real floor) const;
  std::vector<std::size_t> sharpEdges(std::size_t v, Real floor) const;
  bool isOneRing(std::size_t v) const;
  bool runsBetweenCreases(std::size_t v, Real floor) const;
  Rule ruleAt(std::size_t v, Real floor) const;
  std::optional<Real> fallingSharpness(std::size_t v) const;

  // The vertex and edge passes of refineVertex over the linear values, the vertex pass first as it takes the edge
  // midpoints.
  void moveVertex(std::size_t v, std::span<Real> point, std::span<Real const> next) const;
  void applyRule(std::span<Real> point, std::size_t v, Rule const& rule, std::span<Real const> next) const;
  void smoothPoint(std::span<Real> point, std::size_t v, std::span<Real const> next) const;
  void moveEdges(std::vector<Real>& next, std::size_t width) const;

  void smoothLimit(std::span<Real> point, std::size_t v, std::span<Real const> source) const;

  // The corner at the same vertex in the next face of its ring, where the edge between them joins.
  std::optional<std::size_t> turned(std::size_t corner) const;

  std::size_t vertexOf(std::size_t corner) const;
  std::size_t backEdge(std::size_t corner) const;

  // The vertices of refined() on an edge, on a corner's edge and in its face.
  std::size_t edgeRow(std::size_t edge) const;
  std::size_t edgePoint(std::size_t corner) const;
  std::size_t facePoint(std::size_t corner) const;
  std::size_t refinedVertexCount() const;
  std::vector<int> childFaces() const;

  std::vector<Real> maskValues(std::span<Real const> values, std::size_t width) const;
  Neighbours neighbours(std::size_t corner) const;
  std::size_t farRow(std::size_t edge, std::size_t v) const;
  std::optional<GMANVector> sideNormal(std::size_t side, std::span<SubdivisionSpoke const> spokes) const;
  bool isTwoFaceRing(std::size_t side) const;

  std::vector<bool> drawnEdges() const; // one per edge
  // The middle of an edge's arc, from the values of the vertices of refined().
  GMANVector arcMiddle(std::size_t edge, std::span<Real const> next) const;
  GMANVector adjacentEdgePoints(std::size_t corner, std::span<Real const> next) const;

  std::vector<std::size_t> faceStarts{0}; // face i holds corners faceStarts[i] to faceStarts[i + 1]
  std::vector<int> faceVertices;          // the vertex of each corner
  std::vector<Corner> corners;
  std::vector<Edge> edges;
  std::vector<Vertex> vertices;
  std::vector<bool> drawn;                // one per face
  std::vector<std::size_t> ringCorners;   // every corner, by side and in ring order within one
  std::vector<std::size_t> sideStarts{0}; // side s holds ringCorners sideStarts[s] to sideStarts[s + 1]
  std::vector<std::size_t> vertexSides;   // vertex v has sides vertexSides[v] to vertexSides[v + 1]
  std::vector<std::size_t> cornerSides;   // the side of each corner
  bool allQuads = true;
};

} // namespace gman
