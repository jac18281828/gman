/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026 John Cairns <john@2ad.com>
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

#include <string>

#include "ri.h"

namespace gman {

// The platform calls GMANLoadable makes. CMake compiles exactly one of
// gmanmoduleposix.cpp, gmanmodulewin32.cpp and gmanmodulenone.cpp into gman.

// The handle of the module at path; null when the open fails.
RtVoid* openModule(char const* path);

// The address of the named symbol in module; null when the module has none.
RtVoid* findSymbol(RtVoid* module, char const* name);

// Closes module, a handle openModule returned: dlclose on POSIX, FreeLibrary on
// Windows. The module's statics are destroyed as it unmaps. A build with no
// loading has no module to close.
void closeModule(RtVoid* module);

// The reason for the last failed openModule or findSymbol.
std::string moduleError();

} // namespace gman
