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

#include "gman/export.h"
#include "gmanoptions.h"
#include "gmanray.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "gmanviewingsystem.h"

namespace gman {

// A step along a surface and the change of s and t over it.
struct GMAN_EXPORT TextureStep {
  GMANVector P;
  Real s = 0;
  Real t = 0;
};

// What one sample covers of a surface: two steps u and v along the surface, the direction ray from which the point is
// seen, of any length, and the width across it.
struct GMAN_EXPORT TextureArea {
  TextureStep u;
  TextureStep v;
  GMANVector ray;
  Real width = 0;
};

// Publishes area to the texture lookups of the calling thread until destroyed, when the area published before it
// returns. A null area, or one of width 0, publishes none.
class GMAN_EXPORT TextureAreaScope {
public:
  explicit TextureAreaScope(TextureArea const* area);
  ~TextureAreaScope() { slot = previous; }
  TextureAreaScope(TextureAreaScope const&) = delete;
  TextureAreaScope& operator=(TextureAreaScope const&) = delete;

private:
  // The calling thread's published area, found once.
  TextureArea const*& slot;
  TextureArea const* previous;
};

// The area that the calling thread publishes, or null.
GMAN_EXPORT TextureArea const* publishedTextureArea();

// What a sample width wide across ray covers of the surface at hit, its steps those over which s and t change by 1
// as hitSurfacePoint maps them.
GMAN_EXPORT TextureArea hitTextureArea(GMANRay const& ray, GMANHit const& hit, Real width);

// Option "texture" "float width": the factor on the width that a texture is averaged over, 1 unless set. 0 reads at a
// point. A value below 0, of another type or empty logs one warning and gives 1.
GMAN_EXPORT Real textureWidth(GMANOptions const& options);

// The width of a sample at depth z of camera space.
struct GMAN_EXPORT SampleWidth {
  Real atEye = 0;
  Real perDepth = 0;

  Real at(Real z) const { return atEye + perDepth * z; }
};

// The width of each of samples that share a pixel of camera: the pixel's smaller side over the square root of samples,
// times textureWidth.
GMAN_EXPORT SampleWidth sampleWidth(GMANViewingSystem const& camera, GMANOptions const& options, Real samples);

} // namespace gman
