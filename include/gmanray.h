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

#include "gmancolor.h"
#include "gmanpoint.h"
#include "gmanprimitive.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "ri.h"

/*
 * RenderMan API GMANRay
 *
 * An origin, a direction and a [tmin, tmax] interval along it. The
 * constructor always normalizes the direction, so every GMANRay's t is a
 * distance, and an RI_EPSILON self-hit rejection means the same distance
 * at every pixel.
 */
class GMANRay {
  GMANPoint origin;
  GMANVector direction;
  gman::Real tmin;
  gman::Real tmax;

public:
  GMANRay(GMANPoint const& o, GMANVector const& d, gman::Real tMin = RI_EPSILON, gman::Real tMax = RI_INFINITY)
      : origin(o), direction(d), tmin(tMin), tmax(tMax) {
    // A zero-length direction has no unit vector and stays as given: it
    // survives construction silently rather than being rejected.
    direction = gman::normalized(direction).value_or(direction);
  }

  GMANPoint const& getOrigin() const { return origin; }
  GMANVector const& getDirection() const { return direction; }
  gman::Real getTMin() const { return tmin; }
  gman::Real getTMax() const { return tmax; }

  // The point t units along the ray from its origin.
  GMANPoint pointAt(gman::Real t) const {
    return GMANPoint(origin.getX() + direction.getX() * t, origin.getY() + direction.getY() * t,
                     origin.getZ() + direction.getZ() * t);
  }
};

/*
 * RenderMan API GMANHit
 *
 * What an intersect fills in on a hit: the distance, the hit point, the
 * surface normal and parameters, the camera-space partial derivatives of
 * the hit point along them (dPdu, dPdv: exact for the u and v the hit
 * reports, unnormalized, zero where u is undefined or the parameterization
 * is singular), the unit camera-space interpolated normal, which
 * gman::hitSurfacePoint turns to give a shader its N (shadingNormal, empty
 * when it equals normal), the camera-space point on the smooth surface the
 * hit's vertex normals imply that a shadow ray into N's hemisphere leaves
 * from where the light lies at or near the facet's plane, as
 * gman::smoothShadowOrigin places it (shadowOrigin; any other shadow ray,
 * and every one when it is empty, leaves from point), the primitive's own
 * "Cs" and "Os" at the hit (empty where the primitive carries none, so the
 * attribute's colour and opacity apply) and the primitive hit. intersect
 * returns bool and writes this record only on a hit, so a
 * default-constructed GMANHit -- primitive null -- is a miss.
 */
struct GMANHit {
  gman::Real t = 0.0;
  GMANPoint point;
  GMANVector normal;
  gman::Real u = 0.0;
  gman::Real v = 0.0;
  GMANVector dPdu;
  GMANVector dPdv;
  std::optional<GMANVector> shadingNormal;
  std::optional<GMANPoint> shadowOrigin;
  std::optional<GMANColor> Cs;
  std::optional<GMANColor> Os;
  // Null means no primitive was hit. The primitive outlives any hit
  // against it, so this pointer is non-owning.
  GMANPrimitive const* primitive = nullptr;
};
