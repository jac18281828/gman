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
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "gmanerror.h"
#include "gmanloadable.h"
#include "gmanloadablecache.h"
#include "gmanmodule.h"
#include "ri.h"

/*
 * RenderMan API GMANLoadable
 *
 */

const char* GMANLoadable::getInfoFncName = "GMANGetLoadableInfo";

namespace {

// One module opened by path, with the info block its GMANGetLoadableInfo
// returned.
struct GMANLoadableCacheEntry {
  std::shared_ptr<void> module;
  const GMANLoadableObjectInfo* objInfo;
};

// One reference to each module a GMANLoadable opened, kept until the cache is
// destroyed or gman::releaseLoadableCache drops it. A module closes after the
// cache and every other holder have released their references. A second
// GMANLoadable naming an open module reuses its entry instead of opening it
// again. A module that opens but returns no info has no entry; its reference
// is kept in rejected.
struct GMANLoadableCache {
  std::map<std::string, GMANLoadableCacheEntry> entries;
  std::vector<std::shared_ptr<void>> rejected;
};

GMANLoadableCache& loadableCache() {
  static GMANLoadableCache cache;
  return cache;
}

} // namespace

// default constructor
GMANLoadable::GMANLoadable(const char* path) : object(nullptr), objInfo(nullptr) {

  auto& cache = loadableCache();
  auto cached = cache.entries.find(path);
  if (cached != cache.entries.end()) {
    object = cached->second.module;
    objInfo = cached->second.objInfo;
    return;
  }

  // load the specified path

  const auto opened = gman::openModule(path);

  if (opened == nullptr) {
    const auto reason = gman::moduleError();
    auto errorMsg = std::string("Unable to open shared object specified by: ");
    errorMsg.append(path);
    errorMsg.append(": ");
    errorMsg.append(reason);

    throw(GMANError(RIE_SYSTEM, RIE_SEVERE, errorMsg.c_str()));
  }

  object = std::shared_ptr<void>(opened, gman::closeModule);

  auto getInfo = (LoadInfoFnc)loadSymbol(getInfoFncName);

  if (getInfo == nullptr) {
    const auto reason = gman::moduleError();
    auto errorMsg = std::string("Loadable Info function not found: ");

    errorMsg.append(getInfoFncName);
    errorMsg.append(": ");
    errorMsg.append(reason);

    cache.rejected.push_back(object);
    throw(GMANError(RIE_SYSTEM, RIE_SEVERE, errorMsg.c_str()));
  }

  objInfo = getInfo();

  if (objInfo == nullptr) {
    cache.rejected.push_back(object);
    throw(GMANError(RIE_SYSTEM, RIE_SEVERE, "Loadable module missing info data."));
  }

  cache.entries[path] = {object, objInfo};
};

// default destructor
// Releases this loadable's reference to its module. The module closes when the
// loader cache and every other holder have released theirs.
GMANLoadable::~GMANLoadable() = default;

RtVoid* GMANLoadable::loadSymbol(const char* symName) { return gman::findSymbol(object.get(), symName); }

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

namespace gman {

void releaseLoadableCache() {
  auto& cache = loadableCache();
  cache.entries.clear();
  cache.rejected.clear();
}

} // namespace gman
