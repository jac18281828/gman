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

#pragma once

#include <optional>

#include "gman/export.h"
#include "gmannormal.h"
#include "gmanpoint.h"
#include "gmanshader.h"
#include "gmanshaderenvironment.h"

// The moved point and the normal there, in camera space. An empty N means the
// normal of the moved surface.
struct GMAN_EXPORT GMANDisplaced {
  GMANPoint P;
  std::optional<GMANNormal> N = std::nullopt;
};

/*
 * The base of every displacement shader plugin. A subclass reads its
 * parameters in its constructor, overrides getType to answer DISPLACEMENT and
 * overrides displace, which moves one point of a surface. The answer is the
 * GMANDisplaced that displace returns, in camera space. An empty N means the
 * normal of the moved surface, RSL's calculatenormal(P): a shader reads one
 * point and cannot difference its neighbours. A shader that returns de.P with
 * a new N is a bump map. displace is const: an instance keeps its parameters
 * and never an answer. The plugin exports GMANGetLoadableInfo
 * (gmanloadable.h), GMANLoadShader and GMANDestroyShader (gmanshader.h).
 */

class GMAN_EXPORT GMANDisplacementShader : public GMANShader {
public:
  GMANDisplacementShader(); // default constructor

  virtual ~GMANDisplacementShader(); // default destructor

  // Where the point de.P moves to, and the normal there where the shader sets
  // one.
  virtual GMANDisplaced displace(GMANDisplacementEnv const& de) const = 0;
};
