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
 * RiErrorPrint writes "<SEVERITY>: RIE_xxx -- message" through gmanlog, not
 * straight to std::cout: it reaches the log file at the level its severity
 * maps to (RIE_INFO verbose, RIE_WARNING warning, RIE_ERROR error, RIE_SEVERE
 * disaster), obeys the log level and the screen-output switch, and still
 * records RiLastError.
 */

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#include "check.h"
#include "gmanlog.h"
#include "redirectstdout.h"
#include "ri.h"

namespace {

std::string slurp(char const* path) {
  auto in = std::ifstream(path);
  auto text = std::stringstream();
  text << in.rdbuf();
  return text.str();
}

bool contains(std::string const& haystack, std::string const& needle) {
  return haystack.find(needle) != std::string::npos;
}

} // namespace

int main() {
  char const logPath[] = "errorprintlog.log";
  char const stdoutPath[] = "errorprintlog.out";
  std::remove(logPath);
  std::remove(stdoutPath);

  // Stdout goes to a file while the reports run, so a report that bypasses
  // gmanlog and writes to std::cout shows up there. So does the info line,
  // the one level gmanlog puts on stdout, if screen output stays on.
  auto redirected = false;
  auto lastError = RiLastError;
  {
    const auto redirect = GMANRedirectStdout(stdoutPath);
    redirected = redirect.active();

    setScreenOutput(false);
    setLogFile(logPath);
    setLogLevel(LOGLVL_VERBOSE);

    RiErrorPrint(RIE_NOMEM, RIE_INFO, "info text");
    RiErrorPrint(RIE_RANGE, RIE_WARNING, "warning text");
    RiErrorPrint(RIE_BADTOKEN, RIE_ERROR, "error text");
    RiErrorPrint(RIE_BUG, RIE_SEVERE, "severe text");
    lastError = RiLastError;
    info("info line");

    setLogLevel(LOGLVL_DISASTER);
    RiErrorPrint(RIE_RANGE, RIE_WARNING, "hidden warning");
    RiErrorPrint(RIE_BUG, RIE_SEVERE, "shown severe");
  }
  setLogFile("/dev/null");

  check(redirected, "stdout redirects to a file while the reports run");
  const auto log = slurp(logPath);
  check(contains(log, "GMAN VERBOSE: INFO: RIE_NOMEM -- info text\n"), "RIE_INFO is written at verbose level");
  check(contains(log, "GMAN WARNING: WARNING: RIE_RANGE -- warning text\n"), "RIE_WARNING is written at warning level");
  check(contains(log, "GMAN ERROR: ERROR: RIE_BADTOKEN -- error text\n"), "RIE_ERROR is written at error level");
  check(contains(log, "GMAN DISASTER: SEVERE: RIE_BUG -- severe text\n"), "RIE_SEVERE is written at disaster level");
  check(lastError == RIE_BUG, "RiLastError records the code of the last report");
  check(!contains(log, "hidden warning"), "a report below the log level is not written");
  check(contains(log, "GMAN DISASTER: SEVERE: RIE_BUG -- shown severe\n"),
        "a report at the log level is still written");
  check(slurp(stdoutPath).empty(), "nothing reaches stdout when screen output is off");

  return checkSummary("RiErrorPrint reports through gmanlog");
}
