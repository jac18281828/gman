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
 * Revert check: reverting any of the three closes coverage differently --
 * (1) makes both "renders" checks go red (back to exit 139); (2) does not
 * reproduce on this test's square Format, which is why (3) matters too;
 * (3) alone (with (1) and (2) fixed) leaves "renders" green but every
 * pixel-match assertion red.
 *
 * Compression: a PNG written with no compression parameter is written at
 * zlib's default level, 6. The FLEVEL field of the zlib header that opens the
 * file's first IDAT chunk (RFC 1950 section 2.2) holds the compressor's level
 * class: 0 for levels 0 and 1, 1 for 2 to 5, 2 for 6 and 3 for 7 to 9. Each
 * compression assertion holds when that field equals the class of the wanted
 * level.
 *
 * Display "integer compressionlevel" [n] writes at level n for 0 to 9. Levels
 * 1, 6 and 9 fall in three level classes, decode to identical pixels and write
 * smaller files as the level rises. A level outside 0 to 9, a value of another
 * type and an array of several integers each give one RIE_RANGE warning that
 * names the value and the range, exit 0 and write at level 6. The same
 * parameter on a TIFF Display renders the same image with nothing logged. The
 * default arguments of gman::makeFileOutput and gman::OutputPNG write level 6.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include <png.h>
#include <tiffio.h>

#include "check.h"
#include "gmanfiledrivers.h"
#include "gmanoutput.h"
#include "gmanoutputpng.h"
#include "gmanquantize.h"
#include "rungman.h"

namespace {

void writeFile(const std::string& path, const std::string& contents) {
  auto out = std::ofstream(path);
  out << contents;
}

bool nonEmptyFile(const std::string& path) {
  auto error = std::error_code();
  const auto size = std::filesystem::file_size(path, error);
  return !error && size > 0;
}

// The FLEVEL field of the first IDAT chunk's zlib header: 0 for levels 0 and
// 1, 1 for 2 to 5, 2 for 6 and 3 for 7 to 9. Empty when the file holds no
// IDAT chunk or the chunk does not open with a zlib header.
std::optional<int> levelClassOf(std::string const& path) {
  auto in = std::ifstream(path, std::ios::binary);
  auto signature = std::array<char, 8>{};
  if (!in.read(signature.data(), signature.size())) {
    return std::nullopt;
  }
  auto header = std::array<unsigned char, 8>{};
  while (in.read(reinterpret_cast<char*>(header.data()), header.size())) {
    const auto length = (std::uint32_t{header[0]} << 24) | (std::uint32_t{header[1]} << 16) |
                        (std::uint32_t{header[2]} << 8) | std::uint32_t{header[3]};
    const auto type = std::string(reinterpret_cast<char const*>(header.data()) + 4, 4);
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

std::optional<std::streamoff> sizeOf(std::string const& path) {
  auto error = std::error_code();
  const auto size = std::filesystem::file_size(path, error);
  if (error) {
    return std::nullopt;
  }
  return static_cast<std::streamoff>(size);
}

std::size_t occurrences(std::string const& text, std::string const& needle) {
  auto count = std::size_t{0};
  for (auto at = text.find(needle); at != std::string::npos; at = text.find(needle, at + needle.size())) {
    ++count;
  }
  return count;
}

// What a render of the lit scene varies: the Display's mode, the parameters
// after the mode and any request placed before WorldBegin.
struct LitScene {
  std::string mode = "rgb";
  std::string displayParameters;
  std::string options;
};

// Renders the lit scene to `output` and returns the run. The file is removed
// first: a build directory is reused across ctest invocations, and a failure
// that stops the render before the display opens would otherwise keep the
// previous good file.
GMANRunResult renderLitScene(std::string const& gman, std::string const& output, LitScene const& scene = {}) {
  const auto rib = output + ".rib";
  writeFile(rib, std::format("Display \"{}\" \"file\" \"{}\" {}\n"
                             "Format 64 64 1\n"
                             "Projection \"perspective\" \"fov\" [45]\n"
                             "{}"
                             "WorldBegin\n"
                             "LightSource \"ambientlight\" 1 \"intensity\" [0.5]\n"
                             "AttributeBegin\n"
                             "  Translate 0 0 5\n"
                             "  Sphere 1 -1 1 360\n"
                             "AttributeEnd\n"
                             "WorldEnd\n",
                             output, scene.mode, scene.displayParameters, scene.options));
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

// The Display parameter that sets the PNG level to `value`.
std::string levelParameter(int value) { return std::format("\"integer compressionlevel\" [{}]", value); }

struct Baseline {
  Image png;
  Image tif;
};

// Renders the lit scene to PNG and to TIFF with no compression parameter and
// compares them pixel for pixel.
Baseline checkPngMatchesTiff(std::string const& gman) {
  check(renderLitScene(gman, "pngdriver.png").exitStatus == 0, "PNG scene renders");
  check(nonEmptyFile("pngdriver.png"), "PNG file is non-empty");
  check(levelClassOf("pngdriver.png") == 2, "a PNG with no compression parameter is written at zlib level 6");
  check(renderLitScene(gman, "pngdriver.tif").exitStatus == 0, "equivalent TIFF scene renders");

  auto baseline = Baseline{readPNG("pngdriver.png"), readTIFF("pngdriver.tif")};
  auto const& [png, tif] = baseline;
  check(png.ok, "PNG decodes as well-formed");
  check(png.width == 64 && png.height == 64, "PNG has the requested dimensions");
  check(tif.ok, "TIFF decodes as well-formed");
  if (!png.ok || !tif.ok || png.width != tif.width || png.height != tif.height) {
    return baseline;
  }

  check(png.rgb == tif.rgb, "PNG pixels match the equivalent TIFF render exactly");

  // A silhouette has to be present past the first column, which catches the
  // "only x=0 was written" shape independent of the TIFF comparison above.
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
  return baseline;
}

// Renders the lit scene as rgba to PNG and to TIFF and compares the straight
// colour of the PNG with the premultiplied colour of the TIFF.
void checkStraightAlpha(std::string const& gman) {
  const auto scene = LitScene{.mode = "rgba", .displayParameters = {}, .options = "Quantize \"rgba\" 255 0 255 0\n"};
  check(renderLitScene(gman, "pngdriver_rgba.png", scene).exitStatus == 0, "rgba PNG scene renders");
  check(renderLitScene(gman, "pngdriver_rgba.tif", scene).exitStatus == 0, "rgba TIFF scene renders");

  const auto rgbaPNG = readPNG("pngdriver_rgba.png");
  const auto rgbaTIFF = readRawRGBATIFF("pngdriver_rgba.tif");
  check(rgbaPNG.ok, "rgba PNG decodes as well-formed");
  check(rgbaTIFF.ok, "rgba TIFF reads back raw");

  check(rgbaPNG.width == rgbaTIFF.width && rgbaPNG.height == rgbaTIFF.height, "rgba PNG and TIFF share dimensions");
  if (!rgbaPNG.ok || !rgbaTIFF.ok || rgbaPNG.width != rgbaTIFF.width || rgbaPNG.height != rgbaTIFF.height) {
    return;
  }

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

// Levels 1, 6 and 9 each write their level class, decode to the pixels of the
// PNG written with no parameter and write smaller files as the level rises.
void checkLevelsReachTheFile(std::string const& gman, Image const& defaultPng) {
  const auto level1 = renderLitScene(gman, "pngdriver_level1.png",
                                     {.mode = "rgb", .displayParameters = levelParameter(1), .options = {}});
  const auto level6 = renderLitScene(gman, "pngdriver_level6.png",
                                     {.mode = "rgb", .displayParameters = levelParameter(6), .options = {}});
  const auto level9 = renderLitScene(gman, "pngdriver_level9.png",
                                     {.mode = "rgb", .displayParameters = levelParameter(9), .options = {}});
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
  check(decoded6.rgb == defaultPng.rgb, "level 6 decodes to the pixels of a PNG written with no parameter");

  const auto size1 = sizeOf("pngdriver_level1.png");
  const auto size6 = sizeOf("pngdriver_level6.png");
  const auto size9 = sizeOf("pngdriver_level9.png");
  check(size1 && size6 && size9 && *size1 > *size6 && *size6 > *size9,
        "a higher compression level writes a smaller file on the lit scene");
}

// Renders the lit scene to `output` with `parameter` as its only Display
// parameter. The run exits 0 and logs one RIE_RANGE warning. The warning holds
// `valueText` and the range. The file is at level 6.
void checkWarnsAndWritesLevelSix(std::string const& gman, std::string const& output, std::string const& parameter,
                                 std::string const& valueText) {
  const auto run = renderLitScene(gman, output, {.mode = "rgb", .displayParameters = parameter, .options = {}});
  check(run.exitStatus == 0, std::format("{} renders", parameter));
  check(occurrences(run.output, "RIE_RANGE") == 1, std::format("{} logs one RIE_RANGE warning", parameter));
  check(occurrences(run.output, valueText) == 1,
        std::format("the warning for {} contains \"{}\"", parameter, valueText));
  check(occurrences(run.output, " 0 to 9") >= 1, std::format("the warning for {} contains the range", parameter));
  check(levelClassOf(output) == 2, std::format("{} writes at zlib level 6", parameter));
}

// Levels outside 0 to 9, a value of another type and an array of several
// integers each log the warning once and write at the default level.
void checkInvalidLevels(std::string const& gman) {
  checkWarnsAndWritesLevelSix(gman, "pngdriver_range_high.png", levelParameter(10), "10 is outside");
  checkWarnsAndWritesLevelSix(gman, "pngdriver_range_negative.png", levelParameter(-1), "-1 is outside");
  checkWarnsAndWritesLevelSix(gman, "pngdriver_type_float.png", "\"float compressionlevel\" [9.5]", "9.5");
  checkWarnsAndWritesLevelSix(gman, "pngdriver_type_string.png", "\"string compressionlevel\" [\"best\"]", "best");
  checkWarnsAndWritesLevelSix(gman, "pngdriver_array.png", "\"integer[2] compressionlevel\" [3 9]", "3 9");
}

// A Display that is not PNG renders the same image with the parameter and logs
// nothing about it, whether its level is valid or not.
void checkNonPngDisplayIgnoresLevelParameter(std::string const& gman, Image const& tif) {
  for (const auto value : {9, 10}) {
    const auto output = std::format("pngdriver_level{}.tif", value);
    const auto run =
        renderLitScene(gman, output, {.mode = "rgb", .displayParameters = levelParameter(value), .options = {}});
    check(run.exitStatus == 0, std::format("a TIFF Display with compressionlevel {} renders", value));
    check(occurrences(run.output, "compressionlevel") == 0,
          std::format("a TIFF Display with compressionlevel {} logs nothing about it", value));
    const auto written = readTIFF(output);
    check(written.ok && written.rgb == tif.rgb,
          std::format("a TIFF Display with compressionlevel {} matches the TIFF without it", value));
  }
}

// Saves a 2x2 image through `output` to its path and returns the level class
// of the file.
std::optional<int> savedLevelClass(GMANOutput& output, std::string const& path) {
  std::remove(path.c_str());
  output.save(GMANOutput::RGB, 1.0f, 1.0f, GMANQuantize{255, 0, 255, 0});
  return levelClassOf(path);
}

// A PNG made without a level is written at level 6, through the constructor
// and through the file driver table.
void checkDefaultArguments() {
  auto constructed = gman::OutputPNG("pngdriver_default_constructed.png", 2, 2);
  check(savedLevelClass(constructed, "pngdriver_default_constructed.png") == 2,
        "gman::OutputPNG with no level writes at zlib level 6");

  const auto tabled = gman::makeFileOutput("png", "pngdriver_default_table.png", 2, 2);
  check(tabled != nullptr && savedLevelClass(*tabled, "pngdriver_default_table.png") == 2,
        "gman::makeFileOutput with no level writes a PNG at zlib level 6");
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <gman-binary>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);

  const auto baseline = checkPngMatchesTiff(gman);
  checkStraightAlpha(gman);
  checkLevelsReachTheFile(gman, baseline.png);
  checkInvalidLevels(gman);
  checkNonPngDisplayIgnoresLevelParameter(gman, baseline.tif);
  checkDefaultArguments();

  return checkSummary("png driver holds");
}
