/* SPDX-License-Identifier: LGPL-2.1-or-later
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

/*
 * gman::WorldBuilder owns the primitives it is given, in the order added, and
 * an empty owner adds nothing. freeze() closes them into a GMANWorld and
 * leaves the builder empty. A GMANWorld has no add; copying one shares its
 * primitives, which die with the last world holding them, and clone() returns
 * a builder of deep copies. Iteration holds no state in the world, so walks
 * nest. ofType yields the primitives that are a given type, a derived class
 * under its base.
 */

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <iterator>
#include <ranges>
#include <set>
#include <type_traits>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanowned.h"
#include "gmanprimitive.h"
#include "gmanworld.h"

namespace {

int liveCount = 0;

class CountedPrimitive : public GMANPrimitive {
public:
  CountedPrimitive() { ++liveCount; }
  CountedPrimitive(CountedPrimitive const&) = delete;
  CountedPrimitive& operator=(CountedPrimitive const&) = delete;
  ~CountedPrimitive() override { --liveCount; }

  gman::Owned<GMANPrimitive> clone() const override { return gman::make<CountedPrimitive>(); }
};

class DerivedPrimitive : public CountedPrimitive {};

class UnrelatedPrimitive : public GMANPrimitive {
public:
  gman::Owned<GMANPrimitive> clone() const override { return gman::make<UnrelatedPrimitive>(); }
};

class BarePrimitive : public GMANPrimitive {
public:
  gman::Owned<GMANPrimitive> clone() const override { return gman::make<BarePrimitive>(*this); }
};

template <typename W>
concept AcceptsAdd = requires(W& w, gman::Owned<GMANPrimitive> p) { w.add(std::move(p)); };

static_assert(!AcceptsAdd<GMANWorld>);
static_assert(AcceptsAdd<gman::WorldBuilder>);
static_assert(std::ranges::forward_range<GMANWorld>);
static_assert(std::ranges::forward_range<GMANWorld const>);
static_assert(std::same_as<std::ranges::range_reference_t<GMANWorld>, GMANPrimitive const&>);
static_assert(std::same_as<std::ranges::range_reference_t<GMANWorld const>, GMANPrimitive const&>);
static_assert(std::is_copy_constructible_v<GMANWorld>);
static_assert(std::is_copy_assignable_v<GMANWorld>);
static_assert(std::is_move_constructible_v<gman::WorldBuilder>);

using BaseView = decltype(std::declval<GMANWorld const&>().ofType<CountedPrimitive>());
static_assert(std::ranges::forward_range<BaseView>);
static_assert(std::same_as<std::ranges::range_reference_t<BaseView>, CountedPrimitive const&>);

std::vector<GMANPrimitive const*> addresses(GMANWorld const& world) {
  auto walked = std::vector<GMANPrimitive const*>();
  for (auto const& primitive : world) {
    walked.push_back(&primitive);
  }
  return walked;
}

std::vector<GMANPrimitive const*> addCounted(gman::WorldBuilder& builder, int count) {
  auto added = std::vector<GMANPrimitive const*>();
  for (auto i = 0; i < count; ++i) {
    auto primitive = gman::make<CountedPrimitive>();
    added.push_back(primitive.get());
    builder.add(std::move(primitive));
  }
  return added;
}

void testOrder() {
  auto builder = gman::WorldBuilder();
  const auto added = addCounted(builder, 3);
  const auto world = std::move(builder).freeze();
  check(addresses(world) == added, "a range-for yields the three primitives in the order added");
  check(liveCount == 3, "the world holds the three primitives added to it");
}

void testEmptyOwnerAddsNothing() {
  auto builder = gman::WorldBuilder();
  builder.add(gman::Owned<GMANPrimitive>());
  auto primitive = gman::make<CountedPrimitive>();
  GMANPrimitive const* const added = primitive.get();
  builder.add(std::move(primitive));
  builder.add(gman::Owned<GMANPrimitive>());
  const auto world = std::move(builder).freeze();

  check(std::ranges::distance(world) == 1, "an empty owner adds nothing: the world holds one primitive");
  check(addresses(world) == std::vector<GMANPrimitive const*>{added}, "the one primitive is the one added");
}

void testOwnership() {
  {
    auto builder = gman::WorldBuilder();
    addCounted(builder, 2);
    check(liveCount == 2, "a builder holds what it was given");
  }
  check(liveCount == 0, "a builder destroys its primitives when it leaves its scope");

  {
    auto builder = gman::WorldBuilder();
    addCounted(builder, 2);
    const auto world = std::move(builder).freeze();
  }
  check(liveCount == 0, "a world destroys its primitives when it leaves its scope");

  auto builder = gman::WorldBuilder();
  addCounted(builder, 2);
  auto world = std::move(builder).freeze();
  check(liveCount == 2, "a world holds what it was given");
  world = GMANWorld();
  check(liveCount == 0, "assigning an empty world over a world destroys its primitives at once");

  auto next = gman::WorldBuilder();
  const auto added = addCounted(next, 1);
  world = std::move(next).freeze();
  check(addresses(world) == added, "the assigned world holds the one primitive of its builder");
  check(liveCount == 1, "the assigned world holds one primitive");
}

void testSharedCopy() {
  auto builder = gman::WorldBuilder();
  const auto added = addCounted(builder, 3);
  auto world = std::move(builder).freeze();
  auto copy = world;
  check(addresses(copy) == added && addresses(world) == added, "a copy of a world shares every primitive");
  check(liveCount == 3, "a copy creates no primitive");

  world = GMANWorld();
  check(liveCount == 3 && addresses(copy) == added, "the copy keeps the primitives after its source is reset");
  copy = GMANWorld();
  check(liveCount == 0, "the primitives die with the last world sharing them");
}

void testCloneSharesNothing() {
  auto builder = gman::WorldBuilder();
  const auto added = addCounted(builder, 2);
  const auto world = std::move(builder).freeze();

  const auto cloned = world.clone().freeze();
  const auto clonedAddresses = addresses(cloned);
  check(clonedAddresses.size() == added.size(), "a clone holds as many primitives as its source");
  check(liveCount == 4, "a clone creates a primitive for each one it copies");
  auto distinct = true;
  for (auto const* const entry : clonedAddresses) {
    distinct = distinct && std::ranges::find(added, entry) == added.end();
  }
  check(distinct, "a clone shares no primitive with its source");
  check(addresses(world) == added, "cloning leaves the source as it was");
}

void testFreezeEmptiesTheBuilder() {
  auto builder = gman::WorldBuilder();
  const auto added = addCounted(builder, 2);
  const auto first = std::move(builder).freeze();
  check(addresses(first) == added, "freeze hands every entry to the world");

  const auto second = std::move(builder).freeze();
  check(std::ranges::empty(second), "freeze leaves the builder empty");

  builder.add(gman::make<CountedPrimitive>());
  const auto third = std::move(builder).freeze();
  check(std::ranges::distance(third) == 1 && std::ranges::distance(first) == 2,
        "a builder takes new entries after a freeze, apart from the world it froze");
}

void testDefaultWorldIsEmpty() {
  const auto world = GMANWorld();
  check(world.begin() == world.end(), "a default world's begin equals its end");
  check(std::ranges::empty(world), "a default world is empty");
  const auto copy = world;
  check(copy.begin() == copy.end(), "a copy of a default world is empty");
}

void testConcurrentWalks() {
  auto builder = gman::WorldBuilder();
  addCounted(builder, 4);
  const auto world = std::move(builder).freeze();
  auto pairs = std::set<std::pair<GMANPrimitive const*, GMANPrimitive const*>>();
  for (auto const& outer : world) {
    for (auto const& inner : world) {
      pairs.emplace(&outer, &inner);
    }
  }
  check(pairs.size() == 16, "two nested walks over four primitives visit all 16 ordered pairs");
}

void testOfType() {
  auto builder = gman::WorldBuilder();
  auto base = gman::make<CountedPrimitive>();
  auto derived = gman::make<DerivedPrimitive>();
  auto unrelated = gman::make<UnrelatedPrimitive>();
  auto const* const baseAt = base.get();
  CountedPrimitive const* const derivedAt = derived.get();
  auto const* const unrelatedAt = unrelated.get();
  builder.add(std::move(base));
  builder.add(std::move(derived));
  builder.add(std::move(unrelated));
  builder.add(gman::make<BarePrimitive>());
  const auto world = std::move(builder).freeze();

  auto bases = std::vector<CountedPrimitive const*>();
  for (auto const& primitive : world.ofType<CountedPrimitive>()) {
    bases.push_back(&primitive);
  }
  check(bases == std::vector<CountedPrimitive const*>{baseAt, derivedAt},
        "ofType of the base yields the base and the derived instance in order");

  auto unrelateds = std::vector<UnrelatedPrimitive const*>();
  for (auto const& primitive : world.ofType<UnrelatedPrimitive>()) {
    unrelateds.push_back(&primitive);
  }
  check(unrelateds == std::vector<UnrelatedPrimitive const*>{unrelatedAt}, "ofType of the unrelated class yields one");

  const auto empty = GMANWorld();
  auto none = empty.ofType<CountedPrimitive>();
  check(std::ranges::empty(none), "ofType over an empty world is empty");
}

} // namespace

int main() {
  testOrder();
  testEmptyOwnerAddsNothing();
  testOwnership();
  testSharedCopy();
  testCloneSharesNothing();
  testFreezeEmptiesTheBuilder();
  testDefaultWorldIsEmpty();
  testConcurrentWalks();
  testOfType();

  return checkSummary("the builder owns and orders its primitives, freezes them into a world that copies by sharing, "
                      "clones apart, iterates concurrently and filters by type");
}
