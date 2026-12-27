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

#include <algorithm>

#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanreal.h"
#include "gmanshader.h"
#include "gmanshaderenvironment.h"
#include "gmansurfaceshader.h"
#include "gmanvector.h"

/*
 * RenderMan API GMANSurfaceShader
 *
 */

// default constructor
GMANSurfaceShader::GMANSurfaceShader() : GMANShader() {};

// default destructor
GMANSurfaceShader::~GMANSurfaceShader() = default;

void GMANSurfaceShader::illuminance(int i, GMANVector L, GMANColor Cl, GMANColor Ol) { istmt[i](L, Cl, Ol); }

GMANColor GMANSurfaceShader::albedo(GMANSurfaceEnv const& se) const {
  GMANColor const rho = bsdf(se).rhoD();
  return GMANColor(std::clamp(rho.getRed(), gman::Real(0.0), gman::Real(1.0)),
                   std::clamp(rho.getGreen(), gman::Real(0.0), gman::Real(1.0)),
                   std::clamp(rho.getBlue(), gman::Real(0.0), gman::Real(1.0)));
}

gman::BSDF GMANSurfaceShader::bsdf(GMANSurfaceEnv const& se) const {
  auto builder = gman::BSDFBuilder(se.N);
  builder.addLambert(se.Cs);
  return builder.build();
}
