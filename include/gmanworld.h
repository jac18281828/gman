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

#include <cstddef>
#include <iterator>
#include <memory>
#include <ranges>
#include <utility>
#include <vector>

#include "gman/export.h"
#include "gmanowned.h"
#include "gmanprimitive.h"

class GMANWorld;

namespace gman {

/*
 * gman::WorldBuilder
 *
 * The open world: it owns the primitives added to it, in the order added, and
 * closes into a GMANWorld. The scope that assembles a scene owns the builder;
 * a reader never sees one. It moves and does not copy, as the primitives it
 * owns do not. A builder is not thread-safe: every add, and freeze(), runs on
 * one thread.
 *
 *   auto builder = gman::WorldBuilder();
 *   builder.add(std::move(primitive));
 *   const auto world = std::move(builder).freeze();
 */
class GMAN_EXPORT WorldBuilder {
public:
  WorldBuilder() = default;
  WorldBuilder(WorldBuilder const&) = delete;
  WorldBuilder& operator=(WorldBuilder const&) = delete;
  WorldBuilder(WorldBuilder&&) = default;
  WorldBuilder& operator=(WorldBuilder&&) = default;

  // Appends primitive and takes ownership. An empty owner adds nothing.
  void add(Owned<GMANPrimitive> primitive);

  // Closes the entries added so far, in order, into a GMANWorld and leaves
  // this builder empty.
  GMANWorld freeze() &&;

private:
  std::vector<Owned<GMANPrimitive>> primitives;
};

} // namespace gman

/*
 * GMANWorld
 *
 * The frozen world: every primitive a scene holds, in the order added, closed
 * to change. A world has no add; gman::WorldBuilder builds one and freeze()
 * hands it over. Every scope that reads a scene borrows it as a
 * GMANWorld const&.
 *
 * A world is a cheap value. Copying it shares the primitives, so a copy
 * outlives its source and the primitives live until the last world sharing
 * them goes. clone() is the way back to editing: it returns a builder holding
 * a deep clone of each primitive.
 *
 * A frozen world is thread-safe and supports parallel rendering.
 *
 * begin() and end() are const, and the iterators hold no state in the world,
 * so any number of walks run at once:
 *
 *   for (GMANPrimitive const& primitive : world) { ... }
 *
 * ofType<T>() is the same walk filtered to the primitives that are a T:
 *
 *   for (GMANRayPrimitive const& primitive : world.ofType<GMANRayPrimitive>()) { ... }
 */
class GMAN_EXPORT GMANWorld {
private:
  using Storage = std::vector<gman::Owned<GMANPrimitive>>;

public:
  class Iterator {
  public:
    using value_type = GMANPrimitive;
    using difference_type = std::ptrdiff_t;
    using reference = GMANPrimitive const&;
    using pointer = GMANPrimitive const*;
    using iterator_category = std::forward_iterator_tag;
    using iterator_concept = std::forward_iterator_tag;

    Iterator() = default;

    reference operator*() const { return **position; }
    pointer operator->() const { return position->get(); }

    Iterator& operator++() {
      ++position;
      return *this;
    }

    Iterator operator++(int) {
      const auto before = *this;
      ++position;
      return before;
    }

    friend bool operator==(Iterator const&, Iterator const&) = default;

  private:
    friend class GMANWorld;

    explicit Iterator(Storage::const_iterator at) : position(at) {}

    Storage::const_iterator position;
  };

  // An empty world.
  GMANWorld() = default;

  // A builder holding a deep clone of each primitive, in order. The clone
  // shares nothing with this world and outlives it; this world is unchanged.
  gman::WorldBuilder clone() const;

  Iterator begin() const { return primitives ? Iterator(primitives->begin()) : Iterator(); }
  Iterator end() const { return primitives ? Iterator(primitives->end()) : Iterator(); }

  // The primitives that are a T, in the order added: a derived class appears
  // under its base.
  template <typename T> auto ofType() const {
    return std::ranges::subrange(begin(), end()) | std::views::filter([](GMANPrimitive const& primitive) {
             return dynamic_cast<T const*>(&primitive) != nullptr;
           }) |
           std::views::transform(
               [](GMANPrimitive const& primitive) -> T const& { return dynamic_cast<T const&>(primitive); });
  }

private:
  friend class gman::WorldBuilder;

  explicit GMANWorld(std::shared_ptr<Storage const> shared) : primitives(std::move(shared)) {}

  std::shared_ptr<Storage const> primitives;
};
