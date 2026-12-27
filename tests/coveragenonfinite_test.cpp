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
 * One rule for coverage in every renderer: a surface whose Oi is NaN or +inf
 * is opaque (a NaN clamped to 0 would read transparent), and one whose
 * Oi is -inf is transparent. The z-buffer reads the vertex opacity before it
 * interpolates, since infinite vertices interpolate to NaN. The plugin
 * tests/nonfinitesurface_test_plugin.cpp answers each, with a finite red Ci, over a sphere at the centre of the frame;
 * the centre pixel's alpha and colour read back from the TIFF. A NaN or infinite Ci shades black rather than reaching
 * the pixel. The z-buffer also renders a polygon shaded only at its corners, where Oi is NaN on the left and one half
 * on the right, so alpha blends from opaque to one half across the face.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include <tiffio.h>

#include "check.h"
#include "rungman.h"

namespace {

constexpr std::uint32_t kCentreColumn = 20;

// Alpha along the middle row of the blended polygon, whose screen edges are near columns 5 and 35.
struct ColumnAlpha {
  std::uint32_t column;
  int alpha;
};
constexpr auto kBlendedAlpha = std::array<ColumnAlpha, 3>{{{8, 240}, {20, 189}, {32, 138}}};
constexpr int kBlendTolerance = 3;

struct Pixel {
  bool ok = false;
  int red = 0;
  int green = 0;
  int blue = 0;
  int alpha = 0;
};

Pixel middleRowPixel(std::string const& path, std::uint32_t column) {
  auto pixel = Pixel{};
  auto* const tif = TIFFOpen(path.c_str(), "r");
  if (tif == nullptr) {
    return pixel;
  }
  auto width = std::uint32_t{0};
  auto height = std::uint32_t{0};
  TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &width);
  TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &height);
  auto raster = std::vector<std::uint32_t>(static_cast<std::size_t>(width) * height);
  if (TIFFReadRGBAImageOriented(tif, width, height, raster.data(), ORIENTATION_TOPLEFT, 0)) {
    const auto value = raster[static_cast<std::size_t>(height / 2) * width + column];
    pixel.ok = true;
    pixel.red = static_cast<int>(TIFFGetR(value));
    pixel.green = static_cast<int>(TIFFGetG(value));
    pixel.blue = static_cast<int>(TIFFGetB(value));
    pixel.alpha = static_cast<int>(TIFFGetA(value));
  }
  TIFFClose(tif);
  return pixel;
}

Pixel render(std::string const& gman, std::string const& renderer, std::string const& ci, std::string const& oi) {
  const auto stem = "coverage_" + renderer + "_" + ci + "_" + oi;
  const auto tif = stem + ".tif";
  const auto rib = stem + ".rib";
  std::ofstream(rib) << "Display \"" << tif << "\" \"file\" \"rgba\"\n"
                     << "Format 40 40 1\n"
                     << "Projection \"perspective\" \"fov\" [30]\n"
                     << "Translate 0 0 5\n"
                     << "WorldBegin\n"
                     << "Color [1 0 0]\n"
                     << "Surface \"nonfinitesurface\" \"string ci\" [\"" << ci << "\"] \"string oi\" [\"" << oi
                     << "\"]\n"
                     << "Sphere 1 -1 1 360\n"
                     << "WorldEnd\n";
  const auto result = runGman(gman, {"-r", renderer, rib});
  check(result.exitStatus == 0, renderer + " renders ci " + ci + " oi " + oi);
  return middleRowPixel(tif, kCentreColumn);
}

void testOpacity(std::string const& gman, std::string const& renderer, std::string const& oi, int expectedAlpha) {
  const auto pixel = render(gman, renderer, "finite", oi);
  check(pixel.ok && pixel.alpha == expectedAlpha, renderer + ": Oi " + oi + " reads as alpha " +
                                                      std::to_string(expectedAlpha) + ", got " +
                                                      std::to_string(pixel.alpha));
}

void testRedSurvivesNonFiniteOpacity(std::string const& gman, std::string const& renderer, std::string const& oi) {
  const auto pixel = render(gman, renderer, "finite", oi);
  check(pixel.ok && pixel.red > 200 && pixel.green < 50 && pixel.blue < 50,
        renderer + ": a finite red Ci under Oi " + oi + " stays red, got (" + std::to_string(pixel.red) + ", " +
            std::to_string(pixel.green) + ", " + std::to_string(pixel.blue) + ")");
}

void testNonFiniteColourShadesBlack(std::string const& gman, std::string const& renderer, std::string const& ci) {
  const auto pixel = render(gman, renderer, ci, "finite");
  check(pixel.ok && pixel.red == 0 && pixel.green == 0 && pixel.blue == 0 && pixel.alpha == 255,
        renderer + ": Ci " + ci + " shades an opaque black pixel, got (" + std::to_string(pixel.red) + ", " +
            std::to_string(pixel.green) + ", " + std::to_string(pixel.blue) + ", " + std::to_string(pixel.alpha) + ")");
}

void testNanCornersBlendFromOpaque(std::string const& gman) {
  const auto tif = std::string("coverage_blend.tif");
  const auto rib = std::string("coverage_blend.rib");
  std::ofstream(rib) << "Display \"" << tif << "\" \"file\" \"rgba\"\n"
                     << "Format 40 40 1\n"
                     << "Projection \"perspective\" \"fov\" [30]\n"
                     << "Translate 0 0 5\n"
                     << "WorldBegin\n"
                     << "Color [1 0 0]\n"
                     << "ShadingRate 1000000\n"
                     << "Surface \"nonfinitesurface\" \"string oi\" [\"nanleft\"]\n"
                     << "Polygon \"P\" [-1 -1 0 1 -1 0 1 1 0 -1 1 0]\n"
                     << "WorldEnd\n";
  const auto result = runGman(gman, {"-r", "gmanzbuffer", rib});
  check(result.exitStatus == 0, "gmanzbuffer renders a face with NaN at some corners");
  for (auto const& expected : kBlendedAlpha) {
    const auto pixel = middleRowPixel(tif, expected.column);
    check(pixel.ok && std::abs(pixel.alpha - expected.alpha) <= kBlendTolerance,
          "column " + std::to_string(expected.column) + " reads alpha near " + std::to_string(expected.alpha) +
              ", got " + std::to_string(pixel.alpha));
  }
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <renderer>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto renderer = std::string(argv[2]);
  const auto tracesColour = renderer != "gmanpathtracer";

  testOpacity(gman, renderer, "finite", 255);
  testOpacity(gman, renderer, "nan", 255);
  testOpacity(gman, renderer, "inf", 255);
  testOpacity(gman, renderer, "-inf", 0);
  if (tracesColour) {
    testRedSurvivesNonFiniteOpacity(gman, renderer, "nan");
    testRedSurvivesNonFiniteOpacity(gman, renderer, "inf");
    testNonFiniteColourShadesBlack(gman, renderer, "nan");
    testNonFiniteColourShadesBlack(gman, renderer, "inf");
    testNonFiniteColourShadesBlack(gman, renderer, "-inf");
  }
  if (renderer == "gmanzbuffer") {
    testNanCornersBlendFromOpaque(gman);
  }
  return checkSummary(("coverage reads the same under " + renderer).c_str());
}
