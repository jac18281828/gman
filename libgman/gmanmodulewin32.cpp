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
#include <format>
#include <string>
#include <system_error>

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "gmanmodule.h"
#include "ri.h"

namespace gman {

RtVoid* openModule(char const* path) { return LoadLibraryA(path); }

RtVoid* findSymbol(RtVoid* module, char const* name) {
  return reinterpret_cast<RtVoid*>(GetProcAddress(static_cast<HMODULE>(module), name));
}

void closeModule(RtVoid* module) { FreeLibrary(static_cast<HMODULE>(module)); }

std::string moduleError() {
  const auto code = GetLastError();
  return std::format("{} (error {})", std::system_category().message(static_cast<int>(code)), code);
}

} // namespace gman
