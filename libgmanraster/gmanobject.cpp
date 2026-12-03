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

gman::Owned<GMANPrimitive> GMANObject::clone() const {
  auto copy = gman::make<GMANObject>();
  copy->bbox = bbox;

  std::unordered_map<GMANVertex const*, GMANVertex*> copiedVertex;
  for (GMANVertex const& vertex : vertices()) {
    copiedVertex.emplace(&vertex, copy->addVertex(gman::make<GMANVertex>(vertex)));
  }

  for (GMANBody const& body : bodies()) {
    auto* const bodyCopy = copy->addBody(gman::make<GMANBody>(body.getReflectance(), body.getEmittance()));
    for (GMANSurface const& surface : body.surfaces()) {
      auto* const surfaceCopy = bodyCopy->addSurface(gman::make<GMANSurface>(bodyCopy));
      for (GMANFace const& face : surface.faces()) {
        std::array<GMANVertex*, GMAN_NFACE_VERTS> corners;
        for (auto i = 0; i < GMAN_NFACE_VERTS; ++i) {
          const auto found = copiedVertex.find(face.getVertex(i));
          if (found == copiedVertex.end()) {
            throw GMANError(RIE_BUG, RIE_SEVERE, "A face corner is not one of its object's vertices.");
          }
          corners[i] = found->second;
        }
        surfaceCopy->addFace(gman::make<GMANFace>(face, corners.data(), surfaceCopy));
      }
    }
  }
  return copy;
}
