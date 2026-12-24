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
 * Step 3/4: tests/rib/quadrics.rib renders all seven RenderMan quadric
 * primitives (Sphere, Cone, Cylinder, Hyperboloid, Paraboloid, Torus,
 * Disk) in one scene, in two rows that fill the frame. Two checks: a
 * scanline through each row crosses exactly four silhouettes, the torus
 * giving two, one for each side of its hole; and the rendered image matches
 * the checked-in golden within tolerance.
 *
 * The fixture's own comment records why Cone, Cylinder, Hyperboloid and
 * Paraboloid each declare their own offset before their Rotate: GMAN
 * composes a local transform ahead of everything already accumulated
 * (CTM_new = Local . CTM_old), so declaring the offset first rotates the
 * point about the world origin and then places it, letting the
 * pre-WorldBegin camera Translate carry it to camera space afterward.
 * Confirmed by direct construction while authoring this fixture, not
 * asserted here -- this test only pins the corrected fixture's output.
 */

#include <cstdio>
#include <cstdlib>
#include <string>

#include <tiffio.h>

#include "check.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

int runGman(std::string const& gman, std::string const& rib) { return ::runGman(gman, {rib}).exitStatus; }

// Number of distinct non-background runs along one horizontal scanline --
// one run per silhouette it crosses.
int countSilhouetteRuns(const GmanImage& img, uint32_t y) {
  if (!img.ok) {
    return -1;
  }
  const uint32_t bg = img.at(0, 0);
  auto differsFromBackground = [&](uint32_t p) {
    return std::abs(int(TIFFGetR(p)) - int(TIFFGetR(bg))) > 8 || std::abs(int(TIFFGetG(p)) - int(TIFFGetG(bg))) > 8 ||
           std::abs(int(TIFFGetB(p)) - int(TIFFGetB(bg))) > 8;
  };
  int runs = 0;
  bool inRun = false;
  for (uint32_t x = 0; x < img.width; ++x) {
    bool differs = differsFromBackground(img.at(x, y));
    if (differs && !inRun) {
      ++runs;
    }
    inRun = differs;
  }
  return runs;
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib-dir>\n", argv[0]);
    return 2;
  }
  const std::string gman = argv[1];
  const std::string ribDir = argv[2];

  const std::string rib = ribDir + "/quadrics.rib";
  check(runGman(gman, rib) == 0, "quadrics.rib renders");

  GmanImage img = readGmanTIFF("quadrics.tif");
  check(img.ok, "quadrics.rib: TIFF read back");
  const auto upperRuns = countSilhouetteRuns(img, img.height / 4);
  check(upperRuns == 4, "quadrics.rib: the sphere, cone, cylinder and hyperboloid cross the upper row (" +
                            std::to_string(upperRuns) + " silhouettes)");
  const auto lowerRuns = countSilhouetteRuns(img, img.height * 3 / 4);
  check(lowerRuns == 4, "quadrics.rib: the paraboloid, both sides of the torus and the disk cross the lower row (" +
                            std::to_string(lowerRuns) + " silhouettes)");

  checkGoldenImage("quadrics.tif", ribDir + "/quadrics_golden.tif", GOLDEN_CHANNEL_TOL, GOLDEN_MAX_FRACTION,
                   "quadrics_diff.tif");

  return checkSummary("quadrics holds");
}
