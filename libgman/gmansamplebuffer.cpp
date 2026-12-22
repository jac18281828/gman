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
#include <ranges>
#include <unordered_map>
#include <vector>

#include "gmancolor.h"
#include "gmancomposite.h"
#include "gmanerror.h"
#include "gmanfinitecolor.h"
#include "gmanframebuffer.h"
#include "gmanmath.h"
#include "gmanparallel.h"
#include "gmanreal.h"
#include "gmansamplebuffer.h"
#include "gmantypes.h"
#include "ri.h"

/*
 * RenderMan API GMANSampleBuffer
 *
 */

namespace {

// RiPixelSamples clamps each axis to [1,16], but that bounds neither
// dimension nor the frame's own resolution -- a 4096x2160 Format at
// 16x16 samples/pixel is 2,264,924,160 samples, past INT_MAX for the
// sample-space width*height multiply, and past any sane allocation at
// sizeof(GMANColor)+sizeof(gman::Real) = 16 bytes/sample (33.8GB there).
// 256Mi samples (4GB) is a generous ceiling for this renderer's scale --
// well past any realistic Format/PixelSamples combination that isn't
// already a mistake -- while still catching one.
constexpr std::size_t kMaxSamples = std::size_t(1) << 28;

constexpr gman::Real kIndexLimit = 0x1p30f;

int indexBound(gman::Real position) {
  return static_cast<int>(GMANClamp<gman::Real>(position, -kIndexLimit, kIndexLimit));
}

GMANColor asColour(GMANAlpha const& alpha) { return GMANColor(alpha.getRed(), alpha.getGreen(), alpha.getBlue()); }

GMANAlpha asAlpha(GMANColor const& colour) { return GMANAlpha(colour.getRed(), colour.getGreen(), colour.getBlue()); }

bool isBuiltInFilter(RtFilterFunc filterfunc) {
  return filterfunc == RiGaussianFilter || filterfunc == RiBoxFilter || filterfunc == RiTriangleFilter ||
         filterfunc == RiCatmullRomFilter || filterfunc == RiSincFilter;
}

[[noreturn]] void refuseSampleCount() {
  throw GMANError(RIE_LIMIT, RIE_SEVERE,
                  "PixelSamples/Format requests more samples than this "
                  "renderer will allocate; reduce Format's resolution "
                  "or PixelSamples.");
}

int sampleExtent(int pixels, int samplesPerPixel) {
  const auto extent = static_cast<long long>(pixels) * samplesPerPixel;
  if (extent < 0 || extent > static_cast<long long>(kMaxSamples)) {
    refuseSampleCount();
  }
  return static_cast<int>(extent);
}

} // namespace

GMANSampleBuffer::GMANSampleBuffer(int w, int h, int xs, int ys, const GMANColor& background)
    : width(w), height(h), xsamples(xs), ysamples(ys), sampleWidth(sampleExtent(w, xs)),
      sampleHeight(sampleExtent(h, ys)) {

  // size_t, not int: sampleWidth*sampleHeight overflows a signed int well
  // within realistic Format/PixelSamples inputs (see kMaxSamples' comment
  // above), and an overflowed, wrapped-negative count turned a too-large
  // request into a too-small allocation that render() then wrote past.
  const auto nSamples = (std::size_t)sampleWidth * (std::size_t)sampleHeight;
  if (nSamples > kMaxSamples) {
    refuseSampleCount();
  }
  sampleColor.assign(nSamples, background);
  sampleAlpha.assign(nSamples, GMANAlpha(0.0));
  sampleDepth.assign(nSamples, RI_INFINITY);
  fragments.resize(static_cast<std::size_t>(sampleHeight));

  const auto nPixels = (std::size_t)width * (std::size_t)height;
  resolvedDepth.assign(nPixels, RI_INFINITY);
}

GMANSampleBuffer::~GMANSampleBuffer() = default;

bool GMANSampleBuffer::zTestAndSet(int sx, int sy, gman::Real depth, GMANColor const& color, GMANAlpha const& alpha) {
  const auto idx = sampleIndex(sx, sy);
  if (depth < sampleDepth[idx]) {
    sampleDepth[idx] = depth;
    sampleColor[idx] = gman::finiteChannels(color);
    sampleAlpha[idx] = alpha;
    return true;
  }
  return false;
}

bool GMANSampleBuffer::addFragment(int sx, int sy, gman::Real depth, GMANColor const& color, GMANAlpha const& alpha) {
  const auto idx = sampleIndex(sx, sy);
  if (!(depth < sampleDepth[idx])) {
    return false;
  }

  const auto coverage = asAlpha(gman::clampCoverage(asColour(alpha)));
  const auto colour = gman::finiteChannels(color);
  auto& rowFragments = fragments[sy];
  if (gman::partlyOpaque(coverage)) {
    rowFragments[idx].push_back({depth, colour, coverage});
    return true;
  }

  sampleDepth[idx] = depth;
  sampleColor[idx] = colour;
  sampleAlpha[idx] = coverage;
  const auto kept = rowFragments.find(idx);
  if (kept == rowFragments.end()) {
    return true;
  }
  std::erase_if(kept->second, [depth](Fragment const& fragment) { return fragment.depth >= depth; });
  if (kept->second.empty()) {
    rowFragments.erase(kept);
  }
  return true;
}

std::unordered_map<int, GMANSampleBuffer::Composited> GMANSampleBuffer::compositeFragments() const {
  auto composited = std::unordered_map<int, Composited>{};
  for (auto const& [idx, kept] : fragments | std::views::join) {
    auto ordered = kept;
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](Fragment const& a, Fragment const& b) { return a.depth < b.depth; });

    auto running = gman::Composite{};
    for (auto const& fragment : ordered) {
      running = gman::composeBehind(running, fragment.colour, asColour(fragment.alpha));
      if (gman::transmissionNegligible(running.transmission)) {
        break;
      }
    }
    if (!gman::transmissionNegligible(running.transmission)) {
      running = gman::composeBehind(running, sampleColor[idx], asColour(sampleAlpha[idx]));
    }
    composited[idx] = {running.colour, asAlpha(gman::kWhite - running.transmission), ordered.front().depth};
  }
  return composited;
}

void GMANSampleBuffer::foldFragmentDepths(std::unordered_map<int, Composited> const& composited) {
  for (auto const& [idx, sample] : composited) {
    auto& depth = resolvedDepth[pixelIndex((idx % sampleWidth) / xsamples, (idx / sampleWidth) / ysamples)];
    depth = GMANMin(depth, sample.nearest);
  }
}

void GMANSampleBuffer::resolve(GMANFrameBuffer* frameBuffer, RtFilterFunc filterfunc, gman::Real xwidth,
                               gman::Real ywidth) {
  const auto xhalf = static_cast<gman::Real>(xwidth / 2.0);
  const auto yhalf = static_cast<gman::Real>(ywidth / 2.0);
  const auto composited = compositeFragments();

  const auto resolveRow = [&](int py) {
    for (auto px = 0; px < width; px++) {

      // Pixel centre, in continuous pixel-space units (pixel px spans
      // [px, px+1)).
      const auto cx = static_cast<gman::Real>(px + 0.5);
      const auto cy = static_cast<gman::Real>(py + 0.5);

      // The sample-index range that can fall within the support box,
      // clamped to the sample grid that actually exists -- no sample
      // exists past the frame edge, so the weighted sum below
      // renormalizes over whatever support survives there rather than
      // assuming a full box every filter width implies.
      auto gxMin = indexBound(floor((cx - xhalf) * xsamples));
      auto gxMax = indexBound(ceil((cx + xhalf) * xsamples)) - 1;
      auto gyMin = indexBound(floor((cy - yhalf) * ysamples));
      auto gyMax = indexBound(ceil((cy + yhalf) * ysamples)) - 1;
      gxMin = GMANMax(gxMin, 0);
      gxMax = GMANMin(gxMax, sampleWidth - 1);
      gyMin = GMANMax(gyMin, 0);
      gyMax = GMANMin(gyMax, sampleHeight - 1);

      auto sum = GMANColor();
      auto alphaSum = GMANAlpha();
      auto weightSum = gman::Real{0.0};

      for (auto gy = gyMin; gy <= gyMax; gy++) {
        // Sample j of n along an axis sits at (j+0.5)/n within its pixel;
        // gy is that sample's index in the full sample grid, so this is
        // its position in the same continuous pixel-space units as cx/cy
        // above, independent of which pixel it belongs to.
        const auto sy = static_cast<gman::Real>((gy + 0.5) / (gman::Real)ysamples);
        const auto dy = sy - cy;
        if (dy < -yhalf || dy > yhalf)
          continue;

        for (auto gx = gxMin; gx <= gxMax; gx++) {
          const auto sx = static_cast<gman::Real>((gx + 0.5) / (gman::Real)xsamples);
          const auto dx = sx - cx;
          if (dx < -xhalf || dx > xhalf)
            continue;

          // The kernel has no notion of its own support (RiBoxFilter
          // returns 1.0 unconditionally) -- the dx/dy bounds above are
          // what give every filter a support region, not the call below.
          const auto filtered = filterfunc(dx, dy, xwidth, ywidth);
          const auto weight = std::isfinite(filtered) ? filtered : 0.0f;
          const auto idx = sampleIndex(gx, gy);
          auto weighted = sampleColor[idx];
          auto weightedAlpha = sampleAlpha[idx];
          const auto folded = composited.find(idx);
          if (folded != composited.end()) {
            weighted = folded->second.colour;
            weightedAlpha = folded->second.alpha;
          }
          weighted = weighted * weight;
          sum = sum + weighted;
          weightedAlpha = weightedAlpha * weight;
          alphaSum = alphaSum + weightedAlpha;
          weightSum += weight;
        }
      }

      if (weightSum > RI_EPSILON || weightSum < -RI_EPSILON) {
        sum = sum / weightSum;
        alphaSum = alphaSum / weightSum;
      }

      // Alpha is a coverage fraction, clamped to [0, 1]. Colour passes
      // unclamped in either direction: above 1 from a bright sample, and
      // below 0 from a negative-lobe kernel such as sinc. The output
      // pipeline clamps colour after Exposure.
      frameBuffer->setPixel(px, py, sum);

      auto clampedAlpha = GMANAlpha(GMANMax<GMANColorSample>(GMANMin<GMANColorSample>(alphaSum.getRed(), 1.0), 0.0),
                                    GMANMax<GMANColorSample>(GMANMin<GMANColorSample>(alphaSum.getGreen(), 1.0), 0.0),
                                    GMANMax<GMANColorSample>(GMANMin<GMANColorSample>(alphaSum.getBlue(), 1.0), 0.0));
      frameBuffer->setAlpha(px, py, clampedAlpha);

      // The resolved depth stands in for the pixel's z for
      // GMANRenderer::getDepth's existing contract -- the minimum among
      // the pixel's own samples, not the wider filter support a
      // width-2-and-up kernel reads for colour.
      auto pixelMinDepth = gman::kRiInfinity<gman::Real>;
      for (auto j = 0; j < ysamples; j++) {
        for (auto i = 0; i < xsamples; i++) {
          const auto sxIdx = px * xsamples + i;
          const auto syIdx = py * ysamples + j;
          pixelMinDepth = GMANMin(pixelMinDepth, sampleDepth[sampleIndex(sxIdx, syIdx)]);
        }
      }
      resolvedDepth[pixelIndex(px, py)] = pixelMinDepth;
    }
  };

  if (isBuiltInFilter(filterfunc)) {
    gman::parallelFor(height, [&](int py, int) { resolveRow(py); });
  } else {
    for (auto py = 0; py < height; py++) {
      resolveRow(py);
    }
  }

  foldFragmentDepths(composited);
}

gman::Real GMANSampleBuffer::getResolvedDepth(int x, int y) const { return resolvedDepth[pixelIndex(x, y)]; }
