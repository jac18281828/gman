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
#include <string_view>
#include <utility>
#include <vector>

#include "gman/export.h"
#include "gmancolor.h"
#include "gmandictionary.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmantransform.h"
#include "gmanvector.h"
#include "ri.h"

namespace gman {

// Newell's method: the face normal as the sum of every edge's
// contribution, rather than the cross product of two edges at one
// arbitrarily chosen vertex. Correct for any simple planar polygon,
// including one where three consecutive vertices form a reflex corner.
// Not normalized -- its magnitude is twice the ring's own area.
GMAN_EXPORT GMANVector newellNormal(std::vector<GMANPoint> const& ring);

// True for a ring too small or too thin to shade or intersect: fewer than
// three vertices, or a Newell normal whose magnitude, against the ring's
// own bounding-box extent, reads as a sliver rather than a real face.
GMAN_EXPORT bool isDegeneratePolygon(std::vector<GMANPoint> const& ring);

// The dictionary every standard RI_* token (e.g. RI_P) resolves against,
// shared by both renderers so each parameter list is read with the same
// token IDs it was built with. Must not be mutated concurrently: callers
// only look tokens up in this instance.
GMAN_EXPORT GMANDictionary& standardDictionary();

// The ring's largest bounding-box side, in whichever of x, y or z spans it
// widest. A coincidence tolerance that judges a ring's area or an edge
// length against this extent, rather than against an absolute constant,
// reads a sliver a million times longer than it is wide the same way at any
// scale.
GMAN_EXPORT RtFloat boundingBoxExtent(std::vector<GMANPoint> const& ring);

// pl's token array for token, cast to RtFloat*: NULL when pl carries no
// such token, non-NULL otherwise. token must be one standardDictionary()
// pre-registers (RI_P, RI_PW, RI_S, RI_T, RI_ST), so getTokenId finds it.
inline RtFloat* floatArray(GMANParameterList const& pl, RtToken token) {
  return (RtFloat*)pl.getPointer(standardDictionary().getTokenId(token));
}

// Each of count points' own resolved (s, t): entry i defaults to (p[3i],
// p[3i+1]), overridden by "st" (both components), then by "s" and "t"
// (each its own component). p is non-null and holds 3 * count floats. The
// one definition of the rule every polygon and ray-polygon face resolves
// its texture coordinates through.
GMAN_EXPORT std::vector<std::pair<RtFloat, RtFloat>> polygonTexCoords(GMANParameterList const& pl, RtFloat const* p,
                                                                      std::size_t count);

// Each of pointCount points' own "N" in camera space, unit length, or zero
// where a point's "N" is zero: entry i is point i's normal, turned by the
// inverse transpose of t's transform. The one definition of which "N" a
// polygon request's renderers read. Empty when the request carries no "N",
// when its "N" is neither vertex nor varying or does not hold 3 * pointCount
// floats (each of the last two warns, and the request shades flat), and when
// t's transform has no inverse.
GMAN_EXPORT std::vector<GMANVector> cameraSpacePointNormals(GMANParameterList const& parameters, std::size_t pointCount,
                                                            GMANTransform const& t);

// A polygon request's own "Cs" or "Os", spread over the request's faces and
// points by the storage class it was declared with. A request that carries
// none, or one whose value is unusable, spreads nothing: at answers empty and
// the attribute's colour or opacity applies.
struct GMAN_EXPORT PolygonColors {
  enum class Spread { none, constant, uniform, point };

  Spread spread = Spread::none;
  std::vector<GMANColor> values;

  // The colour the request gives a face's point: face is the mesh's own
  // face index (GMANPolygonMesh::face), point the index into the mesh's
  // points(), never the point's slot within its face. A constant value
  // answers every face and point, a uniform value its face and a per-point
  // value its point. Empty when the spread is none and when the value the
  // spread would read lies outside values: a constant with no value, a face
  // or point past the last value.
  std::optional<GMANColor> at(std::size_t face, std::size_t point) const;
};

// The one definition of which "Cs" or "Os" a polygon request's renderers
// read: token is RI_CS or RI_OS, pointCount the mesh's points and faceCount
// its faces. The first parameter named token decides, as
// GMANParameterList::storageClass and floats answer. Constant takes one
// colour, uniform faceCount, vertex and varying pointCount. A request with
// no such parameter spreads nothing. A facevarying one, or one whose length
// is not its class's count, spreads nothing and logs one warning per call:
// each polygon request calls this once per token.
GMAN_EXPORT PolygonColors polygonColors(GMANParameterList const& parameters, std::string_view token,
                                        std::size_t pointCount, std::size_t faceCount);

} // namespace gman
