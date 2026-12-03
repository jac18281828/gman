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
 * A clone of a clone renders the image its scene renders. For each renderer
 * and fixture, gman renders the fixture directly and again through the
 * clonerender plugin, which renders a clone two generations from the scene
 * after the first clone has died; both exit 0 and write the same TIFF byte
 * for byte.
 */

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "check.h"
#include "rungman.h"

namespace {

constexpr int kRunTimeoutSeconds = 120;

struct Pair {
  char const* renderer;
  char const* fixture;
};

constexpr Pair kPairs[] = {
    {"gmanzbuffer", "quadrics"},     {"gmanzbuffer", "patch_bicubic"},         {"gmanzbuffer", "pointspolygons_cube"},
    {"gmanraytracer", "quadrics"},   {"gmanraytracer", "pointspolygons_cube"}, {"gmanraytracer", "rayarealight_panel"},
    {"gmanraytracer", "cornellbox"}, {"gmanpathtracer", "arealight_panel"},    {"gmanpathtracer", "glassparams_sphere"},
};

std::string slurp(std::filesystem::path const& path) {
  auto in = std::ifstream(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::filesystem::path freshDirectory(std::string const& name) {
  const auto directory = std::filesystem::current_path() / name;
  std::filesystem::remove_all(directory);
  std::filesystem::create_directories(directory);
  return directory;
}

GMANRunResult render(std::string const& gman, std::filesystem::path const& directory,
                     std::vector<std::string> const& arguments) {
  auto options = GMANRunOptions();
  options.workingDirectory = directory.string();
  options.timeoutSeconds = kRunTimeoutSeconds;
  return runGman(gman, arguments, options);
}

void checkPair(std::string const& gman, std::string const& ribDir, Pair const& pair) {
  const auto label = std::string(pair.renderer) + " " + pair.fixture;
  const auto rib = ribDir + "/" + pair.fixture + ".rib";
  const auto image = std::string(pair.fixture) + ".tif";

  unsetenv("GMAN_CLONE_RENDERER");
  const auto directDirectory = freshDirectory(std::string(pair.renderer) + "-" + pair.fixture + "-direct");
  const auto direct = render(gman, directDirectory, {"-r", pair.renderer, rib});
  check(direct.exitStatus == 0 && !direct.crashed && !direct.timedOut, label + ": the direct render exits 0");

  setenv("GMAN_CLONE_RENDERER", pair.renderer, 1);
  const auto cloneDirectory = freshDirectory(std::string(pair.renderer) + "-" + pair.fixture + "-clone");
  const auto cloned = render(gman, cloneDirectory, {"-r", "clonerender", rib});
  unsetenv("GMAN_CLONE_RENDERER");
  check(cloned.exitStatus == 0 && !cloned.crashed && !cloned.timedOut, label + ": the render of a clone exits 0");

  const auto directImage = slurp(directDirectory / image);
  const auto cloneImage = slurp(cloneDirectory / image);
  check(!directImage.empty(), label + ": the direct render writes " + image);
  check(directImage == cloneImage, label + ": the render of a clone equals the direct render byte for byte");
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc != 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);
  for (auto const& pair : kPairs) {
    checkPair(gman, ribDir, pair);
  }
  return checkSummary("clonerender holds");
}
