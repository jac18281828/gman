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

/*
 * gman::Unload as the Destroy of a gman::Owned, with no plugin. A module
 * handle is a shared_ptr<void> whose deleter appends "module released" to an
 * event list. A destroy function appends "destroy function" and a test type's
 * destructor appends "deleted", so each way of freeing the object is
 * observable and its order against the module's release is the list's order.
 */

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanowned.h"

namespace {

using Events = std::vector<std::string>;

Events events;

class Probe {
public:
  ~Probe() { events.push_back("deleted"); }
};

using ProbeOwner = gman::Owned<Probe, gman::Unload<Probe>>;

void destroyProbe(Probe* probe) {
  events.push_back("destroy function");
  std::default_delete<Probe>{}(probe);
}

std::shared_ptr<void> moduleHandle() {
  return {&events, [](void*) { events.push_back("module released"); }};
}

void checkEvents(Events const& expected, std::string const& what) { check(events == expected, what); }

ProbeOwner ownerOf(gman::Unload<Probe> unload) {
  return ProbeOwner(std::make_unique<Probe>().release(), std::move(unload));
}

void checkDestroyFunctionThenModule() {
  events.clear();
  {
    const auto owner = ownerOf(gman::Unload<Probe>(destroyProbe, moduleHandle()));
    check(events.empty(), "with a destroy function: nothing runs while the owner lives");
  }
  checkEvents({"destroy function", "deleted", "module released"},
              "with a destroy function: the function runs, then the module is released, once each");
}

void checkModuleWithoutDestroyFunction() {
  events.clear();
  {
    const auto owner = ownerOf(gman::Unload<Probe>(moduleHandle()));
    check(events.empty(), "with a module alone: nothing runs while the owner lives");
  }
  checkEvents({"deleted", "module released"},
              "with a module alone: the object is deleted, then the module is released");
}

void checkDefaultConstructedDeletes() {
  events.clear();
  {
    const auto owner = ownerOf(gman::Unload<Probe>());
    check(events.empty(), "default-constructed: nothing runs while the owner lives");
  }
  checkEvents({"deleted"}, "default-constructed: the object it was given is deleted");
}

void checkOrderAfterMove() {
  events.clear();
  {
    auto first = ownerOf(gman::Unload<Probe>(destroyProbe, moduleHandle()));
    auto const* const object = first.get();
    {
      const auto second = std::move(first);
      check(first == nullptr && second.get() == object, "after a move: the new owner has the object");
      check(events.empty(), "after a move: nothing runs");
    }
    checkEvents({"destroy function", "deleted", "module released"},
                "after a move: the object dies once with its new owner, and its module goes after it");
  }
  checkEvents({"destroy function", "deleted", "module released"}, "after a move: the moved-from owner adds no event");
}

void checkMoveAssignmentReleasesOldModuleAfterObject() {
  events.clear();
  {
    auto target = ownerOf(gman::Unload<Probe>(destroyProbe, moduleHandle()));
    target = ownerOf(gman::Unload<Probe>());
    checkEvents({"destroy function", "deleted", "module released"},
                "after a move assignment: the old object dies, then its module is released");
  }
  checkEvents({"destroy function", "deleted", "module released", "deleted"},
              "after a move assignment: the new object dies with its owner");
}

void checkModuleReleasedAfterReset() {
  events.clear();
  {
    auto owner = ownerOf(gman::Unload<Probe>(destroyProbe, moduleHandle()));
    owner.reset();
    checkEvents({"destroy function", "deleted"},
                "after reset: the object is destroyed and the module is not yet released");
  }
  checkEvents({"destroy function", "deleted", "module released"}, "after reset: the module goes with the owner");
}

void checkDefaultOwnedDeletes() {
  events.clear();
  {
    const auto owner = gman::make<Probe>();
    check(events.empty(), "gman::Owned<T>: nothing runs while the owner lives");
  }
  checkEvents({"deleted"}, "gman::Owned<T>: the object is deleted");
}

} // namespace

int main() {
  checkDestroyFunctionThenModule();
  checkModuleWithoutDestroyFunction();
  checkDefaultConstructedDeletes();
  checkOrderAfterMove();
  checkMoveAssignmentReleasesOldModuleAfterObject();
  checkModuleReleasedAfterReset();
  checkDefaultOwnedDeletes();

  return checkSummary("unload: an Unload destroys its object, then releases its module");
}
