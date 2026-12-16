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
 * A GMANLoadable built over libgman/gmanmodulenone.cpp cannot load a plugin. Its
 * constructor throws RIE_SYSTEM at RIE_SEVERE with a message naming the path and the
 * missing dynamic loading, whatever the path.
 *
 * This test compiles libgman/gmanloadable.cpp and libgman/gmanmodulenone.cpp itself
 * and does not link gman: linking it beside a second definition of GMANLoadable
 * would put two exported definitions in one process. The GMANError constructor
 * below stands in for libgman/gmanerror.cpp's.
 */

#include <cstdio>
#include <format>
#include <string>

#include "check.h"
#include "gmanerror.h"
#include "gmanloadable.h"
#include "ri.h"

GMANError::GMANError(RtInt cd, RtInt sev, const char* msg) : code(cd), severity(sev), message(msg) {}

namespace {

struct Caught {
  bool threw = false;
  RtInt code = 0;
  RtInt severity = 0;
  std::string message;
};

Caught construct(char const* path) {
  try {
    auto const loadable = GMANLoadable(path);
  } catch (GMANError const& error) {
    return {true, error.getCode(), error.getSeverity(), error.getMessage()};
  }
  return {};
}

void checkRefused(char const* path) {
  const auto caught = construct(path);
  std::printf("%s: code %d, severity %d, message \"%s\"\n", path, static_cast<int>(caught.code),
              static_cast<int>(caught.severity), caught.message.c_str());
  check(caught.threw, std::format("{} is refused", path));
  check(caught.code == RIE_SYSTEM, std::format("{} reports RIE_SYSTEM", path));
  check(caught.severity == RIE_SEVERE, std::format("{} reports RIE_SEVERE", path));
  const auto expected =
      std::format("Unable to open shared object specified by: {}: gman was built without dynamic loading", path);
  check(caught.message == expected, std::format("{} reports the build's missing dynamic loading", path));
}

} // namespace

int main() {
  checkRefused("libmatte.so");
  checkRefused("/no/such/dir/libgmanzbuffer.dylib");
  return checkSummary("loadablewithoutlibdl: ok");
}
