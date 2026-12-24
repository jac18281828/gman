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
 * The one golden-image comparison path in this tree.
 * tests/lighting_test.cpp calls checkGoldenImage() below to compare a
 * rendered TIFF per channel against tests/rib/lights_golden.tif. Every
 * scene needing pixel-regression protection does the same instead of
 * writing a second comparison.
 *
 * Format: TIFF, matching the existing golden and every output driver this
 * renderer already exercises by default -- picking PNG instead would mean
 * converting a passing golden for no behavioral gain.
 *
 * Tolerance: per-channel over red, green, blue and alpha, not exact match
 * (RtFloat rasterization differs slightly between compilers and
 * platforms), plus a small allowed fraction
 * of mismatched pixels (a faceted tessellation boundary can shift by a
 * pixel between platforms at identical float precision -- a
 * tessellation-resolution artifact, not a shading regression;
 * silhouette_test.cpp already accepts an 8% geometric tolerance for the
 * same reason). GOLDEN_CHANNEL_TOL and GOLDEN_MAX_FRACTION below carry
 * values measured for tests/rib/lights.rib, reused tree-wide by every
 * call site.
 *
 * Background: a golden pixel is background when its alpha is 0. Where every
 * golden pixel in the square reaching BACKGROUND_REACH pixels each way is
 * background, the render must equal the golden in all four channels, with
 * no allowance: the background resolves from samples of exactly 0, so a
 * haze or a stray alpha of one level fails. A golden with no background has
 * nothing to guard. An 8-bit TIFF rounds an alpha of 1e-30 to 0, so no
 * golden here can show it.
 *
 * Framing: give a scene's subject a margin of real background, 5 to 10% of
 * the frame on each side. The allowance counts the whole frame, so empty
 * background widens the share of the subject that may be wrong.
 *
 * Regenerating a golden is legitimate only when the change that moved the
 * pixels is itself an intended, reviewed behavior change (a shading,
 * clipping or projection fix). Regenerate by rendering the scene with a
 * known-good gman and copying the output over the checked-in golden, then
 * inspect the diff image (see below) from the old golden one last time
 * before overwriting it, and say so in the commit message.
 */

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <string>
#include <vector>

#include <tiffio.h>

#include "check.h"

struct GmanImage {
  bool ok = false;
  uint32_t width = 0, height = 0;
  std::vector<uint32_t> raster;

  uint32_t at(uint32_t x, uint32_t y) const { return raster[y * width + x]; }
};

inline GmanImage readGmanTIFF(const std::string& path) {
  GmanImage img;
  TIFF* tif = TIFFOpen(path.c_str(), "r");
  if (tif == nullptr) {
    return img;
  }
  TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &img.width);
  TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &img.height);
  img.raster.resize(img.width * img.height);
  img.ok = TIFFReadRGBAImageOriented(tif, img.width, img.height, img.raster.data(), ORIENTATION_TOPLEFT, 0);
  TIFFClose(tif);
  return img;
}

// Red where a pixel failed, its grey level elsewhere -- so a failure shows
// where two images differ, not only that they do.
inline void writeGoldenDiffTIFF(std::string const& path, uint32_t width, uint32_t height,
                                std::vector<unsigned char> const& grey, std::vector<bool> const& failed) {
  auto* tif = TIFFOpen(path.c_str(), "w");
  if (tif == nullptr) {
    return;
  }
  TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, width);
  TIFFSetField(tif, TIFFTAG_IMAGELENGTH, height);
  TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, 3);
  TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 8);
  TIFFSetField(tif, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
  TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB);

  auto row = std::vector<unsigned char>(width * 3);
  for (auto y = uint32_t{0}; y < height; ++y) {
    for (auto x = uint32_t{0}; x < width; ++x) {
      const auto pixel = std::size_t{y} * width + x;
      if (failed[pixel]) {
        row[x * 3 + 0] = 255;
        row[x * 3 + 1] = 0;
        row[x * 3 + 2] = 0;
      } else {
        row[x * 3 + 0] = row[x * 3 + 1] = row[x * 3 + 2] = grey[pixel];
      }
    }
    TIFFWriteScanline(tif, row.data(), y, 0);
  }
  TIFFClose(tif);
}

// Measured 2026-09-07 on all five goldens, on the antialiased images the
// sample-buffer/filtering work regenerated: ubuntu-latest and macos-latest,
// each gcc and clang, plus the ubuntu/clang asan+ubsan debug leg. macOS
// (both compilers) matched every golden pixel exactly. Ubuntu (all three
// legs, identically) differed from lights_golden.tif and
// clipping_golden.tif by one pixel at delta 1 -- RtFloat rounding -- and
// from quadrics_golden.tif by up to six pixels reaching delta 57 -- a
// tessellation-boundary shift -- 0.0016% of that scene's 364000 pixels at
// worst. screenwindow and shaders matched exactly everywhere. Few pixels
// differing a lot, not many differing slightly: GOLDEN_CHANNEL_TOL
// separates the two (every rounding delta observed is 1; every
// boundary-shift delta above it clears 24). GOLDEN_MAX_FRACTION
// comfortably clears the measured 0.00055% (2/364000) worst case --
// headroom for a future compiler or runner change, not a number sized
// to a single defect.
constexpr int GOLDEN_CHANNEL_TOL = 24;
constexpr double GOLDEN_MAX_FRACTION = 0.001;
constexpr int BACKGROUND_REACH = 2;

// Flags the pixels with no covered pixel in the square reaching
// BACKGROUND_REACH pixels each way.
inline std::vector<bool> farFromCovered(std::vector<bool> const& covered, uint32_t width, uint32_t height) {
  const auto reach = uint32_t{BACKGROUND_REACH};
  auto guarded = std::vector<bool>(covered.size(), true);
  for (auto y = uint32_t{0}; y < height; ++y) {
    for (auto x = uint32_t{0}; x < width; ++x) {
      if (!covered[std::size_t{y} * width + x]) {
        continue;
      }
      for (auto ny = y - std::min(y, reach); ny <= std::min(y + reach, height - 1); ++ny) {
        for (auto nx = x - std::min(x, reach); nx <= std::min(x + reach, width - 1); ++nx) {
          guarded[std::size_t{ny} * width + nx] = false;
        }
      }
    }
  }
  return guarded;
}

inline bool beyondTolerance(uint32_t a, uint32_t b, int channelTol) {
  return std::abs(int(TIFFGetR(a)) - int(TIFFGetR(b))) > channelTol ||
         std::abs(int(TIFFGetG(a)) - int(TIFFGetG(b))) > channelTol ||
         std::abs(int(TIFFGetB(a)) - int(TIFFGetB(b))) > channelTol ||
         std::abs(int(TIFFGetA(a)) - int(TIFFGetA(b))) > channelTol;
}

// Reads actualPath and goldenPath, asserts matching dimensions, a per-channel
// comparison within tolerance and an exact background, and -- on failure --
// writes diffPath (in the current working directory, already the CMake test's
// own build-tree run directory) showing which pixels failed.
inline void checkGoldenImage(const std::string& actualPath, const std::string& goldenPath, int channelTol,
                             double maxFraction, const std::string& diffPath) {
  const auto actual = readGmanTIFF(actualPath);
  check(actual.ok, "golden image: TIFF read back (" + actualPath + ")");
  if (!actual.ok) {
    return;
  }

  const auto golden = readGmanTIFF(goldenPath);
  check(golden.ok, "golden image: TIFF read back (" + goldenPath + ")");
  if (!golden.ok) {
    return;
  }

  check(actual.width == golden.width && actual.height == golden.height,
        "golden image: dimensions match (" + goldenPath + ")");
  if (actual.width != golden.width || actual.height != golden.height) {
    return;
  }

  const auto total = golden.raster.size();
  auto covered = std::vector<bool>(total);
  for (auto i = std::size_t{0}; i < total; ++i) {
    covered[i] = TIFFGetA(golden.raster[i]) != 0;
  }
  const auto guarded = farFromCovered(covered, golden.width, golden.height);

  auto grey = std::vector<unsigned char>(total);
  auto failed = std::vector<bool>(total);
  auto mismatched = std::size_t{0};
  auto background = std::size_t{0};
  auto changed = std::size_t{0};
  for (auto i = std::size_t{0}; i < total; ++i) {
    const auto a = actual.raster[i];
    const auto g = golden.raster[i];
    const auto beyond = beyondTolerance(a, g, channelTol);
    const auto altered = guarded[i] && a != g;
    if (beyond) {
      ++mismatched;
    }
    if (guarded[i]) {
      ++background;
    }
    if (altered) {
      ++changed;
    }
    grey[i] = static_cast<unsigned char>(TIFFGetR(a));
    failed[i] = beyond || altered;
  }

  const auto fraction = static_cast<double>(mismatched) / static_cast<double>(total);
  const auto passed = fraction < maxFraction;
  check(passed, std::format("golden image: fewer than {:g}% of pixels differ from {} by more than {}/255 per channel "
                            "({}/{} differed)",
                            maxFraction * 100, goldenPath, channelTol, mismatched, total));
  check(changed == 0, std::format("golden image: the background matches {} exactly ({} of {} pixels differed)",
                                  goldenPath, changed, background));
  if (!passed || changed != 0) {
    writeGoldenDiffTIFF(diffPath, golden.width, golden.height, grey, failed);
  }
}
