/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
 *
 * Author: John Cairns <john@2ad.com>
 */

/* LJL - March 2001 - Illuminance added */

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

#include <vector>

#include "gman/export.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanshader.h"
#include "gmanshaderenvironment.h"
#include "gmanvector.h"
#include "ri.h"

/*
 * The base of every surface shader plugin. A subclass reads its parameters
 * in its constructor and answers computeCi and computeOi, the colour and
 * opacity at a hit, and overrides bsdf unless the material is one Lambert
 * lobe of Cs, bsdf's default. bsdf defines the material; computeCi is its
 * RenderMan-style preview. The plugin exports GMANGetLoadableInfo
 * (gmanloadable.h), GMANLoadShader and GMANDestroyShader (gmanshader.h).
 * gman's matte shader, shaders/matte/matte.cpp in the source tree, is a
 * complete example.
 */

class GMAN_EXPORT GMANSurfaceShader : public GMANShader {
protected:
  typedef RtVoid (*illuminanceFunc)(GMANVector L, GMANColor Cl, GMANColor Ol);

  std::vector<illuminanceFunc> istmt;

public:
  GMANSurfaceShader(); // default constructor

  virtual ~GMANSurfaceShader(); // default destructor

  ShaderType getType() const { return SURFACE; }

  RtVoid illuminance(RtInt i, GMANVector L, GMANColor Cl, GMANColor Ol);

  /*
   * Output of a surface shader: computeCi and computeOi answer the colour
   * and opacity the z-buffer and the ray tracer shade with, and bsdf, below,
   * answers the closure the path tracer samples. The path tracer also reads
   * coverage from computeOi, and the ray tracer's shadow walk reads both
   * computeOi and bsdf. const: a shader instance is built fresh per Surface
   * call and holds its own parameters, so shading only reads it.
   */

  // The colour at a hit, RenderMan-style: a preview of bsdf()'s material. A
  // shader keeps the two in agreement on direct light by building both from
  // the same parameters: computeCi's diffuse term lights the reflectance
  // bsdf()'s Lambert lobes carry, and its highlight, shaped by an RSL
  // illumination model such as specular(), takes the colour, weight and
  // roughness bsdf()'s glossy lobe takes. bsdf()'s clamping, energy headroom
  // and roughness-to-alpha mapping count as the same parameters. Ambient
  // light and trace() belong to computeCi alone. Its colour also carries the
  // surface's opacity Os, which bsdf() leaves out; every renderer reads
  // coverage from computeOi.
  virtual GMANColor computeCi(GMANSurfaceEnv const& se) const = 0;
  virtual GMANColor computeOi(GMANSurfaceEnv const& se) const = 0;

  // The diffuse reflectance, specular and Os excluded, each channel in
  // [0, 1]. Answered per hit, since a texture can vary it across one
  // surface. The default reports bsdf(se).rhoD(), each channel clamped to
  // [0, 1], a NaN channel to 0. bsdf() defines it: an override reports the
  // same reflectance.
  virtual GMANColor albedo(GMANSurfaceEnv const& se) const;

  // The material: how the surface scatters light at this hit, the closure
  // the path tracer samples. computeCi previews it and agrees with it on
  // direct light. The default, built at se.N, holds one Lambert lobe of Cs.
  // An override must not call the base albedo, which calls bsdf.
  virtual gman::BSDF bsdf(GMANSurfaceEnv const& se) const;
};
