/* SPDX-License-Identifier: LGPL-2.1-or-later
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

/*
 * What the shadow-start and shadeWithBSDF tests share: builders of a point, a
 * vector, a normal and a colour from doubles, exact equality of each, and a
 * primitive with no geometry to stand for the one a surface point lies on.
 */

#pragma once

#include "gmancolor.h"
#include "gmannormal.h"
#include "gmanowned.h"
#include "gmanpoint.h"
#include "gmanprimitive.h"
#include "gmanreal.h"
#include "gmanvector.h"

namespace shadingtest {

inline gman::Real real(double value) { return static_cast<gman::Real>(value); }

inline GMANVector vec(double x, double y, double z) { return GMANVector(real(x), real(y), real(z)); }

inline GMANPoint pt(double x, double y, double z) { return GMANPoint(real(x), real(y), real(z)); }

inline GMANNormal nrm(double x, double y, double z) { return GMANNormal(real(x), real(y), real(z)); }

inline GMANColor colour(double r, double g, double b) { return GMANColor(real(r), real(g), real(b)); }

inline bool sameVector(GMANVector const& a, GMANVector const& b) {
  return a.getX() == b.getX() && a.getY() == b.getY() && a.getZ() == b.getZ();
}

inline bool samePoint(GMANPoint const& a, GMANPoint const& b) {
  return a.getX() == b.getX() && a.getY() == b.getY() && a.getZ() == b.getZ();
}

inline bool sameColor(GMANColor const& a, GMANColor const& b) {
  return a.getRed() == b.getRed() && a.getGreen() == b.getGreen() && a.getBlue() == b.getBlue();
}

class PlainPrimitive : public GMANPrimitive {
public:
  gman::Owned<GMANPrimitive> clone() const override { return gman::make<PlainPrimitive>(*this); }
};

} // namespace shadingtest
