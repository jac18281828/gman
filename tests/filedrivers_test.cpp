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
 * gman --version's contract: "gman <version>" then a "drivers:" line
 * listing gman::fileDrivers(), space-separated, in table order. CMake
 * computes the expected list for this build (tests/CMakeLists.txt) and
 * passes it on the command line, so this test takes the enabled options as
 * given and checks the program's own output against what the build actually
 * compiled.
 *
 * Each driver's extensions are the table's own contract too: "pnm" and
 * "ppm" both select the PNM driver, and a Display named "x.ppm" renders the
 * same bytes as "x.pnm", beginning "P6".
 */

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

#include "check.h"
#include "gmanerror.h"
#include "gmanfiledrivers.h"
#include "rungman.h"

namespace {

// The line beginning "drivers:" among captured lines, or "" if absent.
std::string driversLine(std::string const& text) {
  auto pos = std::size_t{0};
  while (pos < text.size()) {
    const auto eol = text.find('\n', pos);
    const auto line = text.substr(pos, eol - pos);
    if (line.rfind("drivers:", 0) == 0) {
      return line;
    }
    if (eol == std::string::npos) {
      break;
    }
    pos = eol + 1;
  }
  return "";
}

// The name of the driver `extension` selects, or "" when the lookup throws.
std::string driverFor(std::string const& extension) {
  try {
    const auto output = gman::makeFileOutput(extension, "filedrivers_lookup.out", 1, 1);
    auto const* const entry = gman::fileDriverEntry(*output);
    if (entry == nullptr) {
      return "";
    }
    return entry->name;
  } catch (GMANError const&) {
    return "";
  }
}

std::string readFile(std::string const& path) {
  auto in = std::ifstream(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void writeFile(std::string const& path, std::string const& contents) {
  auto out = std::ofstream(path);
  out << contents;
}

std::string displayScene(std::string const& output) {
  return "Display \"" + output +
         "\" \"file\" \"rgb\"\n"
         "Format 16 16 1\n"
         "Projection \"perspective\" \"fov\" [45]\n"
         "Translate 0 0 5\n"
         "WorldBegin\n"
         "LightSource \"ambientlight\" 1 \"intensity\" [0.5]\n"
         "Sphere 1 -1 1 360\n"
         "WorldEnd\n";
}

void checkPpmLookup() {
  check(driverFor("pnm") == "pnm", "extension pnm selects the pnm driver");
  check(driverFor("ppm") == "pnm", "extension ppm selects the pnm driver");
}

void checkPpmRender(std::string const& gman, GMANRunOptions const& options) {
  const auto ppm = std::string("filedrivers.ppm");
  const auto pnm = std::string("filedrivers.pnm");
  std::remove(ppm.c_str());
  std::remove(pnm.c_str());
  writeFile("filedrivers_ppm.rib", displayScene(ppm));
  writeFile("filedrivers_pnm.rib", displayScene(pnm));
  check(runGman(gman, {"filedrivers_ppm.rib"}, options).exitStatus == 0, "a .ppm Display renders");
  check(runGman(gman, {"filedrivers_pnm.rib"}, options).exitStatus == 0, "a .pnm Display renders");
  const auto ppmBytes = readFile(ppm);
  check(!ppmBytes.empty(), "the .ppm file is non-empty");
  check(ppmBytes.rfind("P6", 0) == 0, "the .ppm file begins P6");
  check(ppmBytes == readFile(pnm), "a .ppm Display writes the same bytes as a .pnm Display");
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc != 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <expected driver list>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto expected = "drivers: " + std::string(argv[2]);

  auto options = GMANRunOptions{};
  options.capture = GMANRunOptions::Capture::stdoutOnly;
  const auto run = runGman(gman, {"--version"}, options);
  check(run.exitStatus == 0, "gman --version exits 0");
  check(run.output.rfind("gman ", 0) == 0, "gman --version's first line names the program");
  check(driversLine(run.output) == expected,
        "gman --version's drivers: line matches this build (\"" + expected + "\")");

  checkPpmLookup();
  checkPpmRender(gman, options);

  return checkSummary("gman --version reports this build's file drivers; ppm selects the pnm driver");
}
