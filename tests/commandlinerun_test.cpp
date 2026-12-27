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
 * text of a request that renders nothing comes from the command-line module
 * the binary is built on. A radiosity request under a renderer that cannot
 * host it exits before any RIB is parsed. Each level prints its lines on its
 * stream, stdout holding the image lines alone, and an error prints and fails
 * the run at every level. Each image written gives one line that names it, the
 * renderer and the seconds it took; an image that fails gives none.
 */

#include <algorithm>
#include <chrono>
#include <cstddef>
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
#include "imageline.h"
#include "rungman.h"

namespace {

using Arguments = std::vector<std::string>;
using Lines = std::vector<std::string>;
using Capture = GMANRunOptions::Capture;

const std::string kWarningRib = "levels.rib";
const std::string kWarningImage = "levels.tif";
constexpr char const* kWarningScene = R"(Display "levels.tif" "file" "rgba"
Format 8 6 1
Projection "perspective"
Translate 0 0 5
WorldBegin
Surface "matte"
Sphere 1 -1 1 360
WorldEnd
)";
const std::string kFovWarning = "FOV not set, defaulting to 90.0.";

const std::string kMissingShaderRib = "missingshader.rib";
constexpr char const* kMissingShaderScene = R"(Display "missingshader.tif" "file" "rgba"
Format 8 6 1
Projection "perspective" "fov" [40]
Translate 0 0 5
WorldBegin
Surface "nosuchshader"
Sphere 1 -1 1 360
WorldEnd
)";

const std::string kUnwritableRib = "unwritable.rib";

constexpr char const* kSceneAfterDisplay = R"(Format 8 6 1
Projection "perspective" "fov" [40]
Translate 0 0 5
WorldBegin
Surface "matte"
Sphere 1 -1 1 360
WorldEnd
)";

constexpr char const* kTimedScene = R"(Projection "perspective" "fov" [40]
Translate 0 0 5
Option "pathtracer" "integer samples" [2560]
Display "slow.tif" "file" "rgba"
Format 48 36 1
FrameBegin 1
WorldBegin
LightSource "distantlight" 1 "intensity" [2.0] "from" [1 2 -3] "to" [0 0 0]
Surface "matte"
Sphere 1 -1 1 360
WorldEnd
FrameEnd
Option "pathtracer" "integer samples" [1]
Display "quick.tif" "file" "rgba"
Format 4 3 1
FrameBegin 2
WorldBegin
Surface "matte"
Sphere 1 -1 1 360
WorldEnd
FrameEnd
)";

// A printed time has one decimal, so it differs from the time it rounds by at most this.
constexpr auto kRoundingSeconds = 0.05;

std::string versionText() { return "gman test\ndrivers: tiff"; }

GMANRunResult run(std::string const& gmanPath, Arguments const& arguments, Capture capture) {
  auto options = GMANRunOptions();
  options.capture = capture;
  return runGman(gmanPath, arguments, options);
}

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
  check(std::ranges::count(quiet.output, '\n') == 2, "a quiet run prints the two errors alone");
}

void checkRadiosityNeedsTheRayTracer(std::string const& gmanPath) {
  unsetEnvironment(kRadiosityVariable);
  const auto control = run(gmanPath, {"-vv", kMissingRib}, Capture::combined);
  check(control.output.find("Parsing " + kMissingRib) != std::string::npos,
        "a missing RIB path reaches parsing when nothing is refused");

  checkRefusedBeforeParsing(gmanPath, {"-vv", "--radiosity", "-r", "gmanzbuffer", kMissingRib},
                            "--radiosity -r gmanzbuffer");
  checkRefusedBeforeParsing(gmanPath, {"-vv", "--radiosity", "-r", "gmanpathtracer", kMissingRib},
                            "--radiosity -r gmanpathtracer");

  setEnvironment(kRadiosityVariable, "1");
  checkRefusedBeforeParsing(gmanPath, {"-vv", "-r", "gmanzbuffer", kMissingRib}, "GMAN_RADIOSITY=1 -r gmanzbuffer");
  unsetEnvironment(kRadiosityVariable);
}

std::ptrdiff_t linesHolding(Lines const& lines, std::string const& text) {
  return std::ranges::count_if(lines,
                               [&text](std::string const& line) { return line.find(text) != std::string::npos; });
}

void checkQuietLevels(std::string const& gmanPath) {
  const auto quiet = runApart(gmanPath, {"-q", kWarningRib});
  check(quiet.exitStatus == 0, "-q renders a scene that warns and exits 0");
  check(quiet.out.empty() && quiet.err.empty(), "-q prints nothing for a scene that warns");

  const auto byDefault = runApart(gmanPath, {kWarningRib});
  check(byDefault.exitStatus == 0, "gman renders a scene that warns and exits 0");
  check(byDefault.out.empty() && byDefault.err == Lines{kFovWarning},
        "by default gman prints the warning alone, on stderr");
}

void checkVerboseLevels(std::string const& gmanPath) {
  const auto once = runApart(gmanPath, {"-v", kWarningRib});
  check(isImageLineAlone(once.out, kWarningImage, "gmanzbuffer"), "-v prints the image line alone on stdout");
  check(once.err == Lines{kFovWarning}, "-v prints the warning alone on stderr");

  const auto twice = runApart(gmanPath, {"-vv", kWarningRib});
  check(isImageLineAlone(twice.out, kWarningImage, "gmanzbuffer"), "-vv prints the image line alone on stdout");
  check(twice.err.size() > 2 && twice.err[0].starts_with("gman ") && twice.err[0].ends_with("see COPYING") &&
            twice.err[1] == "Parsing " + kWarningRib,
        "-vv opens stderr with the banner and the Parsing line");
  check(linesHolding(twice.err, "Settings: ") == 1, "-vv prints the settings on stderr");
  check(linesHolding(twice.err, kFovWarning) == 1, "-vv prints the warning on stderr");
  check(linesHolding(twice.err, "Keyword token:") == 0, "-vv prints no debug line");

  const auto debugging = runApart(gmanPath, {"-d", kWarningRib});
  check(linesHolding(debugging.err, "Keyword token:") > 0, "-d prints debug lines on stderr");
  check(linesHolding(debugging.err, "Parsing " + kWarningRib) == 1, "-d prints what -vv prints");
  check(isImageLineAlone(debugging.out, kWarningImage, "gmanzbuffer"), "-d prints the image line alone on stdout");
}

void checkErrorAtEveryLevel(std::string const& gmanPath) {
  for (auto const& flags : std::vector<Arguments>{{"-q"}, {}, {"-v"}, {"-vv"}, {"-d"}}) {
    auto arguments = flags;
    arguments.push_back(kMissingShaderRib);
    const auto failed = runApart(gmanPath, arguments);
    const auto level = std::string("a missing shader at ") + (flags.empty() ? "the default level" : flags.front());
    check(failed.exitStatus > 0, level + " exits nonzero");
    check(failed.out.empty(), level + " prints nothing on stdout");
    check(linesHolding(failed.err, "ERROR: ") == 1, level + " prints one error on stderr");
  }
}

void checkLevels(std::string const& gmanPath) {
  std::ofstream(kWarningRib) << kWarningScene;
  std::ofstream(kMissingShaderRib) << kMissingShaderScene;
  checkQuietLevels(gmanPath);
  checkVerboseLevels(gmanPath);
  checkErrorAtEveryLevel(gmanPath);
}

void checkFailedWrite(std::string const& gmanPath) {
  std::ofstream(kUnwritableRib) << "Display \"no-such-directory/unwritten.tif\" \"file\" \"rgba\"\n"
                                << kSceneAfterDisplay;
  const auto failed = runApart(gmanPath, {"-v", kUnwritableRib});
  check(failed.exitStatus > 0, "a Display in a missing directory exits nonzero");
  check(failed.out.empty(), "a write that fails prints no image line");
  check(linesHolding(failed.err, "Unable to open output file") == 1,
        "a write that fails names the file it cannot open");
}

void checkSeveralFiles(std::string const& gmanPath) {
  std::ofstream("first.rib") << "Display \"first.tif\" \"file\" \"rgba\"\n" << kSceneAfterDisplay;
  std::ofstream("last.rib") << "Display \"last.tif\" \"file\" \"rgba\"\n" << kSceneAfterDisplay;
  const auto several = runApart(gmanPath, {"-v", "first.rib", kMissingShaderRib, "last.rib"});
  check(several.exitStatus > 0, "a run with one faulty file exits nonzero");
  check(several.out.size() == 2 && imageSeconds(several.out[0], "first.tif", "gmanzbuffer") &&
            imageSeconds(several.out[1], "last.tif", "gmanzbuffer"),
        "each file that renders gives its image line, in order");
  check(linesHolding(several.err, "ERROR: ") == 1, "the faulty file gives one error");
}

// The scene is given twice in one run, and the printed times, less their rounding, add to no more than the run took.
// A start that no image restarts, or that the second file shares with the first, is sure to break the bound only when
// the slow image takes longer than the run spends outside its renders plus 0.4 s, the rounding of four lines both ways.
void checkImagesTimedApart(std::string const& gmanPath, std::string const& renderer) {
  std::ofstream("timed.rib") << kTimedScene;
  const auto start = std::chrono::steady_clock::now();
  const auto timed = run(gmanPath, {"-v", "-r", renderer, "timed.rib", "timed.rib"}, Capture::stdoutOnly);
  const auto wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  const auto lines = linesOf(timed.output);
  check(timed.exitStatus == 0 && lines.size() == 4, "two files of two images give four lines");
  if (lines.size() != 4) {
    return;
  }
  auto leastTotal = 0.0;
  for (auto first = std::size_t{0}; first < lines.size(); first += 2) {
    const auto slow = imageSeconds(lines[first], "slow.tif", renderer);
    const auto quick = imageSeconds(lines[first + 1], "quick.tif", renderer);
    check(slow && quick, "the two lines of a file name its images in order");
    if (!slow || !quick) {
      return;
    }
    leastTotal += *slow + *quick - 2 * kRoundingSeconds;
  }
  check(leastTotal <= wall, "the times of the images add to no more than the run took");
}

struct DisplayCase {
  std::string rib;
  std::string displays;
  std::string written;
  std::string unwritten;
};

void checkDisplayLines(std::string const& gmanPath) {
  const auto cases = std::vector<DisplayCase>{
      {"added.rib", "Display \"kept.tif\" \"file\" \"rgba\"\nDisplay \"+added.tif\" \"file\" \"rgba\"\n", "kept.tif",
       "added.tif"},
      {"replaced.rib", "Display \"replaced.tif\" \"file\" \"rgba\"\nDisplay \"replacing.tif\" \"file\" \"rgba\"\n",
       "replacing.tif", "replaced.tif"},
      {"lone.rib", "Display \"+lone.tif\" \"file\" \"rgba\"\n", "lone.tif", "+lone.tif"},
  };
  for (auto const& display : cases) {
    std::filesystem::remove(display.written);
    std::filesystem::remove(display.unwritten);
    std::ofstream(display.rib) << display.displays << kSceneAfterDisplay;
    const auto shown = runApart(gmanPath, {"-v", display.rib});
    check(shown.exitStatus == 0 && isImageLineAlone(shown.out, display.written, "gmanzbuffer"),
          display.rib + ": one line, naming " + display.written);
    check(std::filesystem::exists(display.written) && !std::filesystem::exists(display.unwritten),
          display.rib + ": " + display.written + " exists, " + display.unwritten + " does not");
  }
}

void checkImageLines(std::string const& gmanPath) {
  checkFailedWrite(gmanPath);
  checkSeveralFiles(gmanPath);
  checkDisplayLines(gmanPath);
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <sphere.rib> [path tracer]\n", argv[0]);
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
  check(render.output.empty(), "a rib file prints nothing on stdout by default");

  std::filesystem::remove("sphere.log");
  const auto logged = run(gmanPath, {"-l", rib}, Capture::stdoutOnly);
  check(logged.exitStatus == 0, "-l renders and exits 0");
  check(std::filesystem::exists("sphere.log"), "-l writes sphere.log");

  const auto named = run(gmanPath, {rib, "-v"}, Capture::stdoutOnly);
  check(named.exitStatus == 0, "a flag after the file renders and exits 0");
  check(isImageLineAlone(linesOf(named.output), "sphere.tif", "gmanzbuffer"),
        "a flag after the file applies: -v prints the image line");

  checkQuietRunPrintsErrors(gmanPath, rib);
  checkRadiosityNeedsTheRayTracer(gmanPath);
  checkLevels(gmanPath);
  checkImageLines(gmanPath);
  if (argc > 3) {
    checkImagesTimedApart(gmanPath, argv[3]);
  }

  return checkSummary("gman's command-line streams, exit status and files are as the module describes");
}
