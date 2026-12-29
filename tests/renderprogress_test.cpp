/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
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
 * Option "statistics" "integer progress" [1] makes a tracer log, at the debug
 * level, one line per whole percent of rows finished, ending at 100%; the same
 * scene without it logs none; and the option leaves the image byte for byte as it
 * was. --progress does the same for a RIB that sets no such option, under every
 * renderer, the z-buffer counting its surfaces; a RIB's own option replaces it.
 * Asked for, the lines print on stderr, those of the radiosity solve among them.
 * Below the debug level a quick render prints none.
 */

#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

#include "check.h"
#include "imageline.h"
#include "rungman.h"

namespace {

constexpr int kRows = 48;
const std::string kLastLine = "100% (48/48 rows)";
const std::string kZBuffer = "gmanzbuffer";
const std::string kScratchRib = "progress_override.rib";
const std::string kRadiosity = "radiosity";

std::vector<int> percentsIn(std::string const& log, std::string const& noun = "rows") {
  const auto progressMark = " " + noun + "), ";
  auto percents = std::vector<int>();
  auto lineStart = std::size_t{0};
  while (lineStart < log.size()) {
    auto lineEnd = log.find('\n', lineStart);
    if (lineEnd == std::string::npos) {
      lineEnd = log.size();
    }
    const auto line = log.substr(lineStart, lineEnd - lineStart);
    lineStart = lineEnd + 1;
    const auto mark = line.find("% (");
    if (mark == std::string::npos || line.find(progressMark) == std::string::npos) {
      continue;
    }
    auto digits = mark;
    while (digits > 0 && line[digits - 1] >= '0' && line[digits - 1] <= '9') {
      --digits;
    }
    percents.push_back(std::stoi(line.substr(digits, mark - digits)));
  }
  return percents;
}

std::vector<int> wholePercentsOf(int total) {
  auto percents = std::vector<int>();
  for (auto done = 1; done <= total; ++done) {
    percents.push_back(done * 100 / total);
  }
  return percents;
}

std::vector<int> wholePercentsOfRows() { return wholePercentsOf(kRows); }

void makeDirectory(std::string const& path) {
  auto error = std::error_code();
  std::filesystem::create_directory(path, error);
}

std::string slurp(std::string const& path) {
  auto in = std::ifstream(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

GMANRunResult renderIn(std::string const& gman, std::string const& renderer, std::string const& rib,
                       std::string const& workdir) {
  makeDirectory(workdir);
  auto options = GMANRunOptions();
  options.workingDirectory = workdir;
  return runGman(gman, {"-d", "-r", renderer, rib}, options);
}

void checkRenderer(std::string const& gman, std::string const& ribDir, std::string const& renderer) {
  const auto on = renderer + "-progress-on";
  const auto off = renderer + "-progress-off";
  const auto withOption = renderIn(gman, renderer, ribDir + "/progress.rib", on);
  const auto without = renderIn(gman, renderer, ribDir + "/progress_off.rib", off);

  check(withOption.exitStatus == 0, renderer + ": renders with the option");
  check(without.exitStatus == 0, renderer + ": renders without the option");

  const auto percents = percentsIn(withOption.output);
  check(percents == wholePercentsOfRows(), renderer + ": one line per row, at each row's whole percent");
  check(withOption.output.find(kLastLine) != std::string::npos, renderer + ": the lines end at " + kLastLine);
  check(withOption.output.find(renderer + ": ") != std::string::npos, renderer + ": the lines name the renderer");
  check(percentsIn(without.output).empty(), renderer + ": no option, no progress line");

  const auto imageOn = slurp(on + "/progress.tif");
  const auto imageOff = slurp(off + "/progress.tif");
  check(!imageOn.empty() && imageOn == imageOff, renderer + ": the image is byte for byte the same either way");
}

GMANRunResult renderWith(std::string const& gman, std::vector<std::string> const& arguments,
                         std::string const& workdir) {
  makeDirectory(workdir);
  auto options = GMANRunOptions{};
  options.workingDirectory = workdir;
  return runGman(gman, arguments, options);
}

std::size_t lineAt(std::string const& log, std::string const& text) {
  const auto at = log.find(text);
  if (at == std::string::npos) {
    return log.size();
  }
  return at;
}

void checkFlag(std::string const& gman, std::string const& ribDir, std::string const& renderer) {
  const auto on = renderer + "-flag-on";
  const auto off = renderer + "-flag-off";
  const auto rib = ribDir + "/progress_off.rib";
  const auto flagged = renderWith(gman, {"-d", "--progress", "-r", renderer, rib}, on);
  const auto plain = renderWith(gman, {"-d", "-r", renderer, rib}, off);

  const auto surfaces = renderer == kZBuffer;
  const auto noun = std::string{surfaces ? "surfaces" : "rows"};
  auto expected = wholePercentsOfRows();
  if (surfaces) {
    expected = wholePercentsOf(1);
  }
  check(flagged.exitStatus == 0, renderer + ": renders with --progress");
  check(percentsIn(flagged.output, noun) == expected,
        renderer + ": --progress logs one line per " + noun + " finished, from a RIB that sets no option");
  check(flagged.output.find(renderer + ": 100%") != std::string::npos,
        renderer + ": the --progress lines name the renderer and end at 100%");
  check(lineAt(flagged.output, "Rendering with " + renderer) < lineAt(flagged.output, renderer + ": 100%"),
        renderer + ": the renderer line comes before the first progress line");
  check(percentsIn(plain.output, noun).empty(), renderer + ": without --progress the same RIB logs no progress line");
  const auto imageOn = slurp(on + "/progress.tif");
  check(!imageOn.empty() && imageOn == slurp(off + "/progress.tif"),
        renderer + ": --progress leaves the image byte for byte as it was");
}

// Writes to path the RIB at source with option before its Translate. False when source has none.
bool writeWithOption(std::string const& source, std::string const& option, std::string const& path) {
  auto text = slurp(source);
  const auto at = text.find("Translate 0 0 5");
  check(at != std::string::npos, source + " has a Translate to follow");
  if (at == std::string::npos) {
    return false;
  }
  text.insert(at, option + "\n");
  std::ofstream(path) << text;
  return true;
}

void checkOverride(std::string const& gman, std::string const& ribDir, std::string const& renderer) {
  const auto workdir = renderer + "-override";
  makeDirectory(workdir);
  if (!writeWithOption(ribDir + "/progress_off.rib", "Option \"statistics\" \"integer progress\" [0]",
                       workdir + "/" + kScratchRib)) {
    return;
  }

  const auto result = renderWith(gman, {"-d", "--progress", "-r", renderer, kScratchRib}, workdir);
  check(result.exitStatus == 0, renderer + ": renders a RIB that turns progress off under --progress");
  check(percentsIn(result.output, "rows").empty() && percentsIn(result.output, "surfaces").empty(),
        renderer + ": a RIB's own progress option replaces --progress");
}

void checkSurfaces(std::string const& gman, std::string const& ribDir) {
  constexpr auto kBoxSurfaces = 7;
  const auto result =
      renderWith(gman, {"-d", "--progress", "-r", kZBuffer, ribDir + "/radiosity_box_off.rib"}, "gmanzbuffer-surfaces");
  check(result.exitStatus == 0, "gmanzbuffer: renders the box under --progress");
  check(percentsIn(result.output, "surfaces") == wholePercentsOf(kBoxSurfaces),
        "gmanzbuffer: one line per surface of the box's seven, at each surface's whole percent");
  check(result.output.find("100% (7/7 surfaces)") != std::string::npos, "gmanzbuffer: the box's lines end at 7/7");
}

std::string joined(std::vector<std::string> const& lines) {
  auto text = std::string{};
  for (auto const& line : lines) {
    text += line + '\n';
  }
  return text;
}

// Under --progress and under the RIB's own option alike, a quick render prints nothing at the default level or under
// -q, and prints its progress on stderr under -d.
void checkStreams(std::string const& gman, std::string const& ribDir, std::string const& renderer) {
  const auto workdir = renderer + "-streams";
  makeDirectory(workdir);
  const auto noun = std::string{renderer == kZBuffer ? "surfaces" : "rows"};
  const auto asked =
      std::vector<std::vector<std::string>>{{"--progress", ribDir + "/progress_off.rib"}, {ribDir + "/progress.rib"}};
  for (auto const& request : asked) {
    for (auto const& level : std::vector<std::vector<std::string>>{{}, {"-q"}, {"-d"}}) {
      const auto debugging = level == std::vector<std::string>{"-d"};
      auto arguments = std::vector<std::string>{"-r", renderer};
      arguments.insert(arguments.end(), level.begin(), level.end());
      arguments.insert(arguments.end(), request.begin(), request.end());
      const auto name =
          renderer + (level.empty() ? "" : " " + level.front()) + (request.size() > 1 ? " --progress" : " option");
      const auto streams = runApart(gman, arguments, workdir);
      check(streams.exitStatus == 0, name + ": renders");
      check(percentsIn(joined(streams.out), noun).empty(), name + ": no progress line prints on stdout");
      if (debugging) {
        check(!percentsIn(joined(streams.err), noun).empty(), name + ": progress prints on stderr");
      } else {
        check(streams.err.empty() && streams.out.empty(), name + ": a quick render prints nothing");
      }
    }
  }
}

void checkImageLineApart(std::string const& gman, std::string const& ribDir, std::string const& renderer) {
  const auto workdir = renderer + "-image";
  makeDirectory(workdir);
  const auto streams = runApart(gman, {"-d", "--progress", "-r", renderer, ribDir + "/progress_off.rib"}, workdir);
  check(streams.exitStatus == 0, renderer + ": renders with -d --progress");
  check(isImageLineAlone(streams.out, "progress.tif", renderer),
        renderer + ": under -d --progress stdout holds the image line alone");
}

// The box at coarse elements, whose solve stays well within 2 seconds on a slow machine.
void checkRadiosityProgress(std::string const& gman, std::string const& ribDir) {
  const auto workdir = std::string{"radiosity-streams"};
  makeDirectory(workdir);
  if (!writeWithOption(ribDir + "/radiosity_box_off.rib", "Option \"radiosity\" \"float elementsize\" [4]",
                       workdir + "/" + kScratchRib)) {
    return;
  }
  for (auto const& level : std::vector<std::vector<std::string>>{{}, {"-q"}, {"-d"}}) {
    const auto debugging = level == std::vector<std::string>{"-d"};
    auto arguments = std::vector<std::string>{"--radiosity", "--progress", kScratchRib};
    arguments.insert(arguments.end(), level.begin(), level.end());
    const auto name = "radiosity" + (level.empty() ? "" : " " + level.front());
    const auto streams = runApart(gman, arguments, workdir);
    const auto err = joined(streams.err);
    check(streams.exitStatus == 0, name + ": renders");
    if (!debugging) {
      check(streams.err.empty() && streams.out.empty(), name + ": a quick solve prints nothing");
      continue;
    }
    check(isImageLineAlone(streams.out, "radiosity_box_off.tif", "gmanraytracer"),
          name + ": stdout holds the image line alone");
    for (const auto line : {"meshing the scene", "meshed ", "reflectance at ", "direct light at ", "shooting ",
                            " shots, ", "node averages in "}) {
      check(err.find(line) != std::string::npos, name + ": stderr holds the progress line " + line);
    }
  }
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib-dir> <renderer>...\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);
  for (auto i = 3; i < argc; ++i) {
    const auto renderer = std::string{argv[i]};
    if (renderer == kRadiosity) {
      checkRadiosityProgress(gman, ribDir);
      continue;
    }
    if (renderer != kZBuffer) {
      checkRenderer(gman, ribDir, renderer);
    }
    checkStreams(gman, ribDir, renderer);
    checkImageLineApart(gman, ribDir, renderer);
    checkFlag(gman, ribDir, renderer);
    checkOverride(gman, ribDir, renderer);
    if (renderer == kZBuffer) {
      checkSurfaces(gman, ribDir);
    }
  }

  return checkSummary("a renderer logs progress when asked and renders the same image either way");
}
