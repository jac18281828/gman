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
 * Test-only plugin of every kind whose info block records PLUGIN_BUILT_FOR, a
 * compile definition, rather than the version of these headers. Every entry
 * point that builds an object returns null. Compiled three times, as otherminor,
 * otherpatch and nullversion, and dlopened only by the test suite.
 */

#include "gmanindirectpass.h"
#include "gmanloadable.h"
#include "gmanparameterlist.h"
#include "gmanrenderer.h"
#include "gmanrenderman.h"
#include "gmanshader.h"
#include "gmantexture.h"

static GMANLoadableObjectInfo loadableInfo = {
    "Other-version probe (test-only)",
    "John Cairns <john@2ad.com>",
    "Test-only: built for the version PLUGIN_BUILT_FOR names.",
    PLUGIN_BUILT_FOR,
};

extern "C" GMAN_PLUGIN_EXPORT GMANLoadableObjectInfo* GMANGetLoadableInfo(void) { return &loadableInfo; }

extern "C" GMAN_PLUGIN_EXPORT GMANShader* GMANLoadShader(GMANParameterList const& /*parameters*/,
                                                         gman::TextureResolver const&) {
  return nullptr;
}

extern "C" GMAN_PLUGIN_EXPORT void GMANDestroyShader(GMANShader* /*shader*/) {}

extern "C" GMAN_PLUGIN_EXPORT GMANRenderer* GMANLoadRenderer(void) { return nullptr; }

extern "C" GMAN_PLUGIN_EXPORT GMANRenderMan* GMANLoadRenderMan(void) { return nullptr; }

extern "C" GMAN_PLUGIN_EXPORT gman::IndirectPass* GMANCreateIndirectPass(void) { return nullptr; }

extern "C" GMAN_PLUGIN_EXPORT void GMANDestroyIndirectPass(gman::IndirectPass* /*pass*/) {}
