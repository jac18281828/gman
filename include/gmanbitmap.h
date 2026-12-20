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

#include <vector>

#include "gman/export.h"
#include "gmancolor.h"
#include "ri.h"

/*
 * RenderMan API GMANBitmap
 *
 */

class GMAN_EXPORT GMANBitmap {
protected:
  std::vector<GMANColor> pixels;
  std::vector<GMANAlpha> alphas;

  GMANColor background;

  int xres;
  int yres;

  // protected methods

  // these may be overridden by a specific output device
  // depending on how it allocates or frees it's memory

  virtual RtVoid freeMemory();
  virtual RtVoid allocMemory();

public:
  GMANBitmap(); // default constructor

  // construct a bitmap with the specified width and height
  GMANBitmap(int width, int height, const GMANColor& background);

  virtual ~GMANBitmap(); // default destructor

  // setup buffer -- throws GMANError for a negative width or height, or
  // one whose pixel count overflows int
  virtual RtVoid set(int width, int height, const GMANColor& bgcolor);

  // copy operation -- takes the source's dimensions unconditionally
  GMANBitmap& operator=(const GMANBitmap& amap);

  // what is the value of a specific pixel
  virtual const GMANColor& getPixel(int x, int y) const { return pixels[y * xres + x]; };

  // set the color value of a specific pixel; GMANSampleBuffer::resolve calls
  // setPixel and setAlpha from several threads at once, each pixel from one
  // thread
  virtual RtVoid setPixel(int x, int y, const GMANColor& color) { pixels[y * xres + x] = color; };

  // what is the alpha value of a specific pixel
  virtual GMANAlpha const& getAlpha(int x, int y) const { return alphas[y * xres + x]; };

  // set the alpha value of a specific pixel
  virtual RtVoid setAlpha(int x, int y, GMANAlpha const& alpha) { alphas[y * xres + x] = alpha; };

  // set a specific row in the frame buffer
  virtual RtVoid setRow(int y, const GMANColor* row) {
    for (auto i = 0; i < xres; i++) {
      setPixel(i, y, row[i]);
    }
  }

  // get a specific row in the frame buffer
  virtual const GMANColor* getRow(int y) const { return pixels.data() + y * xres; }

  // overwrite color value with the specified color
  // keeping track of alpha layers
  RtVoid overlayPixel(int x, int y, const GMANColor& color, const GMANAlpha& alpha) {
    auto combine = GMANCombine();
    const auto result = combine(getPixel(x, y), color, alpha);
    setPixel(x, y, result);
  };

  // Erase bitmap to background color
  RtVoid erase();

  // Fill bitmap to specified color
  RtVoid fill(const GMANColor& fillColor);

  RtInt getWidth(void) const;
  RtInt getHeight(void) const;
};
