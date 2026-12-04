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

#include "gmanreal.h"
#include "gmanvector.h"

namespace gman {

// The exact sign of ((b - a) x (c - a)) . (p - a): +1 where p lies on the side
// of the plane through a, b and c that the winding a, b, c faces, -1 on the
// other side, and 0 where p lies in the plane or a, b and c are collinear.
//
// The sign is exact, with no tolerance: a floating-point filter with a proven
// error bound decides every input it can, and the rest go to expansion
// arithmetic built from error-free transforms, in the manner of Shewchuk's
// adaptive orient3d. For every finite RtFloat the inputs are exact in
// WideReal and the sign is exact. For a double RtFloat the inputs are already
// WideReal, and the sign is exact barring an overflow or an underflow in a
// product; an input that is not finite, or an overflow in the filter, answers 0.
//
// It needs IEEE round-to-nearest arithmetic without contraction: a compiler
// that fuses a multiply and an add voids the error bound. The source is
// compiled with -ffp-contract=off.
int planeSide(Vector<WideReal> const& a, Vector<WideReal> const& b, Vector<WideReal> const& c,
              Vector<WideReal> const& p);

} // namespace gman
