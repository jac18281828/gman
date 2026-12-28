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
#include <functional>
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>

#include "gmaninvertiblematrix.h"
#include "gmanmatrix4.h"
#include "gmanpoint.h"
#include "gmanprimitive.h"
#include "gmanprimitives.h"
#include "gmanray.h"
#include "gmanraypolygon.h"
#include "gmanraypolygonmesh.h"
#include "gmanrayprimitive.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "gmanworld.h"

// One grid corner, shared by up to four elements. position and normal are
// camera space. inside is false only for a polygon grid node clipping
// found outside the polygon -- kept anyway so its cell's other corners
// still have four to interpolate between.
struct GMANRadiosityNode {
  GMANPoint position;
  GMANVector normal;
  bool inside = true;
};

// One grid cell: a facet over its four corner nodes -- two triangles, one
// at a pole cell where a corner pair coincides, so its own area is the
// other triangle's alone. corners follow the grid's own (u, v) winding:
// (i, j), (i+1, j), (i+1, j+1), (i, j+1).
struct GMANRadiosityElement {
  gman::Real area = 0;
  GMANPoint centre;
  GMANVector normal;
  std::array<std::size_t, 4> corners{};
  // True for a group of a mesh's small faces.
  bool grouped = false;
};

// locate()'s own answer: an element, and the nodes whose light the hit takes, each with its weight,
// the weights summing to 1. A quadric or cut polygon element gives its four corners, in the order of
// GMANRadiosityElement::corners, with the bilinear weights that reproduce the hit point from their
// positions. A grouped face gives the node of each group around the hit, and element is its own group.
struct GMANRadiosityLocation {
  std::size_t element = 0;
  std::vector<std::size_t> corners{};
  std::vector<gman::Real> weights{};
};

// surfacePoint()'s own answer, camera space: the true-surface point P,
// its unit normal N and the area density dA / (ds dt) across the element's
// grid cell. A quadric's N keeps the sign of its own normal, which names one
// side all over the shape; a polygon's N is its plane normal, which is a cut
// element's normal too. primitive is the one the point lies on, a face of a
// mesh.
struct GMANRadiositySurfacePoint {
  GMANPoint P;
  GMANVector N;
  gman::Real density = 0;
  GMANRayPrimitive const* primitive = nullptr;
};

/*
 * Dices every ray primitive a world holds into a camera-space
 * element mesh for a radiosity solver, and locates the element and the node
 * weights under any hit against one. Not GMAN_EXPORT: a test compiles
 * this object library's own sources directly rather than linking an
 * installed one, GMANRayTracer's own reason (renderers/raytracer/
 * gmanraytracerenderer.h).
 *
 * build() walks the world once, dicing each
 * primitive that is one of the seven quadric GMANRayPrimitive classes, a
 * GMANRayPolygon, or a GMANRayPolygonMesh. A mesh dices face by face,
 * through its own getFaceCount()/getFace(); each face is keyed for
 * locate() by its own address, the same address a GMANRayBVH hit reports.
 * Anything else -- an unsupported primitive, or a quadric whose
 * object-to-camera placement will not invert -- is skipped and counted
 * (getSkippedCount()). A degenerate polygon or mesh face is not skipped; it
 * dices to zero elements, since its own intersect() misses it too.
 *
 * A small face of a mesh, one with no hole and some area that would dice to
 * a single cell, shares an element with others: a group. The faces of a
 * group belong to one mesh, lie in one cell and face nearly the same way. A
 * cell is a cube of a grid fixed in world space, through build()'s
 * cameraToWorld, as wide as maxEdgeLength is in the world, and it holds a
 * face by the mean of the face's corners. In mesh order each face joins the
 * first group of its cell whose first face has a unit normal with a dot
 * product above 0.75 with its own, about 41 degrees, and otherwise begins a
 * group, so any two faces of a group lie under 90 degrees apart. A group's
 * area is the sum of its faces', its centre and normal their means by area,
 * and its four corners one node of its own at the centre, which sameNode
 * joins to no other. Elements are numbered in the order their first faces
 * come.
 *
 * Each other diced primitive or face gets an (nu + 1) x (nv + 1) node grid
 * and nu x nv elements. nu and nv are the smallest counts, capped at kMaxDivisions
 * each, that keep every element edge at or under build()'s own
 * maxEdgeLength, measured between camera-space corner nodes; an edge
 * collapsing to a point (a pole) is exempt. A quadric's nodes come from
 * GMANParametric::getLocation(u, v) through its own getObjectToCamera(),
 * u and v spanning [0, 1]; its node normals come from getNormal() through
 * the placement's inverse transpose (AGENTS.md's own normal-transform
 * rule), normalized. A polygon dices over an orthonormal in-plane basis
 * (e0 along its first non-degenerate edge, e1 = normal x e0) instead,
 * every cell clipped against the outer loop and, for a GeneralPolygon,
 * against each hole in turn -- a cell's own area is its clipped outer
 * area minus its clipped hole areas, and a cell whose net area falls at
 * or under the dicer's own minimum is dropped, the fate a cell entirely
 * outside the outer loop already meets. The kept elements sum to the
 * outer loop's own area minus its holes', up to rounding; holes are
 * assumed inside the outer loop and mutually non-overlapping
 * (RiGeneralPolygon's own contract), so no union is computed. A clipped
 * cell keeps its own four unclipped corner nodes regardless, each flagged
 * inside only when it falls inside the outer loop and outside every hole,
 * so it still has four to interpolate between.
 *
 * An element's own area is the sum of its two triangles' own areas: a
 * facet quantity, so its error against a curved primitive's true area
 * falls at second order in the edge length. Its normal is the unit
 * direction of the triangle pair's own area vector, sign-agreed with the
 * average of its corners' normals; its centre is the pair's
 * area-weighted centroid.
 *
 * locate() and visitNodes() are const and touch no shared mutable state, so
 * a solver and the ray tracer's own shading can call them from concurrent
 * gman::parallelFor workers. For a quadric hit, the element comes from
 * (hit.u, hit.v) clamped into the grid; for a polygon or cut mesh-face hit,
 * from the hit point's own in-plane coordinates. A grouped face's hit
 * blends the groups of its mesh in the eight cells whose centres surround
 * the point. Each weighs its cell's trilinear weight times the fourth power
 * of the cosine between the group's normal and the hit's shading normal, or
 * 0 past 90 degrees, and the hit's own group weighs 0.001 more. It returns
 * false for a primitive the mesh does not hold.
 */
class GMANRadiosityMesh {
public:
  // A bound on memory for a huge primitive, not a resolution guarantee: nu
  // and nv each stop growing here even if maxEdgeLength is not yet met.
  static constexpr std::size_t kMaxDivisions = 256;

  GMANRadiosityMesh();
  ~GMANRadiosityMesh();
  GMANRadiosityMesh(GMANRadiosityMesh const&) = delete;
  GMANRadiosityMesh& operator=(GMANRadiosityMesh const&) = delete;
  GMANRadiosityMesh(GMANRadiosityMesh&&) noexcept;
  GMANRadiosityMesh& operator=(GMANRadiosityMesh&&) noexcept;

  // cameraToWorld places the grid that groups small faces.
  void build(GMANWorld const& world, gman::Real maxEdgeLength, GMANMatrix4 const& cameraToWorld = GMANMatrix4());

  // The maxEdgeLength that build() was given.
  gman::Real getElementSize() const { return elementSize; }

  std::size_t getNodeCount() const { return nodes.size(); }
  std::size_t getElementCount() const { return elements.size(); }
  GMANRadiosityNode const& getNode(std::size_t index) const { return nodes[index]; }
  GMANRadiosityElement const& getElement(std::size_t index) const { return elements[index]; }

  // Primitives build() walked but could not dice: not one of the nine
  // supported classes, or a quadric singular under its own placement.
  std::size_t getSkippedCount() const { return skippedCount; }

  // Primitives build() diced with nu or nv at kMaxDivisions, whether that
  // matches what maxEdgeLength would call for exactly or the cap reduced
  // it: each face of a GMANRayPolygonMesh counts as one primitive here.
  std::size_t getCappedCount() const { return cappedCount; }

  // A hit beyond a quadric's or cut polygon's own extent, at any finite
  // distance, resolves to the nearest cell along each axis.
  bool locate(GMANHit const& hit, GMANRadiosityLocation& location) const;

  // Takes one node of a hit's light and its weight.
  using TakeNode = std::function<void(std::size_t node, gman::Real weight)>;

  // locate() without its location: calls take once for each node whose light
  // the hit takes, with weights not yet scaled to sum to 1, and returns the
  // hit's element. Nothing, with no call, where locate() returns false.
  std::optional<std::size_t> visitNodes(GMANHit const& hit, TakeNode const& take) const;

  // The ray primitive element was diced from: for a GMANRayPolygonMesh,
  // the face, the pointer a GMANRayBVH hit reports, and for a group its
  // first face, which carries the mesh's appearance.
  GMANRayPrimitive const* getElementPrimitive(std::size_t element) const;

  // The true surface at (s, t) in [0, 1]^2 across element's grid cell.
  // A quadric's point and normal are its own getLocation/getNormal at the
  // cell's (u, v), through its placement and the placement's inverse
  // transpose, and its density is |dP/ds x dP/dt| by central difference.
  // A polygon's point is the in-plane point, its normal the plane normal
  // and its density the full cell's area; false, with point untouched,
  // where that point lies outside the outer loop or inside a hole.
  //
  // A group of one face takes the points of a cut polygon's cell over that
  // face, false outside its outline. A point of a larger group lies on one of
  // its faces, its normal that face's and its density the group's area. (s, t)
  // names two shares in [0, 1]: that of the group's area lying before the point,
  // in the faces' running order, which picks the face, and that across the face
  // where the point stands. The 4 x 4 subgrid's centres take the middle of every
  // sixteenth of the area, and the 2 x 2 subgrid's take 1/8, 3/8, 5/8 and 7/8.
  // The point is drawn to the mean of the face's corners by one over the
  // sixteenths of the group's area that the face holds, all the way where it
  // holds one or less, and moved onto the face's plane.
  bool surfacePoint(std::size_t element, double s, double t, GMANRadiositySurfacePoint& point) const;

  // True when nodes a and b belong to the same primitive (for a
  // GMANRayPolygonMesh, the same face) and coincide within 1e-6 of its
  // GMANPrimitive::getMagnitude: a closed quadric's u seam and a pole's
  // row.
  // Groups are that relation's transitive closure, fixed at build().
  bool sameNode(std::size_t a, std::size_t b) const;

private:
  struct PrimitiveMesh;

  // Where an element came from: its primitiveMeshes index and grid cell, or
  // its group.
  struct ElementCell;

  struct GroupFace;
  struct Group;

  // A cube of the grid: the floor of a position in cells.
  using Cell = std::array<gman::Real, 3>;

  // Records each of the latest primitive's own elements' cells, read from
  // its cellToElement.
  void recordElementCells();

  // Joins each coincident node pair of the latest primitive into one
  // group in nodeGroups.
  void groupCoincidentNodes();

  // Common tail of diceParametric and dicePolygon: recordElementCells()
  // then groupCoincidentNodes() over the primitive just appended.
  void finishPrimitiveMesh();

  // The quad-facet element over four corner node indices, already
  // appended to nodes. A pole cell -- two adjacent corners coincident --
  // degrades one of its two triangles to zero area on its own; see the
  // .cpp for why that needs no separate case.
  GMANRadiosityElement buildFacetElement(std::array<std::size_t, 4> const& corners) const;

  // Dices primitive, already known to be one of the nine diceable
  // classes; returns false on the one further way it can still fail (a
  // quadric whose placement will not invert).
  bool diceOne(GMANPrimitive const* primitive, gman::Real maxEdgeLength);

  void diceParametric(GMANPrimitive const* primitive, GMANParametric const& parametric,
                      gman::InvertibleMatrix const& objectToCamera, gman::Real maxEdgeLength);

  // Appends a parametric primitive's own nu x nv facet elements over its
  // freshly appended node grid, recording each cell's index in
  // cellToElement.
  void appendParametricElements(std::size_t nu, std::size_t nv, std::size_t nodeOffset,
                                std::vector<std::size_t>& cellToElement);

  void dicePolygon(GMANRayPolygon const& polygon, gman::Real maxEdgeLength);

  // Groups mesh's small faces and dices each other one as its own
  // GMANRayPolygon, each face keyed for visitNodes() by its own address.
  void diceMesh(GMANRayPolygonMesh const& mesh, gman::Real maxEdgeLength);

  // Adds face, of the mesh whose cells are meshCells[mesh], to a group.
  void joinGroup(std::size_t mesh, GMANRayPolygon const& face);

  // Fills the element of a group that has all its faces, and gives it its node.
  void finishGroup(std::size_t group);

  // Where a camera-space point lies on the grid, in cells.
  GMANPoint gridPosition(GMANPoint const& point) const;

  // The group branch of surfacePoint.
  GMANRadiositySurfacePoint groupSurfacePoint(Group const& group, gman::WideReal s, gman::WideReal t) const;

  // visitNodes() for a hit on a face of own.
  void blendGroups(Group const& own, GMANHit const& hit, TakeNode const& take) const;

  // The polygon branch of surfacePoint: the in-plane point and plane
  // normal, false when the point falls outside the outer loop or inside a
  // hole.
  bool polygonSurfacePoint(PrimitiveMesh const& mesh, ElementCell const& cell, double s, double t,
                           GMANRadiositySurfacePoint& point) const;

  // The quadric branch of surfacePoint: point and normal from
  // getLocation/getNormal, density by central difference.
  GMANRadiositySurfacePoint quadricSurfacePoint(PrimitiveMesh const& mesh, ElementCell const& cell, double s,
                                                double t) const;

  std::vector<GMANRadiosityNode> nodes;
  std::vector<GMANRadiosityElement> elements;
  std::vector<PrimitiveMesh> primitiveMeshes;
  // What a hit primitive leads to: a primitiveMeshes index, or a groups index.
  struct Owner {
    std::size_t index = 0;
    bool isGroup = false;
  };
  // Each diced primitive's and grouped face's Owner. Looked up and never iterated, so no address
  // reaches an answer.
  std::unordered_map<GMANPrimitive const*, Owner> ownerOf{};
  std::vector<ElementCell> elementCells;

  std::vector<Group> groups;
  // Per mesh, the groups of each cell, looked up and never iterated.
  std::vector<std::map<Cell, std::vector<std::size_t>>> meshCells{};
  GMANMatrix4 toWorld{};
  gman::Real cellSize = 0;

  // Per node, the lowest node index of its sameNode group.
  std::vector<std::size_t> nodeGroups;
  gman::Real elementSize = 0;
  std::size_t skippedCount = 0;
  std::size_t cappedCount = 0;
};
