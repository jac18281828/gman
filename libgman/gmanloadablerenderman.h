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

#include <memory>

#include "gmanrenderman.h"

namespace gman {

// A RenderMan context with the module that built it; a context built in
// process has no module. A plugin's context is destroyed through its virtual
// destructor, which is plugin code, so the members are declared in the order
// that releases the module after the context.
struct OwnedRenderMan {
  std::shared_ptr<void> module;
  std::unique_ptr<GMANRenderMan> renderMan;
};

// Loads path as a GMANLoadable plugin exporting GMANLoadRenderMan and
// returns the GMANRenderMan instance it constructs, held with the plugin's
// module. The module stays open while the result lives.
OwnedRenderMan loadRenderMan(char const* path);

} // namespace gman
