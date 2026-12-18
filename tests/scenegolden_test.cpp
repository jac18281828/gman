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
 * Renders one scene of tests/rib through the gman binary and compares each
 * image the scene writes with its golden, tests/rib/<image>_golden.tif.
 *
 * Arguments: the gman binary, the tests/rib directory, the scene's file name
 * in it, the renderer, one or more images the scene writes and, after a "--",
 * the textures the scene makes. The scene's committed textures sit in the
 * working directory at their repository-root-relative paths.
 *
 * Every image and made texture is deleted before the run, so a file left by
 * an earlier run cannot hide a failed write. The run must exit 0 and print
 * neither "cannot open" nor "cannot decode", the warnings of a texture or a
 * picture that fails to load.
 */

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "check.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr auto kTextureSeparator = "--";
constexpr auto kImageSuffix = std::string_view(".tif");
constexpr char const* kLoadFailures[] = {"cannot open", "cannot decode"};

struct Request {
  std::string gman;
  std::string ribDirectory;
  std::string scene;
  std::string renderer;
  std::vector<std::string> images;
  std::vector<std::string> madeTextures;
};

Request parseRequest(int argc, char* argv[]) {
  auto request = Request{argv[1], argv[2], argv[3], argv[4], {}, {}};
  auto inTextures = false;
  for (auto i = 5; i < argc; ++i) {
    const auto argument = std::string(argv[i]);
    if (argument == kTextureSeparator) {
      inTextures = true;
    } else if (inTextures) {
      request.madeTextures.push_back(argument);
    } else {
      request.images.push_back(argument);
    }
  }
  return request;
}

std::string imageStem(std::string const& image) { return image.substr(0, image.size() - kImageSuffix.size()); }

std::string goldenPath(Request const& request, std::string const& image) {
  return request.ribDirectory + "/" + imageStem(image) + "_golden.tif";
}

std::string diffPath(std::string const& image) { return imageStem(image) + "_diff.tif"; }

void deleteWrittenFiles(Request const& request) {
  for (auto const& image : request.images) {
    std::remove(image.c_str());
  }
  for (auto const& texture : request.madeTextures) {
    std::remove(texture.c_str());
  }
}

void checkNoLoadFailure(std::string const& output) {
  for (auto const* failure : kLoadFailures) {
    check(output.find(failure) == std::string::npos, std::string("gman prints no \"") + failure + "\"");
  }
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 6) {
    std::fprintf(stderr, "usage: %s <gman> <tests/rib dir> <scene> <renderer> <image>... [-- <made texture>...]\n",
                 argv[0]);
    return 2;
  }
  const auto request = parseRequest(argc, argv);
  check(!request.images.empty(), request.scene + " names an image to compare with its golden");
  deleteWrittenFiles(request);

  const auto run = runGman(request.gman, {"-r", request.renderer, request.ribDirectory + "/" + request.scene});
  std::printf("%s", run.output.c_str());
  check(run.exitStatus == 0,
        request.renderer + " renders " + request.scene + " (exit " + std::to_string(run.exitStatus) + ")");
  checkNoLoadFailure(run.output);

  for (auto const& image : request.images) {
    checkGoldenImage(image, goldenPath(request, image), GOLDEN_CHANNEL_TOL, GOLDEN_MAX_FRACTION, diffPath(image));
  }
  return checkSummary(("every image of " + request.scene + " matches its golden under " + request.renderer).c_str());
}
