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

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <vector>

#include "gmanbitmap.h"
#include "gmancolor.h"
#include "gmandefaults.h"
#include "gmanerror.h"
#include "gmanfiledrivers.h"
#include "gmanframebuffer.h"
#include "gmangamma.h"
#include "gmanoutput.h"
#include "gmanoutputnarrow.h"
#include "gmanoutputpnm.h"
#include "gmanquantize.h"
#include "gmanreal.h"
#include "gmansampling.h"
#include "ri.h"

/*
 * RenderMan API GMANOutput
 *
 */

namespace {

// The dither draw's hash seed: distinct from every seed a renderer's own
// integrator uses, so a pixel's quantization draw is uncorrelated with
// its shading draws.
constexpr std::uint32_t kDitherSeed = 0x5eed;

// What a refusal rule may ask of the output: the name an error gives it and
// the widest sample, the float it writes and whether it refuses a nonzero one.
struct QuantizeTraits {
  std::string_view displayName;
  int bits;
  bool writesFloat;
  bool doesNotQuantize;
};

struct QuantizeRefusal {
  bool (*applies)(QuantizeTraits const&, GMANQuantize const&);
  int code;
  std::string (*message)(QuantizeTraits const&, GMANQuantize const&);
};

bool ditherUnusable(gman::Real dither) { return !(std::isfinite(dither) && dither >= 0); }

// Evaluated in order; the first row that applies stops the request.
auto const kQuantizeRefusals = std::to_array<QuantizeRefusal>({
    {[](QuantizeTraits const&, GMANQuantize const& q) { return q.one < 0; }, RIE_RANGE,
     [](QuantizeTraits const&, GMANQuantize const& q) {
       return std::format("Quantize one {} must not be negative", q.one);
     }},
    {[](QuantizeTraits const& t, GMANQuantize const& q) { return q.one == 0 && !t.writesFloat; }, RIE_INCAPABLE,
     [](QuantizeTraits const& t, GMANQuantize const&) {
       return std::format("{} writes integer samples; Quantize one 0 cannot be honoured", t.displayName);
     }},
    {[](QuantizeTraits const& t, GMANQuantize const& q) { return q.one > 0 && t.doesNotQuantize; }, RIE_INCAPABLE,
     [](QuantizeTraits const& t, GMANQuantize const& q) {
       return std::format("{} does not quantize; Quantize one {} cannot be honoured; use Quantize \"rgba\" 0 0 0 0 or "
                          "omit it",
                          t.displayName, q.one);
     }},
    {[](QuantizeTraits const&, GMANQuantize const& q) { return q.one > 0 && q.min < 0; }, RIE_RANGE,
     [](QuantizeTraits const&, GMANQuantize const& q) {
       return std::format("Quantize min {} must not be negative", q.min);
     }},
    {[](QuantizeTraits const&, GMANQuantize const& q) { return q.one > 0 && q.min > q.max; }, RIE_RANGE,
     [](QuantizeTraits const&, GMANQuantize const& q) {
       return std::format("Quantize min {} exceeds max {}", q.min, q.max);
     }},
    {[](QuantizeTraits const&, GMANQuantize const& q) { return q.one > 0 && ditherUnusable(q.ditheramplitude); },
     RIE_RANGE,
     [](QuantizeTraits const&, GMANQuantize const& q) {
       return std::format("Quantize dither amplitude {} must be a finite number of 0 or greater", q.ditheramplitude);
     }},
    {[](QuantizeTraits const& t, GMANQuantize const& q) {
       return q.one > 0 && static_cast<std::int64_t>(q.max) > (std::int64_t{1} << t.bits) - 1;
     },
     RIE_INCAPABLE,
     [](QuantizeTraits const& t, GMANQuantize const& q) {
       return std::format("{} writes {}-bit samples; Quantize max {} cannot be honoured", t.displayName, t.bits, q.max);
     }},
});

GMANError unwritableDepthMode(char const* token) {
  return GMANError(RIE_UNIMPLEMENT, RIE_ERROR,
                   std::format("Display mode \"{}\" needs depth, which no driver writes", token).c_str());
}

float floatSample(GMANColor::ColorSampleType v) { return std::isnan(v) ? 0.0f : static_cast<float>(v); }

std::vector<float> floatSamples(GMANBitmap const& image, gman::Real gain, gman::Real gamma) {
  auto const width = static_cast<std::size_t>(image.getWidth());
  auto const height = static_cast<std::size_t>(image.getHeight());
  auto floats = std::vector<float>(4 * width * height);
  for (auto y = std::size_t{0}; y < height; y++) {
    for (auto x = std::size_t{0}; x < width; x++) {
      auto const color = gman::gammaCorrected(image.getPixel(static_cast<int>(x), static_cast<int>(y)), gain, gamma);
      auto const& alpha = image.getAlpha(static_cast<int>(x), static_cast<int>(y));
      auto const coverage =
          (alpha.getRed() + alpha.getGreen() + alpha.getBlue()) / static_cast<GMANColor::ColorSampleType>(3.0);
      auto const idx = 4 * (y * width + x);
      floats[idx + 0] = floatSample(color.getRed());
      floats[idx + 1] = floatSample(color.getGreen());
      floats[idx + 2] = floatSample(color.getBlue());
      floats[idx + 3] = floatSample(coverage);
    }
  }
  return floats;
}

} // namespace

// default constructor

GMANOutput::GMANOutput() : GMANFrameBuffer(), outputName() {}

GMANOutput::GMANOutput(const char* name, int width, int height)
    : GMANFrameBuffer(width, height, kDefaultBGColor), outputName(name) {};

// default constructor
GMANOutput::GMANOutput(const char* name, int width, int height, const GMANColor& background)
    : GMANFrameBuffer(width, height, background), outputName(name) {};

// default destructor
GMANOutput::~GMANOutput() = default;

int GMANOutput::maxBitsPerSample() const { return 8; }

bool GMANOutput::writesFloat() const { return false; }

void GMANOutput::writeFloatImage(DisplayMode /*mode*/, std::vector<float> const& /*samples*/, gman::Real /*gamma*/) {}

namespace gman {

DisplayChannels displayChannels(GMANOutput::DisplayMode mode) {
  switch (mode) {
  case GMANOutput::RGB:
    return {0, 3};
  case GMANOutput::RGBA:
    return {0, 4};
  case GMANOutput::A:
    return {3, 1};
  case GMANOutput::Z:
    throw unwritableDepthMode("z");
  case GMANOutput::AZ:
    throw unwritableDepthMode("az");
  case GMANOutput::RGBAZ:
    throw unwritableDepthMode("rgbaz");
  }
  throw GMANError(RIE_BUG, RIE_SEVERE, "Display mode has no channels");
}

void checkQuantize(GMANOutput const& output, GMANQuantize const& quantize) {
  auto const* const entry = fileDriverEntry(output);
  auto const traits =
      QuantizeTraits{entry != nullptr ? std::string_view(entry->displayName) : "output", output.maxBitsPerSample(),
                     output.writesFloat(), entry != nullptr && entry->doesNotQuantize};
  for (auto const& refusal : kQuantizeRefusals) {
    if (refusal.applies(traits, quantize)) {
      throw GMANError(refusal.code, RIE_ERROR, refusal.message(traits, quantize).c_str());
    }
  }
}

} // namespace gman

void GMANOutput::save(DisplayMode mode, gman::Real gain, gman::Real gamma, GMANQuantize const& quantize) {
  gman::displayChannels(mode);
  gman::checkQuantize(*this, quantize);

  if (quantize.one == 0 && writesFloat()) {
    writeFloatImage(mode, floatSamples(*this, gain, gamma), gamma);
    return;
  }

  const auto bitsPerSample = gman::quantizedBitsPerSample(quantize.max);

  auto const* const entry = gman::fileDriverEntry(*this);
  auto const straightColor = entry != nullptr && entry->straightAlpha && mode != RGB;

  auto samples = std::vector<std::uint16_t>(4 * static_cast<std::size_t>(xres) * static_cast<std::size_t>(yres));
  for (auto y = 0; y < yres; y++) {
    for (auto x = 0; x < xres; x++) {
      auto const& alpha = getAlpha(x, y);
      auto const coverage =
          (alpha.getRed() + alpha.getGreen() + alpha.getBlue()) / static_cast<GMANColor::ColorSampleType>(3.0);
      auto linear = getPixel(x, y);
      if (straightColor && coverage > 0 && coverage < 1) {
        linear = linear / coverage;
      }
      auto const color = gman::gammaCorrected(linear, gain, gamma);

      // One draw per pixel serves R, G, B and alpha: the rule is monotone
      // in v for a fixed draw, so equal channels in stay equal out.
      auto const xi = gman::Real{2.0f * gman::unitFloat(gman::sampleHash(kDitherSeed, x, y, 0, 0)) - 1.0f};

      auto const idx = 4 * (static_cast<std::size_t>(y) * static_cast<std::size_t>(xres) + static_cast<std::size_t>(x));
      samples[idx + 0] = gman::quantizedSample(color.getRed(), quantize, xi);
      samples[idx + 1] = gman::quantizedSample(color.getGreen(), quantize, xi);
      samples[idx + 2] = gman::quantizedSample(color.getBlue(), quantize, xi);
      samples[idx + 3] = gman::quantizedSample(coverage, quantize, xi);
    }
  }
  if (auto* const pnm = dynamic_cast<gman::OutputPNM*>(this)) {
    pnm->setMaxval(quantize.max);
  }
  writeImage(mode, samples, bitsPerSample, gamma);
}
