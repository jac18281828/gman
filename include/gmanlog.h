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

#include <format>
#include <string_view>
#include <utility>

#include "gman/export.h"

/*
 * GMAN logging
 *
 * Free functions, not members of a base class. An unqualified debug("...")
 * from anywhere in the tree finds them.
 */

// supported logging levels; a level shows its own messages and those of every level after it in this list
typedef enum {
  LOGLVL_DEBUG = 0,   // debug output, on stderr; gman -d
  LOGLVL_VERBOSE = 1, // the version, each RIB file and the scene settings, on stderr; gman -vv
  LOGLVL_INFO = 2,    // a line for each image written, on stdout; gman -v
  LOGLVL_WARNING = 3, // possible problems, on stderr; the default
  LOGLVL_ERROR = 4,   // errors that have occurred, on stderr; gman -q
  LOGLVL_DISASTER = 5 // critical failures, on stderr
} GMANLogLevel;

// true when lvl would produce output at the current log level
GMAN_EXPORT bool logEnabled(GMANLogLevel lvl);

// write an already-formatted message at lvl to the log sink(s)
GMAN_EXPORT void logWrite(GMANLogLevel lvl, std::string_view message);

// log a debug message
template <class... Args> void debug(std::format_string<Args...> fmt, Args&&... args) {
  if (logEnabled(LOGLVL_DEBUG)) {
    logWrite(LOGLVL_DEBUG, std::format(fmt, std::forward<Args>(args)...));
  }
}

// log a verbose message: the scene and settings a render uses, shown under -vv and -d, on stderr
template <class... Args> void verbose(std::format_string<Args...> fmt, Args&&... args) {
  if (logEnabled(LOGLVL_VERBOSE)) {
    logWrite(LOGLVL_VERBOSE, std::format(fmt, std::forward<Args>(args)...));
  }
}

// log the line that names an image written, shown under -v, -vv and -d, on stdout; stdout holds these lines alone,
// so a plugin's settings belong in verbose()
template <class... Args> void info(std::format_string<Args...> fmt, Args&&... args) {
  if (logEnabled(LOGLVL_INFO)) {
    logWrite(LOGLVL_INFO, std::format(fmt, std::forward<Args>(args)...));
  }
}

// log a warning message
template <class... Args> void warning(std::format_string<Args...> fmt, Args&&... args) {
  if (logEnabled(LOGLVL_WARNING)) {
    logWrite(LOGLVL_WARNING, std::format(fmt, std::forward<Args>(args)...));
  }
}

// write an already-formatted warning unless the same text has been written since the last
// forgetWarningsOnce, and record nothing when warnings are disabled
GMAN_EXPORT void logWarningOnce(std::string_view message);

// log a warning message the first time its formatted text appears since the last forgetWarningsOnce
template <class... Args> void warningOnce(std::format_string<Args...> fmt, Args&&... args) {
  if (logEnabled(LOGLVL_WARNING)) {
    logWarningOnce(std::format(fmt, std::forward<Args>(args)...));
  }
}

// make every text warningOnce has written report again
GMAN_EXPORT void forgetWarningsOnce();

// log an error message
template <class... Args> void error(std::format_string<Args...> fmt, Args&&... args) {
  if (logEnabled(LOGLVL_ERROR)) {
    logWrite(LOGLVL_ERROR, std::format(fmt, std::forward<Args>(args)...));
  }
}

// log a complete disaster
template <class... Args> void disaster(std::format_string<Args...> fmt, Args&&... args) {
  if (logEnabled(LOGLVL_DISASTER)) {
    logWrite(LOGLVL_DISASTER, std::format(fmt, std::forward<Args>(args)...));
  }
}

// set an output file for logging
GMAN_EXPORT void setLogFile(const char* path);

// set to true to have log messages go to the terminal: info() lines on stdout, every other level on stderr
GMAN_EXPORT void setScreenOutput(bool output);

// set the current logging level to lvl
GMAN_EXPORT void setLogLevel(GMANLogLevel lvl);

/*
 * RenderMan API GMANLog
 *
 */

class GMAN_EXPORT GMANLog {
public:
  GMANLog(); // default constructor

  ~GMANLog(); // default destructor

  void setLogLevel(GMANLogLevel lvl) { ::setLogLevel(lvl); }

  void setLogFile(const char* path) { ::setLogFile(path); }

  void setScreenOutput(bool output) { ::setScreenOutput(output); }
};
