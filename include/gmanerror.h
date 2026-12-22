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

#include <string>

#include "gman/export.h"
#include "ri.h"

namespace gman {

/*
 * A position in a RIB being parsed. A line of 0 means no position.
 */
struct SourceLocation {
  std::string file;
  int line{};

  bool known() const { return !file.empty() && line > 0; }
};

/*
 * Publishes a location for the calling thread while it lives and restores
 * the location it replaced on destruction. RiErrorPrint and RiErrorAbort
 * write "<file>:<line>: " ahead of a report while a known location is
 * published; a thread with none publishes nothing and reports as before.
 */
class GMAN_EXPORT LocationScope {
private:
  SourceLocation previous;

public:
  explicit LocationScope(SourceLocation location);
  ~LocationScope();
  LocationScope(LocationScope const&) = delete;
  LocationScope& operator=(LocationScope const&) = delete;
};

} // namespace gman

class GMAN_EXPORT GMANError {
private:
  int code;
  int severity;
  std::string message;
  gman::SourceLocation location;

public:
  GMANError();
  GMANError(int cd, int sev, const char* msg);

  void set(int cd, int sev, const char* msg);
  void setCode(int cd) { code = cd; }
  void setSeverity(int sev) { severity = sev; }
  void setMessage(const char* msg) { message = std::string(msg); }

  int getCode() const { return code; }
  int getSeverity() const { return severity; }
  const char* getMessage() const { return message.c_str(); }

  // Where in a RIB the error belongs, set by the parser as the error leaves
  // it; unknown for an error raised elsewhere.
  gman::SourceLocation const& getLocation() const { return location; }
  void setLocation(gman::SourceLocation const& where) { location = where; }
};

extern void GMAN_EXPORT GMANHandleError(GMANError&);

extern RtErrorHandler GMAN_EXPORT GMANErrorHandler;
