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
 * tests/rib/pathtracer_denoise.rib under the path tracer: the render exits 0, writes its image and logs the
 * a-trous stage with the values the scene sets. Each Option value reaches the filter's parameters, so a stage
 * that is skipped or a value that is dropped changes the line. No golden image: path-traced noise differs
 * between platforms.
 *
 * Arguments: the gman binary and the scene.
 */

#include <cstdio>
#include <fstream>
#include <string>

#include "check.h"
#include "rungman.h"

namespace {

constexpr auto kImage = "pathtracer_denoise.tif";
constexpr auto kDenoiseLine =
    "gmanpathtracer: denoised with the a-trous filter: 3 iterations, sigma color 0.3, normal 0.4, albedo 0.15.";

bool nonEmptyFile(std::string const& path) {
  auto in = std::ifstream(path, std::ios::binary | std::ios::ate);
  return in.good() && in.tellg() > 0;
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <pathtracer_denoise.rib>\n", argv[0]);
    return 2;
  }

  std::remove(kImage);
  const auto result = runGman(argv[1], {"-r", "gmanpathtracer", argv[2]});

  check(result.exitStatus == 0, "the path tracer renders the scene and exits 0");
  check(nonEmptyFile(kImage), "the render writes a non-empty image");
  check(result.output.find(kDenoiseLine) != std::string::npos,
        "the render logs the denoise stage with the scene's values");
  check(result.output.find("must be") == std::string::npos, "no denoise option is rejected");

  return checkSummary("the path tracer denoises the scene with the values its RIB sets");
}
