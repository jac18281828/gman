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

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <format>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "gmanasciicase.h"
#include "gmancolor.h"
#include "gmanerror.h"
#include "gmanlog.h"
#include "gmanoutputtiff.h"
#include "gmanreal.h"
#include "gmantexture.h"
#include "gmantexturearea.h"
#include "gmantiff.h"
#include "ri.h"

namespace gman {

namespace {

constexpr Real kIndexLimit = 0x1p30f;
constexpr Real kHalf = 0.5f;

// Squared widths are in texels. One bilinear read spreads as far as the average over a box sqrt(3) texels wide, so a
// read this wide or narrower takes the full-size texels, and one kNextCopySpread wide takes the next copy alone.
constexpr auto kReadSpread = Real{3};
constexpr auto kCopyStepSquared = Real{4};
constexpr auto kNextCopySpread = kReadSpread * kCopyStepSquared;
constexpr auto kMostReads = Real{64};

// A single opaque black texel: what a missing, unreadable or unsupported
// file decodes to.
std::vector<GMANColor> blackTexel() { return std::vector<GMANColor>(1, kBlack); }

// Resolves one axis index against wrap, reporting whether the resolved
// texel is real (clamp, periodic) or stands in for the wrap's own "outside
// the image" colour (black). Uniform across both axes and both filter
// taps, so a coordinate anywhere outside [0, 1] -- not just past the
// image's outer edge -- already gets clamp/periodic/black's own answer
// with no separate top-level check.
int wrapIndex(int i, int dim, TextureWrap wrap, bool& valid) {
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
  int index;
  Real fraction;
};

Real texelPastIndexRange(Real s, Real x, int dim, TextureWrap wrap) {
  if (wrap != TEXTURE_PERIODIC) {
    return std::copysign(kIndexLimit, x);
  }
  auto position = static_cast<double>(x);
  if (!std::isfinite(x)) {
    position = static_cast<double>(s) * dim;
  }
  return static_cast<Real>(std::fmod(position, static_cast<double>(dim)));
}

// Texel centres sit at (i + 0.5) / dim; solving that for i turns s into a
// coordinate where an integer means "exactly this texel's centre" and a
// half-integer means "exactly between two centres" -- what the direct sampler
// assertions in tests/texture_test.cpp pin.
TexelAxis texelAxis(Real s, int dim, TextureWrap wrap) {
  auto x = s * static_cast<Real>(dim) - kHalf;
  if (std::fabs(x) >= kIndexLimit) {
    x = texelPastIndexRange(s, x, dim, wrap);
  }
  const auto whole = std::floor(x);
  return {static_cast<int>(whole), x - whole};
}

// The full-size texels or a halved copy of them: its first texel in the texture's vector and its sides.
struct Level {
  std::size_t first = 0;
  int width = 1;
  int height = 1;
};

bool isOneTexel(Level const& level) { return level.width == 1 && level.height == 1; }

// The copy that follows level in the vector: each side halved, rounding down, and at least 1.
Level halved(Level const& level) {
  return {level.first + static_cast<std::size_t>(level.width) * level.height, std::max(1, level.width / 2),
          std::max(1, level.height / 2)};
}

// A side is cut into from texels and again into to. The length that texel i of the first shares with texel k of the
// second, where a texel of the first is to long: exact in integers.
std::int64_t sharedLength(std::int64_t i, std::int64_t k, std::int64_t from, std::int64_t to) {
  return std::min((i + 1) * to, (k + 1) * from) - std::max(i * to, k * from);
}

// The mean of the texels of from that texel (x, y) of to covers, each weighted by the share of it that lies inside.
GMANColor meanOver(std::vector<GMANColor> const& texels, Level const& from, Level const& to, std::int64_t x,
                   std::int64_t y) {
  auto sum = kBlack;
  for (auto j = y * from.height / to.height; j * to.height < (y + 1) * from.height; ++j) {
    const auto row = from.first + static_cast<std::size_t>(j) * from.width;
    const auto down = sharedLength(j, y, from.height, to.height);
    for (auto i = x * from.width / to.width; i * to.width < (x + 1) * from.width; ++i) {
      sum = sum + texels[row + i] * static_cast<Real>(down * sharedLength(i, x, from.width, to.width));
    }
  }
  return sum / (static_cast<Real>(from.width) * static_cast<Real>(from.height));
}

// Appends to texels, which end with those of level, each copy that follows it.
void appendCopies(std::vector<GMANColor>& texels, Level level) {
  for (; !isOneTexel(level); level = halved(level)) {
    const auto next = halved(level);
    for (auto y = 0; y < next.height; ++y) {
      for (auto x = 0; x < next.width; ++x) {
        texels.push_back(meanOver(texels, level, next, x, y));
      }
    }
  }
}

// A texture's texels, the copies after the full-size ones, and how a coordinate outside [0, 1] resolves in each.
struct Copies {
  std::vector<GMANColor> const& texels;
  TextureWrap swrap = TEXTURE_CLAMP;
  TextureWrap twrap = TEXTURE_CLAMP;
};

// The bilinear read of level at (s, t).
GMANColor readLevel(Copies const& copies, Level const& level, Real s, Real t) {
  auto const xAxis = texelAxis(s, level.width, copies.swrap);
  auto const yAxis = texelAxis(t, level.height, copies.twrap);
  auto const x0 = xAxis.index;
  auto const y0 = yAxis.index;
  auto const fx = xAxis.fraction;
  auto const fy = yAxis.fraction;

  auto xValid0 = false;
  auto xValid1 = false;
  auto yValid0 = false;
  auto yValid1 = false;
  auto ix0 = wrapIndex(x0, level.width, copies.swrap, xValid0);
  auto ix1 = wrapIndex(x0 + 1, level.width, copies.swrap, xValid1);
  auto iy0 = wrapIndex(y0, level.height, copies.twrap, yValid0);
  auto iy1 = wrapIndex(y0 + 1, level.height, copies.twrap, yValid1);

  const auto texel = [&](int x, int y) {
    return copies.texels[level.first + static_cast<std::size_t>(y) * level.width + x];
  };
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

// An area of a texture in texels of its full size: the squares of its long and short sides, and the change of s and t
// along the whole of the long one.
struct TexelArea {
  Real longSquared = 0;
  Real shortSquared = 0;
  Real alongS = 0;
  Real alongT = 0;
};

// The part of whole that area covers, to average over, or nothing where a read at a point serves: the part is no wider
// than one read, or is unknown, its steps spanning no surface seen along its ray or the result not finite.
std::optional<TexelArea> texelArea(TextureArea const& area, Level const& whole) {
  // A point offset q across the ray lies q.acrossU / det steps along u and q.acrossV / det steps along v.
  const auto acrossU = area.v.P.cross(area.ray);
  const auto acrossV = area.ray.cross(area.u.P);
  const auto det = area.u.P.dot(acrossU);
  if (det == 0) {
    return std::nullopt;
  }
  const auto width = static_cast<Real>(whole.width);
  const auto height = static_cast<Real>(whole.height);
  const auto scale = area.width / det;
  // x and y lie across the ray: the changes of s and of t over the area, in texels.
  const auto x = (acrossU * area.u.s + acrossV * area.v.s) * (scale * width);
  const auto y = (acrossU * area.u.t + acrossV * area.v.t) * (scale * height);
  const auto xx = x.dot(x);
  const auto yy = y.dot(y);
  if (!std::isfinite(xx + yy)) {
    return std::nullopt;
  }
  const auto xy = x.dot(y);
  const auto middle = (xx + yy) * kHalf;
  const auto radius = std::hypot((xx - yy) * kHalf, xy);
  const auto longSquared = middle + radius;
  if (longSquared <= kReadSpread) {
    return std::nullopt;
  }
  const auto longSide = std::sqrt(longSquared);
  const auto angle = std::atan2(2 * xy, xx - yy) * kHalf;
  return TexelArea{longSquared, std::max(Real{0}, middle - radius), std::cos(angle) * longSide / width,
                   std::sin(angle) * longSide / height};
}

// The mean over area about (s, t): reads evenly spaced along its long side, each as wide as its short one.
GMANColor averaged(Copies const& copies, Level level, TexelArea const& area, Real s, Real t) {
  const auto reads =
      std::min(kMostReads, std::ceil(std::sqrt(area.longSquared / std::max(area.shortSquared, kReadSpread))));
  auto readSquared = std::max(area.shortSquared, area.longSquared / (reads * reads));
  while (readSquared >= kNextCopySpread && !isOneTexel(level)) {
    level = halved(level);
    readSquared /= kCopyStepSquared;
  }
  // The share of the next copy that spreads the blend of the two as far as a read is wide.
  const auto next = isOneTexel(level) ? level : halved(level);
  const auto share = std::clamp((readSquared - kReadSpread) / (kNextCopySpread - kReadSpread), Real{0}, Real{1});
  auto sum = kBlack;
  for (auto k = 0; k < static_cast<int>(reads); ++k) {
    const auto along = (static_cast<Real>(k) + kHalf) / reads - kHalf;
    const auto readS = s + along * area.alongS;
    const auto readT = t + along * area.alongT;
    sum = sum + readLevel(copies, level, readS, readT) * (1 - share) + readLevel(copies, next, readS, readT) * share;
  }
  return sum / reads;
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

void reportUnwritten(char const* who, std::string const& textureName) {
  const auto message = std::format("{} could not write \"{}\"; no texture was made.", who, textureName);
  auto error = GMANError(RIE_SYSTEM, RIE_ERROR, message.c_str());
  GMANHandleError(error);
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

  width = static_cast<int>(w);
  height = static_cast<int>(h);
  const auto maxSample = static_cast<Real>((1u << bitsPerSample) - 1u);
  const auto whole = Level{0, width, height};
  auto last = whole;
  while (!isOneTexel(last)) {
    last = halved(last);
  }
  // Room for every copy at once, so that the vector never holds its texels twice.
  texels.reserve(last.first + 1);
  for (auto i = std::size_t{0}; i < rgb.size(); i += 3) {
    texels.push_back(GMANColor(static_cast<Real>(rgb[i + 0]) / maxSample, static_cast<Real>(rgb[i + 1]) / maxSample,
                               static_cast<Real>(rgb[i + 2]) / maxSample));
  }
  appendCopies(texels, whole);
}

GMANColor Texture::sample(Real s, Real t, TextureWrap wrap) const { return sample(s, t, wrap, wrap); }

GMANColor Texture::sample(Real s, Real t, TextureWrap swrap, TextureWrap twrap) const {
  if (!std::isfinite(s) || !std::isfinite(t)) {
    constexpr Real kNaN = std::numeric_limits<Real>::quiet_NaN();
    return GMANColor(kNaN, kNaN, kNaN);
  }
  const auto whole = Level{0, width, height};
  const auto copies = Copies{texels, swrap, twrap};
  auto const* const published = publishedTextureArea();
  const auto area = published != nullptr ? texelArea(*published, whole) : std::nullopt;
  if (!area) {
    return readLevel(copies, whole, s, t);
  }
  return averaged(copies, whole, *area, s, t);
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

TextureResolver::TextureResolver(TextureRegistry& registry) : registry(registry) {}

std::shared_ptr<Texture const> TextureResolver::resolve(std::string const& name) const {
  return registry.resolve(name);
}

bool makeTexture(char const* picture, char const* texture, char const* swrap, char const* twrap,
                 TextureRegistry& textures) {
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
    reportUnwritten("MakeTexture", textureName);
    return false;
  }

  textures.forget(textureName);
  return true;
}

bool makeLatLongEnvironment(char const* picture, char const* texture, TextureRegistry& textures) {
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
    reportUnwritten("MakeLatLongEnvironment", textureName);
    return false;
  }

  textures.forget(textureName);
  return true;
}

} // namespace gman
