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

#include "gmanowned.h"
#include "gmanrenderman.h"

namespace gman {

// Loads path as a GMANLoadable plugin exporting GMANLoadRenderMan and
// returns the GMANRenderMan instance it constructs, owned with the plugin's
// module. The plugin exports no destroy function, so the instance is deleted
// through its virtual destructor, which is plugin code, and the module is
// released after it. The module stays open while the result lives.
Owned<GMANRenderMan, Unload<GMANRenderMan>> loadRenderMan(char const* path);

} // namespace gman
