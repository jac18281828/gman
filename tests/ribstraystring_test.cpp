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
 * A string that follows a complete RIB request raises RIE_SYNTAX through
 * RiErrorHandler and does not stop the parse. Orientation "inside" "extra"
 * reports the stray string after a request that reads one string, and
 * Color 1 0 0 "extra" reports it after a request that reads only numbers;
 * each request keeps its arguments and the Sphere after each still arrives.
 * Dropping either stray string silently, or throwing out of the parse so a
 * Sphere never runs, fails a check below.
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
  std::string orientation;
  std::vector<RtFloat> color;
  int spheres = 0;

  RtVoid RiBegin(RtToken) override {}
  RtVoid RiEnd() override {}
  RtVoid RiOrientation(RtToken value) override { orientation = value; }
  RtVoid RiColor(RtColor value) override { color.assign(value, value + 3); }
  RtVoid RiSphereV(RtFloat, RtFloat, RtFloat, RtFloat, RtInt, RtToken[], RtPointer[]) override { ++spheres; }
};

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const auto rib = std::string(argv[1]) + "/straystring.rib";

  recorded.clear();
  const auto prior = GMANErrorHandler;
  GMANErrorHandler = recordingErrorHandler;

  auto renderMan = RecordingRenderMan();
  auto threw = false;
  try {
    auto parser = GMANRIBParse(renderMan, rib.c_str());
    parser.parse();
  } catch (GMANError const&) {
    threw = true;
  }

  GMANErrorHandler = prior;

  check(!threw, "straystring.rib: the parse does not throw");
  const auto reports = recorded.size();
  check(reports == 2, "straystring.rib: RiErrorHandler receives exactly two reports, one per stray string");
  if (reports == 2) {
    for (auto const& report : recorded) {
      check(report.code == RIE_SYNTAX, "straystring.rib: each report is RIE_SYNTAX");
      check(report.severity == RIE_ERROR, "straystring.rib: each report is at RIE_ERROR");
      check(report.message == "Unexpected string.", "straystring.rib: each message is \"Unexpected string.\"");
    }
  }
  const auto expectedColor = std::vector<RtFloat>{RtFloat{1}, RtFloat{0}, RtFloat{0}};
  check(renderMan.orientation == "inside", "straystring.rib: Orientation keeps inside and does not consume the stray");
  check(renderMan.color == expectedColor, "straystring.rib: Color keeps (1, 0, 0) and does not consume the stray");
  check(renderMan.spheres == 2, "straystring.rib: the Sphere after each stray string still parses");

  return checkSummary("a stray string between RIB requests is RIE_SYNTAX and the next request still parses");
}
