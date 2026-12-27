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
 * SubdivisionMesh from a RIB under the named renderer: a 4 by 4 cage draws the
 * picture of the bicubic B-spline patch of its points and a creased cube that
 * of the plain cube. A texture cut and wrapped by facevarying st shows none of
 * its background, leaves the lighting and the outline as they are and draws as
 * the same values per point or on polygons do. Each warning and each stop
 * prints what it says, the RISpec's example draws without one and
 * samples/mug.rib and samples/dice.rib without a message.
 */

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <fstream>
#include <string>
#include <string_view>

#include "check.h"
#include "goldenimage.h"
#include "ribsmallcopy.h"
#include "rungman.h"

namespace {

constexpr int kChannelTolerance = 4;
// The path tracer resolves the outline more finely, so more of its pixels differ.
constexpr double kPatchMaxFraction = 0.0035;
constexpr double kPathTracedPatchMaxFraction = 0.007;
constexpr double kCubeMaxFraction = 0.0005;
// 16 of the 16,384 pixels of a facevarying scene.
constexpr double kSameMaxFraction = 16.0 / 16384;
constexpr int kGreenExcess = 40;

constexpr auto kScene = std::string_view{"subdivisionmesh_"};

// samples/<name>.rib, which draws <name>.tif, and the empty scene of as many frames that draws the same pictures.
struct Sample {
  char const* name;
  char const* empty;
};

constexpr auto kSamples = std::array<Sample, 2>{{
    {"mug", "Display \"mug.tif\" \"file\" \"rgba\"\nFormat 48 36 1\n"
            "Projection \"perspective\" \"fov\" [30]\nWorldBegin\nWorldEnd\n"},
    {"dice", "FrameBegin 1\nDisplay \"dice_net.tif\" \"file\" \"rgb\"\nFormat 48 36 1\n"
             "Projection \"orthographic\" \"fov\" [90]\nWorldBegin\nWorldEnd\nFrameEnd\n"
             "FrameBegin 2\nDisplay \"dice.tif\" \"file\" \"rgba\"\nFormat 48 36 1\n"
             "Projection \"perspective\" \"fov\" [30]\nWorldBegin\nWorldEnd\nFrameEnd\n"},
}};

struct Message {
  char const* text;
  std::size_t count;
};

constexpr auto kWarnings = std::array<Message, 15>{{
    {"SubdivisionMesh: \"s\" is uniform, and the mesh draws without it.", 1},
    {"SubdivisionMesh: the surface sets its own normals in place of \"N\".", 1},
    {"SubdivisionMesh: \"Cs\" holds 4 numbers in place of 12, and the mesh draws without it.", 1},
    {"SubdivisionMesh: tag 1, \"crease\", names a vertex the mesh lacks, and the mesh draws without it.", 1},
    {"SubdivisionMesh: tag 1, \"crease\", joins vertices 0 and 2, which share no edge, and the mesh draws without that "
     "step.",
     1},
    {"SubdivisionMesh: tag 1, \"bogus\", is unknown, and the mesh draws without it.", 1},
    {"SubdivisionMesh: tag 1, \"corner\", has the wrong number of arguments, and the mesh draws without it.", 1},
    {"SubdivisionMesh: tag 1, \"hole\", names a face the mesh lacks, and the mesh draws without it.", 1},
    {"SubdivisionMesh: tag 1, \"crease\", has the wrong number of arguments, and the mesh draws without it.", 1},
    {"SubdivisionMesh: tag 1, \"crease\", has a negative count, so the mesh is left out.", 1},
    {"SubdivisionMesh: \"P\" is missing, so the mesh is left out.", 1},
    {"SubdivisionMesh: \"P\" holds 4 numbers in place of 12, so the mesh is left out.", 1},
    {"SubdivisionMesh: a face has fewer than three corners or names a vertex twice, so the mesh is left out.", 1},
    {"SubdivisionMesh: gman draws the scheme \"catmull-clark\", so this \"loop\" mesh is left out.", 1},
    {"SubdivisionMesh: every face is a hole or touches an open edge, so nothing is drawn. The tag "
     "\"interpolateboundary\" draws the faces at an open edge.",
     2},
}};

constexpr char const* kLampStart = "SubdivisionMesh: this lamp has ";
constexpr char const* kLampMessage =
    "SubdivisionMesh: this lamp has 8 triangles. The ray tracer and the path tracer read them all for each light "
    "sample, so its light is slow there.";

struct Stop {
  char const* scene;
  char const* message;
};

constexpr auto kStops = std::array<Stop, 6>{{
    {"short_vertices", "SubdivisionMesh: vertices length 3 does not match nvertices sum 4."},
    {"short_nargs", "SubdivisionMesh: nargs length 1 is short of the 2 its counts ask for."},
    {"short_intargs", "SubdivisionMesh: intargs length 1 is short of the 2 its counts ask for."},
    {"short_floatargs", "SubdivisionMesh: floatargs length 0 is short of the 1 its counts ask for."},
    {"short_p", "Parameter \"P\": declared length 15, supplied length 12"},
    {"short_st", "Parameter \"facevarying float[2] st\": declared length 16, supplied length 8"},
}};

// Two scenes that draw one picture.
struct Twins {
  char const* one;
  char const* other;
};

constexpr auto kTwins = std::array<Twins, 4>{{
    {"lit", "plain"},
    {"faces", "cut"},
    {"corner", "point"},
    {"parts", "whole"},
}};

std::size_t occurrences(std::string const& text, std::string_view part) {
  auto count = std::size_t{0};
  for (auto at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size())) {
    ++count;
  }
  return count;
}

std::size_t coveredPixels(std::string const& path) {
  auto const image = readGmanTIFF(path);
  auto covered = std::size_t{0};
  for (auto const pixel : image.raster) {
    covered += TIFFGetA(pixel) != 0 ? 1 : 0;
  }
  return covered;
}

// The covered pixels in which green stands out, as only a panel's background does.
std::size_t greenPixels(std::string const& path) {
  auto const image = readGmanTIFF(path);
  auto green = std::size_t{0};
  for (auto const pixel : image.raster) {
    auto const level = static_cast<int>(TIFFGetG(pixel));
    auto const excess = level - static_cast<int>(std::max(TIFFGetR(pixel), TIFFGetB(pixel)));
    green += TIFFGetA(pixel) != 0 && excess > kGreenExcess ? 1 : 0;
  }
  return green;
}

class Renderer {
public:
  Renderer(std::string gman, std::string ribDir, std::string name)
      : gman(std::move(gman)), ribDir(std::move(ribDir)), name(std::move(name)) {}

  GMANRunResult run(std::string const& rib) const { return runGman(gman, {"-r", name, rib}); }

  bool isPathTracer() const { return name == "gmanpathtracer"; }

  std::string scene(std::string const& stem) const { return ribDir + "/" + std::string(kScene) + stem + ".rib"; }

  std::string malformed(std::string const& stem) const {
    return ribDir + "/malformed/" + std::string(kScene) + stem + ".rib";
  }

  // Renders a scene and returns the picture's name.
  std::string picture(std::string const& stem) const {
    auto const image = std::string(kScene) + stem + ".tif";
    std::remove(image.c_str());
    auto const result = run(scene(stem));
    check(result.exitStatus == 0, name + ": " + stem + " renders");
    check(coveredPixels(image) > 0, name + ": " + stem + " draws");
    return image;
  }

private:
  std::string gman;
  std::string ribDir;
  std::string name;
};

void checkPatch(Renderer const& renderer) {
  auto const cage = renderer.picture("cage");
  auto const patch = renderer.picture("patch");
  auto const maxFraction = renderer.isPathTracer() ? kPathTracedPatchMaxFraction : kPatchMaxFraction;
  checkGoldenImage(cage, patch, kChannelTolerance, maxFraction, "subdivisionmesh_cage_diff.tif");
}

void checkCube(Renderer const& renderer) {
  auto const cube = renderer.picture("cube");
  auto const polygons = renderer.picture("polygons");
  checkGoldenImage(cube, polygons, kChannelTolerance, kCubeMaxFraction, "subdivisionmesh_cube_diff.tif");
}

void checkSeam(Renderer const& renderer) {
  auto const seam = renderer.picture("seam");
  check(greenPixels(seam) == 0, "seam: no pixel shows the background between the panels");
}

void checkTwins(Renderer const& renderer) {
  for (auto const& [one, other] : kTwins) {
    auto const picture = renderer.picture(one);
    auto const twin = renderer.picture(other);
    auto const difference = std::string(kScene) + one + "_diff.tif";
    checkGoldenImage(picture, twin, kChannelTolerance, kSameMaxFraction, difference);
  }
}

void checkWarnings(Renderer const& renderer) {
  auto const result = renderer.run(renderer.scene("warnings"));
  check(result.exitStatus == 0, "warnings: exit 0");
  for (auto const& [text, count] : kWarnings) {
    check(occurrences(result.output, text) == count, std::string("warnings: ") + text);
  }
}

void checkLamp(Renderer const& renderer) {
  auto const result = renderer.run(renderer.scene("lamp"));
  check(result.exitStatus == 0, "lamp: exit 0");
  check(occurrences(result.output, kLampMessage) == 1, "lamp: the lit lamp is told of");
  check(occurrences(result.output, kLampStart) == 1, "lamp: the light turned off is not");
}

void checkStops(Renderer const& renderer) {
  for (auto const& [scene, message] : kStops) {
    auto const result = renderer.run(renderer.malformed(scene));
    check(result.exitStatus == 1 && occurrences(result.output, message) == 1, std::string("stop: ") + message);
  }
}

void checkExample(Renderer const& renderer) {
  std::remove("subdivisionmesh_rispec.tif");
  auto const result = renderer.run(renderer.scene("rispec"));
  check(result.exitStatus == 0 && coveredPixels("subdivisionmesh_rispec.tif") > 0, "the RISpec's example draws");
  check(occurrences(result.output, "SubdivisionMesh") == 0 && occurrences(result.output, "Parameter") == 0,
        "the RISpec's example draws without a warning");
}

// Each sample prints what its empty scene prints: no message about the scene.
void checkSamples(Renderer const& renderer, std::string const& directory) {
  for (auto const& [name, emptyScene] : kSamples) {
    auto const sample = std::string(name);
    auto const small = sample + "_small.rib";
    std::ofstream(small) << emptyScene;
    auto const empty = renderer.run(small);
    auto const picture = sample + ".tif";
    std::remove(picture.c_str());
    check(writeSmallRibCopy(directory + "/" + sample + ".rib", small), sample + ": copies at the small size");
    auto const result = renderer.run(small);
    check(result.exitStatus == 0 && coveredPixels(picture) > 0, sample + ": draws");
    check(result.output == empty.output, sample + ": draws without a message");
  }
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 5) {
    std::fprintf(stderr, "usage: %s <gman-binary> <rib-dir> <samples-dir> <renderer>\n", argv[0]);
    return 2;
  }
  auto const renderer = Renderer(argv[1], argv[2], argv[4]);
  checkPatch(renderer);
  checkCube(renderer);
  checkSeam(renderer);
  checkTwins(renderer);
  checkWarnings(renderer);
  checkLamp(renderer);
  checkStops(renderer);
  checkExample(renderer);
  checkSamples(renderer, argv[3]);
  return checkSummary("SubdivisionMesh draws from a RIB");
}
