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

#include "gman/export.h"
#include "gmandictionary.h"
#include "gmanparameterlist.h"
#include "gmanreal.h"
#include "gmantexture.h"

struct GMANShaderParamInfo {
  char* name;
  GMANTokenEntry::TokenClass cls;
  GMANTokenEntry::TokenType type;
  int quantity;
  union {
    gman::Real* f;
    int* i;
    char* c;
  } def;
  GMANTokenId id;
};

/*
 * RenderMan API GMANShader
 *
 * A user definable and customizable shading object
 * for producing image and rendering customizations
 * on the fly and at run time.
 *
 */

class GMAN_EXPORT GMANShader {
public:
  // public types

  // enumerated shader types
  typedef enum { DISPLACEMENT, VOLUME, IMAGER, LIGHTSOURCE, SURFACE } ShaderType;

  GMANShader();
  virtual ~GMANShader();

  virtual ShaderType getType() const = 0;
};

// A plugin's own pair of entry points, defined with extern "C" linkage so a
// mismatched definition fails to compile rather than silently overloading.
// GMANLoadShader builds one instance from parameters, bound at
// construction, or returns null on failure. textures is a resolve-only view of
// the registry of the scene being built: a shader that samples a texture calls
// textures.resolve(name) once, here in its constructor, for each name it
// holds, and keeps the shared handle it receives, so a file that a hundred
// shaders name decodes once. The view is valid for the call; a shader keeps
// the handles it resolves, never the view. A shader whose parameter names no
// file resolves nothing. The instance outlives the Surface call that built it,
// shared for as long as any Appearance holds it; GMANDestroyShader frees it
// when its last owner releases it.
extern "C" GMAN_PLUGIN_EXPORT GMANShader* GMANLoadShader(GMANParameterList const& parameters,
                                                         gman::TextureResolver const& textures);
extern "C" GMAN_PLUGIN_EXPORT void GMANDestroyShader(GMANShader* shader);
