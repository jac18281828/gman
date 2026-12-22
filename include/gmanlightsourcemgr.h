/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
 *
 * Author: John Cairns <john@2ad.com>
 */

// Added Light List LJL 2000/08/08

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

#include <list>
#include <map>

#include "gman/export.h"
#include "gmancolor.h"
#include "gmanowned.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "ri.h"

/*
 * A built-in light, declared by the RIB light shader ambientlight,
 * distantlight, pointlight, spotlight, arealight or domelight. A dome light
 * is a uniform radiance over the sphere at infinity. It has no position or
 * direction, so the CTM at declaration does not affect it. Position and
 * direction are captured in camera space at RiLightSourceV time, from the CTM
 * in effect then. Shading happens entirely in camera space, so a light
 * declared in any other space would make every N.L wrong. An arealight's
 * placement comes from the geometry it lights (gmanemitter.h), so its
 * position and direction stay at the constructor's defaults and are unused.
 */
enum GMANLightType {
  GMAN_LIGHT_AMBIENT,
  GMAN_LIGHT_DISTANT,
  GMAN_LIGHT_POINT,
  GMAN_LIGHT_SPOT,
  GMAN_LIGHT_AREA,
  GMAN_LIGHT_DOME
};

class GMAN_EXPORT GMANLight {
private:
  GMANLightType type;
  GMANColor cl;                // color * intensity, RiLightSourceV time
  GMANPoint position;          // camera space; pointlight and spotlight
  GMANVector direction;        // camera space, light -> scene; distantlight
                               // and spotlight (the cone's axis)
  gman::Real coneAngle;        // radians; spotlight only
  gman::Real coneDeltaAngle;   // radians; spotlight only
  gman::Real beamDistribution; // spotlight only

public:
  GMANLight(GMANLightType t, const GMANColor& c, const GMANPoint& pos, const GMANVector& dir, gman::Real cAngle = 0.0,
            gman::Real cDeltaAngle = 0.0, gman::Real beamDist = 0.0)
      : type(t), cl(c), position(pos), direction(dir), coneAngle(cAngle), coneDeltaAngle(cDeltaAngle),
        beamDistribution(beamDist) {}

  GMANLightType getType() const { return type; }

  // True for every light but an ambient or a dome light, which have no direction
  // toward them.
  bool hasDirection() const { return type != GMAN_LIGHT_AMBIENT && type != GMAN_LIGHT_DOME; }

  // Const access to state that is otherwise private. gmanemitter.h is a
  // different translation unit, and it uses an arealight's Cl directly,
  // unlike the per-query Cl that sample() computes.
  GMANColor const& getCl() const { return cl; }
  GMANPoint const& getPosition() const { return position; }
  GMANVector const& getDirection() const { return direction; }

  // The direction from a surface point toward this light, and this light's
  // contribution there. An ambient light has no direction: illuminance loops
  // skip it, and a shader adds env.ambient() directly, per RiSL convention.
  // A dome light has no single direction either: l is zero and lightCl is its
  // radiance, which GMANSurfaceEnv::diffuse() adds without an N.L factor.
  // For point lights and spotlights, Cl includes inverse-square falloff, and
  // for spotlights the cone falloff, so a shader's math stays a plain N.L.
  void sample(const GMANPoint& p, GMANVector& l, GMANColor& lightCl) const;
};

/*
 * RenderMan API GMANLightSourceMgr
 *
 * Holds every light RiLightSourceV has declared, keyed by the handle it
 * returned. GMANLightList (below, attribute-scoped) lists the handles
 * currently switched on. A handle resolves to its light here.
 */

class GMANLightSourceMgr {
private:
  std::map<RtLightHandle, gman::Owned<GMANLight>> lights;
  // RtLightHandle is RtPointer (void*); a plain counter, cast to
  // RtLightHandle at handout, is simpler than allocating an object per
  // handle just to have a unique address.
  int nextHandle;

public:
  GMANLightSourceMgr(); // default constructor

  ~GMANLightSourceMgr(); // default destructor

  // Stores light and returns the handle that RiLightSourceV returns to the
  // caller and RiIlluminate later toggles. For an empty light, add stores
  // nothing and returns the null handle, (RtLightHandle)0.
  RtLightHandle add(gman::Owned<GMANLight> light);

  // NULL if h names no light this manager holds.
  const GMANLight* get(RtLightHandle h) const;
};

// One light manager per process. A free function rather than a
// GMANRenderManImpl member so createParametric (tessellation time, where a
// primitive's lit vertices are shaded) does not need a light manager
// threaded through every GMANPrimitiveFactory::getRS* signature to reach it.
GMANLightSourceMgr& gmanLightSourceMgr();

/*
 * A class for light lists storage
 */

class GMANLightList {
private:
  std::list<RtLightHandle> ll;

public:
  void on(RtLightHandle h);
  void off(RtLightHandle h);

  const std::list<RtLightHandle>& getHandles() const { return ll; }
};
