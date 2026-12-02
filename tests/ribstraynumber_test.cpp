/* SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Copyright (c) 2026 Beehtrix <walkin_danger@hotmail.com>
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
 * A number that follows a complete RIB request raises RIE_SYNTAX through
 * RiErrorHandler and does not stop the parse: Color 1 0 0 0.5 sets the
 * colour to (1, 0, 0), reports the stray 0.5, and the Sphere after it still
 * arrives. Skipping the number silently, or throwing out of the parse so
 * the Sphere never runs, each fails a check below.
 */

#include <cstdio>
#include <string>
#include <vector>

#include "check.h"
#include "gmanascii.h"
#include "gmanerror.h"
#include "gmanribparse.h"
#include "ri.h"

namespace {

struct RecordedError {
  RtInt code = 0;
  RtInt severity = 0;
  std::string message;
};

std::vector<RecordedError> recorded;

RtVoid recordingErrorHandler(RtInt code, RtInt severity, char const* message) {
  recorded.push_back({code, severity, message});
}

class RecordingRenderMan : public GMANASCII {
public:
  std::vector<RtFloat> color;
  int spheres = 0;

  RtVoid RiBegin(RtToken) override {}
  RtVoid RiEnd() override {}
  RtVoid RiColor(RtColor value) override { color.assign(value, value + 3); }
  RtVoid RiSphereV(RtFloat, RtFloat, RtFloat, RtFloat, RtInt, RtToken[], RtPointer[]) override { ++spheres; }
};

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const std::string rib = std::string(argv[1]) + "/straynumber.rib";

  recorded.clear();
  RtErrorHandler const prior = GMANErrorHandler;
  GMANErrorHandler = recordingErrorHandler;

  RecordingRenderMan renderMan;
  bool threw = false;
  try {
    GMANRIBParse parser(renderMan, rib.c_str());
    parser.parse();
  } catch (GMANError const&) {
    threw = true;
  }

  GMANErrorHandler = prior;

  check(!threw, "straynumber.rib: the parse does not throw");
  check(recorded.size() == 1, "straynumber.rib: RiErrorHandler sees exactly one report");
  check(!recorded.empty() && recorded.front().code == RIE_SYNTAX, "straynumber.rib: the report is RIE_SYNTAX");
  check(!recorded.empty() && recorded.front().severity == RIE_ERROR, "straynumber.rib: the report is at RIE_ERROR");
  check(!recorded.empty() && recorded.front().message == "Unexpected number.",
        "straynumber.rib: the message is \"Unexpected number.\"");
  check(renderMan.color == std::vector<RtFloat>({1.0f, 0.0f, 0.0f}),
        "straynumber.rib: Color keeps (1, 0, 0) and does not consume the stray");
  check(renderMan.spheres == 1, "straynumber.rib: the Sphere after the stray number still parses");

  return checkSummary("a stray number between RIB requests is RIE_SYNTAX and the next request still parses");
}
