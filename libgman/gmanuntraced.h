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

#include "gmanreal.h"
#include "gmanshaderenvironment.h"
#include "gmanvector.h"

namespace gman {

/*
 * True where se is a surface shaded by a renderer that traces no rays, as at
 * the z-buffer's vertices: tracer is null, surfaceMagnitude is 0 and dPdu is
 * the zero vector. No ray hit meets all three.
 *
 * - The tracer clause rules out a hit shaded with a tracer bound.
 * - The surfaceMagnitude clause rules out the opacity query and the ambient
 *   probe at a hit, which bind no tracer.
 * - The dPdu clause rules out a hit on a primitive with an unbounded box,
 *   whose surfaceMagnitude is 0.
 */
inline bool untraced(GMANSurfaceEnv const& se) {
  return se.tracer == nullptr && se.surfaceMagnitude == Real{0} && magnitude(se.dPdu) == Real{0};
}

} // namespace gman
