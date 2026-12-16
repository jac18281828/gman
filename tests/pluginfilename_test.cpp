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
 * gman::pluginFileName gives the file name of a plugin: CMake's module
 * prefix, the token and CMake's module suffix. The command line holds
 * (token, built file name) pairs, each built name read from the plugin
 * target's own file name, so renaming the file or the function fails this
 * test. The prefix and suffix are the text around the token in the first
 * built name. A token is not inspected: one that ends in .so is composed
 * like any other.
 */

#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>

#include "check.h"
#include "gmanloadable.h"

int main(int argc, char* argv[]) {
  if (argc < 3 || argc % 2 == 0) {
    std::fprintf(stderr, "usage: %s <token> <built file name> [<token> <built file name>]...\n", argv[0]);
    return 2;
  }

  auto prefix = std::string();
  auto suffix = std::string();
  for (auto i = 1; i < argc; i += 2) {
    const auto token = std::string(argv[i]);
    const auto built = std::string(argv[i + 1]);
    check(gman::pluginFileName(token) == built, token + ": the built file name is " + built);

    const auto at = built.find(token);
    if (i == 1 && at != std::string::npos) {
      prefix = built.substr(0, at);
      suffix = built.substr(at + token.size());
    }
  }

  check(!suffix.empty(), "the built file names end in a module suffix");
  check(gman::pluginFileName("plastic.so") == prefix + "plastic.so" + suffix,
        "a token ending in .so is composed without inspection");
  check(gman::pluginFileName("a/b") == prefix + "a/b" + suffix, "a token with a directory part is composed as is");
  check(gman::pluginFileName("") == prefix + suffix, "an empty token gives the prefix and the suffix");

  return checkSummary("plugin file names follow the platform's module convention");
}
