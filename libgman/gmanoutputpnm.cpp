/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
 *
 * Author: John Cairns <john@2ad.com>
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

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "gmanerror.h"
#include "gmanlog.h"
#include "gmanoutput.h"
#include "gmanoutputnarrow.h"
#include "gmanoutputpnm.h"
#include "gmanreal.h"
#include "ri.h"

namespace gman {

namespace {

// Writes `sample` at `dst` as two bytes, most significant first, when `wide`,
// which is how P6 stores a sample whose maxval exceeds 255, or as one byte
// otherwise. Returns the bytes written.
std::size_t putSample(unsigned char* dst, std::uint16_t sample, bool wide) {
  if (wide) {
    dst[0] = static_cast<unsigned char>(sample >> 8);
    dst[1] = static_cast<unsigned char>(sample);
    return 2;
  }
  dst[0] = static_cast<unsigned char>(sample);
  return 1;
}

} // namespace

/*
 * RenderMan API gman::OutputPNM
 *
 */

// default constructor
OutputPNM::OutputPNM(char const* path, int width, int height) : GMANOutput(path, width, height) {};

// default destructor
OutputPNM::~OutputPNM() = default;

void OutputPNM::setMaxval(int value) { maxval = std::max(value, 1); }

int OutputPNM::maxBitsPerSample() const { return 16; }

// Writes a binary portable pixmap directly, with no netpbm dependency: P5
// greymap for coverage alone and P6 for colour. PNM holds no alpha, so colour
// with coverage writes the colour and names the loss. A sample takes two bytes,
// most significant first, when maxval exceeds 255 and one byte otherwise.
void OutputPNM::writeImage(GMANOutput::DisplayMode mode, std::vector<std::uint16_t> const& samples,
                           int /*bitsPerSample*/, Real /*gamma*/) {
  const auto channels = displayChannels(mode);
  const auto components = std::min<std::size_t>(channels.count, 3);
  if (channels.count == 4) {
    warning("PNM cannot carry alpha samples for this display mode; writing colour only.");
  }

  auto* ppmFile = std::fopen(outputName.c_str(), "wb");
  if (!ppmFile) {
    auto errorMsg = std::string("Unable to open output file: ");
    errorMsg.append(outputName);
    throw(GMANError(RIE_SYSTEM, RIE_SEVERE, errorMsg.c_str()));
  }

  // A short fprintf/fwrite, or a failed fclose (stdio's buffered data
  // flushes there, so a write can still fail at that point), all report
  // the same "Unable to write output file" error, built once here.
  auto writeFailure = [this]() {
    auto errorMsg = std::string("Unable to write output file: ");
    errorMsg.append(outputName);
    return GMANError(RIE_SYSTEM, RIE_SEVERE, errorMsg.c_str());
  };

  if (std::fprintf(ppmFile, "P%d\n%d %d\n%d\n", components == 1 ? 5 : 6, xres, yres, maxval) < 0) {
    std::fclose(ppmFile);
    throw(writeFailure());
  }

  const auto wide = quantizedBitsPerSample(maxval) == 16;

  for (auto row = 0; row < yres; row++) {
    for (auto col = 0; col < xres; col++) {
      const auto idx = 4 * ((std::size_t)row * (std::size_t)xres + (std::size_t)col);

      unsigned char pixel[6];
      auto pixelBytes = std::size_t{0};
      for (auto channel = std::size_t{0}; channel < components; channel++) {
        pixelBytes += putSample(pixel + pixelBytes, samples[idx + channels.first + channel], wide);
      }
      if (std::fwrite(pixel, 1, pixelBytes, ppmFile) != pixelBytes) {
        std::fclose(ppmFile);
        throw(writeFailure());
      }
    }
  }

  if (std::fclose(ppmFile) != 0) {
    throw(writeFailure());
  }
}

} // namespace gman
