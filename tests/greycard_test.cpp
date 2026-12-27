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
 * samples/greycard/greycard_<card>.rib puts three matte patches in an empty
 * scene facing the camera, 4%, 18% and 90% grey, or 0%, 18% and 100% on the
 * range card. Each patch's linear value is
 * Cs * (Ka * ambient + Kd * (sun + point * cos(theta) / d^2 + L * F)), L the
 * intensity of an area emitter and F its form factor to the patch, a closed
 * form for a disk, a sphere or a rectangle parallel to the card, and 1 for a
 * sphere around the camera and the card that emits inward. Exposure 1 2.2
 * turns the value into round(255 * v^(1/2.2)). The named renderer, through the
 * gman binary, must read the mean of a 5 x 5 pixel box at each patch's centre
 * within one 8-bit level of that value in every channel. The value is taken
 * where the box's centre pixel lies, half a pixel right of and below the
 * patch's centre. The z-buffer renders no area light, so it reads no area
 * card. With a third argument of "radiosity" the card renders through a frame
 * file that names the radiosity pass, which must print no warning, except on a
 * card lit by ambient light alone, where it prints once that direct light
 * misses every diffuse surface.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <fstream>
#include <iterator>
#include <numbers>
#include <string>
#include <string_view>

#include "check.h"
#include "gmanmath.h"
#include "gmanreal.h"
#include "goldenimage.h"
#include "ri.h"
#include "rungman.h"

namespace {

enum class Shape { none, disk, sphere, rectangle, enclosure };

struct Emitter {
  Shape shape;
  double intensity;
  double centreX;
  double centreY;
  double distance;
  double radius;
  double halfWidth;
  double halfHeight;
};

using Reflectances = std::array<double, 3>;

struct Card {
  char const* name;
  double ambient;
  double sun;
  double point;
  double ka;
  double kd;
  Reflectances reflectance;
  Emitter area;
};

struct Patch {
  char const* name;
  RtFloat x;
};

constexpr Reflectances kStandard = {0.04, 0.18, 0.9};
constexpr Reflectances kFullRange = {0, 0.18, 1};
constexpr Emitter kNoEmitter = {};

constexpr Emitter disk(double intensity, double centreY, double distance, double radius) {
  return {Shape::disk, intensity, 0, centreY, distance, radius, 0, 0};
}

constexpr Emitter sphere(double intensity, double centreY, double distance, double radius) {
  return {Shape::sphere, intensity, 0, centreY, distance, radius, 0, 0};
}

constexpr Emitter enclosure(double intensity) { return {Shape::enclosure, intensity, 0, 0, 0, 0, 0, 0}; }

constexpr Emitter rectangle(double intensity, double centreY, double distance, double halfWidth, double halfHeight) {
  return {Shape::rectangle, intensity, 0, centreY, distance, 0, halfWidth, halfHeight};
}

constexpr Card kCards[] = {
    {"sun", 0, 1, 0, 1, 1, kStandard, kNoEmitter},
    {"point", 0, 0, 9, 1, 1, kStandard, kNoEmitter},
    {"ambient", 1, 0, 0, 1, 1, kStandard, kNoEmitter},
    {"sun_ambient", 0.5, 0.5, 0, 1, 1, kStandard, kNoEmitter},
    {"ambient_ka", 1, 0, 0, 0.5, 1, kStandard, kNoEmitter},
    {"ambient_box", 1, 0, 0, 1, 1, kStandard, kNoEmitter},
    {"range", 0, 1, 0, 1, 1, kFullRange, kNoEmitter},
    {"disk_near", 0, 0, 0, 1, 1, kStandard, disk(64, 2, 2, 0.5)},
    {"disk_far", 0, 0, 0, 1, 1, kStandard, disk(2602, 0, 5.1, 0.1)},
    {"sphere_near", 0, 0, 0, 1, 1, kStandard, sphere(46, 2, 2, 0.5)},
    {"sphere_far", 0, 0, 0, 1, 1, kStandard, sphere(2704, 0, 5.2, 0.1)},
    {"polygon_near", 0, 0, 0, 1, 1, kStandard, rectangle(50, 2, 2, 0.5, 0.5)},
    {"polygon_far", 0, 0, 0, 1, 1, kStandard, rectangle(2044, 0, 5.1, 0.1, 0.1)},
    {"enclosure", 0, 0, 0, 1, 1, kStandard, enclosure(1)},
};

constexpr Patch kPatches[] = {{"black", -1.1}, {"grey", 0}, {"white", 1.1}};

constexpr std::uint32_t kWidth = 200;
constexpr std::uint32_t kHeight = 100;
constexpr RtFloat kFovDegrees = 40;
constexpr RtFloat kCameraDistance = 5;
constexpr RtFloat kPointDepth = 3;
constexpr RtFloat kSunCosine = 1;
constexpr RtFloat kGamma = 2.2;
constexpr RtFloat kLevels = 255;
constexpr RtFloat kTolerance = 1;
constexpr RtFloat kHalfPixel = 0.5;
constexpr std::uint32_t kReadRow = kHeight / 2;
constexpr std::uint32_t kBoxHalfWidth = 2;
constexpr char const* kChannels[] = {"r", "g", "b"};
constexpr char const* kFrame = "greycard_frame.rib";
constexpr char const* kRadiosityOption = "Option \"render\" \"string indirect\" [\"radiosity\"]\n";

constexpr char const* kNoLightWarning =
    "Radiosity: direct light misses every diffuse surface, so this frame matches a plain ray trace.";

bool printsNoRadiosityWarning(std::string const& output) {
  return output.find("Indirect-light pass \"radiosity\"") == std::string::npos &&
         output.find("Radiosity:") == std::string::npos;
}

// The no-light warning stands once in output, and no other radiosity warning does.
bool printsNoLightWarningAlone(std::string output) {
  const auto at = output.find(kNoLightWarning);
  if (at == std::string::npos) {
    return false;
  }
  output.erase(at, std::string_view(kNoLightWarning).size());
  return printsNoRadiosityWarning(output);
}

bool litByAmbientAlone(Card const& card) { return card.sun == 0 && card.point == 0 && card.area.shape == Shape::none; }

bool writeRadiosityFrame(std::string const& card) {
  auto out = std::ofstream(kFrame);
  out << kRadiosityOption << "ReadArchive \"" << card << "\"\n";
  return static_cast<bool>(out);
}

struct Point {
  gman::WideReal x;
  gman::WideReal y;
};

gman::WideReal square(gman::WideReal value) { return value * value; }

gman::WideReal pixelsPerUnit() {
  const auto halfFov = GMANRadians(kFovDegrees / 2);
  return (kHeight / 2) / (kCameraDistance * std::tan(halfFov));
}

std::uint32_t patchColumn(RtFloat x) {
  return static_cast<std::uint32_t>(std::lround(kWidth / 2 + x * pixelsPerUnit()));
}

Point readPoint(RtFloat patchX) {
  const auto scale = pixelsPerUnit();
  const auto column = static_cast<gman::WideReal>(patchColumn(patchX));
  const auto row = static_cast<gman::WideReal>(kReadRow);
  return {(column + kHalfPixel - kWidth / 2) / scale, (kHeight / 2 - (row + kHalfPixel)) / scale};
}

gman::WideReal diskFormFactor(Emitter const& emitter, Point const& at) {
  const auto offsetSquared = square(at.x - emitter.centreX) + square(at.y - emitter.centreY);
  const auto heightSquared = square(emitter.distance);
  const auto radiusSquared = square(emitter.radius);
  const auto reach =
      std::sqrt(square(offsetSquared + heightSquared + radiusSquared) - 4 * offsetSquared * radiusSquared);
  return (1 - (offsetSquared + heightSquared - radiusSquared) / reach) / 2;
}

gman::WideReal sphereFormFactor(Emitter const& emitter, Point const& at) {
  const auto distance =
      std::sqrt(square(at.x - emitter.centreX) + square(at.y - emitter.centreY) + square(emitter.distance));
  return square(emitter.radius / distance) * emitter.distance / distance;
}

gman::WideReal rectangleCorner(gman::WideReal x, gman::WideReal y) {
  const auto xRoot = std::sqrt(1 + square(x));
  const auto yRoot = std::sqrt(1 + square(y));
  return x / xRoot * std::atan(y / xRoot) + y / yRoot * std::atan(x / yRoot);
}

gman::WideReal rectangleFormFactor(Emitter const& emitter, Point const& at) {
  const auto x0 = (emitter.centreX - emitter.halfWidth - at.x) / emitter.distance;
  const auto x1 = (emitter.centreX + emitter.halfWidth - at.x) / emitter.distance;
  const auto y0 = (emitter.centreY - emitter.halfHeight - at.y) / emitter.distance;
  const auto y1 = (emitter.centreY + emitter.halfHeight - at.y) / emitter.distance;
  const auto corners =
      rectangleCorner(x1, y1) - rectangleCorner(x0, y1) - rectangleCorner(x1, y0) + rectangleCorner(x0, y0);
  return corners / (2 * std::numbers::pi);
}

gman::WideReal formFactor(Emitter const& emitter, Point const& at) {
  switch (emitter.shape) {
  case Shape::disk:
    return diskFormFactor(emitter, at);
  case Shape::sphere:
    return sphereFormFactor(emitter, at);
  case Shape::rectangle:
    return rectangleFormFactor(emitter, at);
  case Shape::enclosure:
    return 1;
  case Shape::none:
    break;
  }
  return 0;
}

gman::WideReal linearValue(Card const& card, std::size_t patch, Point const& at) {
  const auto distance = std::sqrt(square(at.x) + square(at.y) + square(kPointDepth));
  const auto pointCosine = kPointDepth / distance;
  const auto point = card.point * pointCosine / square(distance);
  const auto sun = card.sun * kSunCosine;
  const auto area = card.area.intensity * formFactor(card.area, at);
  return card.reflectance[patch] * (card.ka * card.ambient + card.kd * (sun + point + area));
}

gman::WideReal expectedLevel(gman::WideReal linear) { return std::round(kLevels * std::pow(linear, 1 / kGamma)); }

struct Reading {
  RtFloat channel[3];
};

Reading meanAround(GmanImage const& image, std::uint32_t cx, std::uint32_t cy) {
  auto sum = Reading{};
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

void checkPatches(Card const& card, GmanImage const& picture, std::string const& cardName,
                  std::string const& renderer) {
  for (auto index = std::size_t{0}; index < std::size(kPatches); ++index) {
    auto const& patch = kPatches[index];
    const auto target = expectedLevel(linearValue(card, index, readPoint(patch.x)));
    const auto reading = meanAround(picture, patchColumn(patch.x), kReadRow);
    for (auto c = 0; c < 3; ++c) {
      const auto difference = reading.channel[c] - target;
      std::printf("%s %s %s: target %.0f, reading %.2f, difference %+.2f\n", cardName.c_str(), patch.name, kChannels[c],
                  target, reading.channel[c], difference);
      check(std::abs(difference) <= kTolerance,
            renderer + " " + cardName + " " + patch.name + " " + kChannels[c] + " within one level of the target");
    }
  }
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
  const auto cardName = std::string(argv[5]);
  const auto cardRib = std::string(argv[4]) + "/greycard_" + cardName + ".rib";
  const auto image = "greycard_" + cardName + ".tif";

  auto const* card = findCard(cardName);
  if (card == nullptr) {
    std::fprintf(stderr, "unknown card %s\n", cardName.c_str());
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
  if (radiosity && litByAmbientAlone(*card)) {
    check(printsNoLightWarningAlone(run.output), "gman prints the no-light warning once and no other");
  } else if (radiosity) {
    check(printsNoRadiosityWarning(run.output), "gman prints no radiosity warning");
  }

  const auto picture = readGmanTIFF(image);
  const auto readable = picture.ok && picture.width == kWidth && picture.height == kHeight;
  check(readable, std::format("{} reads back at {} x {}", image, kWidth, kHeight));
  if (!readable) {
    return checkSummary("");
  }

  checkPatches(*card, picture, cardName, renderer);
  return checkSummary(
      ("every patch of the " + cardName + " card reads its closed-form value under " + renderer).c_str());
}
