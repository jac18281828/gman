/* SPDX-License-Identifier: LGPL-2.1-or-later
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

/*
 * Test-only plugin of every kind whose info block records no version: the three
 * members every plugin built without builtFor has. Every entry point that builds
 * an object returns null, so it needs no gman type, and a reference parameter is
 * spelled as the pointer the ABI passes. Dlopened only by the test suite.
 */

#include "gman/export.h"

struct GMANLoadableObjectInfo {
  char const* name;
  char const* author;
  char const* description;
};

static GMANLoadableObjectInfo loadableInfo = {
    "Unversioned probe (test-only)",
    "John Cairns <john@2ad.com>",
    "Test-only: an info block that records no version.",
};

extern "C" GMAN_PLUGIN_EXPORT GMANLoadableObjectInfo* GMANGetLoadableInfo(void) { return &loadableInfo; }

extern "C" GMAN_PLUGIN_EXPORT void* GMANLoadShader(void const* /*parameters*/, void const* /*textures*/) {
  return nullptr;
}

extern "C" GMAN_PLUGIN_EXPORT void GMANDestroyShader(void* /*shader*/) {}

extern "C" GMAN_PLUGIN_EXPORT void* GMANLoadRenderer(void) { return nullptr; }

extern "C" GMAN_PLUGIN_EXPORT void* GMANLoadRenderMan(void) { return nullptr; }

extern "C" GMAN_PLUGIN_EXPORT void* GMANCreateIndirectPass(void) { return nullptr; }

extern "C" GMAN_PLUGIN_EXPORT void GMANDestroyIndirectPass(void* /*pass*/) {}
