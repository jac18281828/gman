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

#pragma once

#include <cstdint>
#include <vector>

#include "gmanoutput.h"
#include "ri.h"

namespace gman {

/*
 * RenderMan API gman::OutputPNM
 *
 */

class OutputPNM : public GMANOutput {
public:
  // default constructor
  OutputPNM(char const* path, int width, int height);

  ~OutputPNM(); // default destructor

  // The header's maxval, at least 1: the largest sample the request allows.
  // 255 until a request sets it.
  void setMaxval(int value);

  // Writes one byte a sample at a maxval up to 255 and two, most significant
  // first, above it.
  int maxBitsPerSample() const override;

protected:
  RtVoid writeImage(GMANOutput::DisplayMode mode, std::vector<std::uint16_t> const& samples, int bitsPerSample,
                    RtFloat gamma) override;

private:
  int maxval = 255;
};

} // namespace gman
