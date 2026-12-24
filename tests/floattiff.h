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
 * A 32-bit IEEE float TIFF, read back sample for sample.
 */

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <tiffio.h>

// A 32-bit IEEE float TIFF's samples, as libtiff decodes them, with the tags
// that say how they are stored.
struct FloatImage {
  bool ok = false;
  int width = 0, height = 0;
  int samplesPerPixel = 0;
  int bitsPerSample = 0;
  int sampleFormat = SAMPLEFORMAT_UINT;
  std::vector<float> data;

  float at(int x, int y, int channel) const {
    return data[(std::size_t)(y * width + x) * (std::size_t)samplesPerPixel + (std::size_t)channel];
  }
};

inline FloatImage readTIFFFloat(std::string const& path) {
  auto img = FloatImage{};
  auto* tif = TIFFOpen(path.c_str(), "r");
  if (tif == nullptr) {
    return img;
  }

  auto width = uint32_t{0};
  auto height = uint32_t{0};
  auto samplesPerPixel = uint16_t{0};
  auto bitsPerSample = uint16_t{0};
  auto sampleFormat = uint16_t{SAMPLEFORMAT_UINT};
  TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &width);
  TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &height);
  TIFFGetField(tif, TIFFTAG_SAMPLESPERPIXEL, &samplesPerPixel);
  TIFFGetField(tif, TIFFTAG_BITSPERSAMPLE, &bitsPerSample);
  TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLEFORMAT, &sampleFormat);

  img.width = (int)width;
  img.height = (int)height;
  img.samplesPerPixel = samplesPerPixel;
  img.bitsPerSample = bitsPerSample;
  img.sampleFormat = sampleFormat;
  if (bitsPerSample != 32 || sampleFormat != SAMPLEFORMAT_IEEEFP) {
    TIFFClose(tif);
    return img;
  }

  const auto rowSamples = (std::size_t)width * (std::size_t)samplesPerPixel;
  auto scanline = std::vector<float>(rowSamples);
  img.data.resize((std::size_t)height * rowSamples);
  auto ok = (std::size_t)TIFFScanlineSize(tif) == rowSamples * sizeof(float);
  for (auto y = uint32_t{0}; ok && y < height; ++y) {
    if (TIFFReadScanline(tif, scanline.data(), y) < 0) {
      ok = false;
      break;
    }
    std::copy(scanline.begin(), scanline.end(), img.data.begin() + (std::ptrdiff_t)((std::size_t)y * rowSamples));
  }
  TIFFClose(tif);

  img.ok = ok;
  return img;
}
