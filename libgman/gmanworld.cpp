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

#include <memory>
#include <utility>
#include <vector>

#include "gmanowned.h"
#include "gmanprimitive.h"
#include "gmanworld.h"

namespace gman {

void WorldBuilder::add(Owned<GMANPrimitive> primitive) {
  if (!primitive) {
    return;
  }
  primitives.push_back(std::move(primitive));
}

GMANWorld WorldBuilder::freeze() && {
  auto world = GMANWorld(std::make_shared<std::vector<Owned<GMANPrimitive>> const>(std::move(primitives)));
  primitives.clear();
  return world;
}

} // namespace gman

gman::WorldBuilder GMANWorld::clone() const {
  auto builder = gman::WorldBuilder();
  for (auto const& primitive : *this) {
    builder.add(primitive.clone());
  }
  return builder;
}
