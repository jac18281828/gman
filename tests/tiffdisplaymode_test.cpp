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
 * gman::OutputTIFF::save against its DisplayMode contract: "rgb" writes
 * three samples and no ExtraSamples tag; "rgba" keeps four and tags the
 * fourth EXTRASAMPLE_ASSOCALPHA; "a" writes one MinIsBlack sample, the
 * coverage, with no ExtraSamples tag, at 8 bits, at 16 bits and as float;
 * "z", "az" and "rgbaz" need depth, which no
 * driver writes, so save throws RIE_UNIMPLEMENT and leaves no file. Reads
 * the produced files back with libtiff directly (tests/ is exempt from AGENTS.md's one-includer rule
 * for tiffio.h).
 */

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "check.h"
#include "gmanerror.h"
#include "gmanoutputtiff.h"
#include "ri.h"

extern "C" {
#include <tiffio.h>
}

namespace {

void checkRGBFile(char const* path) {
  std::remove(path);
  auto output = gman::OutputTIFF(path, 2, 2);
  output.save(GMANOutput::RGB, 1.0, 1.0, GMANQuantize{255, 0, 255, 0.5});

  auto* tif = TIFFOpen(path, "r");
  check(tif != nullptr, "rgb: file opens");
  if (tif == nullptr) {
    return;
  }

  auto samplesPerPixel = uint16_t{0};
  TIFFGetField(tif, TIFFTAG_SAMPLESPERPIXEL, &samplesPerPixel);
  check(samplesPerPixel == 3, "rgb: SamplesPerPixel is 3");

  auto photometric = uint16_t{0};
  TIFFGetField(tif, TIFFTAG_PHOTOMETRIC, &photometric);
  check(photometric == PHOTOMETRIC_RGB, "rgb: Photometric is RGB");

  auto extraCount = uint16_t{0};
  auto* extraTypes = static_cast<uint16_t*>(nullptr);
  const auto hasExtra = TIFFGetField(tif, TIFFTAG_EXTRASAMPLES, &extraCount, &extraTypes);
  check(!hasExtra, "rgb: no ExtraSamples tag");

  TIFFClose(tif);
}

void checkRGBAFile(char const* path) {
  std::remove(path);
  auto output = gman::OutputTIFF(path, 2, 2);
  output.save(GMANOutput::RGBA, 1.0, 1.0, GMANQuantize{255, 0, 255, 0.5});

  auto* tif = TIFFOpen(path, "r");
  check(tif != nullptr, "rgba: file opens");
  if (tif == nullptr) {
    return;
  }

  auto samplesPerPixel = uint16_t{0};
  TIFFGetField(tif, TIFFTAG_SAMPLESPERPIXEL, &samplesPerPixel);
  check(samplesPerPixel == 4, "rgba: SamplesPerPixel is 4");

  auto photometric = uint16_t{0};
  TIFFGetField(tif, TIFFTAG_PHOTOMETRIC, &photometric);
  check(photometric == PHOTOMETRIC_RGB, "rgba: Photometric is RGB");

  auto extraCount = uint16_t{0};
  auto* extraTypes = static_cast<uint16_t*>(nullptr);
  const auto hasExtra = TIFFGetField(tif, TIFFTAG_EXTRASAMPLES, &extraCount, &extraTypes);
  check(hasExtra != 0, "rgba: ExtraSamples tag is present");
  check(extraCount == 1, "rgba: ExtraSamples names exactly one sample");
  check(hasExtra != 0 && extraCount == 1 && extraTypes[0] == EXTRASAMPLE_ASSOCALPHA,
        "rgba: the one ExtraSamples value is EXTRASAMPLE_ASSOCALPHA");

  TIFFClose(tif);
}

// A pixel whose red, 0.2, differs from its coverage, (0.2 + 0.5 + 0.8) / 3 =
// 0.5, so a driver that writes the red channel in coverage's place reads wrong.
void fillCoverageDiffersFromRed(gman::OutputTIFF& output) {
  output.setPixel(0, 0, GMANColor(0.2f, 0.3f, 0.4f));
  output.setAlpha(0, 0, GMANAlpha(0.2f, 0.5f, 0.8f));
}

void checkAFile(char const* label, char const* path, GMANQuantize const& request, double expected, double tolerance) {
  std::remove(path);
  auto output = gman::OutputTIFF(path, 2, 2);
  fillCoverageDiffersFromRed(output);
  output.save(GMANOutput::A, 1.0, 1.0, request);

  auto* tif = TIFFOpen(path, "r");
  check(tif != nullptr, std::string(label) + ": file opens");
  if (tif == nullptr) {
    return;
  }

  auto samplesPerPixel = uint16_t{0};
  TIFFGetField(tif, TIFFTAG_SAMPLESPERPIXEL, &samplesPerPixel);
  check(samplesPerPixel == 1, std::string(label) + ": SamplesPerPixel is 1");

  auto photometric = uint16_t{0};
  TIFFGetField(tif, TIFFTAG_PHOTOMETRIC, &photometric);
  check(photometric == PHOTOMETRIC_MINISBLACK, std::string(label) + ": Photometric is MinIsBlack");

  auto extraCount = uint16_t{0};
  auto* extraTypes = static_cast<uint16_t*>(nullptr);
  const auto hasExtra = TIFFGetField(tif, TIFFTAG_EXTRASAMPLES, &extraCount, &extraTypes);
  check(hasExtra == 0 || extraCount == 0, std::string(label) + ": no ExtraSamples tag");

  auto bitsPerSample = uint16_t{0};
  TIFFGetField(tif, TIFFTAG_BITSPERSAMPLE, &bitsPerSample);
  auto row = std::vector<unsigned char>(static_cast<std::size_t>(TIFFScanlineSize(tif)));
  check(TIFFReadScanline(tif, row.data(), 0, 0) >= 0, std::string(label) + ": first row reads");
  auto actual = 0.0;
  if (bitsPerSample == 8) {
    actual = row[0];
  } else if (bitsPerSample == 16) {
    auto word = uint16_t{0};
    std::memcpy(&word, row.data(), sizeof(word));
    actual = word;
  } else {
    auto sample = 0.0f;
    std::memcpy(&sample, row.data(), sizeof(sample));
    actual = sample;
  }
  check(std::fabs(actual - expected) <= tolerance, std::string(label) + ": pixel (0, 0) reads " +
                                                       std::to_string(actual) + " (expected " +
                                                       std::to_string(expected) + ")");

  TIFFClose(tif);
}

void checkDepthRefused(char const* path) {
  std::remove(path);
  auto output = gman::OutputTIFF(path, 2, 2);
  auto code = RtInt{0};
  auto severity = RtInt{0};
  try {
    output.save(GMANOutput::Z, 1.0, 1.0, GMANQuantize{255, 0, 255, 0.5});
  } catch (GMANError const& error) {
    code = error.getCode();
    severity = error.getSeverity();
  }
  check(code == RIE_UNIMPLEMENT && severity == RIE_ERROR, "z: save throws RIE_UNIMPLEMENT at RIE_ERROR");
  auto* const file = std::fopen(path, "rb");
  check(file == nullptr, "z: save leaves no file");
  if (file != nullptr) {
    std::fclose(file);
  }
}

} // namespace

int main() {
  checkRGBFile("rgb.tif");
  checkRGBAFile("rgba.tif");
  checkAFile("a 8 bits", "a8.tif", GMANQuantize{255, 0, 255, 0}, 128, 0);
  checkAFile("a 16 bits", "a16.tif", GMANQuantize{65535, 0, 65535, 0}, 32768, 0);
  checkAFile("a float", "afloat.tif", GMANQuantize{0, 0, 0, 0}, 0.5, 1e-6);
  checkDepthRefused("z.tif");

  return checkSummary("tiffdisplaymode holds");
}
