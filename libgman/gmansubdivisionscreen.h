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

#include <span>

#include "gmanreal.h"
#include "gmansubdivision.h"
#include "gmanviewingsysteminputs.h"

namespace gman {

/// How many pixels cover one unit of length in camera space.
class PixelScale {
public:
  explicit PixelScale(ViewingSystemInputs const& camera);

  /// Under a perspective camera the answer falls with distance from the eye, which is above 0. An orthographic camera
  /// has one.
  Real pixelsPerUnit(Real distance) const;

private:
  bool perspective = true;
  Real atUnitDistance = 0;
};

/// Whether the straight edges of these camera-space arcs draw a smooth surface: at least 99% of their length on screen
/// is in edges within half a pixel of the surface.
bool isSmoothOnScreen(std::span<SubdivisionArc const> arcs, PixelScale const& scale);

} // namespace gman
