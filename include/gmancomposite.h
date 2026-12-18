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
#include "gmancolor.h"

namespace gman {

// True once transmission is invisible in an 8-bit image on every channel.
GMAN_EXPORT bool transmissionNegligible(GMANColor const& transmission);

// Each channel of os clamped to [0, 1]: a NaN and +infinity read as 1,
// -infinity reads as 0, and a finite value outside the range reads as the
// nearer bound. RISpec's default Opacity is 1, so a NaN leaves a surface
// opaque: GMANMin and GMANMax drop a NaN operand, so GMANMin(NaN, 1) is 1 and
// GMANMax then leaves it at 1, where GMANClamp would map a NaN to 0.
GMAN_EXPORT GMANColor clampCoverage(GMANColor const& os);

// True when any channel of alpha reads below 1, so the surface it covers
// leaves something behind it visible in that channel. A NaN channel reads as
// 1, as the fold reads it, and a channel above 1 is not below 1.
GMAN_EXPORT bool partlyOpaque(GMANAlpha const& alpha);

// What a front-to-back composite has accumulated: colour is the light the
// layers so far add, each through the transmission left before it, and
// transmission is what still reaches past the last layer, per channel. A
// fresh Composite is black with full transmission.
struct GMAN_EXPORT Composite {
  GMANColor colour = kBlack;
  GMANColor transmission = kWhite;
};

// running after one more layer lies behind every layer it holds: colour gains
// the layer's Ci through the transmission left, then transmission shrinks by
// the layer's own opacity Oi. Each channel of Oi is clamped to [0, 1] first:
// a NaN and +infinity read as 1, so the layer is opaque in that channel,
// -infinity reads as 0, and a finite value outside the range reads as the
// nearer bound. Ci already carries its Oi, so no second Oi multiplies the
// running colour. The caller decides when to stop, by transmissionNegligible;
// the background is in neither field, and a caller adds it through the
// transmission left.
GMAN_EXPORT Composite composeBehind(Composite const& running, GMANColor const& Ci, GMANColor const& Oi);

} // namespace gman
