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
 * What a test that renders one scene two ways shares: the render, the RMS
 * difference of the two pictures, and the textures it writes itself.
 */

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <numbers>
#include <random>
#include <string>
#include <vector>

#include <tiffio.h>

#include "check.h"
#include "goldenimage.h"
#include "rungman.h"

inline constexpr uint32_t kStrandTexels = 512;
inline constexpr int kStrandCount = 46;

inline void writeText(std::string const& path, std::string const& contents) {
  auto file = std::ofstream(path, std::ios::binary | std::ios::trunc);
  file << contents;
}

// Renders rib, which displays to name.tif, under renderer and reads the picture.
inline GmanImage render(std::string const& gman, std::string const& renderer, std::string const& name,
                        std::string const& rib) {
  writeText(name + ".rib", rib);
  const auto run = runGman(gman, {"-r", renderer, name + ".rib"});
  check(run.exitStatus == 0, name + " renders under " + renderer);
  return readGmanTIFF(name + ".tif");
}

// The squared difference of two pixels over their four channels, each from 0 to 1.
inline double squaredDifference(uint32_t a, uint32_t b) {
  const auto channel = [](int x, int y) { return (x - y) / 255.0; };
  const auto red = channel(TIFFGetR(a), TIFFGetR(b));
  const auto green = channel(TIFFGetG(a), TIFFGetG(b));
  const auto blue = channel(TIFFGetB(a), TIFFGetB(b));
  const auto alpha = channel(TIFFGetA(a), TIFFGetA(b));
  return red * red + green * green + blue * blue + alpha * alpha;
}

// The RMS difference of two pictures, from 0 to 1; 1 where either is missing or their sizes differ.
inline double rms(GmanImage const& a, GmanImage const& b) {
  if (!a.ok || !b.ok || a.raster.size() != b.raster.size()) {
    return 1.0;
  }
  auto sum = 0.0;
  for (auto i = std::size_t{0}; i < a.raster.size(); ++i) {
    sum += squaredDifference(a.raster[i], b.raster[i]);
  }
  return std::sqrt(sum / (4.0 * static_cast<double>(a.raster.size())));
}

// Writes an RGB TIFF of width by height texels from pixels, three bytes a texel, its top row first.
inline bool writeRgb(std::string const& path, uint32_t width, uint32_t height, std::vector<unsigned char>& pixels) {
  auto* tif = TIFFOpen(path.c_str(), "w");
  if (tif == nullptr) {
    return false;
  }
  TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, width);
  TIFFSetField(tif, TIFFTAG_IMAGELENGTH, height);
  TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 8);
  TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, 3);
  TIFFSetField(tif, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
  TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB);
  TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, 1);
  auto ok = true;
  for (auto y = uint32_t{0}; y < height && ok; ++y) {
    ok = TIFFWriteScanline(tif, pixels.data() + std::size_t{3} * width * y, y, 0) >= 0;
  }
  TIFFClose(tif);
  return ok;
}

// Writes a grey map of side texels a side, its texel (x, y) greyAt(x, y).
template <typename Grey> inline void writeGrey(std::string const& path, uint32_t side, Grey const& greyAt) {
  auto pixels = std::vector<unsigned char>();
  for (auto y = uint32_t{0}; y < side; ++y) {
    for (auto x = uint32_t{0}; x < side; ++x) {
      pixels.insert(pixels.end(), 3, static_cast<unsigned char>(greyAt(x, y)));
    }
  }
  check(writeRgb(path, side, side, pixels), path + " writes");
}

// Writes strand-colour.tif and strand-opacity.tif: an opacity map of wavy vertical
// strands, 3 to 9 texels wide, over kStrandTexels a side, and the colour of the
// strand on top at each texel.
inline void writeStrandMaps() {
  auto rng = std::mt19937(3);
  const auto uniform = [&rng](double lo, double hi) { return lo + (hi - lo) * (rng() / 4294967296.0); };
  const auto size = static_cast<double>(kStrandTexels);
  auto opacity = std::vector<double>(std::size_t{kStrandTexels} * kStrandTexels, 0.0);
  auto tone = opacity;
  for (auto strand = 0; strand < kStrandCount; ++strand) {
    const auto middle = uniform(0.0, size);
    const auto sway = uniform(2.0, 8.0);
    const auto waves = uniform(0.5, 2.0);
    const auto phase = uniform(0.0, 1.0);
    const auto half = uniform(1.5, 4.5);
    const auto shade = uniform(0.25, 1.0);
    for (auto y = uint32_t{0}; y < kStrandTexels; ++y) {
      const auto centre = middle + sway * std::sin(2.0 * std::numbers::pi * (y / size * waves + phase));
      for (auto x = uint32_t{0}; x < kStrandTexels; ++x) {
        const auto across = std::fabs(std::remainder(x - centre, size));
        const auto cover = std::clamp(half - across + 0.5, 0.0, 1.0);
        const auto at = std::size_t{kStrandTexels} * y + x;
        if (cover > opacity[at]) {
          tone[at] = shade;
          opacity[at] = cover;
        }
      }
    }
  }
  auto colour = std::vector<unsigned char>();
  auto alpha = std::vector<unsigned char>();
  for (auto i = std::size_t{0}; i < opacity.size(); ++i) {
    for (const auto tint : {0.75, 0.5, 0.6}) {
      colour.push_back(static_cast<unsigned char>(255.0 * tint * tone[i]));
      alpha.push_back(static_cast<unsigned char>(255.0 * opacity[i]));
    }
  }
  check(writeRgb("strand-colour.tif", kStrandTexels, kStrandTexels, colour) &&
            writeRgb("strand-opacity.tif", kStrandTexels, kStrandTexels, alpha),
        "strands: the maps write");
}
