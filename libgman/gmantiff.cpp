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

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "gmanoutputtiff.h"
#include "gmantiff.h"

// The tree's one <tiffio.h>. Every other production file reaches a TIFF only
// through the classes above, so a libtiff symbol appearing anywhere else is
// a leak, not a convenience.
extern "C" {
#include <tiffio.h>
}

namespace gman {

namespace {

// gman's own six-way Compression, mapped to libtiff's constants -- the one
// switch every writer shares instead of one copy per caller.
uint16_t libtiffCompression(OutputTIFF::Compression compression) {
  switch (compression) {
  case OutputTIFF::NONE:
    return COMPRESSION_NONE;
  case OutputTIFF::PACKBITS:
    return COMPRESSION_PACKBITS;
  case OutputTIFF::LZW:
    return COMPRESSION_LZW;
  case OutputTIFF::CCITTRLE:
    return COMPRESSION_CCITTRLE;
  case OutputTIFF::CCITTFAX3:
    return COMPRESSION_CCITTFAX3;
  case OutputTIFF::CCITTFAX4:
    return COMPRESSION_CCITTFAX4;
  }
  return COMPRESSION_NONE;
}

// Whether the file carries exactly one associated-alpha extra sample.
bool hasOnlyAssociatedAlpha(TIFF* handle) {
  auto count = std::uint16_t{0};
  auto const* types = static_cast<std::uint16_t const*>(nullptr);
  return TIFFGetField(handle, TIFFTAG_EXTRASAMPLES, &count, &types) != 0 && count == 1 && types != nullptr &&
         types[0] == EXTRASAMPLE_ASSOCALPHA;
}

// Whether the file carries no extra samples.
bool hasNoExtraSamples(TIFF* handle) {
  auto count = std::uint16_t{0};
  auto const* types = static_cast<std::uint16_t const*>(nullptr);
  return TIFFGetField(handle, TIFFTAG_EXTRASAMPLES, &count, &types) == 0 || count == 0;
}

// The samples per pixel of a file readable at full 16-bit depth, or 0 when
// the file is not one: unsigned 16-bit samples in strips, one contiguous
// plane, top-left oriented, and either three-sample RGB, RGB with exactly one
// associated-alpha fourth sample, or one-sample greyscale, the first and last
// with no extra samples.
std::uint16_t fullDepthSamplesPerPixel(TIFF* handle) {
  auto bitsPerSample = std::uint16_t{0};
  auto sampleFormat = std::uint16_t{0};
  auto planarConfig = std::uint16_t{0};
  auto orientation = std::uint16_t{0};
  auto samplesPerPixel = std::uint16_t{0};
  auto photometric = std::uint16_t{0};
  TIFFGetFieldDefaulted(handle, TIFFTAG_BITSPERSAMPLE, &bitsPerSample);
  TIFFGetFieldDefaulted(handle, TIFFTAG_SAMPLEFORMAT, &sampleFormat);
  TIFFGetFieldDefaulted(handle, TIFFTAG_PLANARCONFIG, &planarConfig);
  TIFFGetFieldDefaulted(handle, TIFFTAG_ORIENTATION, &orientation);
  TIFFGetFieldDefaulted(handle, TIFFTAG_SAMPLESPERPIXEL, &samplesPerPixel);
  if (bitsPerSample != 16 || sampleFormat != SAMPLEFORMAT_UINT || planarConfig != PLANARCONFIG_CONTIG ||
      orientation != ORIENTATION_TOPLEFT || TIFFIsTiled(handle) != 0) {
    return 0;
  }
  if (TIFFGetField(handle, TIFFTAG_PHOTOMETRIC, &photometric) == 0) {
    return 0;
  }
  if (photometric == PHOTOMETRIC_MINISBLACK && samplesPerPixel == 1 && hasNoExtraSamples(handle)) {
    return samplesPerPixel;
  }
  if (photometric == PHOTOMETRIC_RGB && samplesPerPixel == 3 && hasNoExtraSamples(handle)) {
    return samplesPerPixel;
  }
  if (photometric == PHOTOMETRIC_RGB && samplesPerPixel == 4 && hasOnlyAssociatedAlpha(handle)) {
    return samplesPerPixel;
  }
  return 0;
}

// Reads a file fullDepthSamplesPerPixel accepted, one scanline at a time.
// False on a scanline error.
bool decodeFullDepth(TIFF* handle, std::uint32_t width, std::uint32_t height, std::uint16_t samplesPerPixel,
                     std::vector<std::uint16_t>& rgb) {
  auto scanline = std::vector<std::uint16_t>(((std::size_t)TIFFScanlineSize(handle) + 1) / 2);
  rgb.resize((std::size_t)width * (std::size_t)height * 3);
  for (auto y = std::uint32_t{0}; y < height; ++y) {
    if (TIFFReadScanline(handle, scanline.data(), y, 0) < 0) {
      return false;
    }
    auto* out = rgb.data() + (std::size_t)y * (std::size_t)width * 3;
    for (auto x = std::size_t{0}; x < width; ++x) {
      auto const* in = scanline.data() + x * samplesPerPixel;
      const auto grey = samplesPerPixel == 1;
      out[x * 3 + 0] = in[0];
      out[x * 3 + 1] = grey ? in[0] : in[1];
      out[x * 3 + 2] = grey ? in[0] : in[2];
    }
  }
  return true;
}

// Reads any file through libtiff's own 8-bit RGBA conversion.
bool decodeEightBit(TIFF* handle, std::uint32_t width, std::uint32_t height, std::vector<std::uint16_t>& rgb) {
  auto raster = std::vector<std::uint32_t>((std::size_t)width * (std::size_t)height, 0);
  const auto ok = TIFFReadRGBAImageOriented(handle, width, height, raster.data(), ORIENTATION_TOPLEFT, 0);
  if (ok == 0 || width == 0 || height == 0) {
    return false;
  }

  rgb.resize((std::size_t)width * (std::size_t)height * 3);
  for (auto i = std::size_t{0}; i < raster.size(); ++i) {
    rgb[i * 3 + 0] = TIFFGetR(raster[i]);
    rgb[i * 3 + 1] = TIFFGetG(raster[i]);
    rgb[i * 3 + 2] = TIFFGetB(raster[i]);
  }
  return true;
}

TIFF* openSilently(char const* path, char const* mode) {
  [[maybe_unused]] static const auto handlersSilenced = [] {
    TIFFSetErrorHandler(nullptr);
    TIFFSetWarningHandler(nullptr);
    return true;
  }();
  return TIFFOpen(path, mode);
}

} // namespace

TIFFReader::TIFFReader(std::string const& path) : handle(openSilently(path.c_str(), "r")) {}

TIFFReader::~TIFFReader() {
  if (handle != nullptr) {
    TIFFClose(handle);
  }
}

bool TIFFReader::isOpen() const { return handle != nullptr; }

std::optional<std::string> TIFFReader::wrapModes() const {
  auto* tag = static_cast<char*>(nullptr);
  if (TIFFGetField(handle, TIFFTAG_PIXAR_WRAPMODES, &tag) && tag != nullptr) {
    return std::string(tag);
  }
  return std::nullopt;
}

std::uint16_t TIFFReader::storedBitsPerSample() const {
  auto bitsPerSample = std::uint16_t{0};
  TIFFGetFieldDefaulted(handle, TIFFTAG_BITSPERSAMPLE, &bitsPerSample);
  return bitsPerSample;
}

bool TIFFReader::decode(std::uint32_t& width, std::uint32_t& height, std::uint16_t& bitsPerSample,
                        std::vector<std::uint16_t>& rgb) {
  TIFFGetField(handle, TIFFTAG_IMAGEWIDTH, &width);
  TIFFGetField(handle, TIFFTAG_IMAGELENGTH, &height);

  const auto samplesPerPixel = fullDepthSamplesPerPixel(handle);
  if (samplesPerPixel == 0) {
    bitsPerSample = 8;
    return decodeEightBit(handle, width, height, rgb);
  }

  bitsPerSample = 16;
  return width != 0 && height != 0 && decodeFullDepth(handle, width, height, samplesPerPixel, rgb);
}

TIFFWriter::TIFFWriter(std::string const& path, std::uint32_t width, std::uint32_t height,
                       std::uint16_t samplesPerPixel, std::uint16_t bitsPerSample, OutputTIFF::Compression compression)
    : handle(openSilently(path.c_str(), "w")) {
  if (handle == nullptr) {
    return;
  }
  TIFFSetField(handle, TIFFTAG_IMAGEWIDTH, width);
  TIFFSetField(handle, TIFFTAG_IMAGELENGTH, height);
  TIFFSetField(handle, TIFFTAG_BITSPERSAMPLE, bitsPerSample);
  TIFFSetField(handle, TIFFTAG_SAMPLESPERPIXEL, samplesPerPixel);
  TIFFSetField(handle, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
  TIFFSetField(handle, TIFFTAG_PHOTOMETRIC, samplesPerPixel == 1 ? PHOTOMETRIC_MINISBLACK : PHOTOMETRIC_RGB);
  TIFFSetField(handle, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(handle, TIFFTAG_COMPRESSION, libtiffCompression(compression));
}

TIFFWriter::~TIFFWriter() {
  if (handle != nullptr) {
    TIFFClose(handle);
  }
}

bool TIFFWriter::isOpen() const { return handle != nullptr; }

void TIFFWriter::setRowsPerStrip(std::uint32_t rowsPerStrip) {
  TIFFSetField(handle, TIFFTAG_ROWSPERSTRIP, rowsPerStrip);
}

std::uint32_t TIFFWriter::defaultStripSize(std::uint32_t hint) const {
  return (std::uint32_t)TIFFDefaultStripSize(handle, hint);
}

void TIFFWriter::setSoftware(std::string const& text) { TIFFSetField(handle, TIFFTAG_SOFTWARE, text.c_str()); }

void TIFFWriter::setWrapModes(std::string const& modes) {
  TIFFSetField(handle, TIFFTAG_PIXAR_WRAPMODES, modes.c_str());
}

void TIFFWriter::setTextureFormat(std::string const& format) {
  TIFFSetField(handle, TIFFTAG_PIXAR_TEXTUREFORMAT, format.c_str());
}

void TIFFWriter::tagAlphaAssociated() {
  const auto extraSample = std::uint16_t{EXTRASAMPLE_ASSOCALPHA};
  TIFFSetField(handle, TIFFTAG_EXTRASAMPLES, 1, &extraSample);
}

void TIFFWriter::tagIEEEFloat() { TIFFSetField(handle, TIFFTAG_SAMPLEFORMAT, SAMPLEFORMAT_IEEEFP); }

std::size_t TIFFWriter::scanlineSize() const { return (std::size_t)TIFFScanlineSize(handle); }

bool TIFFWriter::writeScanline(unsigned char* data, std::uint32_t row) {
  return TIFFWriteScanline(handle, data, row, 0) >= 0;
}

bool TIFFWriter::close() {
  if (handle == nullptr) {
    return true;
  }
  auto* const closing = std::exchange(handle, nullptr);
  const auto flushed = TIFFFlush(closing) != 0;
  const auto closeDescriptor = TIFFGetCloseProc(closing);
  const auto descriptor = TIFFClientdata(closing);
  TIFFCleanup(closing);
  const auto closed = closeDescriptor(descriptor) == 0;
  return flushed && closed;
}

} // namespace gman
