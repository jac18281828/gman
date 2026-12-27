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
 * The library starts at LOGLVL_WARNING. verbose() reaches the log at
 * LOGLVL_VERBOSE and LOGLVL_DEBUG and stays quiet at LOGLVL_INFO and above;
 * info() still shows at LOGLVL_VERBOSE.
 */

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

#include "check.h"
#include "gmanlog.h"

namespace {

const std::string kVerboseLine = "GMAN VERBOSE: world has 3 primitives\n";
const std::string kInfoLine = "GMAN INFO: rendering\n";

std::string logAt(GMANLogLevel level) {
  const auto path = std::string{"logverbose.log"};
  std::remove(path.c_str());
  setLogFile(path.c_str());
  setScreenOutput(false);
  setLogLevel(level);

  verbose("world has {} primitives", 3);
  info("rendering");

  setLogFile("/dev/null");
  setLogLevel(LOGLVL_WARNING);
  setScreenOutput(true);

  auto in = std::ifstream{path, std::ios::binary};
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void testLibraryDefault() {
  check(logEnabled(LOGLVL_WARNING) && !logEnabled(LOGLVL_INFO),
        "before any call sets the level, warnings are enabled and info is not");
}

void testVerboseShowsAtVerboseAndDebug() {
  check(logAt(LOGLVL_VERBOSE).find(kVerboseLine) != std::string::npos, "verbose() shows at LOGLVL_VERBOSE");
  check(logAt(LOGLVL_DEBUG).find(kVerboseLine) != std::string::npos, "verbose() shows at LOGLVL_DEBUG");
}

void testVerboseHidesAtInfoAndAbove() {
  for (const auto level : {LOGLVL_INFO, LOGLVL_WARNING, LOGLVL_ERROR, LOGLVL_DISASTER}) {
    check(logAt(level).find("GMAN VERBOSE") == std::string::npos,
          "verbose() is silent at level " + std::to_string(static_cast<int>(level)));
  }
}

void testInfoShowsAtVerbose() {
  check(logAt(LOGLVL_VERBOSE).find(kInfoLine) != std::string::npos, "info() shows at LOGLVL_VERBOSE");
}

void testLevelOrder() {
  check(LOGLVL_DEBUG < LOGLVL_VERBOSE && LOGLVL_VERBOSE < LOGLVL_INFO, "LOGLVL_VERBOSE sits between debug and info");
}

} // namespace

int main() {
  testLibraryDefault();
  testVerboseShowsAtVerboseAndDebug();
  testVerboseHidesAtInfoAndAbove();
  testInfoShowsAtVerbose();
  testLevelOrder();

  return checkSummary("verbose() shows under -vv and -d and not by default");
}
