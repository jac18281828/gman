/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
 *
 */
/*---------------------------------------------------------
 * Author:
   Copyright (C) Lionel Joseph Lacour 2000, 2001
   December 2000  First release
  ---------------------------------------------------------
  Primitives datas storage.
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

#include "gman/export.h"
#include "gmanbbox.h"
#include "gmanowned.h"
#include "gmanreal.h"

/*
 * RenderMan API GMANPrimitive
 *
 */

class GMAN_EXPORT GMANPrimitive {
public:
  virtual ~GMANPrimitive(); // default destructor

  // The bound given at construction rounded outward by one float step, fixed
  // for the primitive's life: the unbounded default for a primitive with no
  // bound of its own. It serves culling and checks, never a calculation, and
  // sits one step looser than the geometry.
  const GMANBBox& getBBox() const;

  // The largest absolute coordinate of the exact bound given at construction,
  // 0 when the primitive is unbounded: the scale its float error grows with.
  gman::Real getMagnitude() const;

  // A copy of this primitive, of its own dynamic type. The copy owns what the
  // primitive owns and shares only what is immutable: the surface shader, the
  // lights and the parameter-list block it was declared with. It outlives the
  // primitive and changes nothing in it.
  virtual gman::Owned<GMANPrimitive> clone() const = 0;

protected:
  // A primitive with no box of its own: the unbounded default.
  GMANPrimitive();

  // A primitive bounded by exactBound, the tightest box its geometry fits in.
  // GMANPrimitive is a virtual base of every primitive family, so the
  // most-derived class passes exactBound here. A bounded box is stored
  // rounded outward by one float step; an unbounded one is stored as given.
  explicit GMANPrimitive(GMANBBox const& exactBound);

private:
  const GMANBBox bbox;
  const gman::Real magnitude;
};
