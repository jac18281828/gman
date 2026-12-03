/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2001, 2000, 1999  John Cairns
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

#include "gmanface.h"
#include "gmansurface.h"
#include "gmanvector.h"
#include "gmanvertex.h"
#include "gmanviewingsystem.h"
#include "ri.h"

/*
 * RenderMan API GMANFace
 *
 */

// default constructor
GMANFace::GMANFace(GMANVertex** verts, GMANSurface* p) : color() {
  parentSurf = p;
  area = 0.0f;

  // RenderMan default: both sides visible until RiSides/RiOrientation say
  // otherwise (matches GMANAttributes' own defaults).
  sides = 2;
  orientation = RI_OUTSIDE;

  for (auto i = 0; i < GMAN_NFACE_VERTS; i++) {
    vertices[i] = verts[i];
  };
};

GMANFace::GMANFace(GMANFace const& source, GMANVertex** verts, GMANSurface* p)
    : area(source.area), parentSurf(p), color(source.color), normal(source.normal), sides(source.sides),
      orientation(source.orientation) {
  for (auto i = 0; i < GMAN_NFACE_VERTS; i++) {
    vertices[i] = verts[i];
  }
}

// default destructor
GMANFace::~GMANFace() = default;

RtVoid GMANFace::calcArea(RtVoid) {
  auto result = GMANVector();

  auto va = GMANVector(vertices[0]->getLocation(), vertices[1]->getLocation());
  auto vb = GMANVector(vertices[0]->getLocation(), vertices[2]->getLocation());
  auto vc = GMANVector(vertices[3]->getLocation(), vertices[0]->getLocation());

  result = va.cross(vb);
  area = gman::magnitude(result) / 2.0;

  result = vb.cross(vc);
  area += gman::magnitude(result) / 2.0;
}

RtVoid GMANFace::calcNormal(RtVoid) {
  auto va = GMANVector(vertices[0]->getLocation(), vertices[1]->getLocation());
  auto vb = GMANVector(vertices[0]->getLocation(), vertices[2]->getLocation());

  normal = va.cross(vb);

  normal = gman::normalized(normal).value_or(normal);
}

namespace gman {

/*
 * RiSides 2 (the RenderMan default) means both sides are visible: no
 * culling. Only a single-sided face is culled, and then only by whether
 * its normal -- already in camera space, since it was computed from
 * already-transformed vertex positions at tessellation time -- faces the
 * camera. RiOrientation "inside" inverts which winding counts as facing
 * out.
 *
 * The centroid of the face's four vertices approximates the point on the
 * face the camera's view direction is measured to. Which direction counts
 * as facing is the camera's to say: the real per-face view vector under
 * perspective, a fixed +z axis under orthographic, where the two agree
 * on-axis and diverge only near the silhouette. GMANFace::getNumVerts
 * isn't const-qualified, so this uses the same GMAN_NFACE_VERTS it always
 * returns.
 */
bool faceVisible(GMANViewingSystem const& camera, GMANFace const& face) {
  if (face.getSides() != 1) {
    return true;
  }

  auto centroid = GMANVector(0.0, 0.0, 0.0);
  for (auto i = 0; i < GMAN_NFACE_VERTS; ++i) {
    centroid = centroid + GMANVector(face.getVertex(i)->getLocation());
  }
  centroid = centroid * (1.0 / GMAN_NFACE_VERTS);

  auto facingCamera = camera.facesCamera(centroid, face.getNormal());
  if (face.getOrientation() == RI_INSIDE) {
    facingCamera = !facingCamera;
  }
  return facingCamera;
}

} // namespace gman
