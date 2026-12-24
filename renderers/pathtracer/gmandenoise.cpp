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
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <string>
#include <vector>

#include "gmancolor.h"
#include "gmandenoise.h"
#include "gmanerror.h"
#include "gmannormal.h"
#include "gmanparallel.h"
#include "gmanreal.h"
#include "ri.h"

namespace {

constexpr int kTapRadius = 2;
constexpr std::array<gman::WideReal, 5> kSplineWeights = {1.0 / 16.0, 1.0 / 4.0, 3.0 / 8.0, 1.0 / 4.0, 1.0 / 16.0};

using Triple = std::array<gman::WideReal, 3>;

struct Guides {
  int width = 0;
  int height = 0;
  std::vector<Triple> albedo;
  std::vector<Triple> normal;
  std::vector<bool> usable;
};

struct Sigmas {
  gman::WideReal normal;
  gman::WideReal albedo;
};

bool finite(GMANColor const& c) {
  return std::isfinite(c.getRed()) && std::isfinite(c.getGreen()) && std::isfinite(c.getBlue());
}

bool finite(GMANNormal const& n) {
  return std::isfinite(n.getX()) && std::isfinite(n.getY()) && std::isfinite(n.getZ());
}

bool finitePositive(gman::Real value) { return std::isfinite(value) && value > 0.0f; }

Triple triple(GMANColor const& c) {
  return {static_cast<gman::WideReal>(c.getRed()), static_cast<gman::WideReal>(c.getGreen()),
          static_cast<gman::WideReal>(c.getBlue())};
}

Triple triple(GMANNormal const& n) {
  return {static_cast<gman::WideReal>(n.getX()), static_cast<gman::WideReal>(n.getY()),
          static_cast<gman::WideReal>(n.getZ())};
}

GMANColor toColor(Triple const& t) {
  return GMANColor(static_cast<gman::Real>(t[0]), static_cast<gman::Real>(t[1]), static_cast<gman::Real>(t[2]));
}

Triple dividedBy(Triple const& t, gman::WideReal divisor) { return {t[0] / divisor, t[1] / divisor, t[2] / divisor}; }

// The colour of a covered pixel's surface: its colour less the background's
// share, over its coverage.
Triple surfaceColor(gman::GuidedImage const& image, std::size_t index) {
  const auto coverage = static_cast<gman::WideReal>(image.coverage[index]);
  const auto uncovered = gman::WideReal{1} - coverage;
  const auto background = triple(image.background);
  auto surface = triple(image.color[index]);
  for (auto c = std::size_t{0}; c < surface.size(); ++c) {
    surface[c] -= uncovered * background[c];
  }
  return dividedBy(surface, coverage);
}

// A pixel of the given coverage by a surface of colour surface, the background
// taking the rest.
Triple overBackground(Triple const& surface, gman::WideReal coverage, Triple const& background) {
  const auto uncovered = gman::WideReal{1} - coverage;
  auto pixel = Triple{};
  for (auto c = std::size_t{0}; c < pixel.size(); ++c) {
    pixel[c] = coverage * surface[c] + uncovered * background[c];
  }
  return pixel;
}

gman::WideReal squaredDistance(Triple const& a, Triple const& b) {
  auto sum = gman::WideReal{0};
  for (auto i = std::size_t{0}; i < a.size(); ++i) {
    const auto difference = a[i] - b[i];
    sum += difference * difference;
  }
  return sum;
}

gman::WideReal gaussian(gman::WideReal distanceSquared, gman::WideReal sigma) {
  return std::exp(-distanceSquared / (sigma * sigma));
}

void requireRange(bool ok, char const* name, std::string const& requirement) {
  if (!ok) {
    throw GMANError(RIE_RANGE, RIE_ERROR, std::format("atrousDenoise: {} must be {}.", name, requirement).c_str());
  }
}

void requireSize(std::size_t size, std::size_t expected, char const* name) {
  if (size != expected) {
    throw GMANError(
        RIE_CONSISTENCY, RIE_ERROR,
        std::format("atrousDenoise: {} holds {} elements, width times height is {}.", name, size, expected).c_str());
  }
}

void validate(gman::GuidedImage const& image, gman::AtrousParameters const& parameters) {
  requireRange(parameters.iterations >= 1, "iterations", "at least 1");
  requireRange(!parameters.sigmaColor || finitePositive(*parameters.sigmaColor), "sigmaColor", "finite and positive");
  requireRange(finitePositive(parameters.sigmaNormal), "sigmaNormal", "finite and positive");
  requireRange(finitePositive(parameters.sigmaAlbedo), "sigmaAlbedo", "finite and positive");
  requireRange(image.width >= 0 && image.height >= 0, "width and height", "not negative");
  const auto pixels = static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height);
  requireSize(image.color.size(), pixels, "color");
  requireSize(image.albedo.size(), pixels, "albedo");
  requireSize(image.normal.size(), pixels, "normal");
  requireSize(image.coverage.size(), pixels, "coverage");
}

bool usablePixel(gman::GuidedImage const& image, std::size_t index) {
  return image.coverage[index] > gman::Real{0} && finite(image.color[index]) && finite(image.albedo[index]) &&
         finite(image.normal[index]);
}

gman::Real resolvedColorSigma(gman::GuidedImage const& image, gman::AtrousParameters const& parameters) {
  if (parameters.sigmaColor) {
    return *parameters.sigmaColor;
  }
  auto norms = std::vector<gman::WideReal>();
  for (auto i = std::size_t{0}; i < image.color.size(); ++i) {
    if (!usablePixel(image, i)) {
      continue;
    }
    const auto c = surfaceColor(image, i);
    const auto norm = std::sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
    if (norm > 0.0) {
      norms.push_back(norm);
    }
  }
  if (norms.empty()) {
    return 0.0f;
  }
  auto const lowerMedian = norms.begin() + static_cast<std::ptrdiff_t>((norms.size() - 1) / 2);
  std::nth_element(norms.begin(), lowerMedian, norms.end());
  return static_cast<gman::Real>(
      std::min(*lowerMedian, static_cast<gman::WideReal>(std::numeric_limits<gman::Real>::max())));
}

Guides makeGuides(gman::GuidedImage const& image) {
  auto guides = Guides();
  guides.width = image.width;
  guides.height = image.height;
  const auto pixels = image.color.size();
  guides.albedo.resize(pixels);
  guides.normal.resize(pixels);
  guides.usable.resize(pixels);
  for (auto i = std::size_t{0}; i < pixels; ++i) {
    guides.usable[i] = usablePixel(image, i);
    if (guides.usable[i]) {
      const auto coverage = static_cast<gman::WideReal>(image.coverage[i]);
      guides.albedo[i] = dividedBy(triple(image.albedo[i]), coverage);
      guides.normal[i] = dividedBy(triple(image.normal[i]), coverage);
    }
  }
  return guides;
}

Triple filteredPixel(Guides const& guides, Sigmas const& sigmas, gman::WideReal colorSigma, std::int64_t step,
                     std::vector<Triple> const& source, int x, int y) {
  const auto centre =
      static_cast<std::size_t>(y) * static_cast<std::size_t>(guides.width) + static_cast<std::size_t>(x);
  auto sum = Triple{0.0, 0.0, 0.0};
  auto total = gman::WideReal{0};
  for (auto dy = -kTapRadius; dy <= kTapRadius; ++dy) {
    const auto qy = y + step * dy;
    if (qy < 0 || qy >= guides.height) {
      continue;
    }
    for (auto dx = -kTapRadius; dx <= kTapRadius; ++dx) {
      const auto qx = x + step * dx;
      if (qx < 0 || qx >= guides.width) {
        continue;
      }
      const auto tap =
          static_cast<std::size_t>(qy) * static_cast<std::size_t>(guides.width) + static_cast<std::size_t>(qx);
      if (!guides.usable[tap]) {
        continue;
      }
      const auto colorWeight = gaussian(squaredDistance(source[centre], source[tap]), colorSigma);
      const auto normalWeight = gaussian(squaredDistance(guides.normal[centre], guides.normal[tap]), sigmas.normal);
      const auto albedoWeight = gaussian(squaredDistance(guides.albedo[centre], guides.albedo[tap]), sigmas.albedo);
      const auto spline = kSplineWeights[static_cast<std::size_t>(dx + kTapRadius)] *
                          kSplineWeights[static_cast<std::size_t>(dy + kTapRadius)];
      const auto weight = spline * colorWeight * normalWeight * albedoWeight;
      for (auto c = std::size_t{0}; c < sum.size(); ++c) {
        sum[c] += weight * source[tap][c];
      }
      total += weight;
    }
  }
  for (auto& channel : sum) {
    channel /= total;
  }
  return sum;
}

void filterLevel(Guides const& guides, Sigmas const& sigmas, gman::WideReal colorSigma, std::int64_t step,
                 std::vector<Triple> const& source, std::vector<Triple>& target, int workers) {
  gman::parallelFor(
      guides.height,
      [&](int row, int) {
        for (auto x = 0; x < guides.width; ++x) {
          const auto index =
              static_cast<std::size_t>(row) * static_cast<std::size_t>(guides.width) + static_cast<std::size_t>(x);
          if (guides.usable[index]) {
            target[index] = filteredPixel(guides, sigmas, colorSigma, step, source, x, row);
          } else {
            target[index] = source[index];
          }
        }
      },
      workers);
}

} // namespace

namespace gman {

Real atrousColorSigma(GuidedImage const& image, AtrousParameters const& parameters) {
  validate(image, parameters);
  return resolvedColorSigma(image, parameters);
}

std::vector<GMANColor> atrousDenoise(GuidedImage const& image, AtrousParameters const& parameters, int workers) {
  validate(image, parameters);
  const auto baseColorSigma = static_cast<gman::WideReal>(resolvedColorSigma(image, parameters));
  if (baseColorSigma == 0.0) {
    return image.color;
  }

  const auto guides = makeGuides(image);
  const auto sigmas =
      Sigmas{static_cast<gman::WideReal>(parameters.sigmaNormal), static_cast<gman::WideReal>(parameters.sigmaAlbedo)};
  auto current = std::vector<Triple>(image.color.size());
  for (auto i = std::size_t{0}; i < current.size(); ++i) {
    if (guides.usable[i]) {
      current[i] = surfaceColor(image, i);
    }
  }
  auto next = std::vector<Triple>(current.size());

  const auto extent = std::int64_t{std::max(image.width, image.height)};
  auto step = std::int64_t{1};
  for (auto level = 0; level < parameters.iterations && step < extent; ++level, step *= 2) {
    filterLevel(guides, sigmas, baseColorSigma / static_cast<gman::WideReal>(step), step, current, next, workers);
    current.swap(next);
  }

  const auto background = triple(image.background);
  auto result = std::vector<GMANColor>(image.color.size());
  for (auto i = std::size_t{0}; i < result.size(); ++i) {
    if (guides.usable[i]) {
      result[i] = toColor(overBackground(current[i], static_cast<gman::WideReal>(image.coverage[i]), background));
    } else {
      result[i] = image.color[i];
    }
  }
  return result;
}

} // namespace gman
