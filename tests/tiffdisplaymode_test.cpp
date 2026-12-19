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
 * fourth EXTRASAMPLE_ASSOCALPHA; "z", "az" and "rgbaz" need depth, which no
 * driver writes, so save throws RIE_UNIMPLEMENT and leaves no file. Reads
 * the produced files back with libtiff directly (tests/ is exempt from AGENTS.md's one-includer rule
 * for tiffio.h).
 */

#include <cstdio>

#include "check.h"
#include "gmanerror.h"
#include "gmanoutputtiff.h"
#include "ri.h"

extern "C" {
#include <tiffio.h>
}

namespace {

void checkRGBFile(char const* path) {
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
  checkDepthRefused("z.tif");

  return checkSummary("tiffdisplaymode holds");
}
