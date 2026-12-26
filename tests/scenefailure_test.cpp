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
 * A scene file that ends inside its world block, or makes a texture gman cannot
 * write, exits EXIT_FAILURE and prints one error naming the file and line, even
 * under -q. An archive may open a world block that the file reading it closes,
 * and a frame block may stay open once its picture is written.
 */

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

#include "check.h"
#include "rungman.h"

namespace {

constexpr auto kTimeoutSeconds = 20;
constexpr auto kPicture = "picture.tif";
constexpr auto kOptions = std::string_view{"Display \"picture.tif\" \"file\" \"rgb\"\n"
                                           "Format 16 12 1\n"
                                           "Projection \"perspective\"\n"
                                           "Translate 0 0 5\n"};
constexpr auto kBall = std::string_view{"Sphere 1 -1 1 360\n"};
constexpr auto kUnclosedWorld = std::string_view{"ERROR: RIE_NESTING -- "};

std::size_t countOf(std::string const& text, std::string_view word) {
  auto count = std::size_t{0};
  for (auto at = text.find(word); at != std::string::npos; at = text.find(word, at + word.size())) {
    ++count;
  }
  return count;
}

void writeRib(std::string const& name, std::string const& contents) { std::ofstream(name) << contents; }

std::string withOptions(std::string const& requests) { return std::string(kOptions) + requests; }

GMANRunResult renderQuietly(std::string const& gman, std::string const& rib) {
  std::filesystem::remove(kPicture);
  auto options = GMANRunOptions{};
  options.timeoutSeconds = kTimeoutSeconds;
  return runGman(gman, {"-q", rib}, options);
}

void checkRenders(std::string const& gman, std::string const& rib) {
  const auto result = renderQuietly(gman, rib);
  check(result.exitStatus == EXIT_SUCCESS, rib + ": exits EXIT_SUCCESS");
  check(countOf(result.output, "ERROR:") == 0, rib + ": prints no error");
  check(std::filesystem::exists(kPicture), rib + ": writes its picture");
}

void checkFails(std::string const& gman, std::string const& rib, std::string const& error) {
  const auto result = renderQuietly(gman, rib);
  check(result.exitStatus == EXIT_FAILURE, rib + ": exits EXIT_FAILURE");
  check(countOf(result.output, "ERROR:") == 1, rib + ": prints one error");
  check(countOf(result.output, error) == 1, rib + ": prints " + error);
}

void checkWorldBlocks(std::string const& gman) {
  const auto ball = std::string(kBall);
  writeRib("opensworld.rib", "WorldBegin\n");
  writeRib("closed.rib", withOptions("WorldBegin\n" + ball + "WorldEnd\n"));
  writeRib("closedoverarchive.rib", withOptions("ReadArchive \"opensworld.rib\"\n" + ball + "WorldEnd\n"));
  writeRib("openframe.rib", withOptions("FrameBegin 1\nWorldBegin\n" + ball + "WorldEnd\n"));
  writeRib("cutshort.rib", withOptions("WorldBegin\nAttributeBegin\n" + ball));
  writeRib("openarchive.rib", withOptions("ReadArchive \"opensworld.rib\"\n" + ball));

  checkRenders(gman, "closed.rib");
  checkRenders(gman, "closedoverarchive.rib");
  checkRenders(gman, "openframe.rib");
  checkFails(gman, "cutshort.rib", "cutshort.rib:5: " + std::string(kUnclosedWorld) + "cutshort.rib");
  check(!std::filesystem::exists(kPicture), "cutshort.rib: writes no picture");
  checkFails(gman, "openarchive.rib", "opensworld.rib:1: " + std::string(kUnclosedWorld) + "openarchive.rib");
}

void checkUnwritableTextures(std::string const& gman) {
  checkRenders(gman, "closed.rib");
  std::filesystem::copy_file(kPicture, "source.tif", std::filesystem::copy_options::overwrite_existing);
  writeRib("texture.rib", "MakeTexture \"source.tif\" \"nosuchdirectory/made.tex\" \"clamp\" \"clamp\" \"box\" 1 1\n");
  writeRib("environment.rib", "MakeLatLongEnvironment \"source.tif\" \"nosuchdirectory/made.env\" \"box\" 1 1\n");

  checkFails(gman, "texture.rib",
             "texture.rib:1: ERROR: RIE_SYSTEM -- MakeTexture could not write \"nosuchdirectory/made.tex\"");
  checkFails(
      gman, "environment.rib",
      "environment.rib:1: ERROR: RIE_SYSTEM -- MakeLatLongEnvironment could not write \"nosuchdirectory/made.env\"");
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc != 2) {
    std::fprintf(stderr, "usage: %s <gman-binary>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  checkWorldBlocks(gman);
  checkUnwritableTextures(gman);
  return checkSummary("a scene file that fails says so and exits EXIT_FAILURE");
}
