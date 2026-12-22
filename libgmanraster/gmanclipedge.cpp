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

#include <cstddef>

#include <math.h>

#include "gmanclipedge.h"
#include "gmancolor.h"
#include "gmanoutputpolygon.h"
#include "gmanreal.h"
#include "gmanvector4.h"
#include "gmanvertex4.h"
#include "ri.h"

/*
 * RenderMan API GMANClipEdge
 *
 */

// default constructor
GMANClipEdge::GMANClipEdge() { first_flag = false; };

// default destructor
GMANClipEdge::~GMANClipEdge() = default;

void GMANClipEdge::output(const GMANVertex4& v, GMANOutputPolygon& out) {

  if (next != NULL)
    next->clip(v, out);
  else
    out.addVertex(v);
}

GMANVertex4 GMANClipEdge::intersect(const GMANVertex4& s, const GMANVertex4& e, bool s_inside) {
  auto const& inside = s_inside ? s : e;
  auto const& outside = s_inside ? e : s;

  const auto r = outside.getCoord() - inside.getCoord();
  const auto d = normal.dot(r);

  auto t = gman::Real{1.0};
  if (fabs(d) > RI_EPSILON)
    t = -normal.dot(inside.getCoord()) / d;

  if (t < 0.0)
    t = 0.0;

  if (t > 1.0)
    t = 1.0;

  // the clip-plane intersection point, in homogeneous clip space
  const auto p = inside.getCoord() + r * t;

  // interpolate colour and alpha by the crossing's fraction along the edge
  const auto weight = GMANAlpha(t);

  auto colorCombine = GMANCombine();
  const auto color = colorCombine(inside.getColor(), outside.getColor(), weight);

  auto alphaCombine = GMANAlphaCombine();

  const auto alpha = alphaCombine(inside.getAlpha(), outside.getAlpha(), weight);
  auto v = GMANVertex4();
  v.set(p, color, alpha);

  return v;
}

void GMANClipEdge::clip(const GMANVertex4& current, GMANOutputPolygon& out) {
  // check visibility
  const auto curr_inside = isInside(current);

  if (first_flag == false) {
    first = current;
    first_inside = curr_inside;
    first_flag = true;
  } else {
    // does edge intersect plane?
    if (start_inside ^ curr_inside) {
      const auto isect = intersect(start, current, start_inside);
      output(isect, out);
    }
  }
  if (curr_inside)
    output(current, out);

  start = current;
  start_inside = curr_inside;
}

void GMANClipEdge::close(GMANOutputPolygon& out) {
  if (first_flag) {
    // does edge intersect plane
    if (start_inside ^ first_inside) {
      const auto isect = intersect(start, first, start_inside);
      output(isect, out);
    }

    if (next != NULL) // more planes
      next->close(out);

    // reset first vertex seen flag
    first_flag = false;
  }
}
