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

#include "gmancolor.h"
#include "gmanemitter.h"
#include "gmanmatrix4.h"
#include "gmanpoint.h"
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

// Walks from point along the unit direction wi, visiting each lamp met. The walk
// starts where gman::shadowStart starts a shadow ray, offset off the surface.
// Every surface, a lamp included, is crossed with the factor that
// gman::blockerTransmittance gives in mode straightThrough. The first hit
// passes free where gman::passesTerminatorExit lets it pass from the start's
// terminatorOrigin. The walk ends where v is black or at the surface after
// gman::kMaxCompositeLayers crossings, and then returns empty. Otherwise it
// escapes and returns v and p of every crossing.
std::optional<ShadowWalkResult> straightWalk(GMANRayBVH const& bvh, std::vector<Emitter> const& emitters,
                                             GMANMatrix4 const& cameraToWorld, SurfacePoint const& point,
                                             GMANVector const& wi, LampVisit const& visit);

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
                            GMANMatrix4 const& cameraToWorld, Departure const& departure, SurfacePoint const& point,
                            GMANVector const& wi, std::vector<Real>& lightWeight);

} // namespace gman
