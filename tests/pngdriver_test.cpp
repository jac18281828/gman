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
 * Guards the PNG output driver (gman::OutputPNG::save, gmanoutputpng.cpp)
 * against three distinct defects:
 *
 * 1. Calling png_read_update_info on a png_ptr from
 *    png_create_write_struct. That function's own doc says it "MUST be
 *    called before png_read_update_info or png_start_read_image" -- a
 *    read-side call, on a struct set up only for writing, that would
 *    corrupt internal libpng state and crash deep inside
 *    png_write_image's compression path.
 * 2. The pixel buffer sized rowbytes*xres instead of rowbytes*yres --
 *    invisible on a square Format, where the two are equal.
 * 3. An inner x-loop that packs each row ending in `break`, so only
 *    pixel x=0 of every row would be written; every other pixel byte
 *    would be whatever `new[]` happened to return.
 *
 * Proof: a PNG render must exit 0, decode as a well-formed PNG of the
 * requested size, and match an equivalent TIFF render of the same scene
 * pixel for pixel -- (3) alone would pass an exit-status or file-size
 * check while writing an image that is visibly wrong past its first
 * column.
 *
 * Straight alpha: an "rgba" render of the same scene to PNG and to TIFF
 * must carry the same alpha bytes, and at every pixel whose alpha lies
 * strictly between 0 and 255 the PNG's straight colour times its alpha
 * must reconstruct the premultiplied colour the TIFF holds, read raw so
 * no reader un-premultiplies it. At least one such pixel must hold PNG
 * colour well above the TIFF's, so a premultiplied PNG cannot pass.
 *
 * Compression: a PNG written with no compression parameter carries zlib's
 * default level, 6. The FLEVEL field of the zlib header that opens the written
 * file's first IDAT chunk (RFC 1950 section 2.2) holds the compressor's level
 * class: 0 for levels 0 and 1, 1 for 2 to 5, 2 for 6 and 3 for 7 to 9. The test
 * checks that field.
 *
 * Display "integer compressionlevel" [n] writes at level n for 0 to 9: levels
 * 1, 6 and 9 give the three level classes, decode to identical pixels and give
 * smaller files as the level rises. A level outside 0 to 9 and a value of
 * another type each log one RIE_RANGE warning naming the parameter, exit 0 and
 * write at level 6. The same parameter on a TIFF Display renders the same
 * image and logs nothing about it.
 *
 * Revert check: reverting any of the three closes coverage differently --
 * (1) makes both "renders" checks go red (back to exit 139); (2) does not
 * reproduce on this test's square Format, which is why (3) matters too;
 * (3) alone (with (1) and (2) fixed) leaves "renders" green but every
 * pixel-match assertion red.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <fstream>
#include <ios>
#include <optional>
#include <string>
#include <vector>

#include <sys/stat.h>

#include <png.h>
#include <tiffio.h>

#include "check.h"
#include "rungman.h"

namespace {

int runGman(std::string const& gman, std::string const& rib) { return ::runGman(gman, {rib}).exitStatus; }

void writeFile(const std::string& path, const std::string& contents) {
  auto out = std::ofstream(path);
  out << contents;
}

bool nonEmptyFile(const std::string& path) {
  struct stat st;
  return stat(path.c_str(), &st) == 0 && st.st_size > 0;
}

// The FLEVEL field of the first IDAT chunk's zlib header: 0 for levels 0 and
// 1, 1 for 2 to 5, 2 for 6 and 3 for 7 to 9. Empty when the file holds no
// IDAT chunk or the chunk does not open with a zlib header.
std::optional<int> levelClassOf(const std::string& path) {
  auto in = std::ifstream(path, std::ios::binary);
  auto signature = std::array<char, 8>{};
  if (!in.read(signature.data(), signature.size())) {
    return std::nullopt;
  }
  auto header = std::array<unsigned char, 8>{};
  while (in.read(reinterpret_cast<char*>(header.data()), header.size())) {
    const auto length = (std::uint32_t{header[0]} << 24) | (std::uint32_t{header[1]} << 16) |
                        (std::uint32_t{header[2]} << 8) | std::uint32_t{header[3]};
    const auto type = std::string(reinterpret_cast<const char*>(header.data()) + 4, 4);
    if (type != "IDAT") {
      in.seekg(std::streamoff{length} + 4, std::ios::cur);
      continue;
    }
    auto zlibHeader = std::array<unsigned char, 2>{};
    if (!in.read(reinterpret_cast<char*>(zlibHeader.data()), zlibHeader.size())) {
      return std::nullopt;
    }
    const auto checksumHolds = (zlibHeader[0] * 256 + zlibHeader[1]) % 31 == 0;
    const auto deflate = (zlibHeader[0] & 0x0f) == 8;
    if (!checksumHolds || !deflate) {
      return std::nullopt;
    }
    return zlibHeader[1] >> 6;
  }
  return std::nullopt;
}

std::optional<std::streamoff> sizeOf(const std::string& path) {
  struct stat st;
  if (stat(path.c_str(), &st) != 0) {
    return std::nullopt;
  }
  return std::streamoff{st.st_size};
}

std::size_t occurrences(const std::string& text, const std::string& needle) {
  auto count = std::size_t{0};
  for (auto at = text.find(needle); at != std::string::npos; at = text.find(needle, at + needle.size())) {
    ++count;
  }
  return count;
}

// A render of the lit rgb scene to `output`, with `displayParameters` after
// the Display line's mode.
GMANRunResult renderLitScene(const std::string& gman, const std::string& output, const std::string& displayParameters) {
  const auto rib = output + ".rib";
  writeFile(rib, std::format("Display \"{}\" \"file\" \"rgb\" {}\n"
                             "Format 64 64 1\n"
                             "Projection \"perspective\" \"fov\" [45]\n"
                             "WorldBegin\n"
                             "LightSource \"ambientlight\" 1 \"intensity\" [0.5]\n"
                             "AttributeBegin\n"
                             "  Translate 0 0 5\n"
                             "  Sphere 1 -1 1 360\n"
                             "AttributeEnd\n"
                             "WorldEnd\n",
                             output, displayParameters));
  std::remove(output.c_str());
  return ::runGman(gman, {rib});
}

struct Image {
  bool ok = false;
  int width = 0, height = 0;
  std::vector<unsigned char> rgb; // 3 bytes/pixel, row-major, top to bottom
  std::vector<unsigned char> alpha;
};

// Decodes a PNG to top-down 8-bit RGB and alpha, the alpha 255 for a file
// that carries none.
Image readPNG(const std::string& path) {
  auto img = Image{};
  auto* fp = std::fopen(path.c_str(), "rb");
  if (fp == nullptr) {
    return img;
  }

  auto* png_ptr = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
  if (png_ptr == nullptr) {
    std::fclose(fp);
    return img;
  }
  auto* info_ptr = png_create_info_struct(png_ptr);
  if (info_ptr == nullptr) {
    png_destroy_read_struct(&png_ptr, nullptr, nullptr);
    std::fclose(fp);
    return img;
  }

  if (setjmp(png_jmpbuf(png_ptr))) {
    png_destroy_read_struct(&png_ptr, &info_ptr, nullptr);
    std::fclose(fp);
    img = Image();
    return img;
  }

  png_init_io(png_ptr, fp);
  png_read_info(png_ptr, info_ptr);

  auto width = png_uint_32{0};
  auto height = png_uint_32{0};
  auto bitDepth = 0;
  auto colorType = 0;
  png_get_IHDR(png_ptr, info_ptr, &width, &height, &bitDepth, &colorType, nullptr, nullptr, nullptr);

  // Normalize to 8-bit RGBA regardless of what's on disk, so this reader
  // works whether or not the driver still emits exactly RGB_ALPHA.
  if (bitDepth == 16)
    png_set_strip_16(png_ptr);
  if (colorType == PNG_COLOR_TYPE_PALETTE)
    png_set_palette_to_rgb(png_ptr);
  if (colorType == PNG_COLOR_TYPE_GRAY && bitDepth < 8)
    png_set_expand_gray_1_2_4_to_8(png_ptr);
  if (png_get_valid(png_ptr, info_ptr, PNG_INFO_tRNS))
    png_set_tRNS_to_alpha(png_ptr);
  if (colorType == PNG_COLOR_TYPE_GRAY || colorType == PNG_COLOR_TYPE_GRAY_ALPHA)
    png_set_gray_to_rgb(png_ptr);
  if (colorType == PNG_COLOR_TYPE_RGB || colorType == PNG_COLOR_TYPE_PALETTE || colorType == PNG_COLOR_TYPE_GRAY)
    png_set_filler(png_ptr, 0xff, PNG_FILLER_AFTER);
  png_read_update_info(png_ptr, info_ptr); // read side: legitimate here

  const auto rowbytes = png_get_rowbytes(png_ptr, info_ptr);
  auto buffer = std::vector<png_byte>(rowbytes * height);
  auto rows = std::vector<png_bytep>(height);
  for (auto y = png_uint_32{0}; y < height; ++y) {
    rows[y] = buffer.data() + y * rowbytes;
  }
  png_read_image(png_ptr, rows.data());
  png_destroy_read_struct(&png_ptr, &info_ptr, nullptr);
  std::fclose(fp);

  img.ok = true;
  img.width = int(width);
  img.height = int(height);
  img.rgb.resize(size_t(width) * height * 3);
  img.alpha.resize(size_t(width) * height);
  for (auto y = png_uint_32{0}; y < height; ++y) {
    for (auto x = png_uint_32{0}; x < width; ++x) {
      auto* px = rows[y] + x * 4;
      const auto dst = (size_t(y) * width + x) * 3;
      img.rgb[dst + 0] = px[0];
      img.rgb[dst + 1] = px[1];
      img.rgb[dst + 2] = px[2];
      img.alpha[size_t(y) * width + x] = px[3];
    }
  }
  return img;
}

Image readTIFF(const std::string& path) {
  auto img = Image{};
  auto* tif = TIFFOpen(path.c_str(), "r");
  if (tif == nullptr) {
    return img;
  }
  auto width = uint32_t{0};
  auto height = uint32_t{0};
  TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &width);
  TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &height);

  auto raster = std::vector<uint32_t>(size_t(width) * height);
  if (!TIFFReadRGBAImageOriented(tif, width, height, raster.data(), ORIENTATION_TOPLEFT, 0)) {
    TIFFClose(tif);
    return img;
  }
  TIFFClose(tif);

  img.ok = true;
  img.width = int(width);
  img.height = int(height);
  img.rgb.resize(size_t(width) * height * 3);
  for (auto i = size_t{0}; i < size_t(width) * height; ++i) {
    img.rgb[i * 3 + 0] = TIFFGetR(raster[i]);
    img.rgb[i * 3 + 1] = TIFFGetG(raster[i]);
    img.rgb[i * 3 + 2] = TIFFGetB(raster[i]);
  }
  return img;
}

Image readRawRGBATIFF(std::string const& path) {
  auto img = Image{};
  auto* tif = TIFFOpen(path.c_str(), "r");
  if (tif == nullptr) {
    return img;
  }
  auto width = uint32_t{0};
  auto height = uint32_t{0};
  auto samplesPerPixel = uint16_t{0};
  TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &width);
  TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &height);
  TIFFGetField(tif, TIFFTAG_SAMPLESPERPIXEL, &samplesPerPixel);
  if (samplesPerPixel != 4) {
    TIFFClose(tif);
    return img;
  }

  auto scanline = std::vector<unsigned char>(size_t(TIFFScanlineSize(tif)));
  img.width = int(width);
  img.height = int(height);
  img.rgb.resize(size_t(width) * height * 3);
  img.alpha.resize(size_t(width) * height);
  for (auto y = uint32_t{0}; y < height; ++y) {
    if (TIFFReadScanline(tif, scanline.data(), y) < 0) {
      TIFFClose(tif);
      return Image();
    }
    for (auto x = uint32_t{0}; x < width; ++x) {
      for (auto c = size_t{0}; c < 3; ++c) {
        img.rgb[(size_t(y) * width + x) * 3 + c] = scanline[size_t(x) * 4 + c];
      }
      img.alpha[size_t(y) * width + x] = scanline[size_t(x) * 4 + 3];
    }
  }
  TIFFClose(tif);
  img.ok = true;
  return img;
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <gman-binary>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);

  auto const* sceneTemplate = "Display \"%s\" \"file\" \"rgb\"\n"
                              "Format 64 64 1\n"
                              "Projection \"perspective\" \"fov\" [45]\n"
                              "WorldBegin\n"
                              "LightSource \"ambientlight\" 1 \"intensity\" [0.5]\n"
                              "AttributeBegin\n"
                              "  Translate 0 0 5\n"
                              "  Sphere 1 -1 1 360\n"
                              "AttributeEnd\n"
                              "WorldEnd\n";

  char scene[1024];
  std::snprintf(scene, sizeof scene, sceneTemplate, "pngdriver.png");
  writeFile("pngdriver.rib", scene);
  // Removed ahead of the run: a build directory is reused across ctest
  // invocations, and a reverted fix that throws before opening the
  // display would otherwise leave the previous good file in place.
  std::remove("pngdriver.png");
  check(runGman(gman, "pngdriver.rib") == 0, "PNG scene renders");
  check(nonEmptyFile("pngdriver.png"), "PNG file is non-empty");
  check(levelClassOf("pngdriver.png") == 2, "a PNG with no compression parameter is written at zlib level 6");

  std::snprintf(scene, sizeof scene, sceneTemplate, "pngdriver.tif");
  writeFile("pngdriver_tif.rib", scene);
  std::remove("pngdriver.tif");
  check(runGman(gman, "pngdriver_tif.rib") == 0, "equivalent TIFF scene renders");

  const auto png = readPNG("pngdriver.png");
  check(png.ok, "PNG decodes as well-formed");
  check(png.width == 64 && png.height == 64, "PNG has the requested dimensions");

  const auto tif = readTIFF("pngdriver.tif");
  check(tif.ok, "TIFF decodes as well-formed");

  if (png.ok && tif.ok && png.width == tif.width && png.height == tif.height) {
    const auto allMatch = png.rgb == tif.rgb;
    check(allMatch, "PNG pixels match the equivalent TIFF render exactly");

    // A silhouette has to be present past the first column -- catches the
    // "only x=0 was written" shape directly, independent of the TIFF
    // comparison above.
    auto nonFirstColumnDiffers = false;
    const auto bg0 = png.rgb[0];
    const auto bg1 = png.rgb[1];
    const auto bg2 = png.rgb[2];
    for (auto y = 0; y < png.height && !nonFirstColumnDiffers; ++y) {
      for (auto x = 1; x < png.width; ++x) {
        const auto i = (size_t(y) * png.width + x) * 3;
        if (png.rgb[i] != bg0 || png.rgb[i + 1] != bg1 || png.rgb[i + 2] != bg2) {
          nonFirstColumnDiffers = true;
          break;
        }
      }
    }
    check(nonFirstColumnDiffers, "PNG has non-background content past column 0");
  }

  auto const* alphaSceneTemplate = "Display \"%s\" \"file\" \"rgba\"\n"
                                   "Format 64 64 1\n"
                                   "Projection \"perspective\" \"fov\" [45]\n"
                                   "Quantize \"rgba\" 255 0 255 0\n"
                                   "WorldBegin\n"
                                   "LightSource \"ambientlight\" 1 \"intensity\" [0.5]\n"
                                   "AttributeBegin\n"
                                   "  Translate 0 0 5\n"
                                   "  Sphere 1 -1 1 360\n"
                                   "AttributeEnd\n"
                                   "WorldEnd\n";

  std::snprintf(scene, sizeof scene, alphaSceneTemplate, "pngdriver_rgba.png");
  writeFile("pngdriver_rgba_png.rib", scene);
  std::remove("pngdriver_rgba.png");
  check(runGman(gman, "pngdriver_rgba_png.rib") == 0, "rgba PNG scene renders");

  std::snprintf(scene, sizeof scene, alphaSceneTemplate, "pngdriver_rgba.tif");
  writeFile("pngdriver_rgba_tif.rib", scene);
  std::remove("pngdriver_rgba.tif");
  check(runGman(gman, "pngdriver_rgba_tif.rib") == 0, "rgba TIFF scene renders");

  const auto rgbaPNG = readPNG("pngdriver_rgba.png");
  const auto rgbaTIFF = readRawRGBATIFF("pngdriver_rgba.tif");
  check(rgbaPNG.ok, "rgba PNG decodes as well-formed");
  check(rgbaTIFF.ok, "rgba TIFF reads back raw");

  check(rgbaPNG.width == rgbaTIFF.width && rgbaPNG.height == rgbaTIFF.height, "rgba PNG and TIFF share dimensions");

  if (rgbaPNG.ok && rgbaTIFF.ok && rgbaPNG.width == rgbaTIFF.width && rgbaPNG.height == rgbaTIFF.height) {
    check(rgbaPNG.alpha == rgbaTIFF.alpha, "rgba PNG alpha bytes match the TIFF's exactly");

    auto partialPixels = 0;
    auto mismatches = 0;
    auto largestExcess = 0;
    for (auto i = size_t{0}; i < rgbaPNG.alpha.size(); ++i) {
      const auto alpha = int{rgbaPNG.alpha[i]};
      if (alpha == 0 || alpha == 255) {
        continue;
      }
      ++partialPixels;
      for (auto c = size_t{0}; c < 3; ++c) {
        const auto straight = int{rgbaPNG.rgb[i * 3 + c]};
        const auto premultiplied = int{rgbaTIFF.rgb[i * 3 + c]};
        if (std::abs(straight * alpha / 255.0 - premultiplied) > 2.0) {
          ++mismatches;
        }
        largestExcess = std::max(largestExcess, straight - premultiplied);
      }
    }
    std::printf("partial pixels: %d, largest PNG-over-TIFF excess: %d\n", partialPixels, largestExcess);
    check(partialPixels > 0, "the rgba scene has partial-coverage pixels");
    check(mismatches == 0, "rgba PNG colour times alpha reconstructs the TIFF's premultiplied colour (" +
                               std::to_string(mismatches) + " channel mismatches)");
    check(largestExcess > 2, "a partial pixel's PNG colour exceeds the TIFF's, so premultiplied colour cannot pass");
  }

  const auto level = [](int value) { return std::format("\"integer compressionlevel\" [{}]", value); };

  const auto level1 = renderLitScene(gman, "pngdriver_level1.png", level(1));
  const auto level6 = renderLitScene(gman, "pngdriver_level6.png", level(6));
  const auto level9 = renderLitScene(gman, "pngdriver_level9.png", level(9));
  check(level1.exitStatus == 0 && level6.exitStatus == 0 && level9.exitStatus == 0,
        "PNG scenes at levels 1, 6 and 9 render");
  check(levelClassOf("pngdriver_level1.png") == 0, "compressionlevel 1 writes the zlib level class of levels 0 and 1");
  check(levelClassOf("pngdriver_level6.png") == 2, "compressionlevel 6 writes the zlib level class of level 6");
  check(levelClassOf("pngdriver_level9.png") == 3, "compressionlevel 9 writes the zlib level class of levels 7 to 9");

  const auto decoded1 = readPNG("pngdriver_level1.png");
  const auto decoded6 = readPNG("pngdriver_level6.png");
  const auto decoded9 = readPNG("pngdriver_level9.png");
  check(decoded1.ok && decoded6.ok && decoded9.ok, "PNGs at levels 1, 6 and 9 decode as well-formed");
  check(decoded1.rgb == decoded6.rgb && decoded6.rgb == decoded9.rgb, "decoded pixels are identical at every level");
  check(decoded6.rgb == png.rgb, "level 6 decodes to the pixels of a PNG written with no parameter");
  const auto size1 = sizeOf("pngdriver_level1.png");
  const auto size6 = sizeOf("pngdriver_level6.png");
  const auto size9 = sizeOf("pngdriver_level9.png");
  check(size1 && size6 && size9 && *size1 > *size6 && *size6 > *size9,
        "a higher compression level writes a smaller file on the lit scene");

  for (const auto value : {10, -1}) {
    const auto output = std::format("pngdriver_range{}.png", value < 0 ? "negative" : "high");
    const auto outOfRange = renderLitScene(gman, output, level(value));
    check(outOfRange.exitStatus == 0, std::format("compressionlevel {} renders", value));
    check(occurrences(outOfRange.output, "RIE_RANGE") == 1,
          std::format("compressionlevel {} logs one RIE_RANGE warning", value));
    check(occurrences(outOfRange.output, std::format("{} is outside 0 to 9", value)) == 1,
          std::format("the warning for compressionlevel {} names the value and the range", value));
    check(levelClassOf(output) == 2, std::format("compressionlevel {} writes at zlib level 6", value));
  }

  struct WrongType {
    std::string type;
    std::string parameter;
  };
  const auto wrongTypes = std::vector<WrongType>{{"float", "\"float compressionlevel\" [9]"},
                                                 {"string", "\"string compressionlevel\" [\"9\"]"}};
  for (const auto& [type, parameter] : wrongTypes) {
    const auto output = std::format("pngdriver_type{}.png", type);
    const auto wrongType = renderLitScene(gman, output, parameter);
    check(wrongType.exitStatus == 0, std::format("{} renders", parameter));
    check(occurrences(wrongType.output, "RIE_RANGE") == 1, std::format("{} logs one RIE_RANGE warning", parameter));
    check(levelClassOf(output) == 2, std::format("{} writes at zlib level 6", parameter));
  }

  for (const auto value : {9, 10}) {
    const auto output = std::format("pngdriver_level{}.tif", value);
    const auto tiff = renderLitScene(gman, output, level(value));
    check(tiff.exitStatus == 0, std::format("a TIFF Display with compressionlevel {} renders", value));
    check(occurrences(tiff.output, "compressionlevel") == 0,
          std::format("a TIFF Display with compressionlevel {} logs nothing about it", value));
    const auto written = readTIFF(output);
    check(written.ok && written.rgb == tif.rgb,
          std::format("a TIFF Display with compressionlevel {} matches the TIFF without it", value));
  }

  return checkSummary("png driver holds");
}
