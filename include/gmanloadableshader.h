/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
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

#include <memory>
#include <string>

#include "gman/export.h"
#include "gmandisplacementshader.h"
#include "gmanimagershader.h"
#include "gmanlightsourceshader.h"
#include "gmanloadable.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanshader.h"
#include "gmansurfaceshader.h"
#include "gmantexture.h"
#include "gmanvolumeshader.h"
#include "ri.h"

/*
 * RenderMan API GMANLoadableShader
 *
 */

class GMANLoadableShader : public GMANShader, GMANLoadable {

public:
  // public types
  typedef GMANShader* (*LoadShaderFnc)(GMANParameterList const&, gman::TextureResolver const&);
  typedef RtVoid (*DestroyShaderFnc)(GMANShader*);

  static const char* LoadShaderFncName;
  static char const* DestroyShaderFncName;

private:
  // The one instance GMANLoadShader returned. It is destroyed through the same
  // plugin's GMANDestroyShader rather than delete, since the plugin's
  // allocator built it, and the module is released after it.
  gman::Owned<GMANShader, gman::Unload<GMANShader>> shader;

public:
  // Builds one instance from parameters through the plugin's own
  // GMANLoadShader, which resolves the textures it names through a
  // resolve-only view of textures.
  GMANLoadableShader(char const* path, GMANParameterList const& parameters, gman::TextureRegistry& textures);

  GMANLoadableShader(GMANLoadableShader const&) = delete;
  GMANLoadableShader& operator=(GMANLoadableShader const&) = delete;
  GMANLoadableShader(GMANLoadableShader&&) = delete;
  GMANLoadableShader& operator=(GMANLoadableShader&&) = delete;

  /*
   * shader interface.
   */

  virtual ShaderType getType() const;

  /*
   * reinterpret the shader as a specific shader instance
   *
   * Useful for converting the shader from GMANShader to the
   * pointer to the specific shader object after a call to getType
   */

  GMANDisplacementShader* getDisplacement();

  GMANImagerShader* getImager();

  GMANLightSourceShader* getLightSource();

  GMANSurfaceShader* getSurface();

  GMANVolumeShader* getVolume();
};

namespace gman {

// Maps name to gman::pluginFileName(name), with no inspection of name, resolves
// it and checks its type against expected. On success, returns the loaded
// module. On any failure -- no module, no GMANLoadShader, no
// GMANDestroyShader, a null shader, or the wrong type -- reports through
// GMANHandleError at RIE_ERROR as `<requestName> "<name>" failed to load:
// <reason>`, quoting name exactly as given, and returns null. requestName
// names the request in the report (for example "Surface"); the caller
// decides what binds on a null return. The shader resolves its textures
// through textures.
GMAN_EXPORT std::unique_ptr<GMANLoadableShader>
resolveLoadableShader(std::string const& requestName, std::string const& name, GMANParameterList const& parameters,
                      gman::TextureRegistry& textures, GMANShader::ShaderType expected);

} // namespace gman
