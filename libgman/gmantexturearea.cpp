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
#include <variant>
#include <vector>

#include "gmanlog.h"
#include "gmanoptions.h"
#include "gmanray.h"
#include "gmanreal.h"
#include "gmantexturearea.h"
#include "gmanvector.h"
#include "gmanviewingsystem.h"

namespace gman {

namespace {

constexpr auto kDefaultWidth = Real{1};
constexpr std::size_t kCacheLine = 128;

// Padded to a cache line, so that no two threads write one line.
struct alignas(kCacheLine) Published {
  TextureArea const* area = nullptr;
};

thread_local Published published;

} // namespace

TextureAreaScope::TextureAreaScope(TextureArea const* area) : slot(published.area), previous(slot) {
  slot = area != nullptr && area->width == 0 ? nullptr : area;
}

TextureArea const* publishedTextureArea() { return published.area; }

TextureArea hitTextureArea(GMANRay const& ray, GMANHit const& hit, Real width) {
  return {{hit.dPdu, 1, 0}, {hit.dPdv, 0, 1}, ray.getDirection(), width};
}

Real textureWidth(GMANOptions const& options) {
  auto const* const named = options.getNamedOption("texture", "width");
  if (named == nullptr) {
    return kDefaultWidth;
  }
  auto const* const reals = std::get_if<std::vector<Real>>(named);
  if (reals == nullptr || reals->empty() || !(reals->front() >= 0)) {
    warningOnce("Option \"texture\" \"width\" must be a float of at least 0; using {}.", kDefaultWidth);
    return kDefaultWidth;
  }
  return reals->front();
}

SampleWidth sampleWidth(GMANViewingSystem const& camera, GMANOptions const& options, Real samples) {
  const auto raster = options.getRasterInfo();
  const auto across = static_cast<Real>(raster.xres);
  const auto down = static_cast<Real>(raster.yres);
  const auto corner = camera.cameraRay(0, 0);
  const auto right = camera.cameraRay(across, 0);
  const auto below = camera.cameraRay(0, down);

  // The length of the frame's side from corner to ray: at the eye, and added by each unit of depth.
  const auto atEye = [&](GMANRay const& ray) { return magnitude(GMANVector(corner.getOrigin(), ray.getOrigin())); };
  const auto atDepth1 = [](GMANRay const& ray) { return ray.getDirection() / ray.getDirection().getZ(); };
  const auto perDepth = [&](GMANRay const& ray) { return magnitude(atDepth1(ray) - atDepth1(corner)); };

  const auto share = textureWidth(options) / std::sqrt(samples);
  return {share * std::min(atEye(right) / across, atEye(below) / down),
          share * std::min(perDepth(right) / across, perDepth(below) / down)};
}

} // namespace gman
