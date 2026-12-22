/* SPDX-License-Identifier: LGPL-2.1-or-later */

/*----------------------------------------------------------
  Copyright (C) Lionel Joseph Lacour 2001, 2002
  February 2001 First release
  ----------------------------------------------------------
  Orthographic viewing system.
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

#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanpoint.h"
#include "gmanray.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "gmanvector4.h"
#include "gmanviewingsystem.h"
#include "gmanvsorthographic.h"

namespace gman {

VSOrthographic::VSOrthographic(int xr, int yr, GMANOptions::ScreenWindowStruct const& s,
                               const GMANMatrix4& worldToCamera, Real nearDist, Real farDist)
    : GMANViewingSystem(xr, yr, s, worldToCamera) {
  mtrx = gman::prjOrtho(nearDist, farDist);
  farPlane = farDist < kRiInfinity<Real>;
}
GMANPoint VSOrthographic::project(GMANPoint const& p) {
  const auto a = GMANVector4::projTransform(p, mtrx.get()).perspective(); // w==1 under ortho; a no-op divide
  auto x = a.getX();
  auto y = a.getY();
  screenToRaster(x, y);
  return a.withX(x).withY(y);
}
GMANRay VSOrthographic::cameraRay(Real x, Real y) const {
  rasterToScreen(x, y);

  // Every ray points down the view axis; the screen point sets the
  // origin instead. GMANViewingSystem::ray carries this into world space
  // via the camera-to-world transform captured at RiWorldBegin.
  return GMANRay(GMANPoint(x, y, 0), GMANVector(0, 0, 1));
}

/*
 * Every ray points down +z, so the view direction is the same at every
 * position and only the normal's z component decides. See
 * VSPerspective::facesCamera for the perspective measure.
 */
bool VSOrthographic::facesCamera(GMANPoint const&, GMANVector const& normal) const { return normal.getZ() > 0; }

RealMatrix const& VSOrthographic::getProjMatrix() const { return mtrx.get(); }

} // namespace gman
