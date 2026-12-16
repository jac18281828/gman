/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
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

#include <ranges>
#include <utility>
#include <vector>

#include "gman/rasterexport.h"
#include "gmanbody.h"
#include "gmanface.h"
#include "gmanowned.h"
#include "gmanprimitive.h"
#include "gmanray.h"
#include "gmansurface.h"
#include "gmanvertex.h"
#include "ri.h"

/*
 * RenderMan API GMANObject
 *
 * An object is composed of one or more bodies, which it owns, and the
 * vertices the faces of those bodies borrow as corners, which it owns too.
 *
 */

class GMANRASTER_EXPORT GMANObject : public GMANPrimitive {
private:
  std::vector<gman::Owned<GMANVertex>> vertexOwners; // vertices

  std::vector<gman::Owned<GMANBody>> bodyOwners; // body's

  GMANObject* next; // next instance

public:
  GMANObject(); // default constructor

  GMANObject(GMANObject const&) = delete;
  GMANObject& operator=(GMANObject const&) = delete;

  ~GMANObject(); // default destructor

  // intersection test
  // return the surface that intersects the ray or NULL
  const GMANSurface* intersects(const GMANRay& ray);

  //
  // return a pointer to a handle for this object
  RtObjectHandle* getHandle();

  // A copy holding its own bodies, surfaces, faces and vertices, in the same
  // order. Each copied face borrows the copy's vertices at the positions its
  // source borrows the object's, and the copy's instance link is null.
  gman::Owned<GMANPrimitive> clone() const override;

  GMANObject* getNext() { return next; };
  RtVoid setNext(GMANObject* o) { next = o; };

  // The bodies, in the order added; the object owns each.
  auto bodies() const {
    return bodyOwners |
           std::views::transform([](gman::Owned<GMANBody> const& body) -> GMANBody const& { return *body; });
  }

  // Appends body and takes ownership. Returns the stored body, which stays
  // valid until the object dies; an empty owner adds nothing and returns
  // null.
  GMANBody* addBody(gman::Owned<GMANBody> body) {
    if (!body) {
      return nullptr;
    }
    bodyOwners.push_back(std::move(body));
    return bodyOwners.back().get();
  }

  // The vertices, in the order added; the object owns each. Faces of the
  // object's bodies borrow their corners from them.
  auto vertices() const {
    return vertexOwners |
           std::views::transform([](gman::Owned<GMANVertex> const& vertex) -> GMANVertex const& { return *vertex; });
  }

  // Appends vertex and takes ownership. Returns the stored vertex, which
  // stays valid until the object dies; an empty owner adds nothing and
  // returns null.
  GMANVertex* addVertex(gman::Owned<GMANVertex> vertex) {
    if (!vertex) {
      return nullptr;
    }
    vertexOwners.push_back(std::move(vertex));
    return vertexOwners.back().get();
  }
};
