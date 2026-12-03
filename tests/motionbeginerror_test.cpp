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
 * RiMotionBegin with a negative count cannot size its time list. The
 * std::length_error that raises is reported through RiErrorHandler as RIE_BUG
 * at RIE_SEVERE, its message prefixed with the request name, and the request
 * returns to its C caller; no exception crosses the C API.
 */

#include <string>

#include "check.h"
#include "ri.h"

namespace {

RtInt lastCode = RIE_NOERROR;
RtInt lastSeverity = RIE_INFO;
std::string lastMessage;

RtVoid recordingErrorHandler(RtInt code, RtInt severity, char const* message) {
  lastCode = code;
  lastSeverity = severity;
  lastMessage = message;
}

} // namespace

int main() {
  RiErrorHandler(recordingErrorHandler);

  auto thrown = false;
  try {
    RiMotionBegin(-1, 0.0, 1.0, RI_NULL);
  } catch (...) {
    thrown = true;
  }

  check(!thrown, "RiMotionBegin(-1, ...) returns to its caller");
  check(lastCode == RIE_BUG, "the failure is reported as RIE_BUG");
  check(lastSeverity == RIE_SEVERE, "the failure is reported at RIE_SEVERE");
  check(lastMessage.starts_with("RiMotionBegin: ") && lastMessage.size() > std::string("RiMotionBegin: ").size(),
        "the report names the request and carries the exception's message: \"" + lastMessage + "\"");

  return checkSummary("RiMotionBegin reports a bad count instead of throwing");
}
