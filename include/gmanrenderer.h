/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
 *
 * Author: John Cairns <john@2ad.com>
 */

/* Added RSP. LJL */
/* LJL - March 2001 - added lightBeams and solarBeams */
/*                  - added illuminance, illuminate and solar */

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
#include "gmanattributes.h"
#include "gmanframebuffer.h"
#include "gmanoptions.h"
#include "gmanpoint.h"
#include "gmanprimitivefactory.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "gmanviewingsystem.h"
#include "gmanworld.h"

/*
 * RenderMan API GMANRenderer
 *
 * The default rendering object, produces a frame buffer from
 * a world and set of light sources and options.
 *
 */

class GMAN_EXPORT GMANRenderer {
protected:
  bool lightBeams(GMANPoint pos1, GMANVector axis1, gman::Real angle1, GMANPoint pos2, GMANVector axis2,
                  gman::Real angle2);
  bool solarBeams(GMANVector axis1, gman::Real angle1, GMANVector axis2, gman::Real angle2);

public:
  GMANRenderer();          // default constructor
  virtual ~GMANRenderer(); // default destructor

  virtual void illuminance(int i, GMANPoint const& p, GMANVector const& axis, gman::Real angle) = 0;

  virtual void illuminate(int i, GMANPoint const& p, GMANVector const& axis, gman::Real angle) = 0;

  virtual void solar(int i, GMANVector const& axis, gman::Real angle) = 0;

  /**
   * To support output of depth all renderers must
   * compute and store depth information.
   *
   * After a call to the 'render' method, this method
   * should return the appropriate depth at xs, ys.
   */
  virtual gman::Real getDepth(int xs, int ys) const = 0;

  /*
   * Default rendering interface.
   *
   * A renderer applies a lighting and environment model to the
   * primitives in world, applies the projection represented
   * by the viewing system, and uses this information to
   * produce a frame buffer with a representation of the environment.
   * The world is borrowed for the call and never modified.
   */
  virtual void render(GMANWorld const& world, GMANFrameBuffer* frameBuffer, GMANViewingSystem* viewingSys,
                      const GMANOptions& options, const GMANAttributes& attributes) = 0;

  /*
   * Each renderer provides its own primitive factory.
   */
  virtual GMANPrimitiveFactory* getPrimitiveFactory() = 0;
};
