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

#pragma once

#include <unordered_map>
#include <vector>

#include "gman/export.h"
#include "gmancolor.h"
#include "gmanframebuffer.h"
#include "gmanreal.h"
#include "ri.h"

namespace gman {

// Raster coordinate of the centre of sample s along one axis, where
// samplesPerPixel samples tile each pixel and origin is the crop offset.
// The sample buffer owns the sample grid, so this shared geometry lives
// beside it for every renderer.
constexpr Real sampleCentre(int origin, int s, int samplesPerPixel) {
  return static_cast<Real>(origin) + (static_cast<Real>(s) + 0.5f) / static_cast<Real>(samplesPerPixel);
}

// Deleted rather than left to implicit conversion: a double crop origin
// or an int64_t sample index would otherwise truncate to int silently,
// with no -Wconversion in the gate build to catch it.
template <class T, class U, class V> Real sampleCentre(T, U, V) = delete;

} // namespace gman

/*
 * RenderMan API GMANSampleBuffer
 *
 * Holds colour and depth at sample resolution -- xsamples*ysamples
 * samples per output pixel -- and resolves them into a GMANFrameBuffer
 * through an RtFilterFunc. A renderer feeds it samples, either composited
 * ones through zTestAndSet or surfaces that may be partly opaque through
 * addFragment, which keeps the partly opaque ones in front of a sample's
 * opaque surface and composites them at resolve; it does not know about
 * polygons, scanlines or any particular rasterizer, so a REYES
 * micropolygon sampler can reuse it unchanged.
 *
 */

class GMAN_EXPORT GMANSampleBuffer {
public:
  // width/height are the output image's pixel resolution; xsamples/
  // ysamples are samples per pixel along each axis. Every sample starts
  // at background colour and RI_INFINITY depth, so an uncovered pixel
  // resolves to background rather than to indeterminate or black.
  GMANSampleBuffer(int width, int height, int xsamples, int ysamples, const GMANColor& background);
  ~GMANSampleBuffer();

  GMANSampleBuffer(const GMANSampleBuffer&) = delete;
  GMANSampleBuffer& operator=(const GMANSampleBuffer&) = delete;
  GMANSampleBuffer(GMANSampleBuffer&&) = delete;
  GMANSampleBuffer& operator=(GMANSampleBuffer&&) = delete;

  int getSampleWidth(void) const { return sampleWidth; }
  int getSampleHeight(void) const { return sampleHeight; }

  // The per-sample visibility test for a sample that is already composited:
  // if depth is closer than the sample's current depth, stores color, alpha
  // and depth and returns true. A NaN depth fails the test; a NaN or infinite
  // channel of color is stored as 0, a finite channel as it is. sx/sy address
  // the full sample grid (pixel index * samples-per-pixel + local sample
  // index), not a single pixel's own samples. It keeps no fragment and
  // touches only its own sample, so calls on distinct samples may run from
  // distinct threads.
  bool zTestAndSet(int sx, int sy, gman::Real depth, GMANColor const& color, GMANAlpha const& alpha);

  // The per-sample visibility test for a surface that may be partly opaque,
  // addressed as zTestAndSet is. Each channel of alpha is clamped to [0, 1],
  // a NaN read as 1, and the fragment is opaque when no channel is below 1.
  // A fragment no closer than the sample's opaque depth is dropped, a NaN
  // depth included, and false is returned. A closer opaque fragment becomes
  // the sample's opaque surface and removes every kept fragment at or behind
  // its depth; a closer partly opaque fragment is kept with its depth, color
  // and alpha. A NaN or infinite channel of color is stored as 0. Returns
  // true when the fragment changed the sample. resolve composites each
  // sample's kept fragments front to back, equal depths in arrival order,
  // then the sample's opaque surface as the last layer. Calls on distinct
  // sample rows may run from distinct threads at once; calls on one row run
  // one at a time, and a sample's fragments keep the order its calls arrive
  // in. Feed a buffer through addFragment or zTestAndSet, never both: resolve
  // composites exactly the fragments addFragment kept.
  bool addFragment(int sx, int sy, gman::Real depth, GMANColor const& color, GMANAlpha const& alpha);

  // Filters every pixel's covering samples through filterfunc and writes
  // the result to frameBuffer, alpha filtered by the same weights in the
  // same pass and published through frameBuffer->setAlpha. Colour is
  // written as filtered, unclamped; alpha is clamped to [0, 1], a NaN read
  // as 1, so a NaN alpha leaves the pixel opaque. A sample that kept no
  // fragment filters as stored; one that kept fragments filters as the
  // composite of them over its opaque surface (or the background, where it
  // holds none), its alpha 1 minus the transmission left per channel.
  // xwidth/ywidth are the filter's full support width in pixel units,
  // symmetric about the pixel centre being resolved (the RISpec
  // convention every kernel in gmanfilters.cpp already follows); a width
  // wider than the frame filters over every sample the frame holds, and a
  // weight the filter answers that is NaN or infinite counts as 0. Also
  // records, per pixel, the minimum depth among that pixel's own samples,
  // opaque surfaces and kept fragments alike -- retrieve with
  // getResolvedDepth after this returns. Calling it again writes the same
  // frame. A filterfunc that is RiGaussianFilter, RiBoxFilter,
  // RiTriangleFilter, RiCatmullRomFilter or RiSincFilter resolves its rows
  // through gman::parallelFor; any other filter resolves them in order on the
  // calling thread, so a filter that holds state needs no lock.
  void resolve(GMANFrameBuffer* frameBuffer, RtFilterFunc filterfunc, gman::Real xwidth, gman::Real ywidth);

  gman::Real getResolvedDepth(int x, int y) const;

private:
  int width, height;             // output image, pixel resolution
  int xsamples, ysamples;        // samples per pixel, per axis
  int sampleWidth, sampleHeight; // width*xsamples, height*ysamples

  std::vector<GMANColor> sampleColor;    // sampleWidth*sampleHeight
  std::vector<GMANAlpha> sampleAlpha;    // sampleWidth*sampleHeight
  std::vector<gman::Real> sampleDepth;   // sampleWidth*sampleHeight
  std::vector<gman::Real> resolvedDepth; // width*height, filled by resolve()

  struct Fragment {
    gman::Real depth;
    GMANColor colour;
    GMANAlpha alpha;
  };

  struct Composited {
    GMANColor colour;
    GMANAlpha alpha;
    gman::Real nearest;
  };

  // The partly opaque fragments each sample kept, in a map per sample row
  // keyed by sample index: addFragment touches only its own row's map, so
  // distinct rows add fragments at once. Sized to sampleHeight at
  // construction; an opaque frame leaves every map empty.
  std::vector<std::unordered_map<int, std::vector<Fragment>>> fragments;

  std::unordered_map<int, Composited> compositeFragments() const;
  void foldFragmentDepths(std::unordered_map<int, Composited> const& composited);

  inline int sampleIndex(int sx, int sy) const { return sy * sampleWidth + sx; }
  inline int pixelIndex(int x, int y) const { return y * width + x; }
};
