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
 * An ambientlight adds the shader's ambient term and nothing else the shader
 * computes. A shinymetal sphere of Ka 0.25, Kr 1 and Cs 0.5 under an
 * environment map, lit by an ambientlight of radiance 0.8 alone, reads
 * Os * Cs * Ka * L = 0.1 in the path tracer, the environment term cancelled.
 * The ray tracer reads Os * Cs * (Ka * L + Kr * E) with E the map's radiance,
 * which shows the map is live and the cancellation has something to cancel.
 */

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <format>
#include <string>
#include <utility>
#include <vector>

#include <tiffio.h>

#include "check.h"
#include "exposurescene.h"
#include "gmantexture.h"

namespace {

constexpr RtFloat kKa = 0.25f;
constexpr RtFloat kCs = 0.5f;
constexpr RtFloat kOs = 1.0f;
constexpr int kMapWidth = 8;
constexpr int kMapHeight = 4;
constexpr unsigned char kMapLevel = 200;

char const* const kPicture = "pathtracerambientterm_picture.tif";
char const* const kMap = "pathtracerambientterm.env";

// Surface "shinymetal" "float Ka" [ka] "string texturename" [textureName]'s
// own parameter list.
GMANParameterList shinyMetalParams(RtFloat ka, std::string const& textureName) {
  static GMANDictionary dictionary;
  RtToken tokens[2] = {RI_KA, RI_TEXTURENAME};
  char* names[1] = {const_cast<char*>(textureName.c_str())};
  RtPointer parms[2] = {&ka, names};
  return GMANParameterList(dictionary, 2, tokens, parms);
}

// The plain RGB TIFF gman::makeLatLongEnvironment reads, every texel one
// level, so the map answers one radiance in every direction.
bool writeUniformPicture(std::string const& path) {
  auto* const tif = TIFFOpen(path.c_str(), "w");
  if (tif == nullptr) {
    return false;
  }
  TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, static_cast<std::uint32_t>(kMapWidth));
  TIFFSetField(tif, TIFFTAG_IMAGELENGTH, static_cast<std::uint32_t>(kMapHeight));
  TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 8);
  TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, 3);
  TIFFSetField(tif, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
  TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB);
  TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, 1);

  auto row = std::vector<unsigned char>(static_cast<std::size_t>(kMapWidth) * 3, kMapLevel);
  auto ok = true;
  for (auto y = 0; y < kMapHeight && ok; ++y) {
    ok = TIFFWriteScanline(tif, row.data(), static_cast<std::uint32_t>(y), 0) >= 0;
  }
  TIFFClose(tif);
  return ok;
}

// Prints, per channel, what the renderer read against what was wanted, and
// asserts every pixel is within kFloatTolerance of it.
void checkChannels(std::vector<double> const (&values)[3], double expected, std::string const& renderer,
                   std::string const& what) {
  for (auto c = 0; c < 3; ++c) {
    const auto stat = meanStderr(values[c]);
    const auto error = largestRelativeError(values[c], expected);
    std::printf("%s %s: wanted %.6f; mean %.6f (worst pixel error %.3g) over %zu pixels; bound %.1g\n",
                renderer.c_str(), channelName(c), expected, stat.mean, error, values[c].size(), kFloatTolerance);
    check(error <= kFloatTolerance,
          std::format("{}: every pixel's {} channel reads {}", renderer, channelName(c), what));
  }
}

} // namespace

int main() {
  check(writeUniformPicture(kPicture), std::string(kPicture) + " writes for gman::makeLatLongEnvironment");
  auto textures = gman::TextureRegistry();
  check(gman::makeLatLongEnvironment(kPicture, kMap, textures),
        std::string(kMap) + " writes via gman::makeLatLongEnvironment");

  const auto light = ambientLight(kAmbientRadiance);
  auto sphere = sphereOnAxis(kAmbientSphereRadius, kAmbientSphereDepth);
  sphere->setAppearance(shadedAppearance(loadShader("shinymetal", shinyMetalParams(kKa, kMap)), kCs, kOs, {&light}));
  auto builder = gman::WorldBuilder();
  builder.add(std::move(sphere));
  const auto world = std::move(builder).freeze();

  const auto options = exposureOptions(kAmbientResolution, 1, 4);
  auto ray = GMANFrameBuffer(kAmbientResolution, kAmbientResolution, options.getBackground());
  auto path = GMANFrameBuffer(kAmbientResolution, kAmbientResolution, options.getBackground());
  renderRayTracer(world, options, ray);
  const auto dropped = renderPathTracer(world, options, path);

  const auto readings =
      collectReadings(ray, path, [&](int x, int y) { return fullyCovered(ray, x, y) && fullyCovered(path, x, y); });
  const auto measured = readings.ray[0].size() >= kMinCoveredPixels;
  check(dropped == 0, "the path tracer drops no path");
  check(measured, std::format("at least {} pixels are fully covered in both renderers", kMinCoveredPixels));
  if (!measured) {
    return checkSummary("the path tracer reads the shader's ambient term alone");
  }

  const auto radiance = static_cast<double>(kAmbientRadiance);
  const auto ambient = static_cast<double>(kOs * kCs * kKa) * radiance;
  const auto environment = static_cast<double>(kMapLevel) / 255.0;
  const auto lit = static_cast<double>(kOs * kCs) * (static_cast<double>(kKa) * radiance + environment);
  checkChannels(readings.path, ambient, "path tracer", "Os * Cs * Ka * L");
  checkChannels(readings.ray, lit, "ray tracer", "Os * Cs * (Ka * L + Kr * E)");

  return checkSummary("the path tracer reads the shader's ambient term with its environment term cancelled");
}
