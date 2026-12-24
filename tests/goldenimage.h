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
 * Sample type: each file's BitsPerSample and SampleFormat tags, defaulted as
 * libtiff defaults them, give it. A render and its golden are both 8-bit
 * unsigned or both 32-bit float of four samples a pixel; any other pair fails.
 * A scene stores its golden as float, with `Quantize "rgba" 0 0 0 0`, when
 * the golden has to show a value above 1, an exact 0 or a shift below the
 * 8-bit tolerance.
 *
 * 8-bit tolerance: per-channel over red, green, blue and alpha, not exact match
 * (RtFloat rasterization differs slightly between compilers and
 * platforms), plus a small allowed fraction
 * of mismatched pixels (a faceted tessellation boundary can shift by a
 * pixel between platforms at identical float precision -- a
 * tessellation-resolution artifact, not a shading regression;
 * silhouette_test.cpp already accepts an 8% geometric tolerance for the
 * same reason). GOLDEN_CHANNEL_TOL and GOLDEN_MAX_FRACTION below carry
 * values measured on 8-bit goldens, reused tree-wide by every call site.
 *
 * Float tolerance: two samples match when both are finite and
 * |actual - golden| <= GOLDEN_FLOAT_TOL + GOLDEN_FLOAT_TOL * |golden|. On the
 * float goldens' scenes, gcc 16, an unoptimized clang build and gcc 14 on
 * arm64 Linux differ from clang by at most 1.9e-6: GOLDEN_FLOAT_TOL is 50
 * times that and a hundredth of a 1% shift in brightness. Float images share
 * the GOLDEN_MAX_FRACTION allowance, since a silhouette may move by a pixel
 * between platforms. A NaN or an infinity in either image fails whatever the
 * allowance.
 *
 * Background: a golden pixel is background when its alpha is 0. Where every
 * golden pixel in the square reaching BACKGROUND_REACH pixels each way is
 * background, the render must equal the golden in all four channels, with
 * no allowance: the background resolves from samples of exactly 0, so a
 * haze or a stray alpha fails. A golden with no background has nothing to
 * guard. An 8-bit TIFF rounds an alpha of 1e-30 to 0; a float one holds it.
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
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <optional>
#include <string>
#include <vector>

#include <tiffio.h>

#include "check.h"
#include "floattiff.h"

constexpr float GOLDEN_FLOAT_TOL = 1e-4f;
constexpr int GOLDEN_FLOAT_CHANNELS = 4;

struct GoldenSampleType {
  uint16_t bits = 0;
  uint16_t format = SAMPLEFORMAT_UINT;

  bool operator==(GoldenSampleType const&) const = default;
};

constexpr auto GOLDEN_BYTE_SAMPLES = GoldenSampleType{8, SAMPLEFORMAT_UINT};
constexpr auto GOLDEN_FLOAT_SAMPLES = GoldenSampleType{32, SAMPLEFORMAT_IEEEFP};

struct GmanImage {
  bool ok = false;
  uint32_t width = 0, height = 0;
  std::vector<uint32_t> raster;

  uint32_t at(uint32_t x, uint32_t y) const { return raster[y * width + x]; }
};

// The sample type the file's tags give; nothing when the file does not open.
inline std::optional<GoldenSampleType> readSampleType(std::string const& path) {
  auto* tif = TIFFOpen(path.c_str(), "r");
  if (tif == nullptr) {
    return std::nullopt;
  }
  auto type = GoldenSampleType{};
  TIFFGetFieldDefaulted(tif, TIFFTAG_BITSPERSAMPLE, &type.bits);
  TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLEFORMAT, &type.format);
  TIFFClose(tif);
  return type;
}

inline std::string sampleTypeName(GoldenSampleType type) {
  switch (type.format) {
  case SAMPLEFORMAT_UINT:
    return std::format("{}-bit unsigned", type.bits);
  case SAMPLEFORMAT_INT:
    return std::format("{}-bit signed", type.bits);
  case SAMPLEFORMAT_IEEEFP:
    return std::format("{}-bit float", type.bits);
  default:
    return std::format("{}-bit of sample format {}", type.bits, type.format);
  }
}

// Why a render and a golden of these types do not compare; nothing when they do.
inline std::optional<std::string> sampleTypeRefusal(std::string const& actualPath, GoldenSampleType actual,
                                                    std::string const& goldenPath, GoldenSampleType golden) {
  if (actual != golden) {
    return std::format("golden image: {} is {} and {} is {}", actualPath, sampleTypeName(actual), goldenPath,
                       sampleTypeName(golden));
  }
  if (golden != GOLDEN_BYTE_SAMPLES && golden != GOLDEN_FLOAT_SAMPLES) {
    return std::format("golden image: {} and {} are {}, and a golden is 8-bit unsigned or 32-bit float", actualPath,
                       goldenPath, sampleTypeName(golden));
  }
  return std::nullopt;
}

// A float sample as an 8-bit one: clamped to [0, 1], and 0 for a NaN.
inline unsigned char byteLevel(float sample) {
  if (std::isnan(sample)) {
    return 0;
  }
  return static_cast<unsigned char>(std::lround(std::clamp(sample, 0.0f, 1.0f) * 255.0f));
}

// Four float samples packed as TIFFReadRGBAImage packs a pixel, red lowest.
inline uint32_t packRGBA(float const* samples) {
  auto packed = uint32_t{0};
  for (auto c = 0; c < GOLDEN_FLOAT_CHANNELS; ++c) {
    packed |= uint32_t{byteLevel(samples[c])} << (8 * c);
  }
  return packed;
}

// A float image of four samples a pixel in 8 bits, not ok when a sample is not
// finite.
inline GmanImage readFloatAsGmanImage(std::string const& path) {
  const auto source = readTIFFFloat(path);
  const auto finite = std::ranges::all_of(source.data, [](float sample) { return std::isfinite(sample); });
  auto img = GmanImage();
  if (!source.ok || source.samplesPerPixel != GOLDEN_FLOAT_CHANNELS || !finite) {
    return img;
  }
  img.width = static_cast<uint32_t>(source.width);
  img.height = static_cast<uint32_t>(source.height);
  img.raster.resize(std::size_t{img.width} * img.height);
  for (auto i = std::size_t{0}; i < img.raster.size(); ++i) {
    img.raster[i] = packRGBA(&source.data[i * GOLDEN_FLOAT_CHANNELS]);
  }
  img.ok = true;
  return img;
}

inline GmanImage readGmanTIFF(const std::string& path) {
  if (readSampleType(path) == GOLDEN_FLOAT_SAMPLES) {
    return readFloatAsGmanImage(path);
  }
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

inline int largestChannelDifference(uint32_t a, uint32_t b) {
  return std::max({std::abs(int(TIFFGetR(a)) - int(TIFFGetR(b))), std::abs(int(TIFFGetG(a)) - int(TIFFGetG(b))),
                   std::abs(int(TIFFGetB(a)) - int(TIFFGetB(b))), std::abs(int(TIFFGetA(a)) - int(TIFFGetA(b)))});
}

inline bool floatsMatch(float actual, float golden) {
  return std::isfinite(actual) && std::isfinite(golden) &&
         std::fabs(actual - golden) <= GOLDEN_FLOAT_TOL + GOLDEN_FLOAT_TOL * std::fabs(golden);
}

// One pixel of a render against the same pixel of its golden.
struct GoldenPixel {
  bool beyond = false;    // a channel past the tolerance
  bool differs = false;   // a channel not exactly equal
  bool nonFinite = false; // a NaN or an infinity in either image
  float largest = 0.0f;   // the largest finite difference of a channel
  unsigned char grey = 0; // the render's red, as the diff picture shows it
};

inline GoldenPixel comparePixel(uint32_t actual, uint32_t golden, int channelTol) {
  const auto largest = largestChannelDifference(actual, golden);
  return {.beyond = largest > channelTol,
          .differs = actual != golden,
          .largest = static_cast<float>(largest),
          .grey = static_cast<unsigned char>(TIFFGetR(actual))};
}

inline void addChannel(GoldenPixel& pixel, float actual, float golden) {
  pixel.beyond = pixel.beyond || !floatsMatch(actual, golden);
  pixel.differs = pixel.differs || actual != golden;
  if (!std::isfinite(actual) || !std::isfinite(golden)) {
    pixel.nonFinite = true;
    return;
  }
  pixel.largest = std::max(pixel.largest, std::fabs(actual - golden));
}

inline GoldenPixel comparePixel(float const* actual, float const* golden) {
  auto pixel = GoldenPixel{.grey = byteLevel(actual[0])};
  for (auto c = 0; c < GOLDEN_FLOAT_CHANNELS; ++c) {
    addChannel(pixel, actual[c], golden[c]);
  }
  return pixel;
}

// What a comparison of two images of one size counts, and the two planes of its
// diff picture.
struct GoldenComparison {
  std::size_t total = 0;
  std::size_t mismatched = 0;
  std::size_t nonFinite = 0;
  std::size_t background = 0;
  std::size_t changed = 0;
  float largest = 0.0f;
  std::vector<unsigned char> grey;
  std::vector<bool> failed;
};

// Adds pixel i to the counts. A guarded pixel is background, which has to be
// exact.
inline void countPixel(GoldenComparison& comparison, std::size_t i, GoldenPixel const& pixel, bool guarded) {
  const auto altered = guarded && pixel.differs;
  if (pixel.beyond) {
    ++comparison.mismatched;
  }
  if (pixel.nonFinite) {
    ++comparison.nonFinite;
  }
  if (guarded) {
    ++comparison.background;
  }
  if (altered) {
    ++comparison.changed;
  }
  comparison.largest = std::max(comparison.largest, pixel.largest);
  comparison.grey[i] = pixel.grey;
  comparison.failed[i] = pixel.beyond || altered;
}

// Counts pixelAt(i) over every pixel, `covered` being the golden's coverage.
template <typename PixelAt>
GoldenComparison compareEachPixel(std::vector<bool> const& covered, uint32_t width, uint32_t height, PixelAt pixelAt) {
  const auto guarded = farFromCovered(covered, width, height);
  const auto total = covered.size();
  auto comparison =
      GoldenComparison{.total = total, .grey = std::vector<unsigned char>(total), .failed = std::vector<bool>(total)};
  for (auto i = std::size_t{0}; i < total; ++i) {
    countPixel(comparison, i, pixelAt(i), guarded[i]);
  }
  return comparison;
}

// Compares two 8-bit images of one size.
inline GoldenComparison compareGolden(GmanImage const& actual, GmanImage const& golden, int channelTol) {
  auto covered = std::vector<bool>(golden.raster.size());
  for (auto i = std::size_t{0}; i < covered.size(); ++i) {
    covered[i] = TIFFGetA(golden.raster[i]) != 0;
  }
  return compareEachPixel(covered, golden.width, golden.height,
                          [&](std::size_t i) { return comparePixel(actual.raster[i], golden.raster[i], channelTol); });
}

// Compares two float images of one size and four samples a pixel.
inline GoldenComparison compareGolden(FloatImage const& actual, FloatImage const& golden) {
  auto covered = std::vector<bool>(golden.data.size() / GOLDEN_FLOAT_CHANNELS);
  for (auto i = std::size_t{0}; i < covered.size(); ++i) {
    covered[i] = golden.data[i * GOLDEN_FLOAT_CHANNELS + 3] != 0.0f;
  }
  const auto width = static_cast<uint32_t>(golden.width);
  const auto height = static_cast<uint32_t>(golden.height);
  return compareEachPixel(covered, width, height, [&](std::size_t i) {
    const auto first = i * GOLDEN_FLOAT_CHANNELS;
    return comparePixel(&actual.data[first], &golden.data[first]);
  });
}

// Asserts that both images read back, at one size.
template <typename Image>
bool readBackAtOneSize(Image const& actual, std::string const& actualPath, Image const& golden,
                       std::string const& goldenPath) {
  check(actual.ok, "golden image: TIFF read back (" + actualPath + ")");
  check(golden.ok, "golden image: TIFF read back (" + goldenPath + ")");
  if (!actual.ok || !golden.ok) {
    return false;
  }
  const auto sameSize = actual.width == golden.width && actual.height == golden.height;
  check(sameSize, "golden image: dimensions match (" + goldenPath + ")");
  return sameSize;
}

// Asserts the allowance, the exact background and that every sample is finite;
// a failure writes diffPath.
inline void checkComparison(GoldenComparison const& comparison, uint32_t width, uint32_t height,
                            std::string const& goldenPath, std::string const& tolerance, double maxFraction,
                            std::string const& diffPath) {
  const auto fraction = static_cast<double>(comparison.mismatched) / static_cast<double>(comparison.total);
  const auto passed = fraction < maxFraction;
  check(passed, std::format("golden image: fewer than {:g}% of pixels differ from {} by more than {} per channel "
                            "({}/{} differed, largest difference {:g})",
                            maxFraction * 100, goldenPath, tolerance, comparison.mismatched, comparison.total,
                            comparison.largest));
  check(comparison.changed == 0,
        std::format("golden image: the background matches {} exactly ({} of {} pixels differed)", goldenPath,
                    comparison.changed, comparison.background));
  check(comparison.nonFinite == 0,
        std::format("golden image: every sample of the render and of {} is finite ({} pixels held one that is not)",
                    goldenPath, comparison.nonFinite));
  if (!passed || comparison.changed != 0 || comparison.nonFinite != 0) {
    writeGoldenDiffTIFF(diffPath, width, height, comparison.grey, comparison.failed);
  }
}

inline void checkByteGolden(std::string const& actualPath, std::string const& goldenPath, int channelTol,
                            double maxFraction, std::string const& diffPath) {
  const auto actual = readGmanTIFF(actualPath);
  const auto golden = readGmanTIFF(goldenPath);
  if (!readBackAtOneSize(actual, actualPath, golden, goldenPath)) {
    return;
  }
  checkComparison(compareGolden(actual, golden, channelTol), golden.width, golden.height, goldenPath,
                  std::format("{}/255", channelTol), maxFraction, diffPath);
}

inline void checkFloatGolden(std::string const& actualPath, std::string const& goldenPath, double maxFraction,
                             std::string const& diffPath) {
  const auto actual = readTIFFFloat(actualPath);
  const auto golden = readTIFFFloat(goldenPath);
  if (!readBackAtOneSize(actual, actualPath, golden, goldenPath)) {
    return;
  }
  const auto rgba = actual.samplesPerPixel == GOLDEN_FLOAT_CHANNELS && golden.samplesPerPixel == GOLDEN_FLOAT_CHANNELS;
  check(rgba, std::format("golden image: four samples a pixel ({} holds {}, {} holds {})", actualPath,
                          actual.samplesPerPixel, goldenPath, golden.samplesPerPixel));
  if (!rgba) {
    return;
  }
  checkComparison(compareGolden(actual, golden), static_cast<uint32_t>(golden.width),
                  static_cast<uint32_t>(golden.height), goldenPath,
                  std::format("{:g} + {:g} x |golden|", GOLDEN_FLOAT_TOL, GOLDEN_FLOAT_TOL), maxFraction, diffPath);
}

// Asserts that actualPath matches goldenPath at the sample type the two files
// give: one size, every pixel within that type's tolerance but for maxFraction
// of them, and an exact background. channelTol is the 8-bit tolerance. A
// failure writes diffPath (in the current working directory, already the CMake
// test's own build-tree run directory) showing which pixels failed.
inline void checkGoldenImage(const std::string& actualPath, const std::string& goldenPath, int channelTol,
                             double maxFraction, const std::string& diffPath) {
  const auto actualType = readSampleType(actualPath);
  const auto goldenType = readSampleType(goldenPath);
  if (!actualType || !goldenType) {
    check(actualType.has_value(), "golden image: TIFF read back (" + actualPath + ")");
    check(goldenType.has_value(), "golden image: TIFF read back (" + goldenPath + ")");
    return;
  }
  const auto refusal = sampleTypeRefusal(actualPath, *actualType, goldenPath, *goldenType);
  if (refusal) {
    check(false, *refusal);
    return;
  }
  if (*goldenType == GOLDEN_FLOAT_SAMPLES) {
    checkFloatGolden(actualPath, goldenPath, maxFraction, diffPath);
    return;
  }
  checkByteGolden(actualPath, goldenPath, channelTol, maxFraction, diffPath);
}
