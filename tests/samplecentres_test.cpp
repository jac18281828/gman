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
 * Under gmanzbuffer every sample shows the surface, depth, colour and alpha found at its own centre. The scenes are
 * orthographic, matte under an ambient light, with a 1 by 1 box filter and no quantizer dither. The first three checks
 * scale their geometry from the raw output of a fixed-seed std::mt19937.
 *
 * Triangles: 20 opaque triangles inside a 100 by 80 frame, each above 300 square pixels with a colour at every corner,
 * at 1 and at 3 samples a pixel along each axis. A pixel's alpha is the share of its sample centres inside the
 * triangle, within 1 of 255, and where the triangle covers the pixel whole its colour is the mean of the closed form
 * at the centres, within 2. A pixel with a sample centre within 0.001 pixels of an edge goes uninspected.
 *
 * Crossing planes: 8 pairs of opaque planes, one red and one green, that cross inside a 64 by 64 frame. Each pixel
 * shows the plane that is nearer at its centre; a pixel whose depths differ by less than 0.0001 goes uninspected.
 *
 * Folded patches: 4 flat half-opaque bilinear patch meshes of 9 by 9 points whose diced quads fold over one another.
 * Each mesh overruns the frame, so an odd number of layers covers every sample: no pixel's alpha lies within 1 of 255
 * of the alpha of 0, 2 or 4 layers.
 *
 * Channels far apart: an opaque polygon in an 8 by 8 frame whose left corners carry a "Cs" or an "Os" of 2e38 and whose
 * right corners carry -2e38, so the ends of a row differ by more than any gman::Real. Its left edge passes through the
 * centres of column 2, and columns 2 to 5 read 255, 255, 0 and 0, within 1: red, green and blue for "Cs", which is
 * opaque throughout, and red and alpha for "Os" over a red surface.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <format>
#include <fstream>
#include <random>
#include <string>

#include <tiffio.h>

#include "check.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

using Colour = std::array<double, 3>;

struct Point {
  double x;
  double y;
};

struct Triangle {
  std::array<Point, 3> corners;
  std::array<Colour, 3> colours;
};

struct Plane {
  double a;
  double b;
  double c;

  double depth(double x, double y) const { return a * x + b * y + c; }
};

constexpr std::mt19937::result_type kSeed = 36;
constexpr double kChannelMax = 255.0;

constexpr int kTriangleWidth = 100;
constexpr int kTriangleHeight = 80;
constexpr double kPixelsPerUnit = kTriangleHeight / 2.0;
constexpr int kTriangles = 20;
constexpr double kMinimumArea = 300.0;
constexpr double kEdgeClearance = 0.001;
constexpr double kAlphaTolerance = 1.0;
constexpr double kColourTolerance = 2.0;
constexpr int kMinimumTrianglePixels = 150000;
constexpr int kMinimumWholePixels = 10000;

constexpr int kPlaneFrame = 64;
constexpr int kPlanePairs = 8;
constexpr double kMinimumDepthGap = 0.0001;
constexpr int kMinimumPlanePixels = 32000;

constexpr int kMeshFrame = 200;
constexpr int kMeshes = 4;
constexpr int kMeshPoints = 9;
constexpr double kMeshSpacing = 0.4;
constexpr double kMeshShift = 0.3;
constexpr double kOpacity = 0.5;
constexpr std::array<int, 3> kEvenLayers = {0, 2, 4};
constexpr int kMinimumMeshPixels = 160000;
constexpr int kMinimumFoldedPixels = 1000;

constexpr int kFarFrame = 8;
constexpr int kFarFirstRow = 1;
constexpr int kFarLastRow = 6;
constexpr int kFarFirstColumn = 2;
constexpr std::array<double, 4> kFarSteps = {kChannelMax, kChannelMax, 0.0, 0.0};
constexpr double kChannelTolerance = 1.0;

double draw(std::mt19937& engine, double low, double high) {
  const auto unit = static_cast<double>(engine()) / (static_cast<double>(std::mt19937::max()) + 1.0);
  return low + (high - low) * unit;
}

std::string scene(std::string const& stem, int width, int height, int samples, std::string const& body) {
  return std::format("Display \"{}.tif\" \"file\" \"rgba\"\n"
                     "Format {} {} 1\n"
                     "PixelSamples {} {}\n"
                     "PixelFilter \"box\" 1 1\n"
                     "Quantize \"rgba\" 255 0 255 0\n"
                     "Projection \"orthographic\"\n"
                     "Clipping 0.5 50\n"
                     "Translate 0 0 5\n"
                     "WorldBegin\n"
                     "LightSource \"ambientlight\" 1 \"intensity\" [1]\n"
                     "Surface \"matte\" \"Ka\" [1] \"Kd\" [0]\n"
                     "{}"
                     "WorldEnd\n",
                     stem, width, height, samples, samples, body);
}

GmanImage render(std::string const& gman, std::string const& stem, std::string const& rib) {
  auto out = std::ofstream(stem + ".rib");
  out << rib;
  out.close();
  std::remove((stem + ".tif").c_str());
  check(runGman(gman, {"-r", "gmanzbuffer", stem + ".rib"}).exitStatus == 0, stem + " renders");
  const auto image = readGmanTIFF(stem + ".tif");
  check(image.ok, stem + " reads back");
  return image;
}

std::array<double, 4> channels(std::uint32_t pixel) {
  return {static_cast<double>(TIFFGetR(pixel)), static_cast<double>(TIFFGetG(pixel)),
          static_cast<double>(TIFFGetB(pixel)), static_cast<double>(TIFFGetA(pixel))};
}

double cross(Point const& from, Point const& to, Point const& at) {
  return (to.x - from.x) * (at.y - from.y) - (to.y - from.y) * (at.x - from.x);
}

double distanceToEdge(Point const& from, Point const& to, Point const& at) {
  const auto dx = to.x - from.x;
  const auto dy = to.y - from.y;
  const auto along = std::clamp(((at.x - from.x) * dx + (at.y - from.y) * dy) / (dx * dx + dy * dy), 0.0, 1.0);
  return std::hypot(at.x - from.x - along * dx, at.y - from.y - along * dy);
}

Triangle drawTriangle(std::mt19937& engine) {
  auto triangle = Triangle{};
  auto area = 0.0;
  while (area <= kMinimumArea) {
    for (auto& corner : triangle.corners) {
      corner.x = draw(engine, 0.05, 0.95) * kTriangleWidth;
      corner.y = draw(engine, 0.05, 0.95) * kTriangleHeight;
    }
    area = std::fabs(cross(triangle.corners[0], triangle.corners[1], triangle.corners[2])) / 2.0;
  }
  for (auto& colour : triangle.colours) {
    for (auto& channel : colour) {
      channel = draw(engine, 0.0, 1.0);
    }
  }
  return triangle;
}

std::string polygon(Triangle const& triangle) {
  auto positions = std::string();
  for (auto const& corner : triangle.corners) {
    positions += std::format("{} {} 0 ", (corner.x - kTriangleWidth / 2.0) / kPixelsPerUnit,
                             (kTriangleHeight / 2.0 - corner.y) / kPixelsPerUnit);
  }
  auto colours = std::string();
  for (auto const& colour : triangle.colours) {
    colours += std::format("{} {} {} ", colour[0], colour[1], colour[2]);
  }
  return std::format("Polygon \"P\" [{}] \"Cs\" [{}]\n", positions, colours);
}

struct Covered {
  int centres = 0;
  bool nearEdge = false;
  Colour sum{};
};

Covered sampleTriangle(Triangle const& triangle, int px, int py, int samples) {
  auto const& corners = triangle.corners;
  const auto area = cross(corners[0], corners[1], corners[2]);
  auto covered = Covered{};
  for (auto j = 0; j < samples; ++j) {
    for (auto i = 0; i < samples; ++i) {
      const auto at = Point{px + (i + 0.5) / samples, py + (j + 0.5) / samples};
      auto weights = std::array<double, 3>{};
      for (auto k = std::size_t{0}; k < weights.size(); ++k) {
        auto const& from = corners[(k + 1) % 3];
        auto const& to = corners[(k + 2) % 3];
        weights[k] = cross(from, to, at) / area;
        covered.nearEdge = covered.nearEdge || distanceToEdge(from, to, at) < kEdgeClearance;
      }
      if (std::ranges::any_of(weights, [](double weight) { return weight < 0.0; })) {
        continue;
      }
      ++covered.centres;
      for (auto channel = std::size_t{0}; channel < covered.sum.size(); ++channel) {
        for (auto k = std::size_t{0}; k < weights.size(); ++k) {
          covered.sum[channel] += weights[k] * triangle.colours[k][channel];
        }
      }
    }
  }
  return covered;
}

struct TriangleTally {
  int inspected = 0;
  int whole = 0;
  int wrongAlpha = 0;
  int wrongColour = 0;
};

void tallyTriangle(GmanImage const& image, Triangle const& triangle, int samples, TriangleTally& tally) {
  const auto perPixel = samples * samples;
  for (auto py = 0; py < kTriangleHeight; ++py) {
    for (auto px = 0; px < kTriangleWidth; ++px) {
      const auto covered = sampleTriangle(triangle, px, py, samples);
      if (covered.nearEdge) {
        continue;
      }
      ++tally.inspected;
      const auto got = channels(image.at(px, py));
      const auto alpha = kChannelMax * covered.centres / perPixel;
      tally.wrongAlpha += std::fabs(got[3] - alpha) > kAlphaTolerance ? 1 : 0;
      if (covered.centres != perPixel) {
        continue;
      }
      ++tally.whole;
      auto off = false;
      for (auto channel = std::size_t{0}; channel < covered.sum.size(); ++channel) {
        const auto expected = kChannelMax * covered.sum[channel] / perPixel;
        off = off || std::fabs(got[channel] - expected) > kColourTolerance;
      }
      tally.wrongColour += off ? 1 : 0;
    }
  }
}

void testTriangles(std::string const& gman) {
  for (const auto samples : {1, 3}) {
    auto engine = std::mt19937(kSeed);
    auto tally = TriangleTally{};
    for (auto index = 0; index < kTriangles; ++index) {
      const auto triangle = drawTriangle(engine);
      const auto stem = std::format("triangle_{}_{}", samples, index);
      const auto image = render(gman, stem, scene(stem, kTriangleWidth, kTriangleHeight, samples, polygon(triangle)));
      if (image.ok) {
        tallyTriangle(image, triangle, samples, tally);
      }
    }
    const auto label = std::format("triangles at {} samples", samples);
    check(tally.inspected >= kMinimumTrianglePixels && tally.whole >= kMinimumWholePixels,
          std::format("{}: {} pixels inspected, {} of them covered whole", label, tally.inspected, tally.whole));
    check(tally.wrongAlpha == 0, std::format("{}: alpha is the share of sample centres inside the triangle "
                                             "({} pixels wrong)",
                                             label, tally.wrongAlpha));
    check(tally.wrongColour == 0, std::format("{}: a pixel covered whole has the closed form's colour "
                                              "({} pixels wrong)",
                                              label, tally.wrongColour));
  }
}

Plane drawPlane(std::mt19937& engine) {
  const auto a = draw(engine, -0.8, 0.8);
  const auto b = draw(engine, -0.8, 0.8);
  const auto c = draw(engine, -0.2, 0.2);
  return {a, b, c};
}

std::string polygon(Plane const& plane, char const* colour) {
  auto positions = std::string();
  for (auto const& corner : {Point{-1.5, -1.5}, Point{1.5, -1.5}, Point{1.5, 1.5}, Point{-1.5, 1.5}}) {
    positions += std::format("{} {} {} ", corner.x, corner.y, plane.depth(corner.x, corner.y));
  }
  return std::format("Color [{}]\nPolygon \"P\" [{}]\n", colour, positions);
}

void testCrossingPlanes(std::string const& gman) {
  auto engine = std::mt19937(kSeed);
  auto inspected = 0;
  auto farther = 0;
  for (auto pair = 0; pair < kPlanePairs; ++pair) {
    const auto red = drawPlane(engine);
    const auto green = drawPlane(engine);
    const auto stem = std::format("planes_{}", pair);
    const auto body = polygon(red, "1 0 0") + polygon(green, "0 1 0");
    const auto image = render(gman, stem, scene(stem, kPlaneFrame, kPlaneFrame, 1, body));
    if (!image.ok) {
      continue;
    }
    for (auto py = 0; py < kPlaneFrame; ++py) {
      for (auto px = 0; px < kPlaneFrame; ++px) {
        const auto x = (px + 0.5) / (kPlaneFrame / 2.0) - 1.0;
        const auto y = 1.0 - (py + 0.5) / (kPlaneFrame / 2.0);
        const auto gap = green.depth(x, y) - red.depth(x, y);
        if (std::fabs(gap) < kMinimumDepthGap) {
          continue;
        }
        ++inspected;
        const auto got = channels(image.at(px, py));
        const auto showsRed = got[0] > kChannelMax / 2.0 && got[1] < kChannelMax / 2.0;
        const auto showsGreen = got[1] > kChannelMax / 2.0 && got[0] < kChannelMax / 2.0;
        farther += (gap > 0.0 ? showsRed : showsGreen) ? 0 : 1;
      }
    }
  }
  check(inspected >= kMinimumPlanePixels, std::format("crossing planes: {} pixels inspected", inspected));
  check(farther == 0, std::format("crossing planes: every pixel shows the nearer plane ({} do not)", farther));
}

std::string foldedPatchMesh(std::mt19937& engine) {
  auto positions = std::string();
  const auto first = -kMeshSpacing * (kMeshPoints - 1) / 2.0;
  for (auto row = 0; row < kMeshPoints; ++row) {
    for (auto column = 0; column < kMeshPoints; ++column) {
      const auto x = first + kMeshSpacing * column + draw(engine, -kMeshShift, kMeshShift);
      const auto y = first + kMeshSpacing * row + draw(engine, -kMeshShift, kMeshShift);
      positions += std::format("{} {} 0 ", x, y);
    }
  }
  return std::format("Sides 2\nOpacity [{0} {0} {0}]\n"
                     "PatchMesh \"bilinear\" {1} \"nonperiodic\" {1} \"nonperiodic\" \"P\" [{2}]\n",
                     kOpacity, kMeshPoints, positions);
}

double layeredAlpha(int layers) { return kChannelMax * (1.0 - std::pow(1.0 - kOpacity, layers)); }

void testFoldedPatches(std::string const& gman) {
  auto engine = std::mt19937(kSeed);
  auto inspected = 0;
  auto folded = 0;
  auto even = 0;
  for (auto mesh = 0; mesh < kMeshes; ++mesh) {
    const auto stem = std::format("folded_{}", mesh);
    const auto image = render(gman, stem, scene(stem, kMeshFrame, kMeshFrame, 1, foldedPatchMesh(engine)));
    if (!image.ok) {
      continue;
    }
    for (const auto pixel : image.raster) {
      const auto alpha = channels(pixel)[3];
      ++inspected;
      folded += alpha > layeredAlpha(1) + kAlphaTolerance ? 1 : 0;
      even +=
          std::ranges::any_of(
              kEvenLayers, [alpha](int layers) { return std::fabs(alpha - layeredAlpha(layers)) <= kAlphaTolerance; })
              ? 1
              : 0;
    }
  }
  check(inspected >= kMinimumMeshPixels && folded >= kMinimumFoldedPixels,
        std::format("folded patches: {} pixels inspected, {} under more than one layer", inspected, folded));
  check(even == 0,
        std::format("folded patches: an odd number of layers covers every pixel ({} read an even one)", even));
}

std::string farApartPolygon(char const* token) {
  const auto left = std::string("2e38 2e38 2e38 ");
  const auto right = std::string("-2e38 -2e38 -2e38 ");
  return std::format("ShadingRate 1e9\n"
                     "Polygon \"P\" [-0.375 0.75 0  0.5625 0.75 0  0.5625 -0.75 0  -0.375 -0.75 0] \"{}\" [{}{}{}{}]\n",
                     token, left, right, right, left);
}

template <class Expected>
int wrongFarApartPixels(std::string const& gman, std::string const& stem, std::string const& body, Expected expected) {
  const auto image = render(gman, stem, scene(stem, kFarFrame, kFarFrame, 1, body));
  if (!image.ok) {
    return 1;
  }
  auto wrong = 0;
  for (auto py = kFarFirstRow; py <= kFarLastRow; ++py) {
    for (auto step = std::size_t{0}; step < kFarSteps.size(); ++step) {
      const auto got = channels(image.at(kFarFirstColumn + step, py));
      const std::array<double, 4> want = expected(kFarSteps[step]);
      auto off = false;
      for (auto channel = std::size_t{0}; channel < want.size(); ++channel) {
        off = off || std::fabs(got[channel] - want[channel]) > kChannelTolerance;
      }
      wrong += off ? 1 : 0;
    }
  }
  return wrong;
}

void testChannelsFarApart(std::string const& gman) {
  const auto wrongColour = wrongFarApartPixels(gman, "far_colour", farApartPolygon("Cs"), [](double step) {
    return std::array<double, 4>{step, step, step, kChannelMax};
  });
  check(wrongColour == 0,
        std::format("channels far apart: \"Cs\" of 2e38 and -2e38 interpolates across a row ({} pixels wrong)",
                    wrongColour));
  const auto wrongOpacity =
      wrongFarApartPixels(gman, "far_opacity", "Color [1 0 0]\n" + farApartPolygon("Os"),
                          [](double step) { return std::array<double, 4>{step, 0.0, 0.0, step}; });
  check(wrongOpacity == 0,
        std::format("channels far apart: \"Os\" of 2e38 and -2e38 interpolates across a row ({} pixels wrong)",
                    wrongOpacity));
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <gman-binary>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  testTriangles(gman);
  testCrossingPlanes(gman);
  testFoldedPatches(gman);
  testChannelsFarApart(gman);

  return checkSummary("every sample shows what stands at its centre");
}
