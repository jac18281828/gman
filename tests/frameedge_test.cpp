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
 * Under gmanzbuffer and a 1 by 1 box filter, a surface outside the frame or
 * the crop paints nothing in it. The scenes are matte under an ambient light
 * alone.
 *
 * Outside the frame: an opaque quad that ends 0.3 pixels left of a 100 by 100
 * frame paints no pixel, under both projections and at 1 and 2 samples a
 * pixel.
 *
 * Crop against frame: an opaque quad that ends 0.3 pixels left of a crop, one
 * that starts half a pixel left of it and ends inside its first column, a
 * sphere that the crop's left edge cuts and one that its top edge cuts each
 * give the pixels of the uncropped render within 2 of 255.
 *
 * A tiny frame: an opaque quad with corners at x and y of +-1000 covers a 1 by
 * 1 frame whole, at 2 samples a pixel and under an orthographic camera, under
 * each of 60 screen windows from the raw output of a fixed-seed std::mt19937.
 */

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <fstream>
#include <random>
#include <string>

#include <tiffio.h>

#include "check.h"
#include "cropwindow.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr int frameSize = 100;
constexpr int channelTolerance = 2;
constexpr PixelBlock crop = {30, 20, 50, 60};
constexpr char const* orthographic = "Projection \"orthographic\"";
constexpr int windows = 60;
constexpr std::mt19937::result_type seed = 112;
constexpr char const* coveringQuad = "Polygon \"P\" [-1000 -1000 0  1000 -1000 0  1000 1000 0  -1000 1000 0]\n";

struct Outside {
  char const* projection;
  char const* request;
  char const* quad;
};

// Under Translate 0 0 5 both quads span columns -30 to -0.3 and rows 20 to 80: the perspective one at depth 5 and a
// field of view of 90 is the orthographic one scaled by 5.
constexpr auto outsides = std::array<Outside, 2>{
    Outside{"orthographic", orthographic, "Polygon \"P\" [-1.6 -0.6 0  -1.006 -0.6 0  -1.006 0.6 0  -1.6 0.6 0]\n"},
    Outside{"perspective", "Projection \"perspective\" \"fov\" [90]",
            "Polygon \"P\" [-8 -3 0  -5.03 -3 0  -5.03 3 0  -8 3 0]\n"},
};

struct Cut {
  char const* stem;
  char const* body;
};

// The crop's left edge is column 30, frame x -0.4, and its top edge row 20, frame y 0.6.
constexpr auto cuts = std::array<Cut, 4>{
    Cut{"quad_left_of_crop", "Polygon \"P\" [-0.8 -0.4 0  -0.406 -0.4 0  -0.406 0.4 0  -0.8 0.4 0]\n"},
    Cut{"quad_across_left_edge", "Polygon \"P\" [-0.41 -0.4 0  -0.386 -0.4 0  -0.386 0.4 0  -0.41 0.4 0]\n"},
    Cut{"sphere_on_left_edge", "Translate -0.55 0.072 0\nSphere 0.37 -0.37 0.37 360\n"},
    Cut{"sphere_on_top_edge", "Translate -0.006 0.445 0\nSphere 0.26 -0.26 0.26 360\n"},
};

std::string scene(std::string const& stem, int size, int samples, std::string const& view, std::string const& body) {
  return std::format("Display \"{}.tif\" \"file\" \"rgba\"\n"
                     "Format {} {} 1\n"
                     "PixelSamples {} {}\n"
                     "PixelFilter \"box\" 1 1\n"
                     "{}\n"
                     "Translate 0 0 5\n"
                     "WorldBegin\n"
                     "LightSource \"ambientlight\" 1 \"intensity\" [1]\n"
                     "Surface \"matte\" \"Ka\" [1] \"Kd\" [0]\n"
                     "{}"
                     "WorldEnd\n",
                     stem, size, size, samples, samples, view, body);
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

int channelDifference(std::uint32_t a, std::uint32_t b) {
  return std::max({std::abs(int(TIFFGetR(a)) - int(TIFFGetR(b))), std::abs(int(TIFFGetG(a)) - int(TIFFGetG(b))),
                   std::abs(int(TIFFGetB(a)) - int(TIFFGetB(b))), std::abs(int(TIFFGetA(a)) - int(TIFFGetA(b)))});
}

void testOutsideTheFrame(std::string const& gman) {
  for (auto const& outside : outsides) {
    for (const auto samples : {1, 2}) {
      const auto stem = std::format("outside_{}_{}", outside.projection, samples);
      const auto image = render(gman, stem, scene(stem, frameSize, samples, outside.request, outside.quad));
      if (!image.ok) {
        continue;
      }
      auto painted = 0;
      for (const auto pixel : image.raster) {
        painted += TIFFGetA(pixel) != 0 ? 1 : 0;
      }
      check(painted == 0, std::format("{}: a quad that ends left of the frame paints no pixel ({})", stem, painted));
    }
  }
}

void testCropAgainstFrame(std::string const& gman) {
  for (auto const& cut : cuts) {
    const auto stem = std::string(cut.stem);
    const auto fullStem = stem + "_full";
    const auto full = render(gman, fullStem, scene(fullStem, frameSize, 1, orthographic, cut.body));
    const auto partStem = stem + "_crop";
    const auto part = render(gman, partStem, croppedRib(scene(partStem, frameSize, 1, orthographic, cut.body), crop));
    const auto cropped = CroppedImage{part, crop};
    check(full.ok && cropped.ok(), stem + ": both renders have their sizes");
    if (!full.ok || !cropped.ok()) {
      continue;
    }

    auto differing = 0;
    for (auto y = crop.y; y < crop.y + crop.height; ++y) {
      for (auto x = crop.x; x < crop.x + crop.width; ++x) {
        differing += channelDifference(full.at(x, y), cropped.at(x, y)) > channelTolerance ? 1 : 0;
      }
    }
    check(differing == 0, std::format("{}: the crop gives the full frame's pixels ({} differ)", stem, differing));
  }
}

double draw(std::mt19937& engine, double low, double high) {
  const auto unit = static_cast<double>(engine()) / (static_cast<double>(std::mt19937::max()) + 1.0);
  return low + (high - low) * unit;
}

void testTinyFrame(std::string const& gman) {
  auto engine = std::mt19937(seed);
  auto uncovered = 0;
  for (auto window = 0; window < windows; ++window) {
    const auto left = draw(engine, -3.0, 1.0);
    const auto bottom = draw(engine, -3.0, 1.0);
    const auto width = draw(engine, 0.3, 3.0);
    const auto height = draw(engine, 0.3, 3.0);
    const auto view =
        std::format("{}\nScreenWindow {} {} {} {}", orthographic, left, left + width, bottom, bottom + height);
    const auto stem = std::format("tiny_{}", window);
    const auto image = render(gman, stem, scene(stem, 1, 2, view, coveringQuad));
    if (!image.ok || TIFFGetA(image.raster.front()) != 255) {
      ++uncovered;
    }
  }
  check(uncovered == 0, std::format("tiny: a quad covers a 1 by 1 frame under each of {} screen windows ({} do not)",
                                    windows, uncovered));
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <gman-binary>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  testOutsideTheFrame(gman);
  testCropAgainstFrame(gman);
  testTinyFrame(gman);

  return checkSummary("frame edge holds");
}
