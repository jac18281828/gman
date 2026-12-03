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
 * An RI request that runs out of memory -- collecting an ellipsis request's
 * token/value pairs, or inside the renderer for a vector request -- reports
 * RIE_NOMEM through RiErrorHandler, naming the request, and returns to its C
 * caller; no exception crosses the C API. A replaced operator new, armed to
 * fail once, stands in for the allocation failure.
 */

#include <cstdlib>
#include <new>
#include <string>

#include "check.h"
#include "ri.h"

namespace {

bool armed = false;
bool failed = false;

RtInt lastCode = RIE_NOERROR;
RtInt lastSeverity = RIE_INFO;
std::string lastMessage;

RtVoid recordingErrorHandler(RtInt code, RtInt severity, char const* message) {
  lastCode = code;
  lastSeverity = severity;
  lastMessage = message;
}

void forgetReport() {
  lastCode = RIE_NOERROR;
  lastSeverity = RIE_INFO;
  lastMessage.clear();
}

} // namespace

void* operator new(std::size_t size) {
  if (armed) {
    armed = false;
    failed = true;
    throw std::bad_alloc();
  }
  auto* const p = std::malloc(size == 0 ? 1 : size);
  if (p == nullptr) {
    throw std::bad_alloc();
  }
  return p;
}

void operator delete(void* p) noexcept { std::free(p); }

void operator delete(void* p, std::size_t) noexcept { std::free(p); }

int main() {
  RiErrorHandler(recordingErrorHandler);

  // A sphere's Cs is varying: one colour for each of its four corners.
  RtColor color[4] = {{1, 0, 0}, {1, 0, 0}, {1, 0, 0}, {1, 0, 0}};
  auto thrown = false;
  armed = true;
  try {
    RiSphere(1, -1, 1, 360, "Cs", color, RI_NULL);
  } catch (...) {
    thrown = true;
  }
  armed = false;

  check(failed, "the allocation failure fired while RiSphere collected its parameter list");
  check(!thrown, "RiSphere returns to its caller");
  check(lastCode == RIE_NOMEM, "the failure is reported as RIE_NOMEM");
  check(lastSeverity == RIE_ERROR, "the failure is reported at RIE_ERROR");
  check(lastMessage == "RiSphere: out of memory reading its parameter list",
        "the report names the request: \"" + lastMessage + "\"");

  forgetReport();
  RiSphere(1, -1, 1, 360, "Cs", color, RI_NULL);
  check(lastMessage.find("out of memory") == std::string::npos, "with memory available RiSphere reports no NOMEM");

  // RiSphereV inside a world block, where the renderer accepts the sphere:
  // the first allocation it makes fails.
  RiBegin(RI_NULL);
  RiWorldBegin();
  forgetReport();
  failed = false;
  RtToken tokens[] = {"Cs"};
  RtPointer parms[] = {color};
  thrown = false;
  armed = true;
  try {
    RiSphereV(1, -1, 1, 360, 1, tokens, parms);
  } catch (...) {
    thrown = true;
  }
  armed = false;

  check(failed, "the allocation failure fired inside RiSphereV");
  check(!thrown, "RiSphereV returns to its caller");
  check(lastCode == RIE_NOMEM, "RiSphereV reports the failure as RIE_NOMEM");
  check(lastSeverity == RIE_ERROR, "RiSphereV reports the failure at RIE_ERROR");
  check(lastMessage == "RiSphereV: out of memory", "the report names the request: \"" + lastMessage + "\"");

  forgetReport();
  RiSphereV(1, -1, 1, 360, 1, tokens, parms);
  check(lastCode == RIE_NOERROR, "with memory available RiSphereV reports nothing: \"" + lastMessage + "\"");
  RiWorldEnd();
  RiEnd();

  return checkSummary("a request reports RIE_NOMEM instead of throwing");
}
