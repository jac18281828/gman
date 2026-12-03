/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2002, 2001, 2000, 1999  John Cairns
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

#include <csetjmp>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <vector>
extern "C" {
#include <png.h>
#include <zlib.h>
}

#include "gmandefaults.h"
#include "gmanerror.h"
#include "gmanoutput.h"
#include "gmanoutputpng.h"
#include "ri.h"

namespace gman {

namespace {

// Writes `sample` at `dst` as one byte at 8 bits, or two, most significant
// first, at 16 bits, which is how PNG stores a 16-bit sample. Returns the
// bytes written.
std::size_t putSample(png_byte* dst, std::uint16_t sample, int bitsPerSample) {
  if (bitsPerSample == 16) {
    dst[0] = static_cast<png_byte>(sample >> 8);
    dst[1] = static_cast<png_byte>(sample);
    return 2;
  }
  dst[0] = static_cast<png_byte>(sample);
  return 1;
}

// Samples per pixel for a PNG colour type this driver writes.
std::size_t channelsOf(int colorType) {
  if (colorType == PNG_COLOR_TYPE_GRAY) {
    return 1;
  }
  if (colorType == PNG_COLOR_TYPE_RGB) {
    return 3;
  }
  return 4;
}

// Makes every libpng call, so the frame libpng may longjmp into holds C state
// only: no object with a destructor lives here. Returns false when libpng
// fails; rowStride is the bytes per row of rows.
bool writePng(std::FILE* file, png_uint_32 width, png_uint_32 height, int bitDepth, int colorType,
              png_bytep const* rows, std::size_t rowStride) noexcept {
  /* initialize png */
  auto* png_ptr = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
  if (png_ptr == NULL) {
    return false;
  }

  // allocate the image information data
  auto* info_ptr = png_create_info_struct(png_ptr);
  if (info_ptr == NULL) {
    png_destroy_write_struct(&png_ptr, NULL);
    return false;
  }

  // set the error handler
#ifdef PNG_SETJMP_SUPPORTED
  if (setjmp(png_jmpbuf(png_ptr))) {
    // jump here on error
    png_destroy_write_struct(&png_ptr, &info_ptr);
    return false;
  }
#endif

  /* setup C stream */
  png_init_io(png_ptr, file);

  // set compression level
  png_set_compression_level(png_ptr, Z_BEST_COMPRESSION);

  /* setup image information... */
  png_set_IHDR(png_ptr, info_ptr, width, height, bitDepth, colorType, PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT,
               PNG_FILTER_TYPE_DEFAULT);

  if (png_get_rowbytes(png_ptr, info_ptr) != rowStride) {
    png_destroy_write_struct(&png_ptr, &info_ptr);
    return false;
  }

  // set time
  auto modtime = png_time{};
  png_convert_from_time_t(&modtime, time(NULL));
  png_set_tIME(png_ptr, info_ptr, &modtime);

  // set bgcolor black;
  auto bgcolor = png_color_16{};
  bgcolor.red = 0x0;
  bgcolor.green = 0x0;
  bgcolor.blue = 0x0;
  png_set_bKGD(png_ptr, info_ptr, &bgcolor);

  // write useful comments
  png_text text_ptr[3];
  text_ptr[0].key = const_cast<png_charp>("Title");
  text_ptr[0].text = const_cast<png_charp>("GMAN Generated Image");
  text_ptr[0].compression = PNG_TEXT_COMPRESSION_NONE;
  text_ptr[1].key = const_cast<png_charp>("Copyright");
  text_ptr[1].text = const_cast<png_charp>("Copyright (c) 2002 John Cairns");
  text_ptr[1].compression = PNG_TEXT_COMPRESSION_NONE;
  text_ptr[2].key = const_cast<png_charp>("Author");
  text_ptr[2].text = const_cast<png_charp>("John Cairns <john@2ad.com> ");
  text_ptr[2].compression = PNG_TEXT_COMPRESSION_NONE;
  png_set_text(png_ptr, info_ptr, text_ptr, 2);
  png_write_info(png_ptr, info_ptr);

  // make sure < 8-bit images are packed into pixels as much as possible
  png_set_packing(png_ptr);

  // Write out entire image
  png_write_image(png_ptr, const_cast<png_bytepp>(rows));

  png_write_end(png_ptr, info_ptr);

  // clean up write struct. Passing info_ptr here (not NULL) is what frees
  // it -- png_create_info_struct and the png_set_text/tIME/bKGD calls
  // above all allocate through it, and passing NULL would destroy only
  // png_ptr, leaking the rest.
  png_destroy_write_struct(&png_ptr, &info_ptr);
  return true;
}

} // namespace

/*
 * RenderMan API gman::OutputPNG
 *
 */

// default constructor
OutputPNG::OutputPNG(char const* path, int width, int height) : GMANOutput(path, width, height, DefaultBGColor) {};

// default destructor
OutputPNG::~OutputPNG() = default;

int OutputPNG::maxBitsPerSample() const { return 16; }

RtVoid OutputPNG::writeImage(GMANOutput::DisplayMode mode, std::vector<std::uint16_t> const& samples, int bitsPerSample,
                             RtFloat /*gamma*/) {
  // write a PNG file to 'fileName'

  // open jpeg output file for writing
  auto* pngFile = fopen(outputName.c_str(), "w");
  if (pngFile == NULL) {
    auto errorMsg = std::string("Unable to open output file: ");
    errorMsg.append(outputName);
    throw(GMANError(RIE_SYSTEM, RIE_SEVERE, errorMsg.c_str()));
  }

  // "A" writes coverage alone, one sample, no colour. "RGB" writes colour
  // alone, no alpha. Every other mode -- RGBA and everything this driver
  // has no channel for -- writes RGB plus one coverage sample, the same
  // not-RGB bucket OutputTIFF uses; that colour is straight, divided by
  // coverage where coverage lies strictly between 0 and 1.
  const auto colorType = (mode == RGB) ? PNG_COLOR_TYPE_RGB
                         : (mode == A) ? PNG_COLOR_TYPE_GRAY
                                       : PNG_COLOR_TYPE_RGB_ALPHA;

  // One row of rowStride per scanline -- yres of them, not xres. A square
  // Format hid this: the two are equal there, so the buffer happened to
  // be exactly right.
  const auto rowStride = static_cast<std::size_t>(xres) * channelsOf(colorType) * (bitsPerSample / 8);
  auto image_data = std::vector<png_byte>(rowStride * yres);
  auto row_pointers = std::vector<png_bytep>(yres);

  /* set the row_pointers to point at the correct offset */
  for (auto i = 0; i < yres; ++i)
    row_pointers[i] = image_data.data() + i * rowStride;

  // set x,y pixel color values

  // memory is contiguous by x not by y so order all x operations to
  // occur before y operations to take advantage of CPU cache
  auto rowoffset = std::size_t{0};

  for (auto y = 0; y < yres; y++) {

    // invert order data is written
    // so viewer sees map upright
    auto* src = image_data.data() + rowoffset;

    // avoid a multiply
    rowoffset += rowStride;

    auto colOff = std::size_t{0};

    for (auto x = 0; x < xres; x++) {
      const auto idx = 4 * ((std::size_t)y * (std::size_t)xres + (std::size_t)x);

      if (mode != A) {
        colOff += putSample(src + colOff, samples[idx + 0], bitsPerSample);
        colOff += putSample(src + colOff, samples[idx + 1], bitsPerSample);
        colOff += putSample(src + colOff, samples[idx + 2], bitsPerSample);
      }

      if (mode != RGB) {
        // Coverage, already quantized in save alongside colour with no
        // gain or gamma, at index 3.
        colOff += putSample(src + colOff, samples[idx + 3], bitsPerSample);
      }
    }
  }

  if (!writePng(pngFile, xres, yres, bitsPerSample, colorType, row_pointers.data(), rowStride)) {
    fclose(pngFile);
    throw(GMANError(RIE_SYSTEM, RIE_SEVERE, "Internal PNG library error."));
  }

  // libpng's default write callback checks every fwrite it makes, but
  // stdio only flushes its last buffered block at fclose: a failure there
  // is still a write failure, not yet reported by anything above.
  if (fclose(pngFile) != 0) {
    auto errorMsg = std::string("Unable to write output file: ");
    errorMsg.append(outputName);
    throw(GMANError(RIE_SYSTEM, RIE_SEVERE, errorMsg.c_str()));
  }
}

} // namespace gman
