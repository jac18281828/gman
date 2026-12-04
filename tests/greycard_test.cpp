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
 * samples/greycard/greycard_<card>.rib puts three matte patches, 4%, 18% and
 * 90% grey, in an empty scene facing the camera. Each patch's linear value is
 * Cs * (Ka * ambient + Kd * (sun + point * cos(theta) / d^2)), and Exposure 1
 * 2.2 turns it into round(255 * v^(1/2.2)). The named renderer, through the
 * gman binary, must read the mean of a box of at most 21 x 21 pixels at each
 * patch's centre within one 8-bit level of that value in every channel. With
 * a third argument of "radiosity" the card renders through a frame file that
 * names the radiosity pass, which must print no warning.
 */

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <numbers>
#include <string>

#include "check.h"
#include "goldenimage.h"
#include "ri.h"
#include "rungman.h"

namespace {

struct Card {
  char const* name;
  RtFloat ambient;
  RtFloat sun;
  RtFloat point;
  RtFloat ka;
};

struct Patch {
  char const* name;
  RtFloat x;
  RtFloat reflectance;
};

constexpr Card kCards[] = {
    {"sun", 0, 1, 0, 1},          {"point", 0, 0, 9, 1},       {"ambient", 1, 0, 0, 1}, {"sun_ambient", 0.5, 0.5, 0, 1},
    {"ambient_ka", 1, 0, 0, 0.5}, {"ambient_box", 1, 0, 0, 1},
};

constexpr Patch kPatches[] = {{"black", -1.1, 0.04}, {"grey", 0, 0.18}, {"white", 1.1, 0.9}};

constexpr std::uint32_t kWidth = 600;
constexpr std::uint32_t kHeight = 300;
constexpr RtFloat kFovDegrees = 40;
constexpr RtFloat kCameraDistance = 5;
constexpr RtFloat kPointDepth = 3;
constexpr RtFloat kSunCosine = 1;
constexpr RtFloat kGamma = 2.2;
constexpr RtFloat kLevels = 255;
constexpr RtFloat kTolerance = 1;
constexpr std::uint32_t kBoxHalfWidth = 10;
constexpr char const* kChannels[] = {"r", "g", "b"};
constexpr char const* kFrame = "greycard_frame.rib";
constexpr char const* kRadiosityOption = "Option \"render\" \"string indirect\" [\"radiosity\"]\n";

bool printsNoRadiosityWarning(std::string const& output) {
  return output.find("Indirect-light pass \"radiosity\"") == std::string::npos &&
         output.find("Radiosity:") == std::string::npos;
}

bool writeRadiosityFrame(std::string const& card) {
  std::ofstream out(kFrame);
  out << kRadiosityOption << "ReadArchive \"" << card << "\"\n";
  return static_cast<bool>(out);
}

RtFloat linearValue(Card const& card, Patch const& patch) {
  const auto distance = std::hypot(patch.x, kPointDepth);
  const auto pointCosine = kPointDepth / distance;
  const auto point = card.point * pointCosine / (distance * distance);
  const auto sun = card.sun * kSunCosine;
  return patch.reflectance * (card.ka * card.ambient + sun + point);
}

RtFloat expectedLevel(RtFloat linear) { return std::round(kLevels * std::pow(linear, 1 / kGamma)); }

std::uint32_t patchColumn(RtFloat x) {
  const auto halfFov = kFovDegrees / 2 * std::numbers::pi_v<RtFloat> / 180;
  const auto pixelsPerUnit = (kHeight / 2) / (kCameraDistance * std::tan(halfFov));
  return (std::uint32_t)std::lround(kWidth / 2 + x * pixelsPerUnit);
}

struct Reading {
  RtFloat channel[3];
};

Reading meanAround(GmanImage const& image, std::uint32_t cx, std::uint32_t cy) {
  Reading sum = {{0, 0, 0}};
  auto count = 0;
  for (auto y = cy - kBoxHalfWidth; y <= cy + kBoxHalfWidth; ++y) {
    for (auto x = cx - kBoxHalfWidth; x <= cx + kBoxHalfWidth; ++x) {
      const auto pixel = image.at(x, y);
      sum.channel[0] += TIFFGetR(pixel);
      sum.channel[1] += TIFFGetG(pixel);
      sum.channel[2] += TIFFGetB(pixel);
      ++count;
    }
  }
  for (auto& channel : sum.channel) {
    channel /= count;
  }
  return sum;
}

Card const* findCard(std::string const& name) {
  const auto at =
      std::find_if(std::begin(kCards), std::end(kCards), [&](Card const& card) { return name == card.name; });
  return at == std::end(kCards) ? nullptr : at;
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 6) {
    std::fprintf(stderr, "usage: %s <gman-binary> <renderer> <radiosity|none> <samples/greycard dir> <card>\n",
                 argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto renderer = std::string(argv[2]);
  const auto radiosity = std::string(argv[3]) == "radiosity";
  const auto cardRib = std::string(argv[4]) + "/greycard_" + argv[5] + ".rib";
  const auto image = std::string("greycard_") + argv[5] + ".tif";

  const auto* card = findCard(argv[5]);
  if (card == nullptr) {
    std::fprintf(stderr, "unknown card %s\n", argv[5]);
    return 2;
  }

  std::remove(image.c_str());
  auto rib = cardRib;
  if (radiosity) {
    check(writeRadiosityFrame(cardRib), "the radiosity frame file is written");
    rib = kFrame;
  }

  const auto run = runGman(gman, {"-r", renderer, rib});
  check(run.exitStatus == 0, renderer + " renders " + cardRib + " (exit " + std::to_string(run.exitStatus) + ")");
  if (radiosity) {
    check(printsNoRadiosityWarning(run.output), "gman prints no radiosity warning");
  }

  const auto picture = readGmanTIFF(image);
  check(picture.ok && picture.width == kWidth && picture.height == kHeight, image + " reads back at 600 x 300");
  if (!picture.ok || picture.width != kWidth || picture.height != kHeight) {
    return checkSummary("");
  }

  for (auto const& patch : kPatches) {
    const auto target = expectedLevel(linearValue(*card, patch));
    const auto reading = meanAround(picture, patchColumn(patch.x), kHeight / 2);
    for (auto c = 0; c < 3; ++c) {
      const auto difference = reading.channel[c] - target;
      std::printf("%s %s %s: target %.0f, reading %.2f, difference %+.2f\n", argv[5], patch.name, kChannels[c], target,
                  reading.channel[c], difference);
      check(std::abs(difference) <= kTolerance,
            renderer + " " + argv[5] + " " + patch.name + " " + kChannels[c] + " within one level of the target");
    }
  }

  return checkSummary(
      ("every patch of the " + std::string(argv[5]) + " card reads its closed-form value under " + renderer).c_str());
}
