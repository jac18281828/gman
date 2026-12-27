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

/*
 * The base of every surface shader plugin. A subclass reads its parameters
 * in its constructor and answers computeCi and computeOi, the colour and
 * opacity at a hit, and overrides bsdf unless the material is one Lambert
 * lobe of Cs, bsdf's default. bsdf defines the material the path tracer
 * samples and, where definesBSDF() is true, the material the ray tracer lights
 * through; computeCi is the RenderMan look the z-buffer shades with, as the
 * ray tracer does where definesBSDF() is false. The plugin exports
 * GMANGetLoadableInfo (gmanloadable.h), GMANLoadShader and GMANDestroyShader
 * (gmanshader.h). gman's matte shader, shaders/matte/matte.cpp in the source
 * tree, is a complete example.
 */

class GMAN_EXPORT GMANSurfaceShader : public GMANShader {
protected:
  typedef void (*illuminanceFunc)(GMANVector L, GMANColor Cl, GMANColor Ol);

  std::vector<illuminanceFunc> istmt;

public:
  GMANSurfaceShader(); // default constructor

  virtual ~GMANSurfaceShader(); // default destructor

  ShaderType getType() const { return SURFACE; }

  void illuminance(int i, GMANVector L, GMANColor Cl, GMANColor Ol);

  /*
   * Output of a surface shader: computeCi and computeOi answer the colour
   * and opacity the z-buffer shades with, and bsdf, below, answers the BSDF the
   * path tracer samples. The ray tracer shades with computeCi and computeOi too;
   * where definesBSDF() is true it runs computeCi under the ambient and dome
   * lights alone and lights through bsdf() every light that has a direction. The
   * path tracer takes its ambient light from computeCi and its coverage from
   * computeOi. The ray tracer's shadow walk reads both computeOi and bsdf.
   * const: a shader instance is built fresh per Surface call and holds its own
   * parameters, so shading only reads it.
   */

  // The colour at a hit, RenderMan-style. Its direct-light terms are the
  // RenderMan look, the illuminance loop of an RSL illumination model such as
  // specular(), and need not equal bsdf()'s answer to the same light: a coat
  // in bsdf() carries a Fresnel term that specular() lacks. Its diffuse term
  // reflects what bsdf()'s Lambert lobes reflect. Ambient light, indirect
  // light, trace() and an environment map belong to computeCi alone. Its
  // colour also carries the surface's opacity Os, which bsdf() leaves out;
  // every renderer reads coverage from computeOi.
  virtual GMANColor computeCi(GMANSurfaceEnv const& se) const = 0;

  // The opacity at a hit. Where definesBSDF() is true, gman::opacity gives se
  // no lights.
  virtual GMANColor computeOi(GMANSurfaceEnv const& se) const = 0;

  // The diffuse reflectance, specular and Os excluded, each channel in
  // [0, 1]. Answered per hit, since a texture can vary it across one
  // surface. The default reports bsdf(se).rhoD(), each channel clamped to
  // [0, 1], a NaN channel to 0. bsdf() defines it: an override reports the
  // same reflectance.
  virtual GMANColor albedo(GMANSurfaceEnv const& se) const;

  // The material: how the surface scatters light at this hit, the BSDF
  // the path tracer samples and, where definesBSDF() is true, the ray tracer
  // lights through. The default, built at se.N, holds one Lambert lobe of Cs.
  // An override must not call the base albedo, which calls bsdf.
  virtual gman::BSDF bsdf(GMANSurfaceEnv const& se) const;

  // True when bsdf() is the surface's whole response to every light that has
  // a direction (GMANLight::hasDirection), and computeCi, run under the
  // ambient and dome lights alone, returns everything else: ambient, dome and
  // indirect light, trace(), an environment map and a constant. True also
  // promises that bsdf() reads the surface alone, never the env's lights,
  // occluder, tracer or indirect, that computeOi() answers the same without the
  // env's lights, which gman::opacity leaves out, and that the surface is lit
  // at the point's own P: a shader that shades a displaced copy of its env
  // returns false. A renderer may then take direct light from bsdf() and the
  // rest from computeCi (gman::shadeWithBSDF), as the ray tracer does. The
  // default is false, which leaves the whole look to computeCi. A shader that
  // overrides bsdf() checks each of these and returns true.
  virtual bool definesBSDF() const { return false; }
};
