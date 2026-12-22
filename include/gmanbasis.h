/* SPDX-License-Identifier: LGPL-2.1-or-later */

/*----------------------------------------------------------
  Copyright (C) Lionel Joseph Lacour 2000, 2001
  2000/08/02  Fisrt release
  2001/02     Added bicubic Patch and PatchMesh tools
  ----------------------------------------------------------
  Handle basis storage.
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
#include "gmanmatrix4.h"
#include "gmanpoint.h"
#include "gmanreal.h"

class GMAN_EXPORT GMANBasis {
private:
  GMANMatrix4 uBasis;
  int uStep;
  GMANMatrix4 vBasis;
  int vStep;

  int offset(int astart, int bstart, int a, int b, int nu, int nv, int pntSize) const;

public:
  GMANBasis();

  // copy ctor
  GMANBasis(const GMANBasis& basis);

  ~GMANBasis();

  /* The user-declared copy ctor and destructor above deprecate the implicit
   * copy assignment, which gcc rejects under -Werror=deprecated-copy. The copy
   * ctor is purely memberwise, so the defaulted assignment matches it. */
  GMANBasis& operator=(const GMANBasis&) = default;

  GMANBasis(const GMANMatrix4& ubss, int ustp, const GMANMatrix4& vbss, int vstp)
      : uBasis(ubss), uStep(ustp), vBasis(vbss), vStep(vstp) {}

  GMANPoint bicubic(gman::Real u, gman::Real v, gman::Real const* pts) const;
  GMANPoint bicubicZ(gman::Real u, gman::Real v, gman::Real const* pts) const;
  GMANPoint bicubicW(gman::Real u, gman::Real v, gman::Real const* pts) const;

  GMANPoint bicubicMesh(gman::Real u, gman::Real v, int nu, bool uwrap, int nv, bool vwrap,
                        gman::Real const* pts) const;
  GMANPoint bicubicMeshZ(gman::Real u, gman::Real v, int nu, int nv, gman::Real const* pts) const;
  GMANPoint bicubicMeshW(gman::Real u, gman::Real v, int nu, bool uwrap, int nv, bool vwrap,
                         gman::Real const* pts) const;

  int getUStep() const { return uStep; }
  int getVStep() const { return vStep; }
};
