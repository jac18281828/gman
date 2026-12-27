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
 * Test-only displacement shader. Its "string function" parameter picks the one
 * GMANDisplacementEnv builtin an instance calls, "string from" and "string to"
 * the spaces a transform converts between and "string texturename" the map
 * texture reads. A scalar answers in the x of P, a colour, a point or a vector
 * in P and a normal in N. "normal" answers de.P and de.N, and any other name
 * de.P alone.
 */

#include <memory>
#include <string>

#include "gmancolor.h"
#include "gmandisplacementshader.h"
#include "gmanloadable.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanshaderenvironment.h"
#include "gmanshaderparams.h"
#include "gmantexture.h"
#include "gmanvector.h"

namespace gmanshader {

namespace {

std::shared_ptr<gman::Texture const> resolveNamed(GMANParameterList const& parameters,
                                                  gman::TextureResolver const& textures) {
  const auto name = getStringParam(parameters, "texturename", "");
  if (name.empty()) {
    return nullptr;
  }
  return textures.resolve(name);
}

GMANDisplaced scalar(gman::Real value) { return {GMANPoint(value, 0, 0)}; }

} // namespace

class displaceprobe : public GMANDisplacementShader {
public:
  displaceprobe(GMANParameterList const& parameters, gman::TextureResolver const& textures)
      : function(getStringParam(parameters, "function", "")), from(getStringParam(parameters, "from", "current")),
        to(getStringParam(parameters, "to", "current")), map(resolveNamed(parameters, textures)) {}

  ShaderType getType() const override { return DISPLACEMENT; }

  GMANDisplaced displace(GMANDisplacementEnv const& de) const override {
    if (function == "noise(v)") {
      return scalar(de.noise(de.u));
    }
    if (function == "noise(u,v)") {
      return scalar(de.noise(de.u, de.v));
    }
    if (function == "noise(p)") {
      return scalar(de.noise(de.P));
    }
    if (function == "noise(p,t)") {
      return scalar(de.noise(de.P, de.time));
    }
    if (function == "pnoise(v,pv)") {
      return scalar(de.pnoise(de.u, de.du));
    }
    if (function == "pnoise(p,pp)") {
      return scalar(de.pnoise(de.P, de.E));
    }
    if (function == "cellnoise(v)") {
      return scalar(de.cellnoise(de.u));
    }
    if (function == "cellnoise(p)") {
      return scalar(de.cellnoise(de.P));
    }
    if (function == "texture" && map) {
      const auto color = de.texture(*map, de.s, de.t);
      return {GMANPoint(color.getRed(), color.getGreen(), color.getBlue())};
    }
    if (function == "transform") {
      return {de.transform(from, to, de.P)};
    }
    if (function == "vtransform") {
      return {de.vtransform(from, to, de.dPdu)};
    }
    if (function == "ntransform") {
      return {de.P, de.ntransform(from, to, de.N)};
    }
    if (function == "normal") {
      return {de.P, de.N};
    }
    return {de.P};
  }

private:
  std::string const function;
  std::string const from;
  std::string const to;
  std::shared_ptr<gman::Texture const> const map;
};

} // namespace gmanshader

static GMANLoadableObjectInfo loadableInfo = {
    "Displacement env probe (test-only)",
    "John Cairns <john@2ad.com>",
    "Test-only: answers what one GMANDisplacementEnv builtin returns.",
};

extern "C" GMAN_PLUGIN_EXPORT GMANLoadableObjectInfo* GMANGetLoadableInfo(void) { return &loadableInfo; }

extern "C" GMAN_PLUGIN_EXPORT GMANShader* GMANLoadShader(GMANParameterList const& parameters,
                                                         gman::TextureResolver const& textures) {
  return new gmanshader::displaceprobe(parameters, textures);
}

extern "C" GMAN_PLUGIN_EXPORT void GMANDestroyShader(GMANShader* shader) { delete shader; }
