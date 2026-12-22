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

#include "gman/rayexport.h"
#include "gmaninvertiblematrix.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanprimitive.h"
#include "gmanprimitives.h"
#include "gmanray.h"
#include "gmanrayprimitive.h"
#include "gmanreal.h"
#include "gmantransform.h"

class GMANRAY_EXPORT GMANRayTorus : public GMANRayPrimitive, public GMANTorus {
public:
  GMANRayTorus(gman::Real majorradius, gman::Real minorradius, gman::Real phimin, gman::Real phimax,
               gman::Real thetamax, GMANParameterList pl)
      : GMANTorus(majorradius, minorradius, phimin, phimax, thetamax, pl) {}

  // Placed by transform's shutter-open matrix, GMANRaySphere's own pattern:
  // a singular matrix cannot invert into an object space to intersect in,
  // so the torus is built anyway and simply misses.
  GMANRayTorus(gman::Real majorradius, gman::Real minorradius, gman::Real phimin, gman::Real phimax,
               gman::Real thetamax, GMANParameterList pl, GMANTransform const& transform);

  bool intersect(GMANRay const& ray, GMANHit& hit) const override;

  gman::Owned<GMANPrimitive> clone() const override;

  // The shutter-open matrix placing the torus, for a renderer that needs
  // to reproduce its own placement (e.g. dicing it into camera space).
  // Empty for a singular matrix.
  std::optional<gman::InvertibleMatrix> const& getObjectToCamera() const { return objectToCamera; }

private:
  // The shutter-open matrix and its inverse: motion blur is out of scope
  // here.
  std::optional<gman::InvertibleMatrix> objectToCamera = gman::InvertibleMatrix();
};
