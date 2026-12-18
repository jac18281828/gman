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
#include <limits>

#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanshadingnormal.h"
#include "gmanvector.h"
#include "ri.h"

namespace gman {

namespace {

constexpr double kParallelNormals = 1.0 - 1.0e-6;
constexpr double kMinReflectionElevation = 0.01;
constexpr RtFloat kLiftFadeCosine = static_cast<RtFloat>(0.1);

struct UnitVector {
  double x;
  double y;
  double z;
  bool valid;
};

UnitVector unitOf(double x, double y, double z) {
  const auto length = std::sqrt(x * x + y * y + z * z);
  if (!(length >= std::numeric_limits<double>::min())) {
    return {0.0, 0.0, 0.0, false};
  }
  return {x / length, y / length, z / length, true};
}

UnitVector unitOf(GMANVector const& v) { return unitOf(v.getX(), v.getY(), v.getZ()); }

double dotOf(UnitVector const& a, GMANVector const& b) {
  return a.x * static_cast<double>(b.getX()) + a.y * static_cast<double>(b.getY()) +
         a.z * static_cast<double>(b.getZ());
}

double dotOf(UnitVector const& a, UnitVector const& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

RtFloat blended(RtFloat from, RtFloat to, WideReal weight) {
  return static_cast<RtFloat>(from + weight * (static_cast<WideReal>(to) - from));
}

} // namespace

RtFloat bumpShadowing(GMANVector const& baseNormal, GMANVector const& shadingNormal, GMANVector const& w) {
  const auto base = unitOf(baseNormal);
  const auto shading = unitOf(shadingNormal);
  if (!base.valid || !shading.valid) {
    return 1.0f;
  }

  const auto baseDotShading = dotOf(base, shading);
  const auto turn = baseDotShading < 0.0 ? -1.0 : 1.0;
  const auto alignment = turn * baseDotShading;
  if (alignment >= kParallelNormals) {
    return 1.0f;
  }
  if (alignment == 0.0) {
    return 0.0f;
  }

  const auto shadingDotW = dotOf(shading, w);
  if (shadingDotW == 0.0) {
    return 1.0f;
  }

  const auto g = turn * dotOf(base, w) / (shadingDotW * alignment);
  if (!(g > 0.0)) {
    return 0.0f;
  }
  if (g >= 1.0) {
    return 1.0f;
  }
  return static_cast<RtFloat>(-g * g * g + g * g + g);
}

GMANPoint smoothShadowOrigin(GMANPoint const& P, GMANPoint const& smoothOrigin, GMANVector const& Ng,
                             GMANVector const& w) {
  const auto geometric = unitOf(Ng);
  const auto toward = unitOf(w);
  if (!geometric.valid || !toward.valid) {
    return smoothOrigin;
  }

  const auto cosine = dotOf(geometric, toward);
  if (!(cosine > 0.0)) {
    return smoothOrigin;
  }
  if (cosine >= kLiftFadeCosine) {
    return P;
  }

  const auto weight = 1.0 - cosine / kLiftFadeCosine;
  return GMANPoint(blended(P.getX(), smoothOrigin.getX(), weight), blended(P.getY(), smoothOrigin.getY(), weight),
                   blended(P.getZ(), smoothOrigin.getZ(), weight));
}

GMANVector ensureValidReflection(GMANVector const& Ng, GMANVector const& wo, GMANVector const& N) {
  const auto geometric = unitOf(Ng);
  const auto toViewer = unitOf(wo);
  const auto shading = unitOf(N);
  if (!geometric.valid || !toViewer.valid || !shading.valid) {
    return N;
  }

  const auto viewerSide = dotOf(geometric, toViewer) < 0.0 ? -1.0 : 1.0;
  const auto up = UnitVector{viewerSide * geometric.x, viewerSide * geometric.y, viewerSide * geometric.z, true};
  const auto shadingSide = dotOf(up, shading) < 0.0 ? -1.0 : 1.0;
  const auto n = UnitVector{shadingSide * shading.x, shadingSide * shading.y, shadingSide * shading.z, true};

  const auto viewElevation = dotOf(up, toViewer);
  const auto threshold = std::fmin(0.9 * viewElevation, kMinReflectionElevation);
  const auto reflectedElevation = 2.0 * dotOf(n, toViewer) * dotOf(n, up) - viewElevation;
  if (reflectedElevation >= threshold) {
    return N;
  }

  const auto tilt = dotOf(n, up);
  const auto across = unitOf(n.x - tilt * up.x, n.y - tilt * up.y, n.z - tilt * up.z);
  if (!across.valid) {
    return N;
  }

  const auto viewAcross = dotOf(across, toViewer);
  const auto viewAngle = std::atan2(viewAcross, viewElevation);
  const auto reach = std::acos(std::fmin(1.0, threshold / std::hypot(viewAcross, viewElevation)));
  const auto bend = std::atan2(dotOf(n, across), tilt);
  const auto validBend = std::fmin(std::fmax(bend, 0.5 * (viewAngle - reach)), 0.5 * (viewAngle + reach));

  const auto alongAcross = shadingSide * std::sin(validBend);
  const auto alongUp = shadingSide * std::cos(validBend);
  return GMANVector(static_cast<RtFloat>(alongAcross * across.x + alongUp * up.x),
                    static_cast<RtFloat>(alongAcross * across.y + alongUp * up.y),
                    static_cast<RtFloat>(alongAcross * across.z + alongUp * up.z));
}

} // namespace gman
