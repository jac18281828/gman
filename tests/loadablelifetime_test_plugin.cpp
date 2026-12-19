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
 * Test-only surface shader that records its life in loadablelifetime.log,
 * in the working directory, one line per event: "created" when GMANLoadShader
 * builds an instance, "destroyed" when GMANDestroyShader frees one, "loaded"
 * when the module is mapped and "unloaded" when it is unmapped. The mapping
 * and unmapping lines come from the constructor and destructor of a
 * file-scope object. The log serves as the unload record for
 * loadablelifetime_test.cpp and loadableteardown_test.cpp. The module defines
 * no inline variable and no template static: g++ emits those with unique
 * binding, and glibc never unloads a module that holds one.
 */

#include <cstdio>

#include "gmanloadable.h"
#include "gmansurfaceshader.h"
#include "gmantexture.h"

namespace {

void record(char const* event) {
  auto* const log = std::fopen("loadablelifetime.log", "a");
  if (log == nullptr) {
    return;
  }
  std::fprintf(log, "%s\n", event);
  std::fclose(log);
}

class ModuleMapping {
public:
  ModuleMapping() { record("loaded"); }
  ~ModuleMapping() { record("unloaded"); }
};

const auto moduleMapping = ModuleMapping();

} // namespace

namespace gmanshader {

class lifetimeprobe : public GMANSurfaceShader {
public:
  GMANColor computeCi(GMANSurfaceEnv const& se) const override { return se.Cs; }
  GMANColor computeOi(GMANSurfaceEnv const& se) const override { return se.Os; }
};

} // namespace gmanshader

static GMANLoadableObjectInfo loadableInfo = {
    "Life-recording probe (test-only)",
    "John Cairns <john@2ad.com>",
    "Test-only: records its mapping, instances and unmapping in loadablelifetime.log.",
};

extern "C" GMAN_PLUGIN_EXPORT GMANLoadableObjectInfo* GMANGetLoadableInfo(void) { return &loadableInfo; }

extern "C" GMAN_PLUGIN_EXPORT GMANShader* GMANLoadShader(GMANParameterList const& /*parameters*/,
                                                         gman::TextureResolver const&) {
  record("created");
  return new gmanshader::lifetimeprobe();
}

extern "C" GMAN_PLUGIN_EXPORT void GMANDestroyShader(GMANShader* shader) {
  delete shader;
  record("destroyed");
}
