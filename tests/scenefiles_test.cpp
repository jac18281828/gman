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
 * Each file of one gman command renders the picture it renders alone, pixel for
 * pixel, whatever the file before it set, declared, read or left open and
 * however it ended. The command line's --bit-depth, --progress and --radiosity
 * hold for every file.
 */

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "check.h"
#include "rungman.h"

namespace {

using Flags = std::vector<std::string>;

constexpr auto kTimeoutSeconds = 20;
constexpr auto kSeedRib = "seed.rib";
constexpr auto kFirstRib = "first.rib";
constexpr auto kSecondRib = "second.rib";
constexpr auto kFirstPicture = "first.pnm";
constexpr auto kSecondPicture = "second.pnm";
constexpr auto kSixteenBitMaximum = std::string_view{"65535"};
constexpr auto kHeaderBytes = std::size_t{20};
constexpr auto kFinished = std::string_view{"gmanzbuffer: 100%"};

constexpr auto kStepBack = std::string_view{"Translate 0 0 5\n"};
constexpr auto kBall = std::string_view{"Sphere 1 -1 1 360\n"};
constexpr auto kWall = std::string_view{"Sphere 3 -3 3 360\n"};
constexpr auto kFloor = std::string_view{"Polygon \"P\" [-3 -1 -3  3 -1 -3  3 -1 3  -3 -1 3]\n"};
constexpr auto kLamp = std::string_view{"LightSource \"pointlight\" 2 \"intensity\" [8] \"from\" [2 3 -2]\n"};
constexpr auto kAmbient = std::string_view{"LightSource \"ambientlight\" 1\n"};

struct Scenes {
  std::optional<std::string> seed;
  std::string first;
  std::string second;
};

struct Renders {
  std::optional<std::string> alone;
  std::optional<std::string> after;
  GMANRunResult pair;
};

std::string scene(std::string_view display, std::string_view options, std::string_view world) {
  return std::format("Display \"{}\" \"file\" \"rgb\"\nFormat 40 30 1\nProjection \"perspective\" \"fov\" [40]\n"
                     "{}WorldBegin\n{}{}WorldEnd\n",
                     display, options, kAmbient, world);
}

std::string secondScene(std::string_view options, std::string_view world) {
  return scene(kSecondPicture, options, world);
}

std::string plainSecondScene() { return secondScene(kStepBack, kBall); }

std::string sceneLeavingNoCamera(std::string_view display, std::string_view world) {
  return scene(display, "", std::format("{}{}", kStepBack, world));
}

std::optional<std::string> contentsOf(std::filesystem::path const& path) {
  auto in = std::ifstream(path, std::ios::binary);
  if (!in) {
    return std::nullopt;
  }
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void writeScenes(std::filesystem::path const& directory, Scenes const& scenes) {
  std::filesystem::remove_all(directory);
  std::filesystem::create_directories(directory);
  if (scenes.seed) {
    std::ofstream(directory / kSeedRib) << *scenes.seed;
  }
  std::ofstream(directory / kFirstRib) << scenes.first;
  std::ofstream(directory / kSecondRib) << scenes.second;
}

GMANRunResult render(std::string const& gman, std::filesystem::path const& directory, Flags const& flags,
                     Flags const& ribs) {
  auto arguments = flags;
  arguments.insert(arguments.end(), ribs.begin(), ribs.end());
  auto options = GMANRunOptions{};
  options.timeoutSeconds = kTimeoutSeconds;
  options.workingDirectory = directory.string();
  return runGman(gman, arguments, options);
}

void renderSeed(std::string const& gman, std::filesystem::path const& directory, Scenes const& scenes,
                std::string const& label) {
  if (!scenes.seed) {
    return;
  }
  check(render(gman, directory, {}, {kSeedRib}).exitStatus == EXIT_SUCCESS, label + "the seed file renders");
}

Renders renderBothWays(std::string const& gman, std::string const& label, std::string_view name, Scenes const& scenes,
                       Flags const& flags = {}) {
  const auto alone = std::filesystem::current_path() / name / "alone";
  const auto after = std::filesystem::current_path() / name / "after";
  writeScenes(alone, scenes);
  writeScenes(after, scenes);

  renderSeed(gman, alone, scenes, label);
  render(gman, alone, flags, {kFirstRib});
  const auto single = render(gman, alone, flags, {kSecondRib});
  check(single.exitStatus == EXIT_SUCCESS, label + "the second file renders alone");

  renderSeed(gman, after, scenes, label);
  const auto pair = render(gman, after, flags, {kFirstRib, kSecondRib});
  return {contentsOf(alone / kSecondPicture), contentsOf(after / kSecondPicture), pair};
}

void checkSamePicture(std::string const& label, Renders const& renders) {
  check(!renders.pair.crashed && !renders.pair.timedOut, label + "gman does not crash or hang");
  check(renders.alone && renders.after && *renders.alone == *renders.after,
        label + "the second picture is the one the file renders alone");
  check(renders.alone && renders.alone->find_first_not_of('\0', kHeaderBytes) != std::string::npos,
        label + "the picture rendered alone is not blank");
}

void checkSucceeds(std::string const& label, Renders const& renders) {
  check(renders.pair.exitStatus == EXIT_SUCCESS, label + "gman exits EXIT_SUCCESS");
  checkSamePicture(label, renders);
}

void checkCameraOptionsAttributes(std::string const& gman) {
  const auto label = std::string{"after a camera, options and attributes: "};
  const auto first = scene(kFirstPicture, "PixelSamples 1 1\nTranslate 0.4 0 5\nColor [1 0 0]\n", kBall);
  checkSucceeds(label, renderBothWays(gman, label, "camera", {std::nullopt, first, plainSecondScene()}));
}

void checkDeclaration(std::string const& gman) {
  const auto label = std::string{"after a declaration: "};
  const auto first = "Declare \"Kd\" \"uniform color\"\n" + sceneLeavingNoCamera(kFirstPicture, kBall);
  const auto second = secondScene(kStepBack, std::format("Surface \"matte\" \"Kd\" [0.8]\n{}", kBall));
  checkSucceeds(label, renderBothWays(gman, label, "declaration", {std::nullopt, first, second}));
}

void checkTexture(std::string const& gman) {
  const auto label = std::string{"after a texture rendered over: "};
  const auto surface = std::string{"Surface \"paintedplastic\" \"texturename\" [\"map.tif\"]\n"};
  const auto seed = sceneLeavingNoCamera("map.tif", std::format("Color [1 0 0]\n{}", kWall));
  const auto first =
      sceneLeavingNoCamera("map.tif", std::format("AttributeBegin\n{}AttributeEnd\nColor [0 1 0]\n{}", surface, kWall));
  const auto second = secondScene(surface + std::string{kStepBack}, kBall);
  checkSucceeds(label, renderBothWays(gman, label, "texture", {seed, first, second}));
}

void checkFailedFile(std::string const& gman) {
  const auto label = std::string{"after a file that fails in its world block: "};
  const auto first = sceneLeavingNoCamera(kFirstPicture, std::format("Surface \"nosuchsurface\"\n{}", kBall));
  const auto renders = renderBothWays(gman, label, "failed", {std::nullopt, first, plainSecondScene()});
  check(renders.pair.output.find("nosuchsurface") != std::string::npos, label + "the first file fails on its surface");
  check(renders.pair.exitStatus == EXIT_FAILURE, label + "gman exits EXIT_FAILURE");
  checkSamePicture(label, renders);
}

void checkOpenBlocks(std::string const& gman) {
  const auto label = std::string{"after open blocks: "};
  const auto first = std::string{"AttributeBegin\nColor [1 0 0]\nTransformBegin\nTranslate 0.4 0 0\n"
                                 "MotionBegin [0 1]\nTranslate 0 0.4 0\n"};
  checkSucceeds(label, renderBothWays(gman, label, "open", {std::nullopt, first, plainSecondScene()}));
}

std::size_t occurrences(std::string_view text, std::string_view part) {
  auto count = std::size_t{0};
  for (auto at = text.find(part); at != std::string_view::npos; at = text.find(part, at + part.size())) {
    ++count;
  }
  return count;
}

void checkCommandLine(std::string const& gman) {
  const auto label = std::string{"--bit-depth 16 --progress: "};
  const auto first = sceneLeavingNoCamera(kFirstPicture, kBall);
  const auto renders = renderBothWays(gman, label, "flags", {std::nullopt, first, plainSecondScene()},
                                      {"-d", "--bit-depth", "16", "--progress"});
  checkSucceeds(label, renders);
  check(renders.after && renders.after->substr(0, kHeaderBytes).find(kSixteenBitMaximum) != std::string::npos,
        label + "the second picture holds 16-bit samples");
  check(occurrences(renders.pair.output, kFinished) == 2, label + "each file logs its progress");
}

void checkRadiosity(std::string const& gman) {
  const auto label = std::string{"--radiosity: "};
  const auto first = sceneLeavingNoCamera(kFirstPicture, kBall);
  const auto lit = std::format("{}Color [1 0.2 0.2]\n{}Color [1 1 1]\n{}", kLamp, kFloor, kBall);
  const auto scenes = Scenes{std::nullopt, first, secondScene(kStepBack, lit)};
  const auto bounced = renderBothWays(gman, label, "radiosity", scenes, {"--radiosity"});
  checkSucceeds(label, bounced);
  const auto direct = renderBothWays(gman, label, "direct", scenes, {"-r", "gmanraytracer"});
  check(bounced.alone != direct.alone, label + "bounce light changes the second picture");
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <gman-binary>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string{argv[1]};

  checkCameraOptionsAttributes(gman);
  checkDeclaration(gman);
  checkTexture(gman);
  checkFailedFile(gman);
  checkOpenBlocks(gman);
  checkCommandLine(gman);
  checkRadiosity(gman);

  return checkSummary("scenefiles holds");
}
