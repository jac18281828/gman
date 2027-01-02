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

#include <array>
#include <cstddef>

#include "gmanclipedge.h"
#include "gmanclipplanes.h"
#include "gmanface.h"
#include "gmanoptions.h"
#include "gmanoutputpolygon.h"
#include "gmanpolygonclipper.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "gmanvector4.h"
#include "gmanvertex.h"
#include "gmanvertex4.h"
#include "gmanviewingsystem.h"

namespace {

constexpr unsigned kPlaneCount = GMANBOTTOM + 1U;
constexpr unsigned kAllPlanes = (1U << kPlaneCount) - 1U;

GMANVector4 unitPlane(GMANVector4 const& plane) { return gman::normalized(plane).value_or(plane); }

} // namespace

namespace gman {

// The six w-relative half-spaces of the canonical clip volume (-w<=x<=w,
// -w<=y<=w, -w<=z<=w under the GL-style z mapping gman::prjPersp and
// gman::prjOrtho produce): each needs a w component, not the 3-vector frustum
// direction alone, or the "plane" is the coordinate space halved at 0. The side
// planes follow RiScreenWindow, the window GMANViewingSystem::screenToRaster
// maps to the raster, under both projections: a window wider than the
// canonical +-1 square shows more of the projected scene, not less. They stand
// a whole pixel outside the frame, so rounding does not carry a crossing into
// it. The yon plane is unscaled: a product with 1 or -1 is exact, so a vertex
// with z == w reads exactly 0 and passes, with or without fused multiply-add.
// With no far plane it passes every vertex whose w is not negative.
std::array<GMANVector4, GMANBOTTOM + 1> clipPlanes(GMANViewingSystem const& camera) {
  auto const& sw = camera.getScreenWindow();
  auto left = gman::Real{-1};
  auto top = gman::Real{-1};
  camera.rasterToScreen(left, top);
  const auto right = sw.right + (sw.left - left);
  const auto bottom = sw.bottom - (top - sw.top);

  auto planes = std::array<GMANVector4, GMANBOTTOM + 1>{};
  planes[GMANFRONT] = unitPlane(GMANVector4(0.0, 0.0, 1.0, 1.0));
  planes[GMANBACK] = camera.hasFarPlane() ? GMANVector4(0.0, 0.0, -1.0, 1.0) : GMANVector4(0.0, 0.0, 0.0, 1.0);
  planes[GMANLEFT] = unitPlane(GMANVector4(1.0, 0.0, 0.0, -left));
  planes[GMANRIGHT] = unitPlane(GMANVector4(-1.0, 0.0, 0.0, right));
  planes[GMANTOP] = unitPlane(GMANVector4(0.0, -1.0, 0.0, top));
  planes[GMANBOTTOM] = unitPlane(GMANVector4(0.0, 1.0, 0.0, -bottom));
  return planes;
}

} // namespace gman

/*
 * RenderMan API GMANPolygonClipper
 *
 */

// default constructor
GMANPolygonClipper::GMANPolygonClipper() {
  pclip = &(clipper[GMANFRONT]);

  clipper[GMANFRONT].add(&(clipper[GMANBACK]));
  clipper[GMANBACK].add(&(clipper[GMANLEFT]));
  clipper[GMANLEFT].add(&(clipper[GMANRIGHT]));
  clipper[GMANRIGHT].add(&(clipper[GMANTOP]));
  clipper[GMANTOP].add(&(clipper[GMANBOTTOM]));
  clipper[GMANBOTTOM].add(NULL);
};

// default destructor
GMANPolygonClipper::~GMANPolygonClipper() = default;

unsigned GMANPolygonClipper::planesPassed(GMANVertex4 const& corner) const {
  auto passed = 0U;
  for (auto plane = 0U; plane < kPlaneCount; plane++) {
    if (clipper[plane].isInside(corner)) {
      passed |= 1U << plane;
    }
  }
  return passed;
}

int GMANPolygonClipper::clip(GMANFace const* face, GMANOutputPolygon& out, const GMANViewingSystem* vs) {
  const auto planes = gman::clipPlanes(*vs);
  for (auto plane = 0U; plane < kPlaneCount; plane++) {
    clipper[plane].setNormal(planes[plane]);
  }
  // The yon plane keeps its unscaled normal for the inside test; a crossing
  // takes the normalized one.
  clipper[GMANBACK].setNormal(unitPlane(planes[GMANBACK]));
  clipper[GMANBACK].setInsideNormal(planes[GMANBACK]);

  const auto nVerts = face->getNumVerts();
  auto corners = std::array<GMANVertex4, GMAN_NFACE_VERTS>();
  auto passesAll = kAllPlanes;
  auto failsAll = kAllPlanes;
  for (auto i = 0; i < nVerts; i++) {
    // get world space vertex position pointer
    auto const* vert = face->getVertex(i);

    // set homogeneous coord
    corners[i].set(vert->getLocation(), vert->getColor(), vert->getAlpha(), vs->getProjMatrix());

    const auto passed = planesPassed(corners[i]);
    passesAll &= passed;
    failsAll &= ~passed;
  }

  // A face wholly inside skips the chain; one wholly beyond a plane appends nothing.
  if (failsAll != 0) {
    return out.getNumVert();
  }
  if (passesAll == kAllPlanes) {
    for (auto i = 0; i < nVerts; i++) {
      out.addVertex(corners[i]);
    }
    return out.getNumVert();
  }

  for (auto i = 0; i < nVerts; i++) {
    pclip->clip(corners[i], out);
  }
  pclip->close(out);

  return out.getNumVert();
}
