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

#include <optional>
#include <vector>

#include "gmancolor.h"
#include "gmannormal.h"
#include "gmanreal.h"

/*
 * The path tracer's post-sampling stage: a filter reads the resolved image
 * and the guides the path tracer writes beside it, and returns the filtered
 * colour. A filter reads a GuidedImage as const, so it writes neither guide.
 *
 * atrousDenoise is the edge-avoiding a-trous wavelet filter of H. Dammertz,
 * D. Sewtz, J. Hanika and H. P. A. Lensch, "Edge-Avoiding A-Trous Wavelet
 * Transform for fast Global Illumination Filtering", High Performance
 * Graphics 2010, with first-hit albedo standing in for the paper's
 * world-space position guide. Albedo is scale-free in [0, 1], where a
 * position's sigma would depend on scene units.
 *
 * The filter averages the camera rays that hit a surface. A pixel's coverage
 * is the fraction of its camera rays that hit one, and the background takes
 * the rest of the pixel. The filter reads each covered pixel's surface colour,
 * (color - (1 - coverage) * background) / coverage, and its surface guides,
 * albedo / coverage and normal / coverage.
 */

namespace gman {

// A resolved image and its guides. Pixel (x, y) is element y * width + x of
// each vector.
struct GuidedImage {
  int width = 0;
  int height = 0;
  // Resolved radiance, linear, before exposure, averaged over every camera ray.
  std::vector<GMANColor> color;
  // First-hit diffuse reflectance, averaged over every camera ray.
  std::vector<GMANColor> albedo;
  // First-hit normal, camera space, facing the camera, averaged over every
  // camera ray.
  std::vector<GMANNormal> normal;
  // The fraction of the camera rays that hit a surface, in [0, 1].
  std::vector<Real> coverage;
  // The radiance of a camera ray that hits no surface.
  GMANColor background;
};

// The filter's parameters, named as the paper names them.
struct AtrousParameters {
  // The level count N: level i runs with a tap step of 2^i. A level whose
  // step reaches the larger image side leaves the image unchanged, so any
  // count is safe. At least 1.
  int iterations = 5;
  // sigma_rt, the colour weight's sigma at level 0; level i uses 2^-i times
  // it. Absent, the lower median of the positive Euclidean norms of the
  // surface colours of the image's finite covered pixels. The paper's default,
  // the largest norm, lets one bright pixel set a sigma that no shadow edge
  // falls below; the median keeps the edges no guide marks. Finite and
  // positive when given.
  std::optional<Real> sigmaColor;
  // sigma_n, the normal weight's sigma. Finite and positive.
  Real sigmaNormal = 0.5f;
  // sigma_x re-purposed: the albedo weight's sigma. Finite and positive.
  Real sigmaAlbedo = 0.2f;
};

// The colour sigma atrousDenoise uses for image under parameters: the given
// sigmaColor, else the lower median of the positive Euclidean norms of the
// surface colours of the finite covered pixels, the element at index
// (n - 1) / 2 of the n sorted norms, saturating at the largest finite Real. 0
// when the surface colour of every such pixel is black, which makes
// atrousDenoise return the colour unchanged. Throws what atrousDenoise throws
// for the same arguments.
Real atrousColorSigma(GuidedImage const& image, AtrousParameters const& parameters);

// Filters the surface colours of image and returns the colour, one element per
// pixel: coverage * filtered + (1 - coverage) * background. Each level
// i = 0 ... iterations - 1 replaces every surface colour by the average of its
// 25 taps, spaced 2^i pixels apart, weighted by the B3 spline
// (1/16, 1/4, 3/8, 1/4, 1/16) in each axis and by three Gaussians of squared
// distance: the surface colours of the current level over sigmaColor / 2^i,
// the surface normals over sigmaNormal and the surface albedos over
// sigmaAlbedo. A tap counts once whatever its coverage. A tap outside the
// image contributes nothing and the weights renormalize over the taps that
// remain. A filtered surface colour is a convex combination of the input
// surface colours: the filter neither clamps nor scales radiance, and an image
// of one surface colour is a fixed point.
//
// A pixel of coverage 0, or with a non-finite channel in its colour, albedo or
// normal, is excluded: it contributes to no neighbour and its output is its
// input colour. When the colour sigma resolves to 0, the colour returns
// unchanged.
//
// Each level reads one buffer and writes another through gman::parallelFor
// with the given workers, so the result is bitwise identical at every worker
// count. Throws GMANError(RIE_RANGE, RIE_ERROR, ...) for fewer than 1
// iteration or a sigma that is not finite and positive, and
// GMANError(RIE_CONSISTENCY, RIE_ERROR, ...) when a vector's size differs
// from width * height.
std::vector<GMANColor> atrousDenoise(GuidedImage const& image, AtrousParameters const& parameters, int workers);

} // namespace gman
