/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026 John Cairns <john@2ad.com>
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

#include <memory>
#include <utility>
#include <vector>

#include "gmanbbox.h"
#include "gmanowned.h"
#include "gmanprimitive.h"
#include "gmanray.h"
#include "gmanraypolygon.h"
#include "gmanraypolygonmesh.h"

namespace {

GMANBBox meshBBox(std::vector<std::unique_ptr<GMANRayPolygon>> const& faces) {
  const auto faceBox = [](std::unique_ptr<GMANRayPolygon> const& face) {
    return gman::polygonBBox(face->getOuterLoop());
  };
  return gman::boundsOf(faces, faceBox).value_or(GMANBBox::unbounded());
}

} // namespace

GMANRayPolygonMesh::GMANRayPolygonMesh(std::vector<std::unique_ptr<GMANRayPolygon>> polygons)
    : GMANPrimitive(meshBBox(polygons)), faces(std::move(polygons)) {
  for (auto const& face : faces) {
    face->mesh = this;
  }
}

gman::Owned<GMANPrimitive> GMANRayPolygonMesh::clone() const {
  auto copies = std::vector<gman::Owned<GMANRayPolygon>>();
  copies.reserve(faces.size());
  for (auto const& face : faces) {
    copies.push_back(gman::make<GMANRayPolygon>(*face));
  }
  auto copy = gman::make<GMANRayPolygonMesh>(std::move(copies));
  copy->setAppearance(getAppearance());
  return copy;
}

bool GMANRayPolygonMesh::intersect(GMANRay const& ray, GMANHit& hit) const {
  auto found = false;
  for (auto const& face : faces) {
    auto candidate = GMANHit();
    if (!face->intersect(ray, candidate)) {
      continue;
    }
    if (!found || candidate.t < hit.t) {
      hit = candidate;
      found = true;
    }
  }
  return found;
}
