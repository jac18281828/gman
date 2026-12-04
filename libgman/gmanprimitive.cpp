/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2001, 2000, 1999  John Cairns
 *
 */
/*---------------------------------------------------------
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

#include "gmanbbox.h"
#include "gmanprimitive.h"

/*
 * RenderMan API GMANPrimitive
 *
 */
///////////////////////////////////////////////////////////////////////////////////////////////
////  GMAN_PRIMITIVE.CPP
///////////////////////////////////////////////////////////////////////////////////////////////

// default constructor
GMANPrimitive::GMANPrimitive() : bbox(GMANBBox::unbounded()) {};

// bounded constructor
GMANPrimitive::GMANPrimitive(GMANBBox const& box) : bbox(box) {};

// default destructor
GMANPrimitive::~GMANPrimitive() = default;

const GMANBBox& GMANPrimitive::getBBox() const { return bbox; };
