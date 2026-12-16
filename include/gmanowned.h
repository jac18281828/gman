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

#include <memory>
#include <utility>

namespace gman {

/*
 * GMAN ownership
 *
 * The one owner a primitive, a light or a plugin object has. A factory
 * returns an Owned, the world or the light manager takes one, and the owned
 * object dies with its owner. An empty Owned stands for a request that built
 * nothing.
 */

// An owner of one T, destroying it when the owner goes. Destroy is the
// callable that destroys the object; it defaults to delete.
template <typename T, typename Destroy = std::default_delete<T>> using Owned = std::unique_ptr<T, Destroy>;

// The Destroy for an object a plugin built, as Owned<T, Unload<T>>. Built with
// the plugin's destroy function and the module's handle, an Unload runs that
// function on the object. Built with the handle alone, it deletes the object,
// as a plugin with no destroy function needs. Default-constructed, it has no
// module and deletes the object. The object is destroyed first. The handle is
// released after, when the owner is destroyed or reassigned, so the module
// stays mapped while plugin code runs. A reset() destroys the object alone.
template <typename T> class Unload {
public:
  using DestroyFn = void (*)(T*);

  Unload() = default;

  explicit Unload(std::shared_ptr<void> moduleHandle) : module(std::move(moduleHandle)) {}

  Unload(DestroyFn destroyFn, std::shared_ptr<void> moduleHandle)
      : destroy(destroyFn), module(std::move(moduleHandle)) {}

  void operator()(T* object) const {
    if (destroy == nullptr) {
      std::default_delete<T>{}(object);
      return;
    }
    destroy(object);
  }

private:
  DestroyFn destroy = nullptr;
  std::shared_ptr<void> module;
};

// Builds a T from args and returns its owner.
template <typename T, typename... Args> Owned<T> make(Args&&... args) {
  return std::make_unique<T>(std::forward<Args>(args)...);
}

} // namespace gman
