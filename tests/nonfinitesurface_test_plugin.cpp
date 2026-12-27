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
 * Test-only surface shader whose Ci and Oi are each either finite (Cs and
 * Os) or a chosen non-finite value, named by its "string ci" and "string oi"
 * parameters: "nan", "inf" or "-inf" in every channel. An "oi" of "nanleft" is
 * NaN where P has a negative x and one half elsewhere.
 */

#include <limits>
#include <string>

#include "gmanloadable.h"
#include "gmanparameterlist.h"
#include "gmanshaderparams.h"
#include "gmansurfaceshader.h"
#include "gmantexture.h"

namespace {

constexpr RtFloat kHalfOpacity = 0.5f;

} // namespace

namespace gmanshader {

class nonfinitesurface : public GMANSurfaceShader {
public:
  explicit nonfinitesurface(GMANParameterList const& parameters)
      : ciMode(getStringParam(parameters, "ci", "finite")), oiMode(getStringParam(parameters, "oi", "finite")) {}

  GMANColor computeCi(GMANSurfaceEnv const& se) const override { return answer(ciMode, se.Cs); }
  GMANColor computeOi(GMANSurfaceEnv const& se) const override {
    if (oiMode == "nanleft") {
      const auto half = GMANColor(kHalfOpacity, kHalfOpacity, kHalfOpacity);
      return se.P.getX() < 0 ? answer("nan", se.Os) : half;
    }
    return answer(oiMode, se.Os);
  }

private:
  static GMANColor answer(std::string const& mode, GMANColor const& finite) {
    auto value = RtFloat{};
    if (mode == "nan") {
      value = std::numeric_limits<RtFloat>::quiet_NaN();
    } else if (mode == "inf") {
      value = std::numeric_limits<RtFloat>::infinity();
    } else if (mode == "-inf") {
      value = -std::numeric_limits<RtFloat>::infinity();
    } else {
      return finite;
    }
    return GMANColor(value, value, value);
  }

  std::string const ciMode;
  std::string const oiMode;
};

} // namespace gmanshader

static GMANLoadableObjectInfo loadableInfo = {
    "Non-finite Ci and Oi probe (test-only)",
    "John Cairns <john@2ad.com>",
    "Test-only: answers a NaN or infinite Ci or Oi on request so a render can prove a renderer's guard.",
};

extern "C" GMAN_PLUGIN_EXPORT GMANLoadableObjectInfo* GMANGetLoadableInfo(void) { return &loadableInfo; }

extern "C" GMAN_PLUGIN_EXPORT GMANShader* GMANLoadShader(GMANParameterList const& parameters,
                                                         gman::TextureResolver const&) {
  return new gmanshader::nonfinitesurface(parameters);
}

extern "C" GMAN_PLUGIN_EXPORT void GMANDestroyShader(GMANShader* shader) { delete shader; }
