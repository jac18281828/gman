/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2002 John Cairns <john@2ad.com>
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

#pragma once

#include <cstdint>
#include <vector>

#include "gmanoutput.h"
#include "ri.h"

namespace gman {

/*
 * RenderMan API gman::OutputTIFF
 *
 */

class OutputTIFF : public GMANOutput {
public:
  // public types
  typedef enum { NONE, PACKBITS, LZW, CCITTRLE, CCITTFAX3, CCITTFAX4 } Compression;

private:
  Compression compression;

public:
  OutputTIFF(char const* path, int width, int height); // default constructor

  ~OutputTIFF(); // default destructor

  // get/set the TIFF compression type
  RtVoid setCompression(Compression c);

  Compression getCompression(void) const;

  int maxBitsPerSample() const override;

  // Writes 32-bit IEEE float samples.
  bool writesFloat() const override;

protected:
  RtVoid writeFloatImage(GMANOutput::DisplayMode mode, std::vector<float> const& samples, RtFloat gamma) override;

  RtVoid writeImage(GMANOutput::DisplayMode mode, std::vector<std::uint16_t> const& samples, int bitsPerSample,
                    RtFloat gamma) override;
};

} // namespace gman
