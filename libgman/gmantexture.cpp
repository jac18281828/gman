/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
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

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "gmanasciicase.h"
#include "gmancolor.h"
#include "gmanlog.h"
#include "gmanoutputtiff.h"
#include "gmantexture.h"
#include "gmantiff.h"
#include "ri.h"

namespace gman {

namespace {

constexpr RtFloat kIndexLimit = 0x1p30f;
constexpr RtFloat kHalf = 0.5f;

// A single opaque black texel: what a missing, unreadable or unsupported
// file decodes to.
std::vector<GMANColor> blackTexel() { return std::vector<GMANColor>(1, kBlack); }

// Resolves one axis index against wrap, reporting whether the resolved
// texel is real (clamp, periodic) or stands in for the wrap's own "outside
// the image" colour (black). Uniform across both axes and both filter
// taps, so a coordinate anywhere outside [0, 1] -- not just past the
// image's outer edge -- already gets clamp/periodic/black's own answer
// with no separate top-level check.
RtInt wrapIndex(RtInt i, RtInt dim, TextureWrap wrap, bool& valid) {
  valid = true;
  switch (wrap) {
  case TEXTURE_PERIODIC: {
    const auto m = i % dim;
    return m < 0 ? m + dim : m;
  }
  case TEXTURE_BLACK:
    if (i < 0 || i >= dim) {
      valid = false;
      return 0;
    }
    return i;
  case TEXTURE_CLAMP:
  default:
    if (i < 0)
      return 0;
    if (i >= dim)
      return dim - 1;
    return i;
  }
}

struct TexelAxis {
  RtInt index;
  RtFloat fraction;
};

RtFloat texelPastIndexRange(RtFloat s, RtFloat x, RtInt dim, TextureWrap wrap) {
  if (wrap != TEXTURE_PERIODIC) {
    return std::copysign(kIndexLimit, x);
  }
  auto position = static_cast<double>(x);
  if (!std::isfinite(x)) {
    position = static_cast<double>(s) * dim;
  }
  return static_cast<RtFloat>(std::fmod(position, static_cast<double>(dim)));
}

// Texel centres sit at (i + 0.5) / dim; solving that for i turns s into a
// coordinate where an integer means "exactly this texel's centre" and a
// half-integer means "exactly between two centres" -- what the direct cache
// assertions in tests/texture_test.cpp pin.
TexelAxis texelAxis(RtFloat s, RtInt dim, TextureWrap wrap) {
  auto x = s * static_cast<RtFloat>(dim) - kHalf;
  if (std::fabs(x) >= kIndexLimit) {
    x = texelPastIndexRange(s, x, dim, wrap);
  }
  const auto whole = std::floor(x);
  return {static_cast<RtInt>(whole), x - whole};
}

// Matches a wrap name case-insensitively, the way gmanribparse.cpp's
// filterByName matches a pixel filter.
bool wrapByName(std::string const& name, TextureWrap& wrap) {
  if (equalsIgnoreCase(name, "periodic")) {
    wrap = TEXTURE_PERIODIC;
    return true;
  }
  if (equalsIgnoreCase(name, "clamp")) {
    wrap = TEXTURE_CLAMP;
    return true;
  }
  if (equalsIgnoreCase(name, "black")) {
    wrap = TEXTURE_BLACK;
    return true;
  }
  return false;
}

// Parses libtiff's Pixar wrap-modes tag's "<swrap>,<twrap>" -- the form
// libtiff's own texture tools write. False, leaving swrap/twrap
// untouched, unless both halves name a known wrap mode.
bool parseWrapModes(char const* tag, TextureWrap& swrap, TextureWrap& twrap) {
  const auto joined = std::string(tag);
  const auto comma = joined.find(',');
  if (comma == std::string::npos) {
    return false;
  }
  auto s = TextureWrap{};
  auto t = TextureWrap{};
  if (!wrapByName(joined.substr(0, comma), s) || !wrapByName(joined.substr(comma + 1), t)) {
    return false;
  }
  swrap = s;
  twrap = t;
  return true;
}

// RISpec's wrap names, written lower-case -- the inverse of wrapByName.
char const* wrapName(TextureWrap wrap) {
  switch (wrap) {
  case TEXTURE_PERIODIC:
    return "periodic";
  case TEXTURE_BLACK:
    return "black";
  case TEXTURE_CLAMP:
  default:
    return "clamp";
  }
}

// Whether the file stores 16 bits per sample but decoded at 8, so its
// texture carries less precision than the file holds.
bool readNarrowed(TIFFReader const& reader, std::uint16_t bitsPerSample) {
  return reader.storedBitsPerSample() == 16 && bitsPerSample == 8;
}

// Row y of rgb (w pixels, three samples each) as the bytes libtiff expects
// for a bitsPerSample-bit scanline: one byte per sample at 8 bits, one
// host-order uint16 per sample at 16.
std::vector<unsigned char> scanlineBytes(std::vector<std::uint16_t> const& rgb, std::uint32_t w, std::uint32_t y,
                                         std::uint16_t bitsPerSample) {
  const auto samples = static_cast<std::size_t>(w) * 3;
  const auto first = rgb.begin() + static_cast<std::size_t>(y) * samples;
  if (bitsPerSample == 16) {
    auto row = std::vector<unsigned char>(samples * sizeof(std::uint16_t));
    std::memcpy(row.data(), &*first, row.size());
    return row;
  }
  return std::vector<unsigned char>(first, first + samples);
}

// Writes rgb (w*h pixels, three samples each, top-left oriented, each in
// [0, 2^bitsPerSample - 1]) to name as a single-level RGB TIFF of
// bitsPerSample bits, 8 or 16, carrying sw/tw in the Pixar wrap-modes tag
// and format in the Pixar texture-format tag. False, removing any partial
// file, if the file cannot be opened, a scanline fails to write or the file
// fails to close.
bool writeTexture(const std::string& name, uint32_t w, uint32_t h, std::uint16_t bitsPerSample,
                  std::vector<std::uint16_t> const& rgb, TextureWrap sw, TextureWrap tw, std::string const& format) {
  auto writer = TIFFWriter(name, w, h, 3, bitsPerSample, OutputTIFF::NONE);
  if (!writer.isOpen()) {
    return false;
  }

  writer.setRowsPerStrip(1);
  const auto wrapModes = std::string(wrapName(sw)) + "," + wrapName(tw);
  writer.setWrapModes(wrapModes);
  writer.setTextureFormat(format);

  auto writeOk = true;
  for (auto y = std::uint32_t{0}; y < h && writeOk; ++y) {
    auto row = scanlineBytes(rgb, w, y, bitsPerSample);
    writeOk = writer.writeScanline(row.data(), y);
  }

  const auto closed = writer.close();
  const auto written = writeOk && closed;
  if (!written) {
    std::remove(name.c_str());
  }
  return written;
}

// Opens pictureName and decodes it into w/h/bitsPerSample/rgb, the shape
// makeTexture and makeLatLongEnvironment share. who names the caller
// ("MakeTexture", "MakeLatLongEnvironment") in a warning; each keeps its own
// exact message text otherwise. A 16-bit picture decoded at 8 bits warns
// that it was narrowed. False, w/h/rgb left as decode leaves them, on either
// failure.
bool openAndDecodePicture(char const* who, std::string const& pictureName, std::string const& textureName, uint32_t& w,
                          uint32_t& h, std::uint16_t& bitsPerSample, std::vector<std::uint16_t>& rgb) {
  auto reader = TIFFReader(pictureName);
  if (!reader.isOpen()) {
    warning("{} \"{}\": cannot open picture \"{}\"", who, textureName.c_str(), pictureName.c_str());
    return false;
  }

  if (!reader.decode(w, h, bitsPerSample, rgb)) {
    warning("{} \"{}\": cannot decode picture \"{}\"", who, textureName.c_str(), pictureName.c_str());
    return false;
  }

  if (readNarrowed(reader, bitsPerSample)) {
    warning("{} \"{}\": 16-bit picture \"{}\" read at 8 bits", who, textureName.c_str(), pictureName.c_str());
  }

  return true;
}

} // namespace

Texture::Texture(std::string const& name) : width(1), height(1) {
  auto reader = TIFFReader(name);
  if (!reader.isOpen()) {
    warningOnce("texture \"{}\": cannot open, using opaque black", name.c_str());
    texels = blackTexel();
    return;
  }

  const auto wrapModes = reader.wrapModes();
  if (wrapModes && !parseWrapModes(wrapModes->c_str(), swrap, twrap)) {
    warningOnce("texture \"{}\": unrecognized wrap modes \"{}\", using clamp", name.c_str(), wrapModes->c_str());
  }

  auto w = std::uint32_t{0};
  auto h = std::uint32_t{0};
  auto bitsPerSample = std::uint16_t{0};
  auto rgb = std::vector<std::uint16_t>();
  // A 16-bit RGB or greyscale file reads at full depth; every other layout
  // libtiff knows -- greyscale, palette, RGB, RGBA -- reads through its
  // 8-bit conversion instead of a switch over the photometric tag.
  // Top-left oriented: row 0 comes back as the image's top row, which is
  // texture space's own convention -- t=0 is the top, with no flip.
  const auto ok = reader.decode(w, h, bitsPerSample, rgb);

  if (!ok) {
    warningOnce("texture \"{}\": cannot decode, using opaque black", name.c_str());
    texels = blackTexel();
    return;
  }

  if (readNarrowed(reader, bitsPerSample)) {
    warningOnce("texture \"{}\": 16-bit file read at 8 bits", name.c_str());
  }

  width = static_cast<RtInt>(w);
  height = static_cast<RtInt>(h);
  const auto maxSample = static_cast<RtFloat>((1u << bitsPerSample) - 1u);
  texels.reserve(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
  for (auto i = std::size_t{0}; i < rgb.size(); i += 3) {
    texels.push_back(GMANColor(static_cast<RtFloat>(rgb[i + 0]) / maxSample,
                               static_cast<RtFloat>(rgb[i + 1]) / maxSample,
                               static_cast<RtFloat>(rgb[i + 2]) / maxSample));
  }
}

GMANColor Texture::sample(RtFloat s, RtFloat t, TextureWrap wrap) const { return sample(s, t, wrap, wrap); }

GMANColor Texture::sample(RtFloat s, RtFloat t, TextureWrap swrap, TextureWrap twrap) const {
  if (!std::isfinite(s) || !std::isfinite(t)) {
    constexpr RtFloat kNaN = std::numeric_limits<RtFloat>::quiet_NaN();
    return GMANColor(kNaN, kNaN, kNaN);
  }
  auto const xAxis = texelAxis(s, width, swrap);
  auto const yAxis = texelAxis(t, height, twrap);
  auto const x0 = xAxis.index;
  auto const y0 = yAxis.index;
  auto const fx = xAxis.fraction;
  auto const fy = yAxis.fraction;

  auto xValid0 = false;
  auto xValid1 = false;
  auto yValid0 = false;
  auto yValid1 = false;
  auto ix0 = wrapIndex(x0, width, swrap, xValid0);
  auto ix1 = wrapIndex(x0 + 1, width, swrap, xValid1);
  auto iy0 = wrapIndex(y0, height, twrap, yValid0);
  auto iy1 = wrapIndex(y0 + 1, height, twrap, yValid1);

  auto c00 = (xValid0 && yValid0) ? texel(ix0, iy0) : kBlack;
  auto c10 = (xValid1 && yValid0) ? texel(ix1, iy0) : kBlack;
  auto c01 = (xValid0 && yValid1) ? texel(ix0, iy1) : kBlack;
  auto c11 = (xValid1 && yValid1) ? texel(ix1, iy1) : kBlack;

  auto w00 = (1 - fx) * (1 - fy);
  auto w10 = fx * (1 - fy);
  auto w01 = (1 - fx) * fy;
  auto w11 = fx * fy;

  return GMANColor(w00 * c00.getRed() + w10 * c10.getRed() + w01 * c01.getRed() + w11 * c11.getRed(),
                   w00 * c00.getGreen() + w10 * c10.getGreen() + w01 * c01.getGreen() + w11 * c11.getGreen(),
                   w00 * c00.getBlue() + w10 * c10.getBlue() + w01 * c01.getBlue() + w11 * c11.getBlue());
}

std::shared_ptr<Texture const> TextureRegistry::resolve(std::string const& name) {
  auto it = textures.find(name);
  if (it == textures.end()) {
    it = textures.emplace(name, std::make_shared<Texture const>(name)).first;
  }
  return it->second;
}

void TextureRegistry::forget(std::string const& name) { textures.erase(name); }

void TextureRegistry::clear() { textures.clear(); }

Texture& TextureCache::entry(std::string const& name) {
  auto it = textures.find(name);
  if (it == textures.end()) {
    it = textures.emplace(name, Texture(name)).first;
  }
  return it->second;
}

GMANColor TextureCache::sample(std::string const& name, RtFloat s, RtFloat t, TextureWrap wrap) {
  return entry(name).sample(s, t, wrap);
}

GMANColor TextureCache::sample(std::string const& name, RtFloat s, RtFloat t) {
  auto& tex = entry(name);
  return tex.sample(s, t, tex.swrap, tex.twrap);
}

void TextureCache::forget(std::string const& name) { textures.erase(name); }

void TextureCache::clear() { textures.clear(); }

TextureCache& textureCache() {
  static auto cache = TextureCache();
  return cache;
}

bool makeTexture(char const* picture, char const* texture, char const* swrap, char const* twrap) {
  const auto textureName = std::string(texture != nullptr ? texture : "");
  if (textureName.empty()) {
    warning("MakeTexture: empty texture name; request skipped.");
    return false;
  }

  auto sw = TextureWrap{};
  auto tw = TextureWrap{};
  if (!wrapByName(swrap != nullptr ? swrap : "", sw) || !wrapByName(twrap != nullptr ? twrap : "", tw)) {
    warning("MakeTexture \"{}\": unknown wrap mode \"{}\",\"{}\"", textureName.c_str(), swrap != nullptr ? swrap : "",
            twrap != nullptr ? twrap : "");
    return false;
  }

  const auto pictureName = std::string(picture != nullptr ? picture : "");
  auto w = std::uint32_t{0};
  auto h = std::uint32_t{0};
  auto bitsPerSample = std::uint16_t{0};
  auto rgb = std::vector<std::uint16_t>();
  // Same decode call Texture's own constructor uses: a texture made
  // from a picture samples identically to that picture at every texel
  // centre.
  if (!openAndDecodePicture("MakeTexture", pictureName, textureName, w, h, bitsPerSample, rgb)) {
    return false;
  }

  if (!writeTexture(textureName, w, h, bitsPerSample, rgb, sw, tw, "Plain Texture")) {
    warning("MakeTexture \"{}\": failed to write", textureName.c_str());
    return false;
  }

  textureCache().forget(textureName);
  return true;
}

bool makeLatLongEnvironment(char const* picture, char const* texture) {
  const auto textureName = std::string(texture != nullptr ? texture : "");
  if (textureName.empty()) {
    warning("MakeLatLongEnvironment: empty texture name; request skipped.");
    return false;
  }

  const auto pictureName = std::string(picture != nullptr ? picture : "");
  auto w = std::uint32_t{0};
  auto h = std::uint32_t{0};
  auto bitsPerSample = std::uint16_t{0};
  auto rgb = std::vector<std::uint16_t>();
  if (!openAndDecodePicture("MakeLatLongEnvironment", pictureName, textureName, w, h, bitsPerSample, rgb)) {
    return false;
  }

  // RISpec 3.2 Sec 7.1.2: periodic in s so longitude 0 and 360 meet
  // without a seam, clamp in t so the poles hold their edge row/texel.
  if (!writeTexture(textureName, w, h, bitsPerSample, rgb, TEXTURE_PERIODIC, TEXTURE_CLAMP, "LatLong Environment")) {
    warning("MakeLatLongEnvironment \"{}\": failed to write", textureName.c_str());
    return false;
  }

  textureCache().forget(textureName);
  return true;
}

} // namespace gman
