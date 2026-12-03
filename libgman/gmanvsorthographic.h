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

#pragma once

#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanray.h"
#include "gmanviewingsystem.h"
#include "ri.h"

namespace gman {

class VSOrthographic : public GMANViewingSystem {
private:
  GMANMatrix4 mtrx;

public:
  VSOrthographic(RtInt xres, RtInt yres, GMANOptions::ScreenWindowStruct const& s, GMANMatrix4 const& worldToCamera,
                 RtFloat nearDist, RtFloat farDist);
  ~VSOrthographic() = default;

  virtual GMANPoint project(GMANPoint const& p);
  virtual GMANRay cameraRay(RtFloat x, RtFloat y) const;

  virtual bool facesCamera(GMANPoint const& position, GMANVector const& normal) const;

  virtual const RtMatrix& getProjMatrix(RtVoid) const;
};

} // namespace gman
