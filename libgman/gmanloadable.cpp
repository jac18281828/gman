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
#ifdef HAVE_LIBDL
#include <map>

#ifdef _WIN32
#include <format>
#include <system_error>

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#else
#include <format>
#endif
#include <string>

#include "gmanerror.h"
#include "gmanloadable.h"
#include "ri.h"

/*
 * RenderMan API GMANLoadable
 *
 */

const char* GMANLoadable::getInfoFncName = "GMANGetLoadableInfo";

#ifdef HAVE_LIBDL
namespace {

#ifdef _WIN32
RtVoid* openModule(char const* path) { return LoadLibraryA(path); }

RtVoid* findSymbol(RtVoid* module, char const* name) {
  return reinterpret_cast<RtVoid*>(GetProcAddress(static_cast<HMODULE>(module), name));
}

std::string moduleError() {
  const auto code = GetLastError();
  return std::format("{} (error {})", std::system_category().message(static_cast<int>(code)), code);
}
#else
RtVoid* openModule(char const* path) { return dlopen(path, RTLD_LAZY); }

RtVoid* findSymbol(RtVoid* module, char const* name) { return dlsym(module, name); }

std::string moduleError() { return dlerror(); }
#endif

// Handles are keyed by path and retained for the process lifetime: a
// second GMANLoadable naming an already-open module reuses this entry
// instead of dlopen'ing (and, at teardown, dlclose'ing) it again.
struct GMANLoadableCacheEntry {
  GMANLoadableObjectHandle object;
  const GMANLoadableObjectInfo* objInfo;
};

std::map<std::string, GMANLoadableCacheEntry>& loadableCache() {
  static std::map<std::string, GMANLoadableCacheEntry> cache;
  return cache;
}

} // namespace
#endif

// default constructor
GMANLoadable::GMANLoadable(const char* path) : object(nullptr), objInfo(nullptr) {

#ifdef HAVE_LIBDL
  auto& cache = loadableCache();
  auto cached = cache.find(path);
  if (cached != cache.end()) {
    object = cached->second.object;
    objInfo = cached->second.objInfo;
    return;
  }

  // load the specified path

  object = openModule(path);

  if (object == nullptr) {
    const auto reason = moduleError();
    auto errorMsg = std::string("Unable to open shared object specified by: ");
    errorMsg.append(path);
    errorMsg.append(": ");
    errorMsg.append(reason);

    throw(GMANError(RIE_SYSTEM, RIE_SEVERE, errorMsg.c_str()));
  }

  auto getInfo = (LoadInfoFnc)loadSymbol(getInfoFncName);

  if (getInfo == nullptr) {
    const auto reason = moduleError();
    auto errorMsg = std::string("Loadable Info function not found: ");

    errorMsg.append(getInfoFncName);
    errorMsg.append(": ");
    errorMsg.append(reason);

    throw(GMANError(RIE_SYSTEM, RIE_SEVERE, errorMsg.c_str()));
  }

  objInfo = getInfo();

  if (objInfo == nullptr) {
    throw(GMANError(RIE_SYSTEM, RIE_SEVERE, "Loadable module missing info data."));
  }

  cache[path] = {object, objInfo};
#else
  const auto errorMsg = std::format("Unable to load {}: gman was built without dynamic loading (HAVE_LIBDL)", path);
  throw(GMANError(RIE_SYSTEM, RIE_SEVERE, errorMsg.c_str()));
#endif
};

// default destructor
// Handles stay open: the cache above retains them for the process
// lifetime, since dlclose'ing one lets the dynamic linker remap another,
// still-live module into the freed address range.
GMANLoadable::~GMANLoadable() = default;

RtVoid* GMANLoadable::loadSymbol([[maybe_unused]] const char* symName) {
#ifdef HAVE_LIBDL
  return findSymbol(object, symName);
#else
  return nullptr;
#endif
}

// get name of DSO
const char* GMANLoadable::getName() const {
  if ((objInfo == nullptr) || (objInfo->name == nullptr))
    return "Unknown";
  return objInfo->name;
}

// get author of DSO
const char* GMANLoadable::getAuthor() const {
  if ((objInfo == nullptr) || (objInfo->author == nullptr))
    return "Unknown";
  return objInfo->author;
}

// get description of DSO
const char* GMANLoadable::getDescription() const {
  if ((objInfo == nullptr) || (objInfo->description == nullptr))
    return "Unknown";
  return objInfo->description;
}
