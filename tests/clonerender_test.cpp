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
 * for byte. Each fixture renders as a small copy of itself, at the size
 * `kPairs` gives and at a few path-tracer samples, since equality holds at any
 * size.
 */

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "check.h"
#include "environment.h"
#include "rungman.h"

namespace {

constexpr int kRunTimeoutSeconds = 120;
constexpr int kSmallPathSamples = 4;
constexpr char const* kFormatPrefix = "Format ";
constexpr char const* kPathSamplesPrefix = "Option \"pathtracer\" \"integer samples\"";

struct Pair {
  char const* renderer;
  char const* fixture;
  std::uint32_t width;
  std::uint32_t height;
};

constexpr Pair kPairs[] = {
    {"gmanzbuffer", "quadrics", 140, 26},
    {"gmanzbuffer", "patch_bicubic", 20, 20},
    {"gmanzbuffer", "pointspolygons_cube", 20, 20},
    {"gmanraytracer", "quadrics", 140, 26},
    {"gmanraytracer", "pointspolygons_cube", 20, 20},
    {"gmanraytracer", "rayarealight_panel", 16, 12},
    {"gmanraytracer", "cornellbox", 16, 16},
    {"gmanpathtracer", "arealight_panel", 16, 16},
    {"gmanpathtracer", "glassparams_sphere", 16, 12},
};

bool startsWith(std::string const& line, std::string const& prefix) { return line.rfind(prefix, 0) == 0; }

bool writeSmallCopy(std::filesystem::path const& source, std::filesystem::path const& output, Pair const& pair) {
  auto in = std::ifstream(source);
  if (!in) {
    return false;
  }
  auto out = std::ofstream(output, std::ios::binary | std::ios::trunc);
  auto line = std::string();
  while (std::getline(in, line)) {
    if (startsWith(line, kFormatPrefix)) {
      line = std::format("Format {} {} 1", pair.width, pair.height);
    } else if (startsWith(line, kPathSamplesPrefix)) {
      line = std::format("{} [{}]", kPathSamplesPrefix, kSmallPathSamples);
    }
    out << line << "\n";
  }
  return out.good();
}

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
  const auto rib = std::filesystem::absolute(std::string(pair.fixture) + "_small.rib").string();
  check(writeSmallCopy(ribDir + "/" + pair.fixture + ".rib", rib, pair),
        label + ": the small copy of the fixture writes");
  const auto image = std::string(pair.fixture) + ".tif";

  unsetEnvironment("GMAN_CLONE_RENDERER");
  const auto directDirectory = freshDirectory(std::string(pair.renderer) + "-" + pair.fixture + "-direct");
  const auto direct = render(gman, directDirectory, {"-r", pair.renderer, rib});
  check(direct.exitStatus == 0 && !direct.crashed && !direct.timedOut, label + ": the direct render exits 0");

  setEnvironment("GMAN_CLONE_RENDERER", pair.renderer);
  const auto cloneDirectory = freshDirectory(std::string(pair.renderer) + "-" + pair.fixture + "-clone");
  const auto cloned = render(gman, cloneDirectory, {"-r", "clonerender", rib});
  unsetEnvironment("GMAN_CLONE_RENDERER");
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
