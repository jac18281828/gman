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
#include <csetjmp>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <stdio.h>
extern "C" {
#include <jpeglib.h>
}

#include "gmandefaults.h"
#include "gmanerror.h"
#include "gmanlog.h"
#include "gmanoutput.h"
#include "gmanoutputjpeg.h"
#include "gmanreal.h"
#include "ri.h"

namespace gman {

/*
 * RenderMan API gman::OutputJPEG
 *
 */

namespace {

// libjpeg's own documented error-handling pattern: a private jpeg_error_mgr
// extension carrying a jmp_buf, so a fatal libjpeg error -- a failed write
// included -- longjmps back into this driver instead of error_exit's
// default of printing to stderr and calling exit() on the whole process.
struct JPEGErrorManager {
  jpeg_error_mgr pub;
  jmp_buf escape;
  char message[JMSG_LENGTH_MAX];
};

void jpegErrorExit(j_common_ptr cinfo) {
  auto* const err = reinterpret_cast<JPEGErrorManager*>(cinfo->err);
  (*cinfo->err->format_message)(cinfo, err->message);
  std::longjmp(err->escape, 1);
}

} // namespace

// default constructor
//
// 75 matches libjpeg's own conventional default quality.
OutputJPEG::OutputJPEG(char const* path, int width, int height)
    : GMANOutput(path, width, height, kDefaultBGColor), quality(75) {};

// default destructor
OutputJPEG::~OutputJPEG() = default;

void OutputJPEG::writeImage(GMANOutput::DisplayMode mode, std::vector<std::uint16_t> const& samples,
                            int /*bitsPerSample*/, Real /*gamma*/) {
  // Coverage alone is one grey component and colour is three. JPEG has no
  // alpha channel, so colour with coverage writes the colour and names the
  // loss rather than fail a render over a lossy visual proxy.
  const auto channels = displayChannels(mode);
  const auto components = std::min<std::size_t>(channels.count, 3);
  if (channels.count == 4) {
    warning("JPEG cannot carry alpha samples for this display mode; writing RGB only.");
  }

  auto* jpegFile = fopen(outputName.c_str(), "wb");
  if (jpegFile) {
    auto cinfo = jpeg_compress_struct{}; // jpeg compression params
    auto jerr = JPEGErrorManager{};      // error handler

    auto row = std::vector<JSAMPLE>(static_cast<std::size_t>(xres) * components);
    /* pointer to JSAMPLE row */
    JSAMPROW row_pointer[1] = {row.data()};

    // allocate jpeg compression object
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = jpegErrorExit;

    if (setjmp(jerr.escape)) {
      jpeg_destroy_compress(&cinfo);
      fclose(jpegFile);
      throw(GMANError(RIE_SYSTEM, RIE_SEVERE, jerr.message));
    }

    // compress object
    jpeg_create_compress(&cinfo);

    // specify output file
    jpeg_stdio_dest(&cinfo, jpegFile);

    // setup compression params

    cinfo.image_width = xres;
    cinfo.image_height = yres;

    cinfo.input_components = static_cast<int>(components);            // number of color components per pixel
    cinfo.in_color_space = components == 1 ? JCS_GRAYSCALE : JCS_RGB; // color space of image

    // set defaults
    jpeg_set_defaults(&cinfo);

    // set image quality
    jpeg_set_quality(&cinfo, getQuality(), TRUE /* limit to baseline-JPEG values */);

    // start compress job
    jpeg_start_compress(&cinfo, TRUE);

    // copy frameBuffer to jpeg sample array
    for (auto y = 0; y < yres; y++) {
      auto colOff = 0;
      for (auto x = 0; x < xres; x++) {
        const auto idx = 4 * ((std::size_t)y * (std::size_t)xres + (std::size_t)x);

        for (auto component = std::size_t{0}; component < components; ++component) {
          row[colOff++] = static_cast<JSAMPLE>(samples[idx + channels.first + component]);
        }
      }
      // write jpeg scanline
      jpeg_write_scanlines(&cinfo, row_pointer, 1);
    }

    jpeg_finish_compress(&cinfo);

    // we are done
    jpeg_destroy_compress(&cinfo);

    // jpeg_finish_compress's term_destination already flushes libjpeg's own
    // output buffer and raises JERR_FILE_WRITE on a short write, but fclose
    // can still report a write error deferred until the file is closed.
    if (fclose(jpegFile) != 0) {
      auto errorMsg = std::string("Unable to write output file: ");
      errorMsg.append(outputName);
      throw(GMANError(RIE_SYSTEM, RIE_SEVERE, errorMsg.c_str()));
    }
  } else {
    auto errorMsg = std::string("Unable to open output file: ");
    errorMsg.append(outputName);
    throw(GMANError(RIE_SYSTEM, RIE_SEVERE, errorMsg.c_str()));
  }
}

void OutputJPEG::setQuality(int q) { quality = q; }

int OutputJPEG::getQuality() { return quality; }

} // namespace gman
