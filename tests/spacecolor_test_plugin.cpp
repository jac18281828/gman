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
 * Test-only surface shader whose Ci is the point P converted to the space
 * named by its "string space" parameter ("object" by default) and mapped to
 * a colour as 0.5 + 0.5 * coordinate per channel, times ambient(), so a scene
 * lit by one unit ambient light shows the converted point. Oi is Os.
 */

#include <string>

#include "gmancolor.h"
#include "gmanloadable.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanshaderenvironment.h"
#include "gmanshaderparams.h"
#include "gmansurfaceshader.h"
#include "gmantexture.h"
#include "ri.h"

namespace gmanshader {

class spacecolor : public GMANSurfaceShader {
public:
  explicit spacecolor(GMANParameterList const& parameters) : space(getStringParam(parameters, "space", "object")) {}

  GMANColor computeCi(GMANSurfaceEnv const& se) const override {
    constexpr RtFloat kHalf = 0.5;
    const auto converted = se.transform(space, se.P);
    const auto colour =
        GMANColor(kHalf + kHalf * converted.getX(), kHalf + kHalf * converted.getY(), kHalf + kHalf * converted.getZ());
    return colour * se.ambient();
  }

  GMANColor computeOi(GMANSurfaceEnv const& se) const override { return se.Os; }

private:
  std::string const space;
};

} // namespace gmanshader

static GMANLoadableObjectInfo loadableInfo = {
    "Converted point as colour (test-only)",
    "John Cairns <john@2ad.com>",
    "Test-only: shows P in the space named by its space parameter, lit by ambient light.",
};

extern "C" GMAN_PLUGIN_EXPORT GMANLoadableObjectInfo* GMANGetLoadableInfo(void) { return &loadableInfo; }

extern "C" GMAN_PLUGIN_EXPORT GMANShader* GMANLoadShader(GMANParameterList const& parameters,
                                                         gman::TextureResolver const&) {
  return new gmanshader::spacecolor(parameters);
}

extern "C" GMAN_PLUGIN_EXPORT void GMANDestroyShader(GMANShader* shader) { delete shader; }
