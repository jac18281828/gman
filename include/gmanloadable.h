/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
 *
 * Author: John Cairns <john@2ad.com>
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
#include <string>
#include <string_view>

#include "gman/export.h"
#include "gman/version.h"

/* Global loadable object types */

typedef void* GMANLoadableObjectHandle;

// The block a plugin's GMANGetLoadableInfo returns. A plugin initializes it with
// its name, author and description. builtFor is "gman " and the version of the
// headers that compile the plugin, and gman loads the plugin when the major and
// minor version there are its own.
//
// builtFor stays the first member in every release: gman reads it from a block
// that any release laid out. Its default stays a string literal in the default
// argument, which is evaluated in the plugin's own code; an inline variable
// holding the literal can bind to the copy in libgman.
struct GMANLoadableObjectInfo {
  constexpr GMANLoadableObjectInfo(char const* pluginName = nullptr, char const* pluginAuthor = nullptr,
                                   char const* pluginDescription = nullptr,
                                   char const* pluginBuiltFor = "gman " GMAN_VERSION)
      : builtFor(pluginBuiltFor), name(pluginName), author(pluginAuthor), description(pluginDescription) {}

  char const* builtFor;
  char const* name;
  char const* author;
  char const* description;
};

namespace gman {

// The file name of the plugin for token on this platform: CMake's module
// prefix, the token and CMake's module suffix, as in libmatte.so on Linux and
// macOS and matte.dll on Windows. The token is not inspected: "plastic.so"
// maps to the prefix, "plastic.so" and the suffix. Every plugin file name in
// the tree comes from this function.
GMAN_EXPORT std::string pluginFileName(std::string_view token);

} // namespace gman

/*
 * RenderMan API GMANLoadable
 *
 * This class provides the base support for loadable shared
 * objects within GMAN.
 *
 */

class GMAN_EXPORT GMANLoadable {
public:
  // a required function for every loadable object.
  // The function returning the loadable object info struct
  /* Return type is non-const to match what every loader actually defines --
   * the renderer and shader loaders all declare
   * "GMANLoadableObjectInfo *GMANGetLoadableInfo(void)". Declaring it const
   * here made the call through this pointer an incompatible function type,
   * which UBSan reports as undefined behavior. objInfo below is const, so the
   * result still converts on assignment; the plugin ABI is unchanged. */
  typedef GMANLoadableObjectInfo* (*LoadInfoFnc)();

  static const char* getInfoFncName;

protected:
  // The module's handle, shared by the loader cache and by every holder of an
  // object the module built. The module closes when the last of them releases
  // its reference.
  std::shared_ptr<void> object;

  const GMANLoadableObjectInfo* objInfo;

  /*
   * Protected methods
   */

  /*
   * Load a symbol by name form of the current object
   */
  void* loadSymbol(const char* symName);

public:
  // construct a loadable object from the
  // specified path
  GMANLoadable(const char* path); // default constructor

  ~GMANLoadable(); // default destructor

  // get name of DSO
  const char* getName() const;

  // get author of DSO
  const char* getAuthor() const;

  // get description of DSO
  const char* getDescription() const;
};
