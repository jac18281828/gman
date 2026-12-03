/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2001, 2000, 1999  John Cairns
 *
 * Author: John Cairns <john@2ad.com>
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

#include <array>
#include <cstddef>
#include <unordered_map>

#include "gmanbody.h"
#include "gmanerror.h"
#include "gmanface.h"
#include "gmanobject.h"
#include "gmanowned.h"
#include "gmanprimitive.h"
#include "gmansurface.h"
#include "gmanvertex.h"
#include "ri.h"

/*
 * RenderMan API GMANObject
 *
 */

// default constructor
GMANObject::GMANObject() : GMANPrimitive() { next = NULL; };

// default destructor
GMANObject::~GMANObject() = default;

namespace {

using VertexCopies = std::unordered_map<GMANVertex const*, GMANVertex*>;

std::array<GMANVertex*, GMAN_NFACE_VERTS> copiedCorners(GMANFace const& face, VertexCopies const& copies) {
  auto corners = std::array<GMANVertex*, GMAN_NFACE_VERTS>();
  for (auto i = 0; i < GMAN_NFACE_VERTS; ++i) {
    const auto found = copies.find(face.getVertex(i));
    if (found == copies.end()) {
      throw GMANError(RIE_BUG, RIE_SEVERE, "A face corner is not one of its object's vertices.");
    }
    corners[i] = found->second;
  }
  return corners;
}

} // namespace

gman::Owned<GMANPrimitive> GMANObject::clone() const {
  auto copy = gman::make<GMANObject>();
  copy->bbox = bbox;

  auto copiedVertex = VertexCopies();
  for (auto const& vertex : vertices()) {
    copiedVertex.emplace(&vertex, copy->addVertex(gman::make<GMANVertex>(vertex)));
  }

  for (auto const& body : bodies()) {
    auto* const bodyCopy = copy->addBody(gman::make<GMANBody>(body.getReflectance(), body.getEmittance()));
    for (auto const& surface : body.surfaces()) {
      auto* const surfaceCopy = bodyCopy->addSurface(gman::make<GMANSurface>(bodyCopy));
      for (auto const& face : surface.faces()) {
        auto corners = copiedCorners(face, copiedVertex);
        surfaceCopy->addFace(gman::make<GMANFace>(face, corners.data(), surfaceCopy));
      }
    }
  }
  return copy;
}
