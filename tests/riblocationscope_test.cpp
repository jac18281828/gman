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
 * GMANRIBParse::parse publishes the file and line it is reading for the
 * thread while it parses and leaves nothing published afterwards, whether it
 * returns or throws, so a report an embedder makes after the parse prints
 * without a stale location. The Sphere request sees the location published
 * for its statement, which keeps the checks after the parse from passing
 * because nothing was ever published.
 */

#include <cstdio>
#include <fstream>
#include <string>

#include "check.h"
#include "gmanascii.h"
#include "gmanerror.h"
#include "gmanerrorlocation.h"
#include "gmanribparse.h"
#include "ri.h"

namespace {

void silentErrorHandler(int, int, char const*) {}

class LocationRecordingRenderMan : public GMANASCII {
public:
  gman::SourceLocation seenBySphere;

  RtVoid RiBegin(RtToken) override {}
  RtVoid RiEnd() override {}
  RtVoid RiSphereV(RtFloat, RtFloat, RtFloat, RtFloat, RtInt, RtToken[], RtPointer[]) override {
    seenBySphere = gman::publishedLocation();
  }
};

void writeFile(std::string const& name, std::string const& text) {
  auto out = std::ofstream(name);
  out << text;
}

} // namespace

int main() {
  const auto prior = GMANErrorHandler;
  GMANErrorHandler = silentErrorHandler;

  {
    writeFile("locationscopeclean.rib", "WorldBegin\nSphere 1 -1 1 360\nWorldEnd\n");
    auto renderMan = LocationRecordingRenderMan();
    auto threw = false;
    try {
      auto parser = GMANRIBParse(renderMan, "locationscopeclean.rib");
      parser.parse();
    } catch (GMANError const&) {
      threw = true;
    }
    check(!threw, "clean: the parse returns");
    check(renderMan.seenBySphere.known() && renderMan.seenBySphere.file == "locationscopeclean.rib" &&
              renderMan.seenBySphere.line == 2,
          "clean: a request sees the file and line of its statement");
    check(!gman::publishedLocation().known(), "clean: no location stays published after the parse returns");
  }

  {
    writeFile("locationscopebad.rib", "WorldBegin\nSphere 1 -1 q 360\nSphere 1 -1 1 360\n");
    auto renderMan = LocationRecordingRenderMan();
    auto threw = false;
    try {
      auto parser = GMANRIBParse(renderMan, "locationscopebad.rib");
      parser.parse();
    } catch (GMANError const&) {
      threw = true;
    }
    check(threw, "bad float: the parse throws");
    check(!gman::publishedLocation().known(), "bad float: no location stays published after the parse throws");
  }

  GMANErrorHandler = prior;

  return checkSummary("a RIB parse leaves no location published, returning or throwing");
}
