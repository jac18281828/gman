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

#include <cstdio>
#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <string_view>

#include "gmanlog.h"

/* log state */
static GMANLogLevel logLevel = LOGLVL_WARNING;
static FILE* logFile = NULL;
static bool screenOutput = true;
static std::mutex logMutex;
static std::set<std::string, std::less<>> warnedOnce;

bool logEnabled(GMANLogLevel lvl) {
  const auto guard = std::lock_guard(logMutex);
  return lvl >= logLevel;
}

// stdout holds the lines that name images written, so a script can read them as a list.
static FILE* screenFor(GMANLogLevel lvl) { return lvl == LOGLVL_INFO ? stdout : stderr; }

static void writeLocked(GMANLogLevel lvl, std::string_view message) {
  auto const* dispMsg = "";
  switch (lvl) {
  case LOGLVL_DEBUG:
    dispMsg = "GMAN DEBUG: ";
    break;
  case LOGLVL_VERBOSE:
    dispMsg = "GMAN VERBOSE: ";
    break;
  case LOGLVL_INFO:
    dispMsg = "GMAN INFO: ";
    break;
  case LOGLVL_WARNING:
    dispMsg = "GMAN WARNING: ";
    break;
  case LOGLVL_ERROR:
    dispMsg = "GMAN ERROR: ";
    break;
  case LOGLVL_DISASTER:
    dispMsg = "GMAN DISASTER: ";
    break;
  }
  auto line = std::string(message);
  if (!line.ends_with('\n')) {
    line += '\n';
  }
  if (logFile) {
    std::fprintf(logFile, "%s", dispMsg);
    std::fwrite(line.data(), 1, line.size(), logFile);
    std::fflush(logFile);
  }
  if (screenOutput) {
    auto* const screen = screenFor(lvl);
    std::fwrite(line.data(), 1, line.size(), screen);
    std::fflush(screen);
  }
}

void logWrite(GMANLogLevel lvl, std::string_view message) {
  const auto guard = std::lock_guard(logMutex);
  writeLocked(lvl, message);
}

void logWarningOnce(std::string_view message) {
  const auto guard = std::lock_guard(logMutex);
  if (LOGLVL_WARNING < logLevel || warnedOnce.find(message) != warnedOnce.end()) {
    return;
  }
  warnedOnce.emplace(message);
  writeLocked(LOGLVL_WARNING, message);
}

void forgetWarningsOnce() {
  const auto guard = std::lock_guard(logMutex);
  warnedOnce.clear();
}

// set an output file for logging
void setLogFile(const char* path) {
  auto opened = false;
  {
    const auto guard = std::lock_guard(logMutex);
    if (logFile != NULL) {
      std::fclose(logFile);
    }
    logFile = std::fopen(path, "ab");
    opened = logFile != NULL;
  }
  if (!opened) {
    warning("cannot open the log file {}; gman prints to the terminal alone.", path);
    return;
  }
  verbose("Setting log: {}", path);
}

void setScreenOutput(bool output) {
  const auto guard = std::lock_guard(logMutex);
  screenOutput = output;
}

void setLogLevel(GMANLogLevel lvl) {
  const auto guard = std::lock_guard(logMutex);
  logLevel = lvl;
}

/*
 * RenderMan API GMANLog
 *
 */

// default constructor
GMANLog::GMANLog() = default;

// default destructor
GMANLog::~GMANLog() = default;
