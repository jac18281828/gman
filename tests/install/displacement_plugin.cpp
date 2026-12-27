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
 * A displacement shader built outside the gman tree from the installed headers
 * alone, linking gman::gman and nothing else. It calls every builtin that
 * GMANShaderEnv defines in libgman and exports the three entry points a shader
 * plugin defines. The displacement shader header also brings it GMANRadians and
 * the float overloads of abs and sqrt. The module is built and linked only.
 */

#include <memory>
#include <type_traits>

#include <gman/gmandisplacementshader.h>
#include <gman/gmanloadable.h>
#include <gman/gmantexture.h>

static_assert(GMANRadians(180.0f) > 3.14f);
static_assert(std::is_same_v<decltype(abs(0.75f)), float>);
static_assert(std::is_same_v<decltype(sqrt(0.75f)), float>);

namespace gmanshader {

class everybuiltin : public GMANDisplacementShader {
public:
  explicit everybuiltin(gman::TextureResolver const& textures) : map(textures.resolve("height.tif")) {}

  ShaderType getType() const override { return DISPLACEMENT; }

  GMANDisplaced displace(GMANDisplacementEnv const& de) const override {
    const auto noises = de.noise(de.u) + de.noise(de.u, de.v) + de.noise(de.P) + de.noise(de.P, de.time) +
                        de.pnoise(de.u, de.du) + de.pnoise(de.P, de.E) + de.cellnoise(de.u) + de.cellnoise(de.P);
    const auto direction = de.toWorld(de.dPdu);
    const auto colors = de.texture(*map, de.s, de.t) + de.environment(*map, direction);
    const auto point = de.transform("world", "current", de.transform("world", de.P));
    const auto vector = de.vtransform("object", "current", de.vtransform("object", de.dPdv));
    const auto normal = de.ntransform("shader", "current", de.ntransform("shader", de.N));
    const auto height = noises + colors.getRed();
    const auto moved = GMANPoint(point.getX() + height * vector.getX(), point.getY() + height * vector.getY(),
                                 point.getZ() + height * vector.getZ());
    return {moved, normal};
  }

private:
  std::shared_ptr<gman::Texture const> const map;
};

} // namespace gmanshader

static GMANLoadableObjectInfo loadableInfo = {
    "Displacement by every builtin",
    "install test",
    "A displacement shader built against an installed gman.",
};

extern "C" GMAN_PLUGIN_EXPORT GMANLoadableObjectInfo* GMANGetLoadableInfo(void) { return &loadableInfo; }

extern "C" GMAN_PLUGIN_EXPORT GMANShader* GMANLoadShader(GMANParameterList const& /*parameters*/,
                                                         gman::TextureResolver const& textures) {
  return new gmanshader::everybuiltin(textures);
}

extern "C" GMAN_PLUGIN_EXPORT void GMANDestroyShader(GMANShader* shader) { delete shader; }
