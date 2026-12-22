/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 1999-2001 John Cairns <john@2ad.com>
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

#include "gmanoutputpolygon.h"
#include "gmanvector4.h"
#include "gmanvertex4.h"

/* Global types */
enum GMANPlane { GMANFRONT, GMANBACK, GMANLEFT, GMANRIGHT, GMANTOP, GMANBOTTOM };

/*
 * RenderMan API GMANClipEdge
 *
 */

class GMANClipEdge {
private:
  GMANClipEdge* next; // next clipper
  GMANVector4 normal;
  GMANVector4 insideNormal;
  GMANVertex4 first; // first vertex
  GMANVertex4 start; // start vertex

  bool first_inside; // first vertex inside flag
  bool start_inside; // start vertex inside flag
  bool first_flag;   // first vertex seen flag

  // private methods
  GMANVertex4 intersect(const GMANVertex4& s, const GMANVertex4& e, bool s_inside);

  void output(const GMANVertex4& v, GMANOutputPolygon& out);

public:
  GMANClipEdge(); // default constructor

  ~GMANClipEdge(); // default destructor

  void add(GMANClipEdge* c) { next = c; };
  void clip(const GMANVertex4& v, GMANOutputPolygon& p);
  void close(GMANOutputPolygon& p);
  void setNormal(const GMANVector4& n) {
    normal = n;
    insideNormal = n;
  };
  void setInsideNormal(const GMANVector4& n) { insideNormal = n; };
  bool isInside(GMANVertex4 const& v) const { return insideNormal.dot(v.getCoord()) >= 0.0; };
};
