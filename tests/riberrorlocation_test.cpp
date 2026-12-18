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
 * Every error reported while gman parses a RIB names the file and line it
 * belongs to: "<file>:<line>: ERROR: RIE_xxx -- message". A token the parser
 * rejects names its own line; any other error names the line of the request
 * keyword, however many lines the request's arguments run over and whatever
 * follows it. The file is the innermost one being parsed, and returns to the
 * including file when an archive ends. Each fixture is written into the
 * working directory and run out of process (tests/rungman.h), with the
 * request under test followed by a Sphere so a mis-counted parameter list
 * fails the next parse.
 */

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "check.h"
#include "rungman.h"

namespace {

constexpr int runBoundSeconds = 20;

void writeFile(std::string const& name, std::vector<std::string> const& lines) {
  auto out = std::ofstream(name);
  for (auto const& line : lines) {
    out << line << '\n';
  }
}

GMANRunResult run(std::string const& gman, std::vector<std::string> const& args) {
  auto options = GMANRunOptions();
  options.timeoutSeconds = runBoundSeconds;
  return runGman(gman, args, options);
}

bool contains(std::string const& haystack, std::string const& needle) {
  return haystack.find(needle) != std::string::npos;
}

int countOccurrences(std::string const& haystack, std::string const& needle) {
  auto count = 0;
  auto position = std::size_t{0};
  while ((position = haystack.find(needle, position)) != std::string::npos) {
    ++count;
    position += needle.size();
  }
  return count;
}

std::string slurp(std::string const& path) {
  auto in = std::ifstream(path);
  auto text = std::stringstream();
  text << in.rdbuf();
  return text.str();
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <gman-binary>\n", argv[0]);
    return 2;
  }
  auto const gman = std::string(argv[1]);

  const auto prologue = std::vector<std::string>{"Projection \"perspective\" \"fov\" [45]", "WorldBegin"};
  auto fixture = [&](std::vector<std::string> body) {
    auto lines = prologue;
    lines.insert(lines.end(), body.begin(), body.end());
    return lines;
  };

  {
    writeFile("locationtoken.rib", fixture({"Sphere 1 -1 1", "q", "Sphere 1 -1 1 360"}));
    const auto r = run(gman, {"locationtoken.rib"});
    check(!r.crashed && !r.timedOut && r.exitStatus == EXIT_FAILURE, "token: gman stops the file");
    check(contains(r.output, "locationtoken.rib:4: ERROR: RIE_BADFILE -- Expecting float token"),
          "token: a bad float names its own line, not the keyword's");
    check(countOccurrences(r.output, "ERROR: RIE_") == 1, "token: the error prints once");
  }

  {
    writeFile("locationouter.rib", fixture({"ReadArchive \"locationinner.rib\"", "Sphere 1 -1 1 360"}));
    writeFile("locationinner.rib", {"# an archive", "Sphere 1 -1", "1 q", "Sphere 1 -1 1 360"});
    const auto r = run(gman, {"locationouter.rib"});
    check(contains(r.output, "locationinner.rib:3: ERROR: RIE_BADFILE -- Expecting float token"),
          "archive: an error inside an archive names the archive and its line");
    check(!contains(r.output, "locationouter.rib:"), "archive: the including file is not named");
  }

  {
    writeFile("locationreturn.rib", fixture({"ReadArchive \"locationclean.rib\"", "Sphere 1 -1 1 360",
                                             "Sphere 1 -1 1 360", "Sphere 1 -1 q"}));
    writeFile("locationclean.rib",
              {"# a clean archive", "", "Sphere 1 -1 1 360", "", "Sphere 1 -1 1 360", "Sphere 1 -1 1 360"});
    const auto r = run(gman, {"locationreturn.rib"});
    check(contains(r.output, "locationreturn.rib:6: ERROR: RIE_BADFILE -- Expecting float token"),
          "return: after an archive ends, an error names the including file and its own line");
    check(!contains(r.output, "locationclean.rib:"), "return: the finished archive is not named");
  }

  {
    writeFile("locationnupatch.rib", fixture({"NuPatch 2 2 [0 0 1] 0 1 2 2 [0 0 1 1] 0 1",
                                              "\t\"P\" [-1 -1 0  1 -1 0  -1 1 0  1 1 0]", "Sphere 1 -1 1 360"}));
    const auto r = run(gman, {"locationnupatch.rib"});
    check(contains(r.output, "locationnupatch.rib:3: ERROR: RIE_CONSISTENCY -- NuPatch: uknot length 3"),
          "request: a count error names the keyword's line, not its arguments' or the next statement's");
    check(countOccurrences(r.output, "ERROR: RIE_") == 1, "request: the error prints once");
  }

  {
    writeFile("locationparameter.rib", fixture({"Surface \"plastic\"", "\t\"nosuchtoken\" [4]", "Sphere 1 -1 1 360"}));
    const auto r = run(gman, {"locationparameter.rib"});
    check(contains(r.output, "locationparameter.rib:3: ERROR: RIE_BADTOKEN -- GMANDictionary: TOKEN_NOT_FOUND"),
          "dispatch: an error the RI layer reports names the keyword's line");
    check(countOccurrences(r.output, "ERROR: RIE_") == 1, "dispatch: the reported error prints once");
  }

  {
    writeFile("locationshader.rib", fixture({"Surface \"nosuchshader\"", "\t\"Kd\" [1]", "Sphere 1 -1 1 360"}));
    const auto r = run(gman, {"locationshader.rib"});
    check(contains(r.output, "locationshader.rib:3: ERROR: RIE_NOSHADER"),
          "dispatch: a Surface naming a missing shader names the keyword's line");
    check(countOccurrences(r.output, "ERROR: RIE_") == 1, "dispatch: the missing shader prints once");
  }

  {
    writeFile("locationstray.rib", fixture({"Sphere 1 -1 1 360", "", "2", "Sphere 1 -1 1 360"}));
    const auto r = run(gman, {"locationstray.rib"});
    check(contains(r.output, "locationstray.rib:5: ERROR: RIE_SYNTAX -- Unexpected number."),
          "stray: a number between requests names its own line");
  }

  {
    writeFile("locationstraystring.rib", fixture({"Orientation \"inside\"", "\"extra\"", "Sphere 1 -1 1 360"}));
    const auto r = run(gman, {"locationstraystring.rib"});
    check(contains(r.output, "locationstraystring.rib:4: ERROR: RIE_SYNTAX -- Unexpected string."),
          "stray: a string between requests names its own line");
  }

  {
    writeFile("locationarray.rib",
              fixture({"Sphere 1 -1 1 360", "Polygon \"P\" [0 0 0", "1 0 0", "0 1 0", "Sphere 1 -1 1 360"}));
    const auto r = run(gman, {"locationarray.rib"});
    check(contains(r.output, "locationarray.rib:4: ERROR: RIE_SYNTAX -- GMANRIBParse: unterminated array"),
          "array: an unterminated array names the line of its bracket");
  }

  {
    writeFile("locationlog.rib", fixture({"Sphere 1 -1 1", "q", "Sphere 1 -1 1 360"}));
    std::remove("locationlog.log");
    const auto r = run(gman, {"-l", "locationlog.rib"});
    check(r.exitStatus == EXIT_FAILURE, "log: gman stops the file");
    check(contains(slurp("locationlog.log"),
                   "GMAN ERROR: locationlog.rib:4: ERROR: RIE_BADFILE -- Expecting float token"),
          "log: the location follows the level tag");
  }

  return checkSummary("every RIB error names its file and line");
}
