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

#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanshadingnormal.h"
#include "gmanvector.h"

namespace gman {

namespace {

constexpr Real kParallelNormals = 1.0f - 1.0e-6f;
constexpr Real kMinReflectionElevation = 0.01f;
constexpr Real kLiftFadeCosine = 0.1f;

} // namespace

Real bumpShadowing(GMANVector const& baseNormal, GMANVector const& shadingNormal, GMANVector const& w) {
  const auto base = normalized(baseNormal);
  const auto shading = normalized(shadingNormal);
  if (!base || !shading) {
    return 1.0f;
  }

  const auto baseDotShading = base->dot(*shading);
  const auto turn = baseDotShading < 0.0f ? -1.0f : 1.0f;
  const auto alignment = turn * baseDotShading;
  if (alignment >= kParallelNormals) {
    return 1.0f;
  }
  if (alignment == 0.0f) {
    return 0.0f;
  }

  const auto shadingDotW = shading->dot(w);
  if (shadingDotW == 0.0f) {
    return 1.0f;
  }

  const auto g = turn * base->dot(w) / (shadingDotW * alignment);
  if (!(g > 0.0f)) {
    return 0.0f;
  }
  if (g >= 1.0f) {
    return 1.0f;
  }
  return -g * g * g + g * g + g;
}

GMANPoint smoothShadowOrigin(GMANPoint const& P, GMANPoint const& smoothOrigin, GMANVector const& Ng,
                             GMANVector const& w) {
  const auto geometric = normalized(Ng);
  const auto toward = normalized(w);
  if (!geometric || !toward) {
    return smoothOrigin;
  }

  const auto cosine = geometric->dot(*toward);
  if (!(cosine > 0.0f)) {
    return smoothOrigin;
  }
  if (cosine >= kLiftFadeCosine) {
    return P;
  }

  const auto weight = 1.0f - cosine / kLiftFadeCosine;
  return GMANPoint(std::lerp(P.getX(), smoothOrigin.getX(), weight), std::lerp(P.getY(), smoothOrigin.getY(), weight),
                   std::lerp(P.getZ(), smoothOrigin.getZ(), weight));
}

GMANVector ensureValidReflection(GMANVector const& Ng, GMANVector const& wo, GMANVector const& N) {
  const auto geometric = normalized(Ng);
  const auto toViewer = normalized(wo);
  const auto shading = normalized(N);
  if (!geometric || !toViewer || !shading) {
    return N;
  }

  const auto viewerSide = geometric->dot(*toViewer) < 0.0f ? -1.0f : 1.0f;
  const auto up = *geometric * viewerSide;
  const auto shadingSide = up.dot(*shading) < 0.0f ? -1.0f : 1.0f;
  const auto n = *shading * shadingSide;

  const auto viewElevation = up.dot(*toViewer);
  const auto threshold = std::fmin(0.9f * viewElevation, kMinReflectionElevation);
  const auto reflectedElevation = 2.0f * n.dot(*toViewer) * n.dot(up) - viewElevation;
  if (reflectedElevation >= threshold) {
    return N;
  }

  const auto tilt = n.dot(up);
  const auto across = normalized(up.cross(n.cross(up)));
  if (!across) {
    return N;
  }

  const auto viewAcross = across->dot(*toViewer);
  const auto viewAngle = std::atan2(viewAcross, viewElevation);
  const auto reach = std::acos(std::fmin(1.0f, threshold / std::hypot(viewAcross, viewElevation)));
  const auto bend = std::atan2(n.dot(*across), tilt);
  const auto validBend = std::fmin(std::fmax(bend, 0.5f * (viewAngle - reach)), 0.5f * (viewAngle + reach));

  const auto alongAcross = shadingSide * std::sin(validBend);
  const auto alongUp = shadingSide * std::cos(validBend);
  return normalized(*across * alongAcross + up * alongUp).value_or(N);
}

} // namespace gman
