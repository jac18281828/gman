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

#include <cstddef>
#include <functional>
#include <optional>
#include <vector>

#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanemitter.h"
#include "gmanmatrix4.h"
#include "gmanpoint.h"
#include "gmanprimitive.h"
#include "gmanray.h"
#include "gmanraybvh.h"
#include "gmanrayoccluder.h"
#include "gmanrayprimitive.h"
#include "gmanreal.h"
#include "gmanshading.h"
#include "gmanvector.h"

/*
 * The straight walk of a BSDF draw: the light that reaches the departing
 * vertex along the drawn direction through the surfaces that a shadow ray
 * crosses. It is the second sampling technique for the v - p share of a
 * gman::ShadowWalkResult, beside next-event estimation. Defined in
 * gmanpathtracerenderer.cpp and private to renderers/pathtracer.
 */
namespace gman {

// Receives an area emitter that the walk meets on its emitting side: its index
// in emitters, the hit on it and v and p of the crossings before it.
using LampVisit = std::function<void(std::size_t emitter, GMANHit const& hit, ShadowWalkResult const& crossed)>;

// Where the straight walk of a draw along wi from point starts: the origin
// and terminator origin of the shadow ray from point toward wi.
// leavesSurfacePoint is true when gman::shadowStart does not lift the origin,
// so the walk's ray is the path's own ray and the path's next hit is the
// walk's first.
struct StraightWalkStart {
  GMANPoint origin;
  GMANPrimitive const* terminatorOrigin;
  bool leavesSurfacePoint;
};

StraightWalkStart straightWalkStart(SurfacePoint const& point, GMANVector const& wi);

// The first hit of a walk where the caller has found and shaded it: coverage
// is gman::clampCoverage of gman::opacity at the hit and bsdf is gman::bsdf
// there.
struct ShadedHit {
  GMANHit const& hit;
  GMANRayPrimitive const& primitive;
  GMANColor const& coverage;
  BSDF const& bsdf;
};

// Walks from origin along the unit direction wi, visiting each lamp met. Every
// surface, a lamp included, is crossed with the factor that
// gman::blockerTransmittance gives in mode straightThrough. The first hit
// passes free where gman::passesTerminatorExit lets it pass from
// terminatorOrigin, which may be null. The walk ends where v is black or at the
// surface after gman::kMaxCompositeLayers crossings, and then returns empty.
// Otherwise it escapes and returns v and p of every crossing. first, when it
// holds one, is the first hit, and the walk neither traces nor shades it again.
std::optional<ShadowWalkResult> straightWalk(GMANRayBVH const& bvh, std::vector<Emitter> const& emitters,
                                             GMANMatrix4 const& cameraToWorld, GMANPoint origin, GMANVector const& wi,
                                             GMANPrimitive const* terminatorOrigin,
                                             std::optional<ShadedHit> const& first, LampVisit const& visit);

// The scattering vertex that a non-delta draw leaves: the point, primitive and
// emitterScope from which next-event estimation chose its light there, and the
// solid-angle density of the draw.
struct Departure {
  GMANPoint point;
  GMANRayPrimitive const* primitive;
  std::vector<bool> const* scope;
  Real pdf;
};

// The radiance, per unit throughput, that the straight walk of a draw adds:
// Cl (v - p) w for each lamp the walk meets and, when it escapes, for each
// dome light in the departure's scope. w is emitterHitWeight of the draw's
// density against the light choice times the light's solid-angle density at
// the departure. lightWeight is the caller's buffer, sized to emitters.size();
// its contents are overwritten.
GMANColor straightWalkLight(GMANRayBVH const& bvh, std::vector<Emitter> const& emitters,
                            GMANMatrix4 const& cameraToWorld, Departure const& departure, GMANPoint const& origin,
                            GMANVector const& wi, GMANPrimitive const* terminatorOrigin,
                            std::optional<ShadedHit> const& first, std::vector<Real>& lightWeight);

} // namespace gman
