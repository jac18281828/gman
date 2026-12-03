/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2001, 2000, 1999 by John Cairns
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

#pragma once

#include <cstddef>
#include <ranges>
#include <utility>
#include <vector>

#include "gmanerror.h"
#include "gmanface.h"
#include "gmanowned.h"
#include "gmanpoint.h"
#include "gmanray.h"
#include "ri.h"

// forward declaration of body
class GMANBody;

/*
 * RenderMan API GMANSurface
 *
 * A surface owns a list of primitive object types.
 *
 * A primitive is a face or quad.
 *
 */

class GMANSurface {
protected:
  GMANPoint center;

  GMANBody* parentBody;

  std::vector<gman::Owned<GMANFace>> faceOwners; // faces

public:
  // default constructor
  GMANSurface(GMANBody* p) { parentBody = p; };

  // The faces, in the order added; the surface owns each.
  auto faces() const {
    return faceOwners |
           std::views::transform([](gman::Owned<GMANFace> const& face) -> GMANFace const& { return *face; });
  }

  // Appends face and takes ownership. Returns the stored face, which stays
  // valid until the surface dies; an empty owner adds nothing and returns
  // null.
  GMANFace* addFace(gman::Owned<GMANFace> face) {
    if (!face) {
      return nullptr;
    }
    faceOwners.push_back(std::move(face));
    return faceOwners.back().get();
  }

  // test all faces for intersection and return one if it does
  const GMANFace* intersects(const GMANRay& /*ray*/) {
    for ([[maybe_unused]] auto const& face : faces()) {
      // FIXME test face for intersection
    }

    return NULL;
  };

  // return unsent flux
  RtFloat getUnsentFlux(RtVoid) { throw GMANError(RIE_SYSTEM, RIE_ERROR, "Not implemented"); }

  // return the parent body
  GMANBody* getParent(RtVoid) { return parentBody; };

  const GMANPoint& getCenter(RtVoid) const { return center; };
};
