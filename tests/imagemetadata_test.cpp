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
 * The text a written image carries. gman::OutputTIFF stores the Software tag
 * "gman X.Y.Z" and no ImageDescription; gman::OutputPNG stores one tEXt chunk,
 * keyword Software, with the same text. argv[1] is the version X.Y.Z. Reads
 * the produced files back with libtiff and libpng directly (tests/ is exempt
 * from AGENTS.md's one-includer rule for tiffio.h). The PNG check compiles only
 * under GMAN_WITH_PNG.
 */

#include <csetjmp>
#include <cstdio>
#include <string>
#include <vector>

#ifdef GMAN_WITH_PNG
extern "C" {
#include <png.h>
}
#endif

extern "C" {
#include <tiffio.h>
}

#include "check.h"
#include "gmanoutputtiff.h"
#include "gmanquantize.h"
#include "ri.h"

#ifdef GMAN_WITH_PNG
#include "gmanoutputpng.h"
#endif

namespace {

void checkTiffText(std::string const& expectedSoftware) {
  const auto path = "imagemetadata.tif";
  auto output = gman::OutputTIFF(path, 2, 2);
  output.save(GMANOutput::RGB, 1.0, 1.0, GMANQuantize{255, 0, 255, 0.5});

  auto* const tif = TIFFOpen(path, "r");
  check(tif != nullptr, "tiff: file opens");
  if (tif == nullptr) {
    return;
  }

  auto* software = static_cast<char*>(nullptr);
  const auto hasSoftware = TIFFGetField(tif, TIFFTAG_SOFTWARE, &software) != 0;
  check(hasSoftware && software != nullptr && expectedSoftware == software,
        "tiff: Software is exactly \"" + expectedSoftware + "\"");

  auto* description = static_cast<char*>(nullptr);
  check(TIFFGetField(tif, TIFFTAG_IMAGEDESCRIPTION, &description) == 0, "tiff: no ImageDescription tag");

  TIFFClose(tif);
}

#ifdef GMAN_WITH_PNG
struct TextChunk {
  std::string key;
  std::string text;
};

std::vector<TextChunk> readPngText(char const* path) {
  auto* const file = std::fopen(path, "rb");
  if (file == nullptr) {
    return {};
  }
  auto* reader = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
  auto* info = png_create_info_struct(reader);
  if (setjmp(png_jmpbuf(reader))) {
    png_destroy_read_struct(&reader, &info, nullptr);
    std::fclose(file);
    return {};
  }
  png_init_io(reader, file);
  png_read_png(reader, info, PNG_TRANSFORM_IDENTITY, nullptr);

  auto* chunks = static_cast<png_textp>(nullptr);
  auto count = 0;
  png_get_text(reader, info, &chunks, &count);

  auto text = std::vector<TextChunk>();
  for (auto i = 0; i < count; ++i) {
    text.push_back({chunks[i].key, chunks[i].text});
  }
  png_destroy_read_struct(&reader, &info, nullptr);
  std::fclose(file);
  return text;
}

void checkPngText(std::string const& expectedSoftware) {
  const auto path = "imagemetadata.png";
  auto output = gman::OutputPNG(path, 2, 2);
  output.save(GMANOutput::RGB, 1.0, 1.0, GMANQuantize{255, 0, 255, 0.5});

  const auto chunks = readPngText(path);
  check(chunks.size() == 1, "png: exactly one text chunk");
  if (chunks.size() != 1) {
    return;
  }
  check(chunks[0].key == "Software", "png: the chunk's keyword is Software");
  check(chunks[0].text == expectedSoftware, "png: Software is exactly \"" + expectedSoftware + "\"");
}
#endif

} // namespace

int main(int argc, char* argv[]) {
  check(argc == 2, "argv[1] is the version");
  if (argc != 2) {
    return checkSummary("imagemetadata holds");
  }
  const auto expectedSoftware = "gman " + std::string(argv[1]);

  checkTiffText(expectedSoftware);
#ifdef GMAN_WITH_PNG
  checkPngText(expectedSoftware);
#endif

  return checkSummary("imagemetadata holds");
}
