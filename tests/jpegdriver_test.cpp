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
 * A `.jpg`/`.jpeg` Display extension must resolve to a real output, not
 * a null one RiWorldEnd would dereference unconditionally.
 * gman::makeFileOutput (gmanfiledrivers.cpp.in) looks up the extension
 * in a compiled-in driver table and throws RIE_BADFILE -- naming the
 * missing library, or "Unrecognized Display file extension" -- for
 * anything it cannot resolve, rather than returning null; the jpeg
 * entry's factory covers `jpg`/`jpeg` whenever libjpeg is linked in.
 *
 * Proof: a .jpg render exits 0, decodes as a well-formed JPEG of the
 * requested size, and is close to the equivalent TIFF render -- JPEG is
 * lossy, so "close" rather than exact. A genuinely unknown extension
 * (.bogus) must fail with a diagnostic and no file, not crash.
 *
 * Revert check: reverting the added dispatch branch in
 * GMANRenderManImpl::RiWorldBegin makes the "JPEG scene renders" and
 * "unknown extension fails with a diagnostic" assertions go red -- back
 * to a null-`output` crash for both.
 */

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio> // jpeglib.h expects FILE already declared
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include <jpeglib.h>
#include <tiffio.h>

#include "check.h"
#include "rungman.h"

namespace {

// GMANHandleError prints to stdout (gmanerror.cpp's print()), so a caller
// after a diagnostic reads the result's stdout-only output.
GMANRunResult runGman(std::string const& gman, std::string const& rib) {
  auto options = GMANRunOptions();
  options.capture = GMANRunOptions::Capture::stdoutOnly;
  return ::runGman(gman, {rib}, options);
}

void writeFile(const std::string& path, const std::string& contents) {
  auto out = std::ofstream(path);
  out << contents;
}

bool nonEmptyFile(const std::string& path) {
  auto error = std::error_code();
  const auto size = std::filesystem::file_size(path, error);
  return !error && size > 0;
}

bool fileExists(const std::string& path) {
  auto error = std::error_code();
  return std::filesystem::exists(path, error);
}

struct Image {
  bool ok = false;
  int width = 0, height = 0;
  std::vector<unsigned char> rgb; // 3 bytes/pixel, row-major, top to bottom
};

Image readJPEG(const std::string& path) {
  auto img = Image();
  auto* fp = std::fopen(path.c_str(), "rb");
  if (fp == nullptr) {
    return img;
  }

  auto cinfo = jpeg_decompress_struct();
  auto jerr = jpeg_error_mgr();
  cinfo.err = jpeg_std_error(&jerr);
  jpeg_create_decompress(&cinfo);
  jpeg_stdio_src(&cinfo, fp);
  if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
    jpeg_destroy_decompress(&cinfo);
    std::fclose(fp);
    return img;
  }
  cinfo.out_color_space = JCS_RGB;
  jpeg_start_decompress(&cinfo);

  img.width = int(cinfo.output_width);
  img.height = int(cinfo.output_height);
  img.rgb.resize(size_t(img.width) * img.height * 3);

  const auto rowStride = img.width * cinfo.output_components;
  auto row = std::vector<unsigned char>(rowStride);
  unsigned char* rowPtr[1];
  auto y = 0;
  while (cinfo.output_scanline < cinfo.output_height) {
    rowPtr[0] = row.data();
    jpeg_read_scanlines(&cinfo, rowPtr, 1);
    std::copy(row.begin(), row.begin() + img.width * 3, img.rgb.begin() + size_t(y) * img.width * 3);
    ++y;
  }

  jpeg_finish_decompress(&cinfo);
  jpeg_destroy_decompress(&cinfo);
  std::fclose(fp);
  img.ok = true;
  return img;
}

struct GreyImage {
  bool ok = false;
  int components = 0;
  int width = 0, height = 0;
  std::vector<unsigned char> samples;
};

GreyImage readGreyJPEG(const std::string& path) {
  auto img = GreyImage();
  auto* fp = std::fopen(path.c_str(), "rb");
  if (fp == nullptr) {
    return img;
  }

  auto cinfo = jpeg_decompress_struct();
  auto jerr = jpeg_error_mgr();
  cinfo.err = jpeg_std_error(&jerr);
  jpeg_create_decompress(&cinfo);
  jpeg_stdio_src(&cinfo, fp);
  if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
    jpeg_destroy_decompress(&cinfo);
    std::fclose(fp);
    return img;
  }
  img.components = cinfo.num_components;
  cinfo.out_color_space = cinfo.jpeg_color_space == JCS_GRAYSCALE ? JCS_GRAYSCALE : JCS_RGB;
  jpeg_start_decompress(&cinfo);

  img.width = int(cinfo.output_width);
  img.height = int(cinfo.output_height);
  const auto rowStride = size_t(img.width) * cinfo.output_components;
  img.samples.resize(rowStride * img.height);
  while (cinfo.output_scanline < cinfo.output_height) {
    unsigned char* rowPtr[1] = {img.samples.data() + size_t(cinfo.output_scanline) * rowStride};
    jpeg_read_scanlines(&cinfo, rowPtr, 1);
  }

  jpeg_finish_decompress(&cinfo);
  jpeg_destroy_decompress(&cinfo);
  std::fclose(fp);
  img.ok = true;
  return img;
}

Image readTIFF(const std::string& path) {
  auto img = Image();
  auto* tif = TIFFOpen(path.c_str(), "r");
  if (tif == nullptr) {
    return img;
  }
  auto width = std::uint32_t{0};
  auto height = std::uint32_t{0};
  TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &width);
  TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &height);

  auto raster = std::vector<std::uint32_t>(size_t(width) * height);
  if (!TIFFReadRGBAImageOriented(tif, width, height, raster.data(), ORIENTATION_TOPLEFT, 0)) {
    TIFFClose(tif);
    return img;
  }
  TIFFClose(tif);

  img.ok = true;
  img.width = int(width);
  img.height = int(height);
  img.rgb.resize(size_t(width) * height * 3);
  for (auto i = std::size_t{0}; i < size_t(width) * height; ++i) {
    img.rgb[i * 3 + 0] = TIFFGetR(raster[i]);
    img.rgb[i * 3 + 1] = TIFFGetG(raster[i]);
    img.rgb[i * 3 + 2] = TIFFGetB(raster[i]);
  }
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

  auto const* alphaSceneTemplate = "Display \"%s\" \"file\" \"a\"\n"
                                   "Format 64 64 1\n"
                                   "Projection \"perspective\" \"fov\" [45]\n"
                                   "WorldBegin\n"
                                   "LightSource \"ambientlight\" 1 \"intensity\" [0.5]\n"
                                   "AttributeBegin\n"
                                   "  Translate 0 0 5\n"
                                   "  Sphere 1 -1 1 360\n"
                                   "AttributeEnd\n"
                                   "WorldEnd\n";

  auto const* rgbaSceneTemplate = "Display \"%s\" \"file\" \"rgba\"\n"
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
  std::snprintf(scene, sizeof scene, sceneTemplate, "jpegdriver.jpg");
  writeFile("jpegdriver.rib", scene);
  // Removed ahead of the run: a build directory is reused across ctest
  // invocations, and a reverted fix that throws before opening the
  // display would otherwise leave the previous good file in place.
  std::remove("jpegdriver.jpg");
  check(runGman(gman, "jpegdriver.rib").exitStatus == 0, "JPEG scene renders");
  check(nonEmptyFile("jpegdriver.jpg"), "JPEG file is non-empty");

  std::snprintf(scene, sizeof scene, sceneTemplate, "jpegdriver.tif");
  writeFile("jpegdriver_tif.rib", scene);
  std::remove("jpegdriver.tif");
  check(runGman(gman, "jpegdriver_tif.rib").exitStatus == 0, "equivalent TIFF scene renders");

  auto jpg = readJPEG("jpegdriver.jpg");
  check(jpg.ok, "JPEG decodes as well-formed");
  check(jpg.width == 64 && jpg.height == 64, "JPEG has the requested dimensions");

  auto tif = readTIFF("jpegdriver.tif");
  check(tif.ok, "TIFF decodes as well-formed");

  if (jpg.ok && tif.ok && jpg.width == tif.width && jpg.height == tif.height) {
    // JPEG is lossy (4:2:0 chroma subsampling and DCT quantization), so an
    // exact match is the wrong bar. This scene is a two-tone silhouette
    // (flat background, flat-shaded sphere), so the loss concentrates in
    // ringing along the silhouette's edge, where libjpeg's 8x8 DCT blocks
    // straddle a sharp discontinuity -- measured directly (quality-75
    // baseline encoding, this scene) at ~5.5% of channel samples over
    // +-24/255. Failing at 10% leaves margin for encoder-version drift
    // while still catching a real defect: a wrong axis, a swapped
    // channel, or a badly misplaced silhouette moves far more than a
    // thin edge band, closer to "most of the image differs."
    const auto tol = 24;
    auto mismatches = std::size_t{0};
    for (auto i = std::size_t{0}; i < jpg.rgb.size(); ++i) {
      if (std::abs(int(jpg.rgb[i]) - int(tif.rgb[i])) > tol) {
        ++mismatches;
      }
    }
    const auto mismatchFraction = double(mismatches) / double(jpg.rgb.size());
    check(mismatchFraction < 0.10, "JPEG pixels are within tolerance of the equivalent TIFF render "
                                   "(fewer than 10% of channel samples exceed +-24/255)");
  }

  // ---- a mode JPEG cannot carry warns and still writes RGB ----
  std::snprintf(scene, sizeof scene, rgbaSceneTemplate, "jpegdriver_rgba.jpg");
  writeFile("jpegdriver_rgba.rib", scene);
  std::remove("jpegdriver_rgba.jpg");
  const auto rgbaRun = runGman(gman, "jpegdriver_rgba.rib");
  check(rgbaRun.exitStatus == 0, "a Display asking for \"rgba\" still exits 0");
  // gmanlog.cpp's screen sink writes a warning's raw text with no "GMAN
  // WARNING: " prefix (only its optional log file gets one), so this
  // checks for the warning's own wording rather than that prefix.
  check(rgbaRun.output.find("JPEG cannot carry alpha samples") != std::string::npos,
        "stdout names the alpha JPEG cannot carry");

  auto rgbaJpg = readJPEG("jpegdriver_rgba.jpg");
  check(rgbaJpg.ok, "the \"rgba\"-requested file still decodes as well-formed JPEG");
  check(rgbaJpg.width == 64 && rgbaJpg.height == 64, "the \"rgba\"-requested file has the requested dimensions");

  // ---- "a" writes the coverage as one grey component, with no warning ----
  std::snprintf(scene, sizeof scene, alphaSceneTemplate, "jpegdriver_a.jpg");
  writeFile("jpegdriver_a.rib", scene);
  std::remove("jpegdriver_a.jpg");
  std::snprintf(scene, sizeof scene, alphaSceneTemplate, "jpegdriver_a.tif");
  writeFile("jpegdriver_a_tif.rib", scene);
  std::remove("jpegdriver_a.tif");
  const auto alphaRun = runGman(gman, "jpegdriver_a.rib");
  check(alphaRun.exitStatus == 0, "a Display asking for \"a\" exits 0");
  check(alphaRun.output.find("cannot carry alpha") == std::string::npos, "an \"a\" Display warns of nothing");
  check(runGman(gman, "jpegdriver_a_tif.rib").exitStatus == 0, "equivalent \"a\" TIFF scene renders");

  const auto alphaJpg = readGreyJPEG("jpegdriver_a.jpg");
  check(alphaJpg.ok, "the \"a\" file decodes as well-formed JPEG");
  check(alphaJpg.components == 1, "the \"a\" file holds one component");
  check(alphaJpg.width == 64 && alphaJpg.height == 64, "the \"a\" file has the requested dimensions");
  const auto alphaTif = readTIFF("jpegdriver_a.tif");
  check(alphaTif.ok, "the \"a\" TIFF decodes as well-formed");
  if (alphaJpg.ok && alphaJpg.components == 1 && alphaTif.ok && alphaJpg.width == alphaTif.width &&
      alphaJpg.height == alphaTif.height) {
    const auto tol = 24;
    auto mismatches = std::size_t{0};
    for (auto i = std::size_t{0}; i < alphaJpg.samples.size(); ++i) {
      if (std::abs(int(alphaJpg.samples[i]) - int(alphaTif.rgb[3 * i])) > tol) {
        ++mismatches;
      }
    }
    check(
        double(mismatches) / double(alphaJpg.samples.size()) < 0.10,
        "the \"a\" JPEG's coverage is within tolerance of the \"a\" TIFF's (fewer than 10% of samples exceed +-24/255)");
    check(alphaJpg.samples[32 * 64 + 32] > 200, "the \"a\" JPEG reads the sphere's centre as covered");
    check(alphaJpg.samples[0] < 55, "the \"a\" JPEG reads the background corner as uncovered");
  }

  // ---- a genuinely unknown extension must diagnose, not crash ----
  std::snprintf(scene, sizeof scene, sceneTemplate, "jpegdriver.bogus");
  writeFile("jpegdriver_bogus.rib", scene);
  std::remove("jpegdriver.bogus");
  const auto bogusExit = runGman(gman, "jpegdriver_bogus.rib").exitStatus;
  check(bogusExit != 0 && bogusExit != -1, "an unrecognized Display extension fails cleanly (not a crash)");
  check(!fileExists("jpegdriver.bogus"), "an unrecognized Display extension writes no file");

  // ---- a Display path whose directory does not exist must fail loudly,
  // not silently report success ----
  std::snprintf(scene, sizeof scene, sceneTemplate, "nonexistent-dir/jpegdriver.jpg");
  writeFile("jpegdriver_unwritable.rib", scene);
  const auto unwritableRun = runGman(gman, "jpegdriver_unwritable.rib");
  check(unwritableRun.exitStatus != 0, "a Display path inside a nonexistent directory fails");
  check(unwritableRun.output.find("Unable to open output file") != std::string::npos,
        "the failure names \"Unable to open output file\"");

  return checkSummary("jpeg driver holds");
}
