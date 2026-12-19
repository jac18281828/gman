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
#include "ri.h"

namespace gman {

// How a sample outside [0, 1] is resolved, per axis, independently for s
// and t. RiMakeTexture records this per file in libtiff's Pixar
// wrap-modes tag; Texture reads it back at construction, and
// TextureCache::sample applies it per axis.
enum TextureWrap { TEXTURE_CLAMP, TEXTURE_PERIODIC, TEXTURE_BLACK };

/*
 * One decoded texture: the RGBA pixels of a single named file, and the
 * bilinear sampler over them. A missing, unreadable or unsupported file
 * decodes to a single opaque black texel and warns at construction, through
 * warningOnce, so the same warning reaches the log once per world block no
 * matter how many registries or caches, or how many lookups in each, build it.
 *
 * Owns its texels in a std::vector, so the compiler's implicit copy/move
 * members are correct as written.
 */
class GMAN_EXPORT Texture {
public:
  explicit Texture(std::string const& name);

  // Bilinear sample at (s, t); t=0 is the image's top row. wrap resolves
  // both s and t identically outside [0, 1], at any finite distance. A NaN or
  // infinite s or t answers NaN in every channel.
  GMANColor sample(RtFloat s, RtFloat t, TextureWrap wrap) const;

  // Per-axis form: wrap resolves s and t independently. The single-wrap
  // overload above forwards here with the same mode on both axes.
  GMANColor sample(RtFloat s, RtFloat t, TextureWrap swrap, TextureWrap twrap) const;

  // Read from libtiff's Pixar wrap-modes tag at construction; an absent
  // or unparseable tag leaves both clamp. TextureCache reads these
  // for its own sample().
  TextureWrap swrap = TEXTURE_CLAMP;
  TextureWrap twrap = TEXTURE_CLAMP;

private:
  RtInt width;
  RtInt height;

  std::vector<GMANColor> texels; // row-major, texels[0] is the top-left

  GMANColor texel(RtInt x, RtInt y) const { return texels[y * width + x]; }
};

/*
 * The textures a scene names, keyed by filename and decoded once: every
 * shader that names a file shares the one decode, however many shaders name
 * it and whatever their other parameters. A shader asks for its textures
 * through GMANLoadShader when it is built and holds the handles.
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
 * Every texture a shading call names, keyed by filename and decoded once
 * per cache -- the gmanLightSourceMgr() idiom, scoped to whichever cache
 * samples it rather than to the process. Keyed on the name rather than the
 * shader instance or its parameter list: the same file decodes to the
 * same texels regardless of which surface samples it, so every
 * "paintedplastic" surface naming that file shares one decode per cache
 * even though each now shades with its own parameters.
 *
 * One cache serves one thread: sample() and forget() take no lock, so two
 * threads sharing a cache race on its map. A cache its caller owns holds
 * whatever it decoded, stale entries included, until the caller destroys
 * it -- makeTexture and makeLatLongEnvironment below forget from the
 * process cache alone.
 */
class GMAN_EXPORT TextureCache {
public:
  // Loads and decodes name on first request; every later request for the
  // same name, hit or miss, reads no file.
  GMANColor sample(std::string const& name, RtFloat s, RtFloat t, TextureWrap wrap);

  // Samples with the texture's own recorded wrap modes.
  GMANColor sample(const std::string& name, RtFloat s, RtFloat t);

  // Drops name from the cache, so the next lookup reads the file again.
  void forget(const std::string& name);

  // Drops every entry, so the next lookup of any name reads its file again.
  void clear();

private:
  // Loads and decodes name on first request; every later request for the
  // same name, hit or miss, reads no file. Both sample overloads route
  // through this.
  Texture& entry(std::string const& name);

  std::map<std::string, Texture> textures;
};

// One cache per process, like gmanLightSourceMgr(), emptied at every
// RiWorldBegin so each world block reads its textures anew. Serves
// single-threaded shading: the z-buffer, and any GMANSurfaceEnv whose
// textureCache member is null, sample through this one cache. The ray
// tracer samples through one cache per worker instead. A threaded caller
// that forgets its own cache races here.
TextureCache& textureCache();

// RiMakeTexture's implementation: decodes picture the way Texture does
// and writes texture as a single-level RGB TIFF carrying swrap and twrap in
// libtiff's Pixar wrap-modes tag. The texture keeps the picture's depth, 8
// or 16 bits. Returns false without throwing, warns once naming texture and
// the cause, and leaves no file at texture on a null or empty name, an
// unknown wrap name, a picture that cannot be opened or decoded, or an output
// that cannot be opened or fully written. A successful write forgets texture
// from textureCache(), so the next lookup reads what was just written.
bool makeTexture(char const* picture, char const* texture, char const* swrap, char const* twrap);

// RiMakeLatLongEnvironment's implementation: decodes picture and writes
// texture as a latitude-longitude environment map, RISpec 3.2 Sec 7.1.2 --
// "periodic,clamp" in the Pixar wrap-modes tag (longitude 0 and 360 meet
// without a seam; latitude clamps at the poles) and "LatLong Environment"
// in the Pixar texture-format tag, RenderMan tools' value for this format.
// The texture keeps the picture's depth, 8 or 16 bits.
// Same failure shape as makeTexture: returns false without throwing, warns
// once naming texture and the cause, and leaves no file at texture on a null
// or empty name, a picture that cannot be opened or decoded, or an output
// that cannot be opened or fully written. A successful write forgets texture
// from textureCache(), so the next lookup reads what was just written.
bool makeLatLongEnvironment(char const* picture, char const* texture);

} // namespace gman
