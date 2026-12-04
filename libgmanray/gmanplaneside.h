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
// adaptive orient3d.
//
// The exact window is every coordinate zero or a multiple of 2^-358 and below
// 2^339 in magnitude. Inside it the answer is the sign of the determinant: the
// filter's permanent stays under 2^1023, and each product of three
// differences is a multiple of 2^-1074, so every error term is representable
// and no product underflows inexactly. Every finite float, widened to
// WideReal, is inside it. A coordinate outside the window, or one that is NaN
// or infinite, answers 0 whatever the other coordinates are, so every
// ordering of a, b, c and p answers alike.
//
// It needs IEEE round-to-nearest arithmetic. Its expansion arithmetic also
// needs each operation rounded as written, so the source is compiled with
// -ffp-contract=off, which governs that file alone; the exact path, exactSide,
// stays out of line for that reason. A filter that a compiler fuses anyway
// stays sound: a fusion only removes a rounding, so the error bound holds with
// fewer terms.
int planeSide(Vector<WideReal> const& a, Vector<WideReal> const& b, Vector<WideReal> const& c,
              Vector<WideReal> const& p);

} // namespace gman
