/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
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

#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "gman/export.h"
#include "gmancolor.h"
#include "gmanreal.h"

namespace gman {

// How a sample outside [0, 1] is resolved, per axis, independently for s
// and t. RiMakeTexture records this per file in libtiff's Pixar
// wrap-modes tag; Texture reads it back at construction, and the texture()
// and environment() shadeops apply it per axis.
enum TextureWrap { TEXTURE_CLAMP, TEXTURE_PERIODIC, TEXTURE_BLACK };

/*
 * One decoded texture: the RGBA pixels of a single named file, its halved
 * copies and the sampler over them. A missing, unreadable or unsupported file
 * decodes to a single opaque black texel and warns at construction, through
 * warningOnce, so the same warning reaches the log once per world block no
 * matter how many registries or how many lookups in each build it.
 *
 * Owns its texels in a std::vector, so the compiler's implicit copy/move
 * members are correct as written.
 */
class GMAN_EXPORT Texture {
public:
  explicit Texture(std::string const& name);

  // The colour at (s, t); t=0 is the image's top row. Where the renderer
  // publishes the area that the calling thread's sample covers, the mean over
  // that area, and otherwise a bilinear read at the point. wrap resolves
  // both s and t identically outside [0, 1], at any finite distance. A NaN or
  // infinite s or t answers NaN in every channel.
  GMANColor sample(Real s, Real t, TextureWrap wrap) const;

  // Per-axis form: wrap resolves s and t independently. The single-wrap
  // overload above forwards here with the same mode on both axes.
  GMANColor sample(Real s, Real t, TextureWrap swrap, TextureWrap twrap) const;

  // Read from libtiff's Pixar wrap-modes tag at construction; an absent
  // or unparseable tag leaves both clamp. The texture() and environment()
  // shadeops sample with these.
  TextureWrap swrap = TEXTURE_CLAMP;
  TextureWrap twrap = TEXTURE_CLAMP;

private:
  int width;
  int height;

  std::vector<GMANColor> texels; // row-major, texels[0] is the top-left; the halved copies follow

  GMANColor texel(int x, int y) const { return texels[y * width + x]; }
};

/*
 * The textures a scene names, keyed by filename and decoded once: every
 * shader that names a file shares the one decode, however many shaders name
 * it and whatever their other parameters. A shader asks for its textures
 * through the TextureResolver that GMANLoadShader hands it when it is built,
 * and holds the handles.
 *
 * resolve() decodes name on the first request; every later request for that
 * name, hit or miss, answers the same pointer and reads no file, until
 * forget(name) or clear() drops it. A missing or undecodable file decodes to
 * one opaque black texel and warns, as Texture does; resolve() never answers
 * null. A handle already issued keeps its texture alive and unchanged across
 * forget() and clear(), so a shader built earlier keeps what it resolved and a
 * shader built afterward decodes the name anew.
 *
 * One registry serves the thread that builds the scene: its members take no
 * lock, so two threads sharing a registry race on its map.
 */
class GMAN_EXPORT TextureRegistry {
public:
  std::shared_ptr<Texture const> resolve(std::string const& name);

  // Drops name, so the next resolve() of it reads the file again.
  void forget(std::string const& name);

  // Drops every name, so the next resolve() of any name reads its file again.
  void clear();

private:
  std::map<std::string, std::shared_ptr<Texture const>> textures;
};

/*
 * A resolve-only view of a TextureRegistry: the one operation a shader needs
 * of the textures a scene names. GMANLoadShader receives it, so a shader
 * resolves the files it names and cannot forget() or clear() the registry
 * behind it.
 *
 * resolve() answers what the registry's resolve() answers for the same name,
 * through the registry the view was built on: the same pointer, the same
 * decode-once and forget semantics, with no copy and no snapshot.
 *
 * The view is valid while the registry it views lives, which covers every
 * GMANLoadShader call. A shader keeps the handles it resolves, never the
 * view.
 */
class GMAN_EXPORT TextureResolver {
public:
  explicit TextureResolver(TextureRegistry& registry);

  std::shared_ptr<Texture const> resolve(std::string const& name) const;

private:
  TextureRegistry& registry;
};

// RiMakeTexture's implementation: decodes picture the way Texture does
// and writes texture as a single-level RGB TIFF carrying swrap and twrap in
// libtiff's Pixar wrap-modes tag. The texture keeps the picture's depth, 8
// or 16 bits. Warns once naming texture and the cause, returns false and
// leaves no file at texture on a null or empty name, an unknown wrap name or a
// picture that cannot be opened or decoded. An output that cannot be opened or
// fully written reports RIE_SYSTEM at RIE_ERROR through GMANHandleError in place
// of the warning, then returns false; an exception from the error handler passes
// to the caller. A successful write forgets texture from textures, so the next
// resolve() of it reads what was just written; a handle already issued keeps the
// texture it resolved.
bool makeTexture(char const* picture, char const* texture, char const* swrap, char const* twrap,
                 TextureRegistry& textures);

// RiMakeLatLongEnvironment's implementation: decodes picture and writes
// texture as a latitude-longitude environment map, RISpec 3.2 Sec 7.1.2 --
// "periodic,clamp" in the Pixar wrap-modes tag (longitude 0 and 360 meet
// without a seam; latitude clamps at the poles) and "LatLong Environment"
// in the Pixar texture-format tag, RenderMan tools' value for this format.
// The texture keeps the picture's depth, 8 or 16 bits.
// Fails as makeTexture does: a null or empty name or a picture that cannot be
// opened or decoded warns, and an output that cannot be opened or fully written
// reports an error. A successful write forgets texture from textures, as
// makeTexture does.
bool makeLatLongEnvironment(char const* picture, char const* texture, TextureRegistry& textures);

} // namespace gman
