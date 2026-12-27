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
 * gman -l names its log by replacing a path's trailing ".xxx" with ".log",
 * or appending ".log" when the path has no such suffix. Exercises every rib
 * name length the rule distinguishes, run out of a scratch directory rather
 * than the checked-in tree. A log holds what gman prints while it renders its
 * file, from both streams, at the level asked, each line behind its prefix,
 * the Parsing line included. A log that cannot be opened is a warning.
 */

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "check.h"
#include "imageline.h"
#include "rungman.h"

namespace {

constexpr char const* kFixtureFormat = "Format 640 480 1";
constexpr char const* kTinyFormat = "Format 8 6 1";

constexpr char const* kWarningScene = R"(Display "warns.tif" "file" "rgba"
Format 8 6 1
Projection "perspective"
Translate 0 0 5
WorldBegin
Surface "matte"
Sphere 1 -1 1 360
WorldEnd
)";

constexpr char const* kCleanScene = R"(Display "clean.tif" "file" "rgba"
Format 8 6 1
Projection "perspective" "fov" [40]
Translate 0 0 5
WorldBegin
Surface "matte"
Sphere 1 -1 1 360
WorldEnd
)";

const std::string kFovWarning = "GMAN WARNING: FOV not set, defaulting to 90.0.";

int runGmanLog(std::string const& gman, std::string const& ribPath, std::string const& workdir) {
  GMANRunOptions options;
  options.workingDirectory = workdir;
  return runGman(gman, {"-l", "-vv", ribPath}, options).exitStatus;
}

std::string slurp(std::string const& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

std::string tinyFrame(std::string text) {
  const auto format = text.find(kFixtureFormat);
  if (format == std::string::npos) {
    return {};
  }
  text.replace(format, std::strlen(kFixtureFormat), kTinyFormat);
  return text;
}

bool holds(std::vector<std::string> const& lines, std::string const& line) {
  return std::ranges::find(lines, line) != lines.end();
}

bool anyStarts(std::vector<std::string> const& lines, std::string const& head) {
  return std::ranges::any_of(lines, [&head](std::string const& line) { return line.starts_with(head); });
}

bool isLoggedImageLine(std::string const& line) {
  const auto prefix = std::string{"GMAN INFO: "};
  return line.starts_with(prefix) && imageSeconds(line.substr(prefix.size()), "warns.tif", "gmanzbuffer").has_value();
}

// The lines a fresh gman -l run of rib leaves in its log.
std::vector<std::string> logOf(std::string const& gman, std::vector<std::string> const& flags, std::string const& name,
                               std::string const& scratch) {
  std::remove((scratch + "/" + name + ".log").c_str());
  auto arguments = flags;
  arguments.insert(arguments.end(), {"-l", name + ".rib"});
  auto options = GMANRunOptions();
  options.workingDirectory = scratch;
  check(runGman(gman, arguments, options).exitStatus == 0, name + ": gman -l renders and exits 0");
  check(std::filesystem::exists(scratch + "/" + name + ".log"), name + ": the log exists");
  return linesOf(slurp(scratch + "/" + name + ".log"));
}

void checkLogLevels(std::string const& gman, std::string const& scratch) {
  std::ofstream(scratch + "/warns.rib") << kWarningScene;
  std::ofstream(scratch + "/clean.rib") << kCleanScene;

  check(logOf(gman, {}, "clean", scratch).empty(), "the default level leaves a clean scene's log empty");
  check(logOf(gman, {"-q"}, "warns", scratch).empty(), "-q leaves a warning out of the log");
  check(logOf(gman, {}, "warns", scratch) == std::vector<std::string>{kFovWarning},
        "the default level logs the warning alone");
  const auto named = logOf(gman, {"-v"}, "warns", scratch);
  check(named.size() == 2 && named.front() == kFovWarning && isLoggedImageLine(named.back()),
        "-v logs the warning and the image line, each behind its prefix");

  const auto verbose = logOf(gman, {"-vv"}, "warns", scratch);
  check(!verbose.empty() && verbose.front() == "GMAN VERBOSE: Setting log: warns.log" &&
            holds(verbose, "GMAN VERBOSE: Parsing warns.rib") && holds(verbose, kFovWarning) &&
            holds(verbose, "GMAN VERBOSE: Rendering with gmanzbuffer"),
        "-vv logs the log's name, the Parsing line, the warning and the renderer, each behind its prefix");
  check(std::ranges::any_of(verbose, isLoggedImageLine), "-vv logs the image line");
  check(!anyStarts(verbose, "GMAN DEBUG: "), "-vv logs no debug line");
  check(std::ranges::none_of(verbose,
                             [](std::string const& line) { return line.find("see COPYING") != std::string::npos; }),
        "the banner stays out of the log");

  const auto debugging = logOf(gman, {"-d"}, "warns", scratch);
  check(anyStarts(debugging, "GMAN DEBUG: Keyword token:") && holds(debugging, "GMAN VERBOSE: Parsing warns.rib") &&
            holds(debugging, kFovWarning),
        "-d logs debug lines with everything else");
}

void checkEachLogKeepsItsFile(std::string const& gman, std::string const& scratch) {
  std::ofstream(scratch + "/one.rib") << kCleanScene;
  std::ofstream(scratch + "/two.rib") << kCleanScene;
  std::remove((scratch + "/one.log").c_str());
  std::remove((scratch + "/two.log").c_str());
  auto options = GMANRunOptions();
  options.workingDirectory = scratch;
  check(runGman(gman, {"-l", "-vv", "one.rib", "two.rib"}, options).exitStatus == 0,
        "two files render with a log each");
  const auto one = linesOf(slurp(scratch + "/one.log"));
  const auto two = linesOf(slurp(scratch + "/two.log"));
  const auto parsingOne = std::string{"GMAN VERBOSE: Parsing one.rib"};
  const auto parsingTwo = std::string{"GMAN VERBOSE: Parsing two.rib"};
  check(holds(one, parsingOne) && !holds(one, parsingTwo), "one.log holds the Parsing line of one.rib alone");
  check(holds(two, parsingTwo) && !holds(two, parsingOne), "two.log holds the Parsing line of two.rib alone");
}

// A directory that bears the log's name makes the open fail on every platform.
void checkBlockedLog(std::string const& gman, std::string const& scratch) {
  std::filesystem::create_directories(scratch + "/blocked.log");
  std::ofstream(scratch + "/blocked.rib") << kCleanScene;
  std::filesystem::remove(scratch + "/clean.tif");
  const auto blocked = runApart(gman, {"-l", "blocked.rib"}, scratch);
  check(blocked.exitStatus == 0, "a log that cannot be opened leaves the run a success");
  check(blocked.out.empty() &&
            blocked.err == std::vector<std::string>{"cannot open the log file blocked.log; gman prints to the terminal "
                                                    "alone."},
        "a log that cannot be opened is a warning on stderr");
  check(std::filesystem::exists(scratch + "/clean.tif"), "the scene renders without its log");
  const auto quiet = runApart(gman, {"-q", "-l", "blocked.rib"}, scratch);
  check(quiet.exitStatus == 0 && quiet.out.empty() && quiet.err.empty(), "-q hides the warning");
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 4) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib/sphere.rib> <scratch dir>\n", argv[0]);
    return 2;
  }

  const std::string gman = argv[1];
  const std::string sphereRib = argv[2];
  const std::string scratch = argv[3];

  std::error_code ec;
  std::filesystem::create_directories(scratch, ec);
  if (ec) {
    std::fprintf(stderr, "cannot create %s: %s\n", scratch.c_str(), ec.message().c_str());
    return 2;
  }

  const auto sphereContents = tinyFrame(slurp(sphereRib));
  check(!sphereContents.empty(), "the sphere fixture names its Format");
  if (sphereContents.empty()) {
    return checkSummary("gman -l names its log file correctly for every path length");
  }

  struct Case {
    char const* name;
    char const* logName;
  };
  const Case cases[] = {
      {"ab", "ab.log"},
      {"scene", "scene.log"},
      {"sphere.rib", "sphere.log"},
      {"sphere.ribx", "sphere.ribx.log"},
  };

  for (Case const& c : cases) {
    const std::string ribPath = scratch + "/" + c.name;
    const std::string logPath = scratch + "/" + c.logName;

    std::ofstream out(ribPath, std::ios::binary);
    out << sphereContents;
    out.close();

    std::filesystem::remove(logPath, ec);

    // Relative: the runner already cd's into scratch, and an absolute
    // ribPath would push every name past the 4-character branch this test
    // means to exercise.
    const int exitCode = runGmanLog(gman, c.name, scratch);
    check(exitCode == 0, std::string(c.name) + ": gman -l exits 0");

    check(std::filesystem::exists(logPath), std::string(c.name) + ": " + c.logName + " exists");

    const std::string logContents = slurp(logPath);
    check(logContents.find("Setting log:") != std::string::npos,
          std::string(c.name) + ": " + c.logName + " contains \"Setting log:\"");
  }

  checkLogLevels(gman, scratch);
  checkEachLogKeepsItsFile(gman, scratch);
  checkBlockedLog(gman, scratch);

  return checkSummary("gman -l names its log file correctly for every path length");
}
