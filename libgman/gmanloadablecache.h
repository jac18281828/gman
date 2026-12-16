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

namespace gman {

// Drops every reference the loader cache holds to a plugin module. A module
// that a shader, a renderer, a RIB writer or an indirect pass still holds stays
// open until that holder releases it; any other module closes. A later load of
// a closed module opens it again. May be called again. The cache of a build
// with no loading is empty, so the call releases nothing. A test uses it to
// observe a close that otherwise happens at process exit.
void releaseLoadableCache();

} // namespace gman
