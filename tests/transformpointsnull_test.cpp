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
 * RiTransformPoints, issued with no active context, reports RIE_NOTSTARTED
 * through RiErrorHandler and returns NULL, as the RenderMan Interface
 * specifies for a failure; no exception crosses the C API.
 */

#include <string>

#include "check.h"
#include "ri.h"

namespace {

RtInt lastCode = RIE_NOERROR;
std::string lastMessage;

RtVoid recordingErrorHandler(RtInt code, RtInt, char const* message) {
  lastCode = code;
  lastMessage = message;
}

} // namespace

int main() {
  RiErrorHandler(recordingErrorHandler);

  // The active context is process-wide, so this runs before any RiBegin.
  RtPoint points[1] = {{1, 2, 3}};
  RtPoint* result = points;
  auto thrown = false;
  try {
    result = RiTransformPoints("camera", "world", 1, points);
  } catch (...) {
    thrown = true;
  }

  check(!thrown, "RiTransformPoints with no context returns to its caller");
  check(result == nullptr, "RiTransformPoints with no context returns NULL");
  check(lastCode == RIE_NOTSTARTED, "RiTransformPoints with no context reports RIE_NOTSTARTED");
  check(lastMessage == "No active context", "the report reads \"" + lastMessage + "\"");

  return checkSummary("RiTransformPoints fails with NULL, not an exception");
}
