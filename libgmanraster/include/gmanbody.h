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

#include <ranges>
#include <utility>
#include <vector>

#include "gmancolor.h"
#include "gmanowned.h"
#include "gmansurface.h"

/*
 * RenderMan API GMANBody
 *
 * A body is a single complete spatial entity made
 * up of surfaces, which it owns.
 *
 */

class GMANBody {
  GMANColor reflectance; // object reflectivity
  GMANColor emittance;   // object emittivity

  std::vector<gman::Owned<GMANSurface>> surfaceOwners; // surfaces in body

public:
  GMANBody(const GMANColor& ref, const GMANColor& emit); // default constructor

  const GMANColor& getReflectance(RtVoid) const { return reflectance; };

  const GMANColor& getEmittance(RtVoid) const { return emittance; };

  // The surfaces, in the order added; the body owns each.
  auto surfaces() const {
    return surfaceOwners | std::views::transform(
                               [](gman::Owned<GMANSurface> const& surface) -> GMANSurface const& { return *surface; });
  }

  // Appends surface and takes ownership. Returns the stored surface, which
  // stays valid until the body dies; an empty owner adds nothing and returns
  // null.
  GMANSurface* addSurface(gman::Owned<GMANSurface> surface) {
    if (!surface) {
      return nullptr;
    }
    surfaceOwners.push_back(std::move(surface));
    return surfaceOwners.back().get();
  }
};
