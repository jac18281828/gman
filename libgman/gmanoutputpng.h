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

#include "gmanfiledrivers.h"
#include "gmanoutput.h"
#include "ri.h"

namespace gman {

/*
 * RenderMan API gman::OutputPNG
 *
 */

class OutputPNG : public GMANOutput {
public:
  // Writes the file at zlib level `compressionLevel`, 0 to 9: higher levels
  // write smaller files more slowly.
  OutputPNG(char const* path, int width, int height, int compressionLevel = kDefaultPngCompressionLevel);

  ~OutputPNG(); // default destructor

  // Writes 8-bit or 16-bit samples, 16 bits a sample when the request's max
  // exceeds 255.
  int maxBitsPerSample() const override;

protected:
  RtVoid writeImage(GMANOutput::DisplayMode mode, std::vector<std::uint16_t> const& samples, int bitsPerSample,
                    RtFloat gamma) override;

private:
  int compressionLevel;
};

} // namespace gman
