/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
 *
 * Author: John Cairns <john@2ad.com>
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

#include "gman/export.h"
#include "gmanerror.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanpoint.h"
#include "gmanray.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "ri.h"

class GMAN_EXPORT GMANViewingSystem {
protected:
  int xres;
  int yres;
  GMANOptions::ScreenWindowStruct sw;

  // False when the far distance is unbounded; the derived class sets it from
  // the far distance it builds its projection with.
  bool farPlane = true;

  // The CTM at RiWorldBegin -- legal only after RiProjection and before
  // any world-space geometry, so it is exactly the world-to-camera
  // transform. cameraToWorld is its inverse, for rays cast from raster
  // space back toward world space.
  GMANMatrix4 worldToCamera;
  GMANMatrix4 cameraToWorld;

  static GMANMatrix4 inverseOrThrow(GMANMatrix4 const& m) {
    const auto inverse = m.inverted();
    if (!inverse) {
      auto error = GMANError(RIE_MATH, RIE_ERROR, "Cannot invert matrix");
      throw error;
    }
    return *inverse;
  }

public:
  GMANViewingSystem(int xr, int yr, const GMANOptions::ScreenWindowStruct& s, const GMANMatrix4& w2c)
      : xres(xr), yres(yr), sw(s), worldToCamera(w2c), cameraToWorld(inverseOrThrow(w2c)) {}
  virtual ~GMANViewingSystem() = default;

  const GMANMatrix4& getWorldToCamera() const { return worldToCamera; }
  const GMANMatrix4& getCameraToWorld() const { return cameraToWorld; }

  // The screen window this viewing system was built with -- RiScreenWindow's
  // default or explicit value. GMANPolygonClipper needs it to derive
  // orthographic's clip planes (prjOrtho has no fov-equivalent natural
  // bound the way prjPersp does; the screen window is the only bound
  // there is).
  const GMANOptions::ScreenWindowStruct& getScreenWindow() const { return sw; }

  // Whether the projection's range ends at a far plane. A far distance of
  // gman::kRiInfinity or more is unbounded: no far plane clips, and the hither
  // plane still does.
  bool hasFarPlane() const { return farPlane; }

  /* LJL February 2001 + project & ray */
  void screenToRaster(gman::Real& x, gman::Real& y) const;
  void rasterToScreen(gman::Real& x, gman::Real& y) const;

  /* Project a point on screen (raster space coords) */
  virtual GMANPoint project(GMANPoint const& p) = 0;

  /* Given an x y coordinate in raster space, return the camera-space ray
   * through it -- origin and direction as gman::VSPerspective and
   * gman::VSOrthographic each build them, before any transform.
   */
  virtual GMANRay cameraRay(gman::Real x, gman::Real y) const = 0;

  /* Given an x y coordinate in raster space, return the world-space ray
   * through it: cameraRay carried into world space through
   * getCameraToWorld().
   */
  GMANRay ray(gman::Real x, gman::Real y) const;

  /* Return true if normal faces the camera at position. Both arguments are
   * camera-space. The test is strict: a normal with a positive component
   * along the view direction faces the camera, and a perpendicular normal
   * does not. gman::VSPerspective measures against the vector from the eye
   * at the camera-space origin to position, so the answer varies across the
   * frame; gman::VSOrthographic measures against +z and ignores position.
   */
  virtual bool facesCamera(GMANPoint const& position, GMANVector const& normal) const = 0;

  /*
   * return the current projective transformation
   * matrix
   */
  virtual gman::RealMatrix const& getProjMatrix() const = 0;
};
