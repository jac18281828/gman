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

constexpr unsigned planeCount = GMANBOTTOM + 1U;
constexpr unsigned allPlanes = (1U << planeCount) - 1U;

// The yon plane tests inside with its unscaled normal: a product with 1 or -1
// is exact, so a vertex with z == w reads exactly 0 and passes, with or
// without fused multiply-add. A crossing keeps the normalized normal. With no
// far plane the yon test passes every vertex whose w is not negative.
void setYonPlane(GMANClipEdge& edge, bool hasFarPlane) {
  if (!hasFarPlane) {
    edge.setNormal(GMANVector4(0.0, 0.0, 0.0, 1.0));
    return;
  }
  const auto yonPlane = GMANVector4(0.0, 0.0, -1.0, 1.0);
  edge.setNormal(gman::normalized(yonPlane).value_or(yonPlane));
  edge.setInsideNormal(yonPlane);
}

} // namespace

/*
 * RenderMan API GMANPolygonClipper
 *
 */

// default constructor
GMANPolygonClipper::GMANPolygonClipper() {
  auto vec = GMANVector4();

  pclip = &(clipper[GMANFRONT]);

  clipper[GMANFRONT].add(&(clipper[GMANBACK]));
  clipper[GMANBACK].add(&(clipper[GMANLEFT]));
  clipper[GMANLEFT].add(&(clipper[GMANRIGHT]));
  clipper[GMANRIGHT].add(&(clipper[GMANTOP]));
  clipper[GMANTOP].add(&(clipper[GMANBOTTOM]));
  clipper[GMANBOTTOM].add(NULL);

  // Set plane normals. GMANClipEdge::isInside tests the inside normal's dot
  // with the vertex's raw (un-divided) homogeneous coordinate against 0, so
  // these are the six w-relative half-spaces of the canonical clip
  // volume (-w<=x<=w, -w<=y<=w, -w<=z<=w under the GL-style z mapping
  // gman::prjPersp and gman::prjOrtho produce) -- each needs a w component
  // of 1, not the 3-vector frustum direction alone, or the "plane" is
  // really just the coordinate-space halved at 0, clipping away anything
  // with that coordinate negative regardless of w.
  //
  // LEFT/RIGHT/TOP/BOTTOM here are placeholders; clip() below rebuilds
  // them from the screen window on every call, for both projections.
  // FRONT (z, near) is correct for both, so clip() leaves it as set. clip()
  // sets BACK, the yon plane, on every call: w >= 0 when the viewing system
  // has no far plane.
  vec = GMANVector4(0.0, 0.0, 1.0, 1.0);
  clipper[GMANFRONT].setNormal(gman::normalized(vec).value_or(vec));

  setYonPlane(clipper[GMANBACK], true);

  vec = GMANVector4(1.0, 0.0, 0.0, 1.0);
  clipper[GMANLEFT].setNormal(gman::normalized(vec).value_or(vec));

  vec = GMANVector4(-1.0, 0.0, 0.0, 1.0);
  clipper[GMANRIGHT].setNormal(gman::normalized(vec).value_or(vec));

  vec = GMANVector4(0.0, -1.0, 0.0, 1.0);
  clipper[GMANTOP].setNormal(gman::normalized(vec).value_or(vec));

  vec = GMANVector4(0.0, 1.0, 0.0, 1.0);
  clipper[GMANBOTTOM].setNormal(gman::normalized(vec).value_or(vec));
};

// default destructor
GMANPolygonClipper::~GMANPolygonClipper() = default;

unsigned GMANPolygonClipper::planesPassed(GMANVertex4 const& corner) const {
  auto passed = 0U;
  for (auto plane = 0U; plane < planeCount; plane++) {
    if (clipper[plane].isInside(corner)) {
      passed |= 1U << plane;
    }
  }
  return passed;
}

int GMANPolygonClipper::clip(GMANFace const* face, GMANOutputPolygon& out, const GMANViewingSystem* vs) {
  // Both projections clip against RiScreenWindow, the window
  // GMANViewingSystem::screenToRaster maps to the raster, grown by one pixel
  // of the full Format on every side: a crossing lies a whole pixel from the
  // frame, and rounding does not carry it in. A window wider than the
  // canonical +-1 square must show more of the projected scene, not less.
  auto const& sw = vs->getScreenWindow();
  auto left = gman::Real{-1};
  auto top = gman::Real{-1};
  vs->rasterToScreen(left, top);
  const auto right = sw.right + (sw.left - left);
  const auto bottom = sw.bottom - (top - sw.top);
  const auto leftPlane = GMANVector4(1.0, 0.0, 0.0, -left);
  clipper[GMANLEFT].setNormal(gman::normalized(leftPlane).value_or(leftPlane));
  const auto rightPlane = GMANVector4(-1.0, 0.0, 0.0, right);
  clipper[GMANRIGHT].setNormal(gman::normalized(rightPlane).value_or(rightPlane));
  const auto topPlane = GMANVector4(0.0, -1.0, 0.0, top);
  clipper[GMANTOP].setNormal(gman::normalized(topPlane).value_or(topPlane));
  const auto bottomPlane = GMANVector4(0.0, 1.0, 0.0, -bottom);
  clipper[GMANBOTTOM].setNormal(gman::normalized(bottomPlane).value_or(bottomPlane));

  setYonPlane(clipper[GMANBACK], vs->hasFarPlane());

  const auto nVerts = face->getNumVerts();
  auto corners = std::array<GMANVertex4, GMAN_NFACE_VERTS>();
  auto passesAll = allPlanes;
  auto failsAll = allPlanes;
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
  if (passesAll == allPlanes) {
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
