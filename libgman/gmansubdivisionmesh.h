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

#include "gmandictionary.h"
#include "gmanpolygonmesh.h"
#include "gmantransform.h"
#include "gmanviewingsysteminputs.h"
#include "ri.h"

namespace gman {

/// One RiSubdivisionMeshV request, borrowed from its caller. counts is null where the caller's array lengths are
/// trusted.
struct SubdivisionRequest {
  RtToken scheme;
  int faceCount;
  int const* faceSizes;
  int const* faceVertices;
  int tagCount;
  RtToken const* tags;
  int const* tagArgumentCounts; // two per tag: integers, then floats
  int const* tagIntegers;
  RtFloat const* tagFloats;
  int parameterCount;
  RtToken* parameterNames;
  RtPointer* parameterValues;
  int const* counts;
};

/// The triangles of the request's surface in object space, as fine as the camera needs. Empty, with a warning, when
/// there is nothing to draw. toCamera takes object space to camera space.
///
/// Throws GMANError at RIE_ERROR: RIE_LIMIT for a smooth surface with more points than gman can number and whatever
/// GMANParameterList throws for the request's parameters.
std::optional<GMANPolygonMesh> subdivisionMesh(SubdivisionRequest const& request, GMANDictionary& dictionary,
                                               ViewingSystemInputs const& camera, GMANTransform const& toCamera);

} // namespace gman
