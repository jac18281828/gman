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
 * AreaLightSource request stripped out. It warns once per process, when the
 * first shape under an illuminated area light arrives: a gman command line
 * with such a shape in any file logs the warning exactly once, and one without
 * logs none. The ray tracer lights from the area light and logs no such
 * warning: its render of the same fixture differs from the stripped scene's in
 * at least one pixel.
 */

#include <cstddef>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "check.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr auto kWarningWords = "shapes with an AreaLightSource are drawn without their light";
constexpr auto kZBufferWarning = "gmanzbuffer: shapes with an AreaLightSource are drawn without their light. "
                                 "The ray tracer and the path tracer render area lights.";

constexpr auto kLampRib = R"(Display "lamp.tif" "file" "rgb"
Format 64 48 1
Projection "perspective" "fov" [40]
Translate 0 0 5
WorldBegin
AttributeBegin
AreaLightSource "arealight" 1 "intensity" [5]
Translate 0 1.5 0
Disk 0 0.5 360
AttributeEnd
Surface "matte"
Sphere 1 -1 1 360
WorldEnd
)";

// The warning's own lines: a line that only holds the message inside other
// text does not count.
std::size_t countWarningLines(std::string const& output) {
  auto in = std::istringstream(output);
  auto line = std::string();
  auto count = std::size_t{0};
  while (std::getline(in, line)) {
    if (line.ends_with('\r')) {
      line.pop_back();
    }
    if (line == kZBufferWarning) {
      ++count;
    }
  }
  return count;
}

std::string replaced(std::string text, std::string const& from, std::string const& to) {
  const auto at = text.find(from);
  check(at != std::string::npos, "the lamp scene holds " + from);
  if (at != std::string::npos) {
    text.replace(at, from.size(), to);
  }
  return text;
}

std::string writeScene(std::string const& path, std::string const& text) {
  auto out = std::ofstream(path, std::ios::binary | std::ios::trunc);
  out << text;
  return path;
}

struct CommandLine {
  std::string name;
  std::vector<std::string> ribs;
  int exitStatus;
  std::size_t warnings;
};

// The z-buffer warns once per process: each command line below runs in its own
// gman, whatever number of files and frames it reads.
void testWarningOncePerProcess(std::string const& gman, std::string const& rendererFlag) {
  const auto lamp = std::string(kLampRib);
  const auto areaLight = std::string("AreaLightSource \"arealight\" 1 \"intensity\" [5]\n");
  const auto plain = replaced(lamp, areaLight, "");
  const auto lampFile = writeScene("lamp.rib", lamp);
  const auto plainFile = writeScene("plain.rib", plain);
  const auto twoFrames =
      writeScene("twoframes.rib", "FrameBegin 1\n" + lamp + "FrameEnd\nFrameBegin 2\n" + plain + "FrameEnd\n");
  const auto noShape = writeScene("noshape.rib", replaced(lamp, "Disk 0 0.5 360\n", "Polygon \"Cs\" [1 0 0]\n"));
  const auto lampOff = writeScene("lampoff.rib", replaced(lamp, areaLight, areaLight + "Illuminate 1 0\n"));
  const auto badShader = writeScene("badshader.rib", replaced(lamp, "Surface \"matte\"", "Surface \"nosuchsurface\""));

  const auto commandLines = std::vector<CommandLine>{
      {"plain", {plainFile}, 0, 0},
      {"lamp, plain", {lampFile, plainFile}, 0, 1},
      {"plain, lamp", {plainFile, lampFile}, 0, 1},
      {"lamp, lamp", {lampFile, lampFile}, 0, 1},
      {"two frames, the lamp in the first", {twoFrames}, 0, 1},
      {"a Polygon with no \"P\" under the area light", {noShape}, 0, 0},
      {"the lamp switched off", {lampOff}, 0, 0},
      {"lamp with a missing surface shader, plain", {badShader, plainFile}, 1, 1},
  };

  for (auto const& commandLine : commandLines) {
    auto args = std::vector<std::string>{"-r", rendererFlag};
    args.insert(args.end(), commandLine.ribs.begin(), commandLine.ribs.end());
    const auto run = runGman(gman, args);
    check(run.exitStatus == commandLine.exitStatus, rendererFlag + ": " + commandLine.name + " exits " +
                                                        std::to_string(commandLine.exitStatus) + " (exit " +
                                                        std::to_string(run.exitStatus) + ")");
    const auto warnings = countWarningLines(run.output);
    check(warnings == commandLine.warnings, rendererFlag + ": " + commandLine.name + " warns " +
                                                std::to_string(commandLine.warnings) + " time(s) (warned " +
                                                std::to_string(warnings) + ")");
  }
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

  check(countWarningLines(tagged.output) == 1, rendererFlag + ": the tagged fixture logs the warning exactly once");

  check(stripped.output.find(kWarningWords) == std::string::npos,
        rendererFlag + ": the stripped fixture, with no AreaLightSource at all, logs none");
}

// The ray tracer's own checks: the tagged fixture logs no area-light warning
// and renders differently from the stripped one, which logs none either.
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

  check(tagged.output.find(kWarningWords) == std::string::npos,
        rendererFlag + ": the tagged fixture logs no area-light warning");

  check(stripped.output.find(kWarningWords) == std::string::npos,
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

  const auto taggedRib = ribDir + "/arealight_sphere.rib";
  const auto strippedRib = std::string("arealight_sphere_stripped.rib");
  writeStrippedFixture(taggedRib, strippedRib);

  if (rendererFlag == "gmanraytracer") {
    testRayTracer(gman, rendererFlag, taggedRib, strippedRib);
    return checkSummary("the gmanraytracer lights an area-light primitive and logs no warning");
  }

  testZBuffer(gman, rendererFlag, taggedRib, strippedRib);
  testWarningOncePerProcess(gman, rendererFlag);
  return checkSummary(
      ("the " + rendererFlag + " draws an area-light primitive unchanged, warning once a process").c_str());
}
