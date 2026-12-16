/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
 *
 * Author: John Cairns <john@2ad.com>
 */

/* added Normal * Matrix -- LJL */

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

#include <math.h>

#include "gman/export.h"
#include "gmannormal.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "ri.h"

namespace gman {

/*
 * RenderMan API Normal
 *
 */

template <typename T> Normal<T>::Normal() : Vector<T>(0, 0, 0) {}

template <typename T> Normal<T>::Normal(T x, T y, T z) : Vector<T>(x, y, z) {}

template <typename T> Normal<T>::Normal(Point<T> const& p) : Vector<T>(p) {}

} // namespace gman

template class GMAN_TEMPLATE_EXPORT gman::Normal<RtFloat>;
template class GMAN_TEMPLATE_EXPORT gman::Normal<gman::PartnerReal>;
