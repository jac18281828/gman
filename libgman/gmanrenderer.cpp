/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
 *
 * Author: John Cairns <john@2ad.com>
 */

/* LJL - March 2001 - added lightBeams and solarBeams */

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

#include <cmath>
#include <numbers>

#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanrenderer.h"
#include "gmanvector.h"

/*
 * RenderMan API GMANRenderer
 *
 */

// default constructor
GMANRenderer::GMANRenderer() = default;

// default destructor
GMANRenderer::~GMANRenderer() = default;

// Test if the apex of the illuminance cone is inside illuminate cone
// and vice-versa
bool GMANRenderer::lightBeams(GMANPoint pos1, GMANVector axis1, gman::Real angle1, GMANPoint pos2, GMANVector axis2,
                              gman::Real angle2) {
  auto p1p2 = GMANVector(pos1, pos2);
  p1p2 = gman::normalized(p1p2).value_or(p1p2);
  auto p2p1 = GMANVector(-p1p2);

  axis1 = gman::normalized(axis1).value_or(axis1);
  gman::Real alpha;

  alpha = p1p2.dot(axis1);
  if (cos(angle1) > alpha)
    return false;

  axis2 = gman::normalized(axis2).value_or(axis2);
  alpha = p2p1.dot(axis2);
  if (cos(angle2) > alpha)
    return false;

  return true;
}

// test if an illuminance statement can receive light
// from a solar lightsource.
bool GMANRenderer::solarBeams(GMANVector axis1, gman::Real angle1, GMANVector axis2, gman::Real angle2) {
  auto angle = angle1 + angle2;
  if (angle > std::numbers::pi)
    angle = std::numbers::pi;

  axis1 = gman::normalized(axis1).value_or(axis1);
  axis2 = gman::normalized(axis2).value_or(axis2);
  if (-axis1.dot(axis2) < cos(angle))
    return false;
  return true;
}
