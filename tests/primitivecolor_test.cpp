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
 * tests/rib/primitivecolor_*.rib put a polygon request's own "Cs" or "Os"
 * over a grey Color or a white one, lit head-on by a distant light over a
 * matte surface of Kd 1 and Ka 0, which reads the colour exactly. The named
 * renderer, through the gman binary, must shade each region of the square
 * with its closed-form colour: a varying or vertex "Cs" blends its corner
 * colours across each face, a uniform "Cs" is flat over each face, a constant
 * "Cs" is flat over the request and a varying "Os" blends the premultiplied
 * channels. A facevarying "Cs" warns once and shades with the attribute's
 * grey. The image splits into 4 x 4 blocks; each block that lies a pixel
 * inside a region has a mean within 3 eight-bit steps of the closed form at
 * the block's centre. The z-buffer's scan converter interpolates colour from
 * the integer raster coordinate, the pixel's top-left corner at one sample per
 * pixel, so under it the closed form is read half a pixel left of and above
 * the block's centre; coverage still follows the pixel centres.
 */

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

using Color = std::array<double, 3>;

struct Point {
  double x;
  double y;
};

constexpr std::uint32_t kResolution = 64;
constexpr std::uint32_t kBlockSide = 4;
constexpr std::uint32_t kBlocksPerSide = kResolution / kBlockSide;
constexpr std::size_t kMinimumBlocks = 16;
constexpr double kHalfExtent = 1.0;
constexpr double kPixelSide = 2.0 * kHalfExtent / kResolution;
constexpr double kPixelCentre = 0.5;
constexpr double kEightBitSteps = 255.0;
constexpr double kStepTolerance = 3.0;
constexpr double kMeanOpacity = 0.5;
constexpr double kFullCoverage = 1.0;
constexpr std::size_t kChannelCount = 4;
constexpr char const* kChannelNames[kChannelCount] = {"red", "green", "blue", "alpha"};
constexpr char const* kRadiosity = "radiosity";
constexpr char const* kZBuffer = "gmanzbuffer";
constexpr double kZBufferShadingShift = 0.5 * kPixelSide;
constexpr char const* kFacevaryingWarning = "\"Cs\" is facevarying";

constexpr Point kP0 = {-1.0, -1.0};
constexpr Point kP1 = {1.0, -1.0};
constexpr Point kP2 = {1.0, 1.0};
constexpr Point kP3 = {-1.0, 1.0};

constexpr Color kRed = {1.0, 0.0, 0.0};
constexpr Color kGreen = {0.0, 1.0, 0.0};
constexpr Color kBlue = {0.0, 0.0, 1.0};
constexpr Color kYellow = {1.0, 1.0, 0.0};
constexpr Color kAttributeGrey = {0.5, 0.5, 0.5};
constexpr Color kOpacityAtP0 = {0.75, 0.5, 0.25};
constexpr Color kOpacityAtP1 = {0.25, 0.75, 0.5};
constexpr Color kOpacityAtP3 = {0.5, 0.25, 0.75};

struct Region {
  std::string name;
  std::vector<Point> outline;
  std::function<Color(Point const&)> colorAt;
  double alpha;
};

Point pixelCentre(std::uint32_t px, std::uint32_t py) {
  return {-kHalfExtent + (px + kPixelCentre) * kPixelSide, kHalfExtent - (py + kPixelCentre) * kPixelSide};
}

double edgeDistance(Point const& from, Point const& to, Point const& at) {
  const auto dx = to.x - from.x;
  const auto dy = to.y - from.y;
  return (dx * (at.y - from.y) - dy * (at.x - from.x)) / std::hypot(dx, dy);
}

double outlineOrientation(std::vector<Point> const& outline) {
  auto area = 0.0;
  for (auto i = std::size_t{0}; i < outline.size(); ++i) {
    auto const& a = outline[i];
    auto const& b = outline[(i + 1) % outline.size()];
    area += a.x * b.y - b.x * a.y;
  }
  return area < 0.0 ? -1.0 : 1.0;
}

bool insideByAPixel(std::vector<Point> const& outline, Point const& at) {
  const auto orientation = outlineOrientation(outline);
  for (auto i = std::size_t{0}; i < outline.size(); ++i) {
    if (orientation * edgeDistance(outline[i], outline[(i + 1) % outline.size()], at) < kPixelSide) {
      return false;
    }
  }
  return true;
}

bool blockInside(std::vector<Point> const& outline, std::uint32_t bx, std::uint32_t by) {
  for (auto py = by * kBlockSide; py < (by + 1) * kBlockSide; ++py) {
    for (auto px = bx * kBlockSide; px < (bx + 1) * kBlockSide; ++px) {
      if (!insideByAPixel(outline, pixelCentre(px, py))) {
        return false;
      }
    }
  }
  return true;
}

Point blockCentre(std::uint32_t bx, std::uint32_t by) {
  const auto first = pixelCentre(bx * kBlockSide, by * kBlockSide);
  const auto last = pixelCentre((bx + 1) * kBlockSide - 1, (by + 1) * kBlockSide - 1);
  return {(first.x + last.x) / 2.0, (first.y + last.y) / 2.0};
}

std::array<double, kChannelCount> blockMean(GmanImage const& image, std::uint32_t bx, std::uint32_t by) {
  auto sum = std::array<double, kChannelCount>{};
  for (auto y = by * kBlockSide; y < (by + 1) * kBlockSide; ++y) {
    for (auto x = bx * kBlockSide; x < (bx + 1) * kBlockSide; ++x) {
      const auto pixel = image.at(x, y);
      sum[0] += TIFFGetR(pixel);
      sum[1] += TIFFGetG(pixel);
      sum[2] += TIFFGetB(pixel);
      sum[3] += TIFFGetA(pixel);
    }
  }
  for (auto& channel : sum) {
    channel /= kBlockSide * kBlockSide;
  }
  return sum;
}

Color blended(Point const& a, Point const& b, Point const& c, Color const& ca, Color const& cb, Color const& cc,
              Point const& at) {
  const auto d = (b.y - c.y) * (a.x - c.x) + (c.x - b.x) * (a.y - c.y);
  const auto wa = ((b.y - c.y) * (at.x - c.x) + (c.x - b.x) * (at.y - c.y)) / d;
  const auto wb = ((c.y - a.y) * (at.x - c.x) + (a.x - c.x) * (at.y - c.y)) / d;
  const auto wc = 1.0 - wa - wb;
  auto color = Color{};
  for (auto channel = std::size_t{0}; channel < color.size(); ++channel) {
    color[channel] = wa * ca[channel] + wb * cb[channel] + wc * cc[channel];
  }
  return color;
}

Region triangle(std::string name, std::array<Point, 3> const& corners, std::array<Color, 3> const& colors,
                double alpha = kFullCoverage) {
  auto colorAt = [corners, colors](Point const& at) {
    return blended(corners[0], corners[1], corners[2], colors[0], colors[1], colors[2], at);
  };
  return {std::move(name), {corners[0], corners[1], corners[2]}, colorAt, alpha};
}

Region flat(std::string name, std::vector<Point> outline, Color const& color) {
  return {std::move(name), std::move(outline), [color](Point const&) { return color; }, kFullCoverage};
}

struct Fixture {
  std::string stem;
  std::vector<Region> regions;
  bool warnsFacevarying;
};

std::vector<Fixture> fixtures() {
  return {
      {"varying", {triangle("triangle P0 P1 P3", {kP0, kP1, kP3}, {kRed, kGreen, kBlue})}, false},
      {"vertex",
       {triangle("face 0 (P0 P1 P2)", {kP0, kP1, kP2}, {kRed, kGreen, kBlue}),
        triangle("face 1 (P0 P2 P3)", {kP0, kP2, kP3}, {kRed, kBlue, kYellow})},
       false},
      {"uniform",
       {triangle("face 0 (P0 P1 P2)", {kP0, kP1, kP2}, {kRed, kRed, kRed}),
        triangle("face 1 (P0 P2 P3)", {kP0, kP2, kP3}, {kBlue, kBlue, kBlue})},
       false},
      {"constant", {flat("square", {kP0, kP1, kP2, kP3}, kGreen)}, false},
      {"opacity",
       {triangle("triangle P0 P1 P3", {kP0, kP1, kP3}, {kOpacityAtP0, kOpacityAtP1, kOpacityAtP3}, kMeanOpacity)},
       false},
      {"facevarying", {flat("square", {kP0, kP1, kP2, kP3}, kAttributeGrey)}, true},
  };
}

struct BlockResult {
  std::size_t blocks = 0;
  double worstDelta = 0.0;
  std::uint32_t worstX = 0;
  std::uint32_t worstY = 0;
  std::size_t worstChannel = 0;
  double worstMean = 0.0;
  double worstExpected = 0.0;
};

BlockResult measureRegion(GmanImage const& image, Region const& region, Point const& shadingShift) {
  auto result = BlockResult();
  for (auto by = std::uint32_t{0}; by < kBlocksPerSide; ++by) {
    for (auto bx = std::uint32_t{0}; bx < kBlocksPerSide; ++bx) {
      if (!blockInside(region.outline, bx, by)) {
        continue;
      }
      ++result.blocks;
      const auto centre = blockCentre(bx, by);
      const auto color = region.colorAt({centre.x + shadingShift.x, centre.y + shadingShift.y});
      const auto mean = blockMean(image, bx, by);
      for (auto channel = std::size_t{0}; channel < kChannelCount; ++channel) {
        const auto expected = kEightBitSteps * (channel < color.size() ? color[channel] : region.alpha);
        const auto delta = std::fabs(mean[channel] - expected);
        if (delta > result.worstDelta) {
          result = BlockResult{result.blocks, delta, bx, by, channel, mean[channel], expected};
        }
      }
    }
  }
  return result;
}

void checkRegion(GmanImage const& image, Region const& region, Point const& shadingShift, std::string const& label) {
  const auto result = measureRegion(image, region, shadingShift);
  std::printf("%s: worst block (%u, %u) %s: mean %.2f, closed form %.2f, off by %.2f steps over %zu blocks\n",
              label.c_str(), (unsigned)result.worstX, (unsigned)result.worstY, kChannelNames[result.worstChannel],
              result.worstMean, result.worstExpected, result.worstDelta, result.blocks);
  check(result.blocks >= kMinimumBlocks, label + ": at least 16 blocks lie a pixel inside the region");
  check(result.worstDelta <= kStepTolerance,
        label + ": every block mean is within 3 eight-bit steps of its closed form");
}

std::size_t linesContaining(std::string const& output, std::string const& needle) {
  auto lines = std::istringstream(output);
  auto count = std::size_t{0};
  for (auto line = std::string(); std::getline(lines, line);) {
    if (line.find(needle) != std::string::npos) {
      ++count;
    }
  }
  return count;
}

void checkWarnings(std::string const& output, Fixture const& fixture, std::string const& label) {
  const auto namingOpacity = linesContaining(output, "\"Os\"");
  if (fixture.warnsFacevarying) {
    check(linesContaining(output, kFacevaryingWarning) == 1, label + ": exactly one line says \"Cs\" is facevarying");
    check(namingOpacity == 0, label + ": no line names \"Os\"");
    return;
  }
  check(linesContaining(output, "\"Cs\"") + namingOpacity == 0, label + ": no line names \"Cs\" or \"Os\"");
}

void checkFixture(std::string const& gman, std::vector<std::string> const& renderer, std::string const& ribDir,
                  Fixture const& fixture, std::string const& rendererName, Point const& shadingShift) {
  const auto label = fixture.stem + " under " + rendererName;
  const auto image = "primitivecolor_" + fixture.stem + ".tif";
  std::remove(image.c_str());

  auto arguments = renderer;
  arguments.push_back(ribDir + "/primitivecolor_" + fixture.stem + ".rib");
  const auto run = runGman(gman, arguments);
  check(run.exitStatus == 0, label + ": gman exits 0 (exit " + std::to_string(run.exitStatus) + ")");
  checkWarnings(run.output, fixture, label);

  const auto picture = readGmanTIFF(image);
  const auto readable = picture.ok && picture.width == kResolution && picture.height == kResolution;
  check(readable, label + ": " + image + " reads back at 64 x 64");
  if (!readable) {
    return;
  }
  for (auto const& region : fixture.regions) {
    checkRegion(picture, region, shadingShift, label + ", " + region.name);
  }
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 5) {
    std::fprintf(stderr, "usage: %s <gman-binary> <renderer> <radiosity|none> <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto rendererName = std::string(argv[2]);
  const auto radiosity = std::string(argv[3]) == kRadiosity;
  const auto ribDir = std::string(argv[4]);

  auto renderer = std::vector<std::string>{"-r", rendererName};
  if (radiosity) {
    renderer.push_back("--radiosity");
  }
  const auto label = radiosity ? rendererName + " with the radiosity pass" : rendererName;

  auto shadingShift = Point{0.0, 0.0};
  if (rendererName == kZBuffer) {
    shadingShift = Point{-kZBufferShadingShift, kZBufferShadingShift};
  }
  for (auto const& fixture : fixtures()) {
    checkFixture(gman, renderer, ribDir, fixture, label, shadingShift);
  }
  return checkSummary(
      ("a polygon request's own \"Cs\" and \"Os\" shade each region at its closed form under " + label).c_str());
}
