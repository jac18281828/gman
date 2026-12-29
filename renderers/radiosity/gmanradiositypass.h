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

#include "gmancolor.h"
#include "gmanindirectpass.h"
#include "gmanoptions.h"
#include "gmanradiositymesh.h"
#include "gmanradiositysolver.h"
#include "gmanray.h"
#include "gmanrayoccluder.h"
#include "gmanvector.h"
#include "gmanworld.h"

/*
 * The ray tracer's indirect-light pass, over a GMANRadiosityMesh and one
 * GMANRadiositySolver solve. Not GMAN_EXPORT, for the mesh's reason
 * (gmanradiositymesh.h): compiled into gman_radiosity_objects and linked
 * into gman_radiosity's module rather than an installed library.
 *
 * prepare() dices world at the element size Option "radiosity" "float
 * elementsize" set, or, unset, the largest side of the box bounding every
 * finite-bounded primitive divided by kDefaultElementDivisions -- 0 with no
 * such primitive, in which case prepare() builds nothing and every hit answers
 * black. The size is that of an element of a mesh as of a wall: a mesh's small
 * faces share elements that wide, on a grid fixed in world space through
 * options' camera-to-world matrix. An element's reflectance is gman::albedo at
 * the point the ray tracer would shade its receiver, or, failing that, its
 * first form-factor sample that hits, or a synthetic hit at the receiver with
 * u = v = 0. A group's is the mean over its samples, each on its own face, with
 * a synthetic hit at a sample that no ray meets. The transmittance is the
 * tauD() of gman::bsdf at the same points, and both are scaled by
 * gman::clampCoverage of its primitive's Opacity, so a surface sends on at
 * most what arrives. One GMANRadiositySolver::solve, at its default sample
 * count, given the area emitters of gman::emitters(world) as its lamps, then
 * answers every element side's H_ind. A GMANError anywhere in this -- the
 * build, an albedo or the solve -- logs one warning naming the cause and
 * leaves this pass answering black. A solve that ends before its first shot,
 * because direct light misses every diffuse surface, the mesh's
 * skipped-primitive count, its capped-primitive count and a shot-capped solve
 * each log a warning but keep their answer, as does gman::emitters for an
 * area-light primitive it skips. A second prepare() replaces the first's.
 * Under gman::progressRequested, prepare() logs the meshing's element count and
 * time, and the reflectance's, each where the phase takes gman::kProgressInterval
 * or longer, and the solve logs the rest. At LOGLVL_DEBUG it logs both however
 * long they take, and the meshing's start.
 *
 * irradiance() locates the nodes and weights under hit, picks the side
 * facing -I by hit's own normal, and answers the weighted mean of that
 * side's node H_ind, which holds no direct light and no glow -- black before
 * prepare(), after a failed one, or where locate() finds nothing. const and
 * re-entrant: it reads only what prepare() built, and holds no mutable member.
 * The clock prepare() reads feeds only the progress lines it logs. The draws on
 * lamps are hashed from a fixed seed; no clock, worker or address order reaches
 * an answer, so two renders of one scene answer byte-identical.
 */
class GMANRadiosityPass : public gman::IndirectPass {
public:
  void prepare(GMANWorld const& world, GMANRayOccluder const& occluder, GMANOptions const& options) override;
  GMANColor irradiance(GMANHit const& hit, GMANVector const& I) const override;

private:
  GMANRadiosityMesh mesh;
  GMANRadiositySolution solution;
  bool ready = false;
};
