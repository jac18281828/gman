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

#include <string>

#include "gman/rayexport.h"
#include "gmancolor.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanray.h"
#include "gmanrayoccluder.h"
#include "gmanvector.h"
#include "gmanworld.h"

namespace gman {

/*
 * Indirect light at a hit, independent of the host that shades it. A host
 * calls irradiance() and hands the value to shading; indirectDiffuse()
 * returns it and calls nothing. One instance holds one frame's solution,
 * so a host loads a fresh one per render() rather than keeping one across
 * calls.
 *
 * irradiance() reports indirect light alone, in the shading units
 * GMANSurfaceEnv::diffuse returns -- the units a GMANRadiositySolver
 * reports H_ind in. A pass answers neither direct light nor glow, the light
 * that goes from a lamp through one diffuse transmitter and straight on,
 * because the host adds both. irradiance() is const and safe to call
 * concurrently once prepare() has returned.
 */
class GMANRAY_EXPORT IndirectPass {
public:
  // Defined out of line, in libgmanray/gmanindirectpass.cpp, so gman_ray
  // emits this class's vtable and typeinfo.
  virtual ~IndirectPass();

  // Readies this pass over world, ahead of any irradiance() call. world is
  // borrowed and read-only, and a pass may keep pointers into it for as long
  // as the host keeps the pass. occluder carries the host's BVH; options lets
  // a pass read its settings without a further interface change.
  virtual void prepare(GMANWorld const& world, GMANRayOccluder const& occluder, GMANOptions const& options) = 0;

  // Indirect light reaching hit from the side I arrives on -- the side
  // facing -I, since a two-sided element can face either way and hit
  // alone does not say which side a ray struck. irradiance(hit, -I) is
  // that of the far side, which a host adds through a diffuse
  // transmitter.
  virtual GMANColor irradiance(GMANHit const& hit, GMANVector const& I) const = 0;
};

// Loads the plugin file gman::pluginFileName(name) names, as Surface
// "plastic" does, and returns a new IndirectPass through its
// GMANCreateIndirectPass. The pass is an instance, not a process singleton,
// and is deleted through the same module's GMANDestroyIndirectPass, so the
// module that allocated it frees it. The module stays open while the pass
// lives. Returns null, after logging one warning naming the library and the
// reason, when the module fails to open, lacks either entry point or
// GMANCreateIndirectPass returns null: a missing pass costs the indirect
// light and the frame still renders.
GMANRAY_EXPORT Owned<IndirectPass, Unload<IndirectPass>> loadIndirectPass(std::string const& name);

} // namespace gman
