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

#include <cstdint>

#include "gman/export.h"
#include "gmancolor.h"
#include "gmanlightsourcemgr.h"
#include "gmanpoint.h"
#include "gmanprimitive.h"
#include "gmanreal.h"
#include "gmanvector.h"

namespace gman {

/*
 * What a renderer supplies to the illuminance loop
 * (GMANSurfaceEnv::diffuse/specular, gmanshaderenvironment.h) and to
 * gman::shadowTransmission as the light that reaches a point. White is unblocked and black fully blocked. The
 * colour can carry a semi-transparent occluder's partial transmission, and
 * the light argument can carry a per-light shadow switch (RenderMan's
 * Attribute "light" "shadows") or an area light, both without a further
 * signature change. A renderer that casts no shadows, such as the z-buffer,
 * passes no Occluder, not one that always returns white.
 *
 * Ng is a parameter because offsetting the origin of a self-hit is a
 * numerical matter of the ray tracer, and P and towardLight do not describe
 * the surface the offset must clear.
 *
 * A dome light has no direction, so diffuse() estimates the fraction of it
 * that is visible through the scene. It calls transmission once for each of
 * domeLightSamples() directions drawn about the shading normal, with
 * RI_INFINITY as the distance. An occluder whose domeLightSamples() is 0, the
 * default, shadows no dome light.
 *
 * A shader built outside this tree against an older header, from before this
 * class existed, still links and runs. Its diffuse() and specular() are
 * inlined into its binary at the revision of the header it was built against,
 * so its compiled code does not check GMANSurfaceEnv's occluder, whatever the
 * member holds. Rebuilding against this header adds the check.
 */
class GMAN_EXPORT Occluder {
public:
  // Defined out of line, in libgman/gmanshading.cpp.
  virtual ~Occluder();

  // towardLight and Ng are each unit length. towardLight points from P
  // toward light, and Ng is the geometric normal of the surface that P lies
  // on. A caller shading a point with no surface passes a zero vector for Ng,
  // which reduces a ray tracer's origin offset to none rather than a NaN.
  // distance is RI_INFINITY when light has no distance (a distant light), and
  // otherwise the length of the l that GMANLight::sample returned, before the
  // illuminance loop or the caller of gman::shadowTransmission normalized it.
  // surfaceMagnitude is the camera-space magnitude of the surface of P
  // (gman::SurfacePoint::surfaceMagnitude), and 0 for a caller with no
  // surface. It has no default value: a default argument on a virtual function
  // binds by the static type, not by the override called.
  virtual GMANColor transmission(GMANLight const& light, GMANPoint const& P, GMANVector const& towardLight,
                                 GMANVector const& Ng, Real distance, Real surfaceMagnitude) const = 0;

  // The variant of transmission for a shadow ray that starts inside the
  // facets of its mesh. gman::shade, gman::shadeWithBSDF and
  // gman::shadowTransmission call it where the shading normal of the point faces
  // the light and its facet normal Ng faces away. origin is the primitive that P
  // lies on. The default returns transmission called with the first six
  // arguments. An override may let the ray pass the first surface it crosses
  // from behind when that surface belongs to the mesh of origin and lies within
  // the size of origin, since that crossing is the ray leaving the faceted
  // solid it started in. It still shadows for every other blocker.
  virtual GMANColor transmissionFromTerminator(GMANLight const& light, GMANPoint const& P,
                                               GMANVector const& towardLight, GMANVector const& Ng, Real distance,
                                               Real surfaceMagnitude, GMANPrimitive const& origin) const;

  // The number of shadow rays diffuse() casts for each dome light, each
  // through transmission. The default is 0: diffuse() casts no dome light
  // rays through an occluder that does not override it, so it shadows no
  // dome light.
  virtual std::uint32_t domeLightSamples() const;
};

} // namespace gman
