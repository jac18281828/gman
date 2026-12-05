/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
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
 * A partly opaque green quad before a red opaque quad composites, under the
 * renderer the third argument names: inside the green quad a pixel reads
 * Ci + (1 - Os) * red per channel at alpha 1, whatever order the quads are drawn
 * in. Pixel (100, 100) reads it, so does every pixel of the interior rectangle,
 * which crosses the facets the quad is diced into and so would show a shared
 * edge composited twice; pixel (30, 100), inside the red quad alone, reads red,
 * and pixel (5, 5) the background. Os is 0, 0.5, 1 and (0.2, 0.5, 0.8), each in
 * both draw orders, and every channel reads within 3 counts, the 8-bit
 * quantization budget the ray tracer's transparency test uses. Each variant
 * renders under a CropWindow over the interior and the background pixel,
 * grown by the pixel filter's reach.
 */

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <format>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include <tiffio.h>

#include "check.h"
#include "cropwindow.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr std::uint32_t kCentre = 100;
constexpr std::uint32_t kRedOnlyColumn = 30;
constexpr std::uint32_t kBackgroundCorner = 5;
constexpr std::uint32_t kInteriorFirst = 50;
constexpr std::uint32_t kInteriorLast = 150;
constexpr std::uint32_t kFilterReach = 1;
constexpr PixelBlock kInterior = {kInteriorFirst, kInteriorFirst, kInteriorLast - kInteriorFirst + 1,
                                  kInteriorLast - kInteriorFirst + 1};
constexpr PixelBlock kBackgroundPixel = {kBackgroundCorner, kBackgroundCorner, 1, 1};
constexpr PixelBlock kCrop = grownBlock(enclosingBlock(kInterior, kBackgroundPixel), kFilterReach);
constexpr int kTolerance = 3;
constexpr double kFullScale = 255.0;
constexpr char const* kSummary = "a partly opaque surface composites over the surface behind it";

struct Opacity {
  std::string label;
  std::array<double, 3> os;
};

struct Rgba {
  double red;
  double green;
  double blue;
  double alpha;
};

struct Fixture {
  std::string head;
  std::map<std::string, std::string> blocks;
  std::string tail;
};

std::vector<Opacity> const kOpacities = {
    {"0", {0.0, 0.0, 0.0}}, {"0.5", {0.5, 0.5, 0.5}}, {"1", {1.0, 1.0, 1.0}}, {"(0.2, 0.5, 0.8)", {0.2, 0.5, 0.8}}};

std::string readFile(std::string const& path) {
  std::ifstream in(path);
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}

bool writeFile(std::string const& path, std::string const& text) {
  std::ofstream out(path);
  out << text;
  return static_cast<bool>(out);
}

bool startsWith(std::string const& line, std::string const& prefix) { return line.rfind(prefix, 0) == 0; }

Fixture parseFixture(std::string const& text) {
  Fixture fixture;
  std::istringstream in(text);
  std::string line;
  std::string open;
  while (std::getline(in, line)) {
    if (!open.empty()) {
      fixture.blocks[open] += line + "\n";
      if (line == "## end " + open) {
        open.clear();
      }
      continue;
    }
    if (startsWith(line, "## begin ")) {
      open = line.substr(std::string("## begin ").size());
      fixture.blocks[open] += line + "\n";
      continue;
    }
    if (fixture.blocks.empty()) {
      fixture.head += line + "\n";
      continue;
    }
    fixture.tail += line + "\n";
  }
  return fixture;
}

std::string withLine(std::string const& text, std::string const& prefix, std::string const& replacement) {
  std::istringstream in(text);
  std::string out;
  std::string line;
  while (std::getline(in, line)) {
    out += (startsWith(line, prefix) ? replacement : line) + "\n";
  }
  return out;
}

std::string variantRib(Fixture const& fixture, Opacity const& opacity, bool greenFirst, std::string const& display) {
  const auto green = withLine(fixture.blocks.at("green"), "Opacity ",
                              std::format("Opacity [{} {} {}]", opacity.os[0], opacity.os[1], opacity.os[2]));
  std::string const& red = fixture.blocks.at("red");
  const auto head = withLine(fixture.head, "Display ", std::format("Display \"{}\" \"file\" \"rgba\"", display));
  return head + (greenFirst ? green + red : red + green) + fixture.tail;
}

Rgba pixelOf(CroppedImage const& image, std::uint32_t column, std::uint32_t row) {
  const auto pixel = image.at(column, row);
  return {static_cast<double>(TIFFGetR(pixel)), static_cast<double>(TIFFGetG(pixel)),
          static_cast<double>(TIFFGetB(pixel)), static_cast<double>(TIFFGetA(pixel))};
}

Rgba expectedInside(std::array<double, 3> const& os) {
  return {kFullScale * (1.0 - os[0]), kFullScale * os[1], 0.0, kFullScale};
}

bool within(Rgba const& measured, Rgba const& expected) {
  return std::fabs(measured.red - expected.red) <= kTolerance &&
         std::fabs(measured.green - expected.green) <= kTolerance &&
         std::fabs(measured.blue - expected.blue) <= kTolerance &&
         std::fabs(measured.alpha - expected.alpha) <= kTolerance;
}

std::string describe(Rgba const& pixel) {
  return std::format("({}, {}, {}, {})", pixel.red, pixel.green, pixel.blue, pixel.alpha);
}

struct InteriorMiss {
  int count = 0;
  std::uint32_t column = 0;
  std::uint32_t row = 0;
};

InteriorMiss interiorMisses(CroppedImage const& image, Rgba const& expected) {
  InteriorMiss miss;
  for (std::uint32_t row = kInteriorFirst; row <= kInteriorLast; ++row) {
    for (std::uint32_t column = kInteriorFirst; column <= kInteriorLast; ++column) {
      if (within(pixelOf(image, column, row), expected)) {
        continue;
      }
      if (miss.count++ == 0) {
        miss.column = column;
        miss.row = row;
      }
    }
  }
  return miss;
}

void checkVariant(std::string const& gman, std::string const& renderer, Fixture const& fixture, Opacity const& opacity,
                  bool greenFirst, std::string const& name) {
  const auto label = std::format("{}, Os {}, {} first", renderer, opacity.label, greenFirst ? "green" : "red");
  std::remove((name + ".tif").c_str());
  check(writeFile(name + ".rib", croppedRib(variantRib(fixture, opacity, greenFirst, name + ".tif"), kCrop)),
        label + ": variant written under a CropWindow");
  check(runGman(gman, {"-r", renderer, name + ".rib"}).exitStatus == 0, label + ": renders");

  const auto image = readCroppedTIFF(name + ".tif", kCrop);
  check(image.ok(), label + ": TIFF read back as the cropped block");
  if (!image.ok()) {
    return;
  }

  const auto expected = expectedInside(opacity.os);
  const auto centre = pixelOf(image, kCentre, kCentre);
  check(within(centre, expected),
        label + ": pixel (100, 100) reads " + describe(centre) + ", expected " + describe(expected));

  const auto miss = interiorMisses(image, expected);
  check(miss.count == 0, label + ": every interior pixel reads the composite, " + std::to_string(miss.count) +
                             " do not, the first at (" + std::to_string(miss.column) + ", " + std::to_string(miss.row) +
                             ")");

  const auto redOnly = pixelOf(image, kRedOnlyColumn, kCentre);
  check(within(redOnly, {kFullScale, 0.0, 0.0, kFullScale}),
        label + ": pixel (30, 100) reads red, got " + describe(redOnly));
  const auto background = pixelOf(image, kBackgroundCorner, kBackgroundCorner);
  check(within(background, {0.0, 0.0, 0.0, 0.0}),
        label + ": pixel (5, 5) reads the background, got " + describe(background));
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 4) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib-dir> <renderer>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);
  const auto renderer = std::string(argv[3]);

  const auto fixture = parseFixture(readFile(ribDir + "/zbuffercomposite.rib"));
  check(fixture.blocks.size() == 2 && fixture.blocks.contains("red") && fixture.blocks.contains("green"),
        "the fixture holds a red and a green block");
  if (fixture.blocks.size() != 2 || !fixture.blocks.contains("red") || !fixture.blocks.contains("green")) {
    return checkSummary(kSummary);
  }

  int index = 0;
  for (Opacity const& opacity : kOpacities) {
    for (const auto greenFirst : {false, true}) {
      checkVariant(gman, renderer, fixture, opacity, greenFirst, std::format("zbuffercomposite_{}", index++));
    }
  }
  return checkSummary(kSummary);
}
