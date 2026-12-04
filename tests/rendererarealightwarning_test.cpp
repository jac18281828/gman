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
 * The z-buffer skips gman::emitters and shades an AreaLightSource-tagged
 * primitive as it shades any other: it renders
 * tests/rib/arealight_sphere.rib pixel for pixel as it would with every
 * AreaLightSource request stripped out, logging exactly one warning naming the
 * area-light primitive it found; the stripped scene alone logs none. The ray
 * tracer lights from the area light and so logs no area-light warning: its
 * render of the same fixture logs no "has no effect here" and differs from the
 * stripped scene's in at least one pixel. Each fixture and renderer
 * combination runs its own gman process -- both loadable renderers keep their
 * own primitive factory in one process-lifetime static instance (see
 * renderers/zbuffer/zbufferloader.cpp and renderers/raytracer/rayloader.cpp),
 * so two parses sharing one process would carry the first one's own tally into
 * the second.
 */

#include <cstdio>
#include <fstream>
#include <string>

#include "check.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

std::size_t countOccurrences(std::string const& haystack, std::string const& needle) {
  auto count = std::size_t{0};
  auto pos = std::size_t{0};
  while ((pos = haystack.find(needle, pos)) != std::string::npos) {
    ++count;
    pos += needle.size();
  }
  return count;
}

// arealight_sphere.rib's own text with every AreaLightSource request's own
// line dropped: the same two coincident, identically shaded spheres, none
// of them tagged.
void writeStrippedFixture(std::string const& sourcePath, std::string const& destPath) {
  auto in = std::ifstream(sourcePath);
  auto out = std::ofstream(destPath, std::ios::binary | std::ios::trunc);
  auto line = std::string();
  while (std::getline(in, line)) {
    if (line.rfind("AreaLightSource", 0) != 0) {
      out << line << "\n";
    }
  }
}

bool imagesIdentical(GmanImage const& a, GmanImage const& b) {
  if (!a.ok || !b.ok || a.width != b.width || a.height != b.height) {
    return false;
  }
  for (auto y = uint32_t{0}; y < a.height; ++y) {
    for (auto x = uint32_t{0}; x < a.width; ++x) {
      if (a.at(x, y) != b.at(x, y)) {
        return false;
      }
    }
  }
  return true;
}

struct RenderResult {
  GmanImage image;
  std::string output;
};

// Renders ribPath under -r rendererFlag, its own fresh gman process, its
// combined stdout and stderr captured, arealight_sphere.rib's own Display
// target read back from tifPath.
RenderResult renderAndRead(std::string const& gman, std::string const& rendererFlag, std::string const& ribPath,
                           std::string const& tifPath) {
  std::remove(tifPath.c_str());
  const auto run = runGman(gman, {"-r", rendererFlag, ribPath});
  check(run.exitStatus == 0,
        ribPath + " renders under " + rendererFlag + " (exit " + std::to_string(run.exitStatus) + ")");
  return {readGmanTIFF(tifPath), run.output};
}

// The z-buffer's own checks: the tagged and stripped fixtures render pixel for
// pixel alike, and only the tagged one logs the warning.
void testZBuffer(std::string const& gman, std::string const& rendererFlag, std::string const& taggedRib,
                 std::string const& strippedRib) {
  // Both fixtures share one Display target, arealight_sphere.rib's own
  // "arealight_sphere.tif": read back immediately after each render, before
  // the next one overwrites it.
  const auto tifPath = std::string("arealight_sphere.tif");

  const auto tagged = renderAndRead(gman, rendererFlag, taggedRib, tifPath);
  check(tagged.image.ok, rendererFlag + ": the tagged fixture's TIFF reads back");
  const auto stripped = renderAndRead(gman, rendererFlag, strippedRib, tifPath);
  check(stripped.image.ok, rendererFlag + ": the stripped fixture's TIFF reads back");

  if (tagged.image.ok && stripped.image.ok) {
    check(imagesIdentical(tagged.image, stripped.image),
          rendererFlag + ": the tagged render is pixel for pixel identical to the stripped one");
  }

  check(countOccurrences(tagged.output, "1 area-light primitive") == 1,
        rendererFlag + ": the tagged fixture logs exactly one warning naming the one area-light primitive found");

  check(countOccurrences(stripped.output, "area-light primitive") == 0,
        rendererFlag + ": the stripped fixture, with no AreaLightSource at all, logs none");
}

// The ray tracer's own checks: the tagged fixture logs no "has no effect here"
// and renders differently from the stripped one, which logs no area-light
// warning either.
void testRayTracer(std::string const& gman, std::string const& rendererFlag, std::string const& taggedRib,
                   std::string const& strippedRib) {
  const auto tifPath = std::string("arealight_sphere.tif");

  const auto tagged = renderAndRead(gman, rendererFlag, taggedRib, tifPath);
  check(tagged.image.ok, rendererFlag + ": the tagged fixture's TIFF reads back");
  const auto stripped = renderAndRead(gman, rendererFlag, strippedRib, tifPath);
  check(stripped.image.ok, rendererFlag + ": the stripped fixture's TIFF reads back");

  if (tagged.image.ok && stripped.image.ok) {
    check(!imagesIdentical(tagged.image, stripped.image),
          rendererFlag + ": the tagged render differs from the stripped one in at least one pixel");
  }

  check(countOccurrences(tagged.output, "has no effect here") == 0,
        rendererFlag + ": the tagged fixture logs no warning that an area light has no effect");

  check(countOccurrences(stripped.output, "area-light primitive") == 0,
        rendererFlag + ": the stripped fixture, with no AreaLightSource at all, logs none");
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 4) {
    std::fprintf(stderr, "usage: %s <gman-binary> <renderer-flag> <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto rendererFlag = std::string(argv[2]);
  const auto ribDir = std::string(argv[3]);

  const auto taggedRib = std::string(ribDir + "/arealight_sphere.rib");
  const auto strippedRib = std::string("arealight_sphere_stripped.rib");
  writeStrippedFixture(taggedRib, strippedRib);

  if (rendererFlag == "gmanraytracer") {
    testRayTracer(gman, rendererFlag, taggedRib, strippedRib);
    return checkSummary("the gmanraytracer lights an area-light primitive and logs no warning");
  }

  testZBuffer(gman, rendererFlag, taggedRib, strippedRib);
  return checkSummary(
      ("the " + rendererFlag + " renders an area-light primitive unchanged, warning once naming it").c_str());
}
