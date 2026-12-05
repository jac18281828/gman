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
 * RIB-dialect corpus coverage for bike.rib: a ReadArchive of a gzip'd child
 * that holds 5,216 bicubic Patch requests, parsed whole and rendered at 48 x 36
 * with one sample per pixel. ribdialect_test.cpp holds the request fixtures
 * and the leak checks.
 */

#include <cstdio>
#include <fstream>
#include <string>

#include "check.h"
#include "ribsmallcopy.h"
#include "rungman.h"

namespace {

bool nonEmptyFile(std::string const& path) {
  auto in = std::ifstream(path, std::ios::binary | std::ios::ate);
  return in.good() && in.tellg() > 0;
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib dir>\n", argv[0]);
    return 2;
  }

  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);

  // ReadArchive of a gzip'd child -- steps 5 and 6 composed, which no other
  // fixture covers (readarchive_test.cpp uses plain files, gzip_test.cpp a
  // gzip'd top-level file). This is also defect 1's payoff: bikeData.rib.gz
  // ends TransformEnd with no trailing newline, which the tokenizer's
  // end-of-input handling must not corrupt into TransformEndd -- that
  // would leave the block unclosed and kill the parse on RIE_NESTING
  // partway through the archive's ~5,300 lines. The whole archive parses
  // and gman reaches exit 0.
  //
  // bike.rib reads bikeData.rib.gz. openRibStream decompresses the archive
  // whole before parsing begins, so reaching any token inside it exercises
  // all of step 6; TransformBegin is the archive's first request and appears
  // nowhere in bike.rib itself, which is what makes it evidence rather than
  // coincidence.
  //
  // getRSPatch wires Patch (bilinear and bicubic) to createParametric, so
  // all 5,216 bicubic Patch requests in bikeData.rib.gz reach a working
  // evaluator (the other defect tests/patchnorender_test.cpp pins: Patch
  // rasterized no pixels while a Sphere in the same scene did), and the
  // rendered image reads as a bicycle rather than every pixel the
  // background color.
  {
    const auto bike = std::string("bike_small.rib");
    check(writeSmallRibCopy(ribDir + "/corpus/bike.rib", bike), "corpus: bike.rib copies at the small size");
    std::remove("bike.tif");
    auto r = runGman(gman, {"-d", bike});
    check(r.output.find("Keyword token: ReadArchive") != std::string::npos, "corpus: bike.rib reaches its ReadArchive");
    check(r.output.find("Keyword token: TransformBegin") != std::string::npos,
          "corpus: the gzip'd archive decompresses and its requests reach the "
          "parser");
    check(r.exitStatus == 0, "corpus: bike.rib parses to completion, exit 0");
    check(nonEmptyFile("bike.tif"), "corpus: bike.rib now parses to completion and writes a "
                                    "non-empty image (defect 1)");
  }

  return checkSummary("RIB dialect corpus coverage holds");
}
