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
 * What only the gman binary shows of its command line: the streams each
 * request writes, its exit status and the files it leaves. Every expected
 * text comes from the command-line module the binary is built on. A radiosity
 * request under a renderer that cannot host it exits before any RIB is parsed.
 */

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <variant>
#include <vector>

#include "check.h"
#include "environment.h"
#include "gmancommandline.h"
#include "rungman.h"

namespace {

using Arguments = std::vector<std::string>;
using Capture = GMANRunOptions::Capture;

std::string versionText() { return "gman test\ndrivers: tiff"; }

GMANRunResult run(std::string const& gmanPath, Arguments const& arguments, Capture capture) {
  auto options = GMANRunOptions();
  options.capture = capture;
  return runGman(gmanPath, arguments, options);
}

std::string firstLine(std::string const& text) { return text.substr(0, text.find('\n')); }

gman::CommandLineExit expectedExit(std::string const& gmanPath, Arguments const& arguments) {
  auto argv = Arguments{gmanPath};
  argv.insert(argv.end(), arguments.begin(), arguments.end());
  auto const parsed = gman::parseCommandLine(argv, versionText);
  if (auto const* const leave = std::get_if<gman::CommandLineExit>(&parsed)) {
    return *leave;
  }
  return gman::CommandLineExit{-1, {}, {}};
}

void checkMatchesModule(std::string const& gmanPath, Arguments const& arguments, std::string const& name) {
  const auto expected = expectedExit(gmanPath, arguments);
  const auto out = run(gmanPath, arguments, Capture::stdoutOnly);
  const auto err = run(gmanPath, arguments, Capture::stderrOnly);
  check(out.exitStatus == expected.status && out.exitStatus == err.exitStatus, name + " exits as the module says");
  check(out.output == expected.out, name + " writes the module's stdout");
  check(err.output == expected.err, name + " writes the module's stderr");
}

constexpr char const* kFixtureFormat = "Format 640 480 1";
constexpr char const* kTinyFormat = "Format 8 6 1";

bool writeTinyFrameRib(std::string const& sourcePath, std::string const& copyPath) {
  auto in = std::ifstream(sourcePath, std::ios::binary);
  auto contents = std::ostringstream();
  contents << in.rdbuf();
  auto text = contents.str();
  const auto format = text.find(kFixtureFormat);
  if (format == std::string::npos) {
    return false;
  }
  text.replace(format, std::strlen(kFixtureFormat), kTinyFormat);
  auto file = std::ofstream(copyPath, std::ios::binary | std::ios::trunc);
  file << text;
  return file.good();
}

constexpr char const* kRadiosityVariable = "GMAN_RADIOSITY";
const std::string kMissingRib = "missing.rib";
const std::string kStrayCharacterRib = "straycharacter.rib";

void checkRefusedBeforeParsing(std::string const& gmanPath, Arguments const& arguments, std::string const& name) {
  checkMatchesModule(gmanPath, arguments, name);
  const auto combined = run(gmanPath, arguments, Capture::combined);
  check(combined.exitStatus != 0, name + " exits nonzero");
  check(combined.output.find("Parsing") == std::string::npos, name + " parses no RIB");
  check(combined.output.find("gmanraytracer") != std::string::npos, name + " names the one renderer that hosts it");
}

void checkQuietRunPrintsErrors(std::string const& gmanPath, std::string const& rib) {
  std::ofstream(kStrayCharacterRib) << "@\n";
  const auto quiet = run(gmanPath, {"-q", kMissingRib, kStrayCharacterRib, rib}, Capture::combined);
  check(quiet.exitStatus != 0, "a quiet run with two faulty files exits nonzero");
  check(quiet.output.find("cannot open \"" + kMissingRib) != std::string::npos,
        "a quiet run prints the error that names the missing file");
  check(quiet.output.find(kStrayCharacterRib + ":1: ERROR: RIE_BADFILE") != std::string::npos,
        "a quiet run prints the error that names the file with a stray character");
  check(std::ranges::count(quiet.output, '\n') == 3, "a quiet run prints the banner and the two errors alone");
}

void checkRadiosityNeedsTheRayTracer(std::string const& gmanPath) {
  unsetEnvironment(kRadiosityVariable);
  const auto control = run(gmanPath, {kMissingRib}, Capture::combined);
  check(control.output.find("Parsing " + kMissingRib) != std::string::npos,
        "a missing RIB path reaches parsing when nothing is refused");

  checkRefusedBeforeParsing(gmanPath, {"--radiosity", "-r", "gmanzbuffer", kMissingRib}, "--radiosity -r gmanzbuffer");
  checkRefusedBeforeParsing(gmanPath, {"--radiosity", "-r", "gmanpathtracer", kMissingRib},
                            "--radiosity -r gmanpathtracer");

  setEnvironment(kRadiosityVariable, "1");
  checkRefusedBeforeParsing(gmanPath, {"-r", "gmanzbuffer", kMissingRib}, "GMAN_RADIOSITY=1 -r gmanzbuffer");
  unsetEnvironment(kRadiosityVariable);
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <sphere.rib>\n", argv[0]);
    return 2;
  }
  const auto gmanPath = std::string(argv[1]);
  const auto rib = std::string("sphere.rib");
  check(writeTinyFrameRib(argv[2], rib), "sphere.rib writes at 8 x 6");

  checkMatchesModule(gmanPath, {}, "no arguments");
  checkMatchesModule(gmanPath, {"-h"}, "-h");

  const auto versionOut = run(gmanPath, {"--version"}, Capture::stdoutOnly);
  const auto versionErr = run(gmanPath, {"--version"}, Capture::stderrOnly);
  check(versionOut.exitStatus == 0, "--version exits 0");
  check(versionErr.output.empty(), "--version writes nothing to stderr");
  check(std::ranges::count(versionOut.output, '\n') == 2 &&
            versionOut.output.substr(versionOut.output.find('\n') + 1).starts_with("drivers:"),
        "--version writes two lines, the second listing the drivers");

  std::filesystem::remove("sphere.tif");
  checkMatchesModule(gmanPath, {"-x", rib}, "-x");
  check(!std::filesystem::exists("sphere.tif"), "-x renders no image");

  std::filesystem::remove("sphere.tif");
  const auto render = run(gmanPath, {rib}, Capture::stdoutOnly);
  check(render.exitStatus == 0, "a rib file renders and exits 0");
  check(std::filesystem::exists("sphere.tif"), "a rib file renders sphere.tif");
  check(std::ranges::count(render.output, '\n') > 1, "a rib file reports its progress after the banner");

  std::filesystem::remove("sphere.log");
  const auto logged = run(gmanPath, {"-l", rib}, Capture::stdoutOnly);
  check(logged.exitStatus == 0, "-l renders and exits 0");
  check(std::filesystem::exists("sphere.log"), "-l writes sphere.log");

  const auto quiet = run(gmanPath, {rib, "-q"}, Capture::stdoutOnly);
  check(quiet.exitStatus == 0, "a flag after the file renders and exits 0");
  check(quiet.output == firstLine(render.output) + "\n",
        "a flag after the file applies: a quiet run prints the banner alone");

  checkQuietRunPrintsErrors(gmanPath, rib);
  checkRadiosityNeedsTheRayTracer(gmanPath);

  return checkSummary("gman's command-line streams, exit status and files are as the module describes");
}
