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

#include <array>

#include "gmanclipedge.h"
#include "gmanvector4.h"
#include "gmanviewingsystem.h"

namespace gman {

// The planes, in clip coordinates and GMANPlane order, that bound what camera
// shows: the screen window grown by one pixel of the full Format on every side,
// the hither plane and, where the camera has one, the yon plane. A vertex is
// inside a plane when their dot product is not negative.
std::array<GMANVector4, GMANBOTTOM + 1> clipPlanes(GMANViewingSystem const& camera);

} // namespace gman
