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

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

#include "gman/export.h"
#include "gmanmatrix4.h"

namespace gman {

// The spaces RenderMan defines before a scene declares any. A scene cannot
// bind a coordinate system to their names.
enum class BuiltInSpace { current, camera, world, object, shader, screen, raster, ndc };

// The built-in space that name spells: "current", "camera", "world", "object",
// "shader", "screen", "raster" or "NDC", matched exactly and case-sensitively.
// Empty for any other name.
GMAN_EXPORT std::optional<BuiltInSpace> builtInSpace(std::string_view name);

// A coordinate system the scene named with RiCoordinateSystem: its matrix to
// camera space and that matrix's inverse, taken at shutter time 0. The inverse
// is empty where the matrix has none.
struct GMAN_EXPORT CoordinateSystem {
  GMANMatrix4 toCamera;
  std::optional<GMANMatrix4> fromCamera = GMANMatrix4();
};

// The names a scene has declared with RiCoordinateSystem, each bound to the
// coordinate system the current transformation defined when the name was
// declared. A table is an immutable value: with returns a new table and changes
// none, so a primitive that holds a table keeps the names that were declared
// when its request was made. Names match exactly and case-sensitively.
class GMAN_EXPORT CoordinateSystems {
public:
  // The table with no names.
  CoordinateSystems() = default;

  // A table holding every name of this one, and name bound to toCamera in place
  // of any entry of that name here. The entry's fromCamera is toCamera's inverse
  // and is empty when toCamera has none.
  [[nodiscard]] CoordinateSystems with(std::string_view name, GMANMatrix4 const& toCamera) const;

  // The coordinate system bound to name, empty when the table has no such name.
  [[nodiscard]] std::optional<CoordinateSystem> find(std::string_view name) const;

private:
  std::map<std::string, CoordinateSystem, std::less<>> entries;
};

} // namespace gman
