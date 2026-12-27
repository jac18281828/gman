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

#include <algorithm>
#include <cmath>

#include "gmancolor.h"
#include "gmancomposite.h"
#include "gmanreal.h"
#include "gmantypes.h"

namespace {

// A transmission below this in every channel is invisible in an 8-bit
// image.
constexpr gman::Real kTransmissionCutoff = (gman::Real)(1.0 / 255.0);

constexpr GMANColorSample kFullCoverage = 1.0;
constexpr GMANColorSample kNoCoverage = 0.0;

GMANColorSample clampCoverageChannel(GMANColorSample v) {
  if (std::isnan(v)) {
    return kFullCoverage;
  }
  return std::max<GMANColorSample>(std::min<GMANColorSample>(v, kFullCoverage), kNoCoverage);
}

} // namespace

namespace gman {

GMANColor clampCoverage(GMANColor const& os) {
  return GMANColor(clampCoverageChannel(os.getRed()), clampCoverageChannel(os.getGreen()),
                   clampCoverageChannel(os.getBlue()));
}

bool partlyOpaque(GMANAlpha const& alpha) {
  return alpha.getRed() < kFullCoverage || alpha.getGreen() < kFullCoverage || alpha.getBlue() < kFullCoverage;
}

bool transmissionNegligible(GMANColor const& transmission) {
  return transmission.getRed() < kTransmissionCutoff && transmission.getGreen() < kTransmissionCutoff &&
         transmission.getBlue() < kTransmissionCutoff;
}

Composite composeBehind(Composite const& running, GMANColor const& Ci, GMANColor const& Oi) {
  auto result = running;
  result.colour = result.colour + running.transmission * Ci;
  result.transmission = running.transmission * (kWhite - clampCoverage(Oi));
  return result;
}

} // namespace gman
