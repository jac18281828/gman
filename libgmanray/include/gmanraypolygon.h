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
#include <utility>
#include <vector>

#include "gman/rayexport.h"
#include "gmanbbox.h"
#include "gmancolor.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanprimitive.h"
#include "gmanprimitives.h"
#include "gmanray.h"
#include "gmanrayprimitive.h"
#include "gmanreal.h"
#include "gmanvector.h"

namespace gman {

// The componentwise min and max of vertices, exact and unbounded for none.
// Already camera space (RiPolygonV bakes the CTM in before the factory
// returns), so unlike every other ray primitive's bound it needs no corner
// transform.
GMANBBox polygonBBox(std::vector<GMANPoint> const& vertices);

// Each point's own resolved (s, t): default its own object-space "P" (x,
// y, the pre-CTM floats a request's factory itself reads), "st" then
// "s"/"t" overriding, GMANRasterPrimitiveFactory's own polygon rule
// (resolvePolygonTextureCoordinates). Returns count entries of (0, 0) when
// pl carries no "P". A GMANRayPolygon's own texCoords and a mesh's shared
// point pool both resolve through this one function.
std::vector<std::pair<Real, Real>> resolvePointTexCoords(GMANParameterList const& pl, std::size_t count);

} // namespace gman

class GMANRayPolygonMesh;

class GMANRAY_EXPORT GMANRayPolygon : public GMANRayPrimitive, public GMANPolygon {
  friend class GMANRayPolygonMesh;

public:
  // outer's vertices are already in camera space, transformed once per
  // vertex by the caller: a polygon is flat, so its transformed vertices
  // are its whole geometry and no per-ray matrix work is needed. Captured
  // by value, so a caller need not keep its transform alive past the call.
  // Direct construction only, with no holes -- every polygon request's
  // face builds through the texCoords constructor below.
  GMANRayPolygon(std::vector<GMANPoint> outer, GMANParameterList pl);

  // outer is the boundary loop, each entry of holes a loop cut out of it.
  // Each loop is tested even-odd on its own, exactly, along the ray; a ray
  // hits when it passes through the outer loop, its boundary included, and
  // through no hole's interior, so a ray on a hole's rim hits. texCoords
  // resolve from pl's own leading entries, the outer loop's flat "P" slots
  // -- the same rule the one-loop constructor uses. Direct construction
  // only, as above.
  GMANRayPolygon(std::vector<GMANPoint> outer, std::vector<std::vector<GMANPoint>> holes, GMANParameterList pl);

  // Every polygon request's face builds this way: outerTexCoords,
  // outerNormals, outerColors and outerOpacities are already gathered per
  // vertex, since no flat pl indexes this face's vertices by local slot.
  // outerNormals are camera-space unit normals, one per outer-loop vertex, or
  // empty for a face with none; a hit then reports their barycentric blend
  // across its fan triangle as GMANHit::shadingNormal, and normal stays the
  // face's own. outerColors and outerOpacities are the primitive's own "Cs"
  // and "Os" at each outer-loop vertex, one per vertex or empty for a face
  // with none; a hit then reports their barycentric blend across its fan
  // triangle as GMANHit::Cs and GMANHit::Os, and empty ones leave both empty.
  GMANRayPolygon(std::vector<GMANPoint> outer, std::vector<std::vector<GMANPoint>> holes,
                 std::vector<std::pair<gman::Real, gman::Real>> outerTexCoords,
                 std::vector<GMANVector> outerNormals = {}, std::vector<GMANColor> outerColors = {},
                 std::vector<GMANColor> outerOpacities = {});

  bool intersect(GMANRay const& ray, GMANHit& hit) const override;

  // A copy that belongs to no mesh: getMesh() is null, whatever this face's
  // is, until a mesh takes it.
  gman::Owned<GMANPrimitive> clone() const override;

  // vertices, the camera-space outer loop a renderer dices, in RiPolygonV's
  // own winding.
  std::vector<GMANPoint> const& getOuterLoop() const { return vertices; }

  // normal, the polygon's own plane normal (see the constructor).
  GMANVector const& getPlaneNormal() const { return normal; }

  // holes, each a loop RiGeneralPolygon cuts from the outer boundary,
  // tested even-odd on its own (see the constructor).
  std::vector<std::vector<GMANPoint>> const& getHoles() const { return holes; }

  // degenerate: whether the constructor found vertices and normal to
  // describe no real face.
  bool isDegenerate() const { return degenerate; }

  // The mesh whose constructor took this face, or null for a face built
  // outside a mesh. Two faces of one polygon request share it, so it is the
  // identity a hit's face and the face a shading point lies on compare by.
  GMANRayPolygonMesh const* getMesh() const { return mesh; }

private:
  GMANRayPolygonMesh const* mesh = nullptr;

  // The plane, the Newell normal and the degeneracy test all come from
  // this loop alone. A ray hits when it passes through this loop, its
  // boundary included, and through the interior of no loop in holes, each
  // loop tested on its own -- no bridging, no combined crossing count.
  std::vector<GMANPoint> vertices;
  std::vector<std::vector<GMANPoint>> holes;

  // The Newell normal, unit length, and whether vertices even describes a
  // real face -- both computed once here rather than per ray.
  GMANVector normal;
  bool degenerate;

  // Each outer-loop vertex's own resolved (s, t) -- default its
  // object-space "P", "st" then "s"/"t" overriding,
  // GMANRasterPrimitiveFactory's own polygon rule -- computed once here
  // rather than per ray. Every entry is (0, 0) when pl carries no "P"
  // (direct construction bypassing the primitive factory). Holes carry no
  // texCoords: a hit lands outside every hole.
  std::vector<std::pair<gman::Real, gman::Real>> texCoords;

  std::vector<GMANVector> vertexNormals;
  std::vector<GMANColor> vertexColors;
  std::vector<GMANColor> vertexOpacities;

  // Computes degeneracy and the unit Newell normal from vertices --
  // the outer loop alone, regardless of how many holes it carries. Shared
  // by every constructor once vertices/holes are set.
  void initGeometry();
};
