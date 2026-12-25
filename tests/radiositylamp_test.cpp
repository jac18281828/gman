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
 * tests/rib/radiositylamp.rib is a closed box lit by one disk lamp. The ray
 * tracer with the radiosity pass must read the mean of each of four blocks of
 * the box, red, green and blue, within 6% of the path tracer's: the lamp's
 * direct light from the ray tracer and its bounce from the pass together make
 * the light the path tracer finds.
 */

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include <tiffio.h>

#include "check.h"
#include "gmanreal.h"
#include "rungman.h"

namespace {

constexpr auto kFullScale = gman::WideReal{65535};
constexpr auto kTolerance = gman::WideReal{0.06};
constexpr auto kChannels = std::size_t{4};

struct Block {
  char const* name;
  std::uint32_t x;
  std::uint32_t y;
  std::uint32_t width;
  std::uint32_t height;
};

constexpr Block kBlocks[] = {
    {"back wall", 9, 9, 6, 6}, {"floor", 9, 21, 6, 2}, {"ceiling", 9, 1, 6, 1}, {"left wall", 1, 9, 3, 6}};

constexpr char const* kChannelNames[] = {"red", "green", "blue"};

constexpr char const* kImage = "radiositylamp.tif";
constexpr char const* kPassOption = "Option \"render\" \"string indirect\" [\"radiosity\"]\n";

// A 16-bit RGBA image, its samples row by row.
struct Picture {
  bool ok = false;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::vector<std::uint16_t> samples;
};

Picture readPicture(std::string const& path) {
  auto picture = Picture();
  auto* const tif = TIFFOpen(path.c_str(), "r");
  if (tif == nullptr) {
    return picture;
  }
  auto channels = std::uint16_t{0};
  auto bits = std::uint16_t{0};
  TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &picture.width);
  TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &picture.height);
  TIFFGetField(tif, TIFFTAG_SAMPLESPERPIXEL, &channels);
  TIFFGetField(tif, TIFFTAG_BITSPERSAMPLE, &bits);
  const auto rowSamples = std::size_t{picture.width} * kChannels;
  picture.ok = channels == kChannels && bits == 16 &&
               static_cast<std::size_t>(TIFFScanlineSize(tif)) == rowSamples * sizeof(std::uint16_t);
  picture.samples.resize(rowSamples * picture.height);
  for (auto y = std::uint32_t{0}; picture.ok && y < picture.height; ++y) {
    picture.ok = TIFFReadScanline(tif, picture.samples.data() + y * rowSamples, y) >= 0;
  }
  TIFFClose(tif);
  return picture;
}

std::array<gman::WideReal, 3> blockMean(Picture const& picture, Block const& block) {
  auto sum = std::array<gman::WideReal, 3>{};
  for (auto y = block.y; y < block.y + block.height; ++y) {
    for (auto x = block.x; x < block.x + block.width; ++x) {
      for (auto c = std::size_t{0}; c < sum.size(); ++c) {
        sum[c] += picture.samples[(std::size_t{y} * picture.width + x) * kChannels + c];
      }
    }
  }
  for (auto& channel : sum) {
    channel /= kFullScale * block.width * block.height;
  }
  return sum;
}

bool replaceOnce(std::string& text, std::string const& from, std::string const& to) {
  const auto at = text.find(from);
  if (at == std::string::npos) {
    return false;
  }
  text.replace(at, from.size(), to);
  return true;
}

// The committed scene with the counts the comparison needs, and with the pass
// named only when radiosity is true.
bool writeScene(std::string const& source, std::string const& destination, bool radiosity) {
  auto in = std::ifstream(source, std::ios::binary);
  auto text = std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  auto edits = std::vector<std::pair<std::string, std::string>>{
      {"PixelSamples 1 1", "PixelSamples 2 2"},
      {"\"integer lightsamples\" [4]", "\"integer lightsamples\" [16]"},
      {"\"integer samples\" [4]", "\"integer samples\" [64]"},
      {"\"float elementsize\" [2.8]", "\"float elementsize\" [1.4]"}};
  if (!radiosity) {
    edits.emplace_back(kPassOption, "");
  }
  auto complete = true;
  for (auto const& [from, to] : edits) {
    complete = replaceOnce(text, from, to) && complete;
  }
  std::ofstream(destination, std::ios::binary) << text;
  return complete;
}

Picture render(std::string const& gman, std::string const& renderer, std::string const& scene) {
  std::remove(kImage);
  const auto run = runGman(gman, {"-r", renderer, "--bit-depth", "16", scene});
  check(run.exitStatus == 0, renderer + " renders " + scene + " (exit " + std::to_string(run.exitStatus) + ")");
  check(run.output.find("Radiosity:") == std::string::npos, renderer + " logs no radiosity warning");
  auto picture = readPicture(kImage);
  check(picture.ok, std::string(kImage) + " reads back as 16-bit RGBA");
  return picture;
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib-dir>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto source = std::string(argv[2]) + "/radiositylamp.rib";

  check(writeScene(source, "radiositylamp_pass.rib", true), "the radiosity copy of the scene is written");
  check(writeScene(source, "radiositylamp_path.rib", false), "the path traced copy of the scene is written");

  const auto passed = render(gman, "gmanraytracer", "radiositylamp_pass.rib");
  const auto traced = render(gman, "gmanpathtracer", "radiositylamp_path.rib");
  if (!passed.ok || !traced.ok || passed.width != traced.width || passed.height != traced.height) {
    return checkSummary("");
  }

  for (auto const& block : kBlocks) {
    const auto got = blockMean(passed, block);
    const auto want = blockMean(traced, block);
    for (auto c = std::size_t{0}; c < got.size(); ++c) {
      const auto label = std::format("{} {}", block.name, kChannelNames[c]);
      std::printf("%s: radiosity %.4f, path traced %.4f\n", label.c_str(), got[c], want[c]);
      check(std::fabs(got[c] - want[c]) <= kTolerance * want[c],
            label + " reads within 6% of the path tracer under radiosity");
    }
  }

  return checkSummary("The radiosity pass bounces a lamp's light as the path tracer does");
}
