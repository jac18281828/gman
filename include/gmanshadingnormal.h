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
#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanvector.h"

/*
 * The shading-normal corrections a renderer applies around a BSDF.
 */

namespace gman {

// The factor that scales the response a bent shading normal gives light or
// a draw toward w: 1 across most of the lit side, falling continuously to 0
// as w passes below baseNormal's horizon, the smooth surface's own
// terminator (Chiang, Li and Burley, "Taming the Shadow Terminator",
// SIGGRAPH 2019). baseNormal is the surface's interpolated normal, which gman
// passes turned by ensureValidReflection, and shadingNormal the bent one;
// neither needs unit length, nor w. A
// shadingNormal parallel to baseNormal, either way round, returns exactly
// 1, as does a zero-length normal or a w perpendicular to shadingNormal;
// a baseNormal perpendicular to shadingNormal returns exactly 0. w may lie
// on either side of the surface.
GMAN_EXPORT Real bumpShadowing(GMANVector const& baseNormal, GMANVector const& shadingNormal, GMANVector const& w);

// The point a shadow ray toward the light starts from on a polygon with vertex
// normals. P is the hit, smoothOrigin the hit lifted onto the smooth surface
// those normals describe (GMANHit::shadowOrigin), Ng the geometric normal on
// the side the shading normal faces and w the direction toward the light; Ng
// and w need not be unit length. With c the cosine between Ng and w, the start
// is smoothOrigin for c <= 0, where the light lies at or behind the polygon's
// plane and the smooth surface still faces it; P for c >= 0.1; and
// P + (1 - c / 0.1) * (smoothOrigin - P) between, a fade that leaves no seam
// where the lift ends. The lift serves the shadow terminator alone: above the
// plane it only moves the ray off the polygon, and the polygon keeps the
// shadow of every surface folded over it. The two ends are exact, c <= 0
// returning smoothOrigin and c >= 0.1 returning P bit-identical. A zero-length
// or non-finite Ng or w returns smoothOrigin.
GMAN_EXPORT GMANPoint smoothShadowOrigin(GMANPoint const& P, GMANPoint const& smoothOrigin, GMANVector const& Ng,
                                         GMANVector const& w);

// The shading normal a bent normal becomes where it faces away from the
// viewer: N unchanged when the reflection of wo about it lies above the
// geometric normal Ng by at least min(0.9 * (wo . Ng), 0.01), else the
// nearest normal in the plane of N and Ng that does (Cycles'
// ensure_valid_reflection). The result has wo . N > 0 on wo's side, so a
// two-sided lobe built on it sees wo and a light there on one side. Ng, wo
// and N need not be unit length. A wo behind Ng is handled on that side of
// the surface, and N on either side of Ng keeps its side. A zero-length
// argument returns N. A valid N comes back bit-identical.
GMAN_EXPORT GMANVector ensureValidReflection(GMANVector const& Ng, GMANVector const& wo, GMANVector const& N);

} // namespace gman
