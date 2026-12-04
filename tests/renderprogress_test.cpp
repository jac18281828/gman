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
 * Option "statistics" "integer progress" [1] makes a tracer log one line per
 * whole percent of rows finished, ending at 100%; the same scene without it
 * logs none; and the option leaves the image byte for byte as it was. --progress
 * does the same for a RIB that sets no such option, under every renderer, the
 * z-buffer counting its surfaces; a RIB's own option replaces it.
 */

#include <cstddef>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <sys/stat.h>

#include "check.h"
#include "rungman.h"

namespace {

constexpr int kRows = 48;
const std::string kLastLine = "100% (48/48 rows)";
const std::string kZBuffer = "gmanzbuffer";
const std::string kScratchRib = "progress_override.rib";

std::vector<int> percentsIn(std::string const& log, std::string const& noun = "rows") {
  const std::string progressMark = " " + noun + "), ";
  std::vector<int> percents;
  std::size_t lineStart = 0;
  while (lineStart < log.size()) {
    std::size_t lineEnd = log.find('\n', lineStart);
    if (lineEnd == std::string::npos) {
      lineEnd = log.size();
    }
    const std::string line = log.substr(lineStart, lineEnd - lineStart);
    lineStart = lineEnd + 1;
    const std::size_t mark = line.find("% (");
    if (mark == std::string::npos || line.find(progressMark) == std::string::npos) {
      continue;
    }
    std::size_t digits = mark;
    while (digits > 0 && line[digits - 1] >= '0' && line[digits - 1] <= '9') {
      --digits;
    }
    percents.push_back(std::stoi(line.substr(digits, mark - digits)));
  }
  return percents;
}

std::vector<int> wholePercentsOf(int total) {
  std::vector<int> percents;
  for (int done = 1; done <= total; ++done) {
    percents.push_back(done * 100 / total);
  }
  return percents;
}

std::vector<int> wholePercentsOfRows() { return wholePercentsOf(kRows); }

std::string slurp(std::string const& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

GMANRunResult renderIn(std::string const& gman, std::string const& renderer, std::string const& rib,
                       std::string const& workdir) {
  mkdir(workdir.c_str(), 0755);
  GMANRunOptions options;
  options.workingDirectory = workdir;
  return runGman(gman, {"-r", renderer, rib}, options);
}

void checkRenderer(std::string const& gman, std::string const& ribDir, std::string const& renderer) {
  const std::string on = renderer + "-progress-on";
  const std::string off = renderer + "-progress-off";
  GMANRunResult const withOption = renderIn(gman, renderer, ribDir + "/progress.rib", on);
  GMANRunResult const without = renderIn(gman, renderer, ribDir + "/progress_off.rib", off);

  check(withOption.exitStatus == 0, renderer + ": renders with the option");
  check(without.exitStatus == 0, renderer + ": renders without the option");

  const std::vector<int> percents = percentsIn(withOption.output);
  check(percents == wholePercentsOfRows(), renderer + ": one line per row, at each row's whole percent");
  check(withOption.output.find(kLastLine) != std::string::npos, renderer + ": the lines end at " + kLastLine);
  check(withOption.output.find(renderer + ": ") != std::string::npos, renderer + ": the lines name the renderer");
  check(percentsIn(without.output).empty(), renderer + ": no option, no progress line");

  const std::string imageOn = slurp(on + "/progress.tif");
  const std::string imageOff = slurp(off + "/progress.tif");
  check(!imageOn.empty() && imageOn == imageOff, renderer + ": the image is byte for byte the same either way");
}

GMANRunResult renderWith(std::string const& gman, std::vector<std::string> const& arguments,
                         std::string const& workdir) {
  mkdir(workdir.c_str(), 0755);
  GMANRunOptions options;
  options.workingDirectory = workdir;
  return runGman(gman, arguments, options);
}

std::size_t lineAt(std::string const& log, std::string const& text) {
  const std::size_t at = log.find(text);
  if (at == std::string::npos) {
    return log.size();
  }
  return at;
}

void checkFlag(std::string const& gman, std::string const& ribDir, std::string const& renderer) {
  const std::string on = renderer + "-flag-on";
  const std::string off = renderer + "-flag-off";
  const std::string rib = ribDir + "/progress_off.rib";
  GMANRunResult const flagged = renderWith(gman, {"--progress", "-r", renderer, rib}, on);
  GMANRunResult const plain = renderWith(gman, {"-r", renderer, rib}, off);

  const bool surfaces = renderer == kZBuffer;
  const std::string noun = surfaces ? "surfaces" : "rows";
  std::vector<int> expected = wholePercentsOfRows();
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
  const std::string imageOn = slurp(on + "/progress.tif");
  check(!imageOn.empty() && imageOn == slurp(off + "/progress.tif"),
        renderer + ": --progress leaves the image byte for byte as it was");
}

void checkOverride(std::string const& gman, std::string const& ribDir, std::string const& renderer) {
  const std::string workdir = renderer + "-override";
  mkdir(workdir.c_str(), 0755);
  std::string text = slurp(ribDir + "/progress_off.rib");
  const std::string anchor = "Translate 0 0 5\n";
  const std::size_t at = text.find(anchor);
  check(at != std::string::npos, renderer + ": progress_off.rib has a Translate to follow");
  if (at == std::string::npos) {
    return;
  }
  text.insert(at, "Option \"statistics\" \"integer progress\" [0]\n");
  std::ofstream(workdir + "/" + kScratchRib) << text;

  GMANRunResult const result = renderWith(gman, {"--progress", "-r", renderer, kScratchRib}, workdir);
  check(result.exitStatus == 0, renderer + ": renders a RIB that turns progress off under --progress");
  check(percentsIn(result.output, "rows").empty() && percentsIn(result.output, "surfaces").empty(),
        renderer + ": a RIB's own progress option replaces --progress");
}

void checkSurfaces(std::string const& gman, std::string const& ribDir) {
  constexpr int kBoxSurfaces = 7;
  GMANRunResult const result =
      renderWith(gman, {"--progress", "-r", kZBuffer, ribDir + "/radiosity_box_off.rib"}, "gmanzbuffer-surfaces");
  check(result.exitStatus == 0, "gmanzbuffer: renders the box under --progress");
  check(percentsIn(result.output, "surfaces") == wholePercentsOf(kBoxSurfaces),
        "gmanzbuffer: one line per surface of the box's seven, at each surface's whole percent");
  check(result.output.find("100% (7/7 surfaces)") != std::string::npos, "gmanzbuffer: the box's lines end at 7/7");
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib-dir> <renderer>...\n", argv[0]);
    return 2;
  }
  const std::string gman = argv[1];
  const std::string ribDir = argv[2];
  for (int i = 3; i < argc; ++i) {
    const std::string renderer = argv[i];
    if (renderer != kZBuffer) {
      checkRenderer(gman, ribDir, renderer);
    }
    checkFlag(gman, ribDir, renderer);
    checkOverride(gman, ribDir, renderer);
    if (renderer == kZBuffer) {
      checkSurfaces(gman, ribDir);
    }
  }

  return checkSummary("a renderer logs progress when asked and renders the same image either way");
}
