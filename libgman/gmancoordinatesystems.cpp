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
#include <array>
#include <optional>
#include <string>
#include <string_view>

#include "gmancoordinatesystems.h"
#include "gmaninvertiblematrix.h"
#include "gmanmatrix4.h"

namespace gman {

std::optional<BuiltInSpace> builtInSpace(std::string_view name) {
  struct Entry {
    std::string_view name;
    BuiltInSpace space;
  };
  constexpr auto table = std::array<Entry, 8>{{
      {"current", BuiltInSpace::current},
      {"camera", BuiltInSpace::camera},
      {"world", BuiltInSpace::world},
      {"object", BuiltInSpace::object},
      {"shader", BuiltInSpace::shader},
      {"screen", BuiltInSpace::screen},
      {"raster", BuiltInSpace::raster},
      {"NDC", BuiltInSpace::ndc},
  }};
  const auto entry = std::ranges::find(table, name, &Entry::name);
  if (entry == table.end()) {
    return std::nullopt;
  }
  return entry->space;
}

CoordinateSystems CoordinateSystems::with(std::string_view name, GMANMatrix4 const& toCamera) const {
  auto extended = *this;
  extended.entries.insert_or_assign(std::string(name),
                                    CoordinateSystem{toCamera, InvertibleMatrix::inverseOf(toCamera)});
  return extended;
}

std::optional<CoordinateSystem> CoordinateSystems::find(std::string_view name) const {
  const auto entry = entries.find(name);
  if (entry == entries.end()) {
    return std::nullopt;
  }
  return entry->second;
}

} // namespace gman
