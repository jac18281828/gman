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

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "gmancolor.h"
#include "gmandictionary.h"
#include "gmaninvertiblematrix.h"
#include "gmanlog.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanpolygon.h"
#include "gmanpolygonmeshfactory.h"
#include "gmanreal.h"
#include "gmantransform.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

// A pure number, not an area: every comparison it guards is a ratio (a
// Newell-normal magnitude divided by an extent squared) rather than a raw
// area, so it reads the same wherever a polygon sits or however large it
// is. float carries about seven decimal digits, so a ratio built from a
// cross-product sum and a division carries absolute error near 1e-7; this
// sits an order above that noise and far below any turn or offset a real
// polygon intends.
const gman::Real kDegeneracyTolerance = (gman::Real)1.0e-6;

} // namespace

namespace gman {

std::string_view storageClassName(GMANTokenEntry::TokenClass storage) {
  switch (storage) {
  case GMANTokenEntry::CONSTANT:
    return "constant";
  case GMANTokenEntry::UNIFORM:
    return "uniform";
  case GMANTokenEntry::VARYING:
    return "varying";
  case GMANTokenEntry::VERTEX:
    return "vertex";
  case GMANTokenEntry::FACEVARYING:
    return "facevarying";
  }
  return "unknown";
}

Real boundingBoxExtent(std::vector<GMANPoint> const& ring) {
  auto minX = ring[0].getX();
  auto maxX = minX;
  auto minY = ring[0].getY();
  auto maxY = minY;
  auto minZ = ring[0].getZ();
  auto maxZ = minZ;
  for (auto i = std::size_t{1}; i < ring.size(); i++) {
    auto const& pt = ring[i];
    if (pt.getX() < minX)
      minX = pt.getX();
    if (pt.getX() > maxX)
      maxX = pt.getX();
    if (pt.getY() < minY)
      minY = pt.getY();
    if (pt.getY() > maxY)
      maxY = pt.getY();
    if (pt.getZ() < minZ)
      minZ = pt.getZ();
    if (pt.getZ() > maxZ)
      maxZ = pt.getZ();
  }
  auto extent = maxX - minX;
  if (maxY - minY > extent)
    extent = maxY - minY;
  if (maxZ - minZ > extent)
    extent = maxZ - minZ;
  return extent;
}

GMANVector newellNormal(std::vector<GMANPoint> const& ring) {
  auto sum = GMANVector();
  const auto n = ring.size();
  // Measured from the first corner, the products hold the ring's own size, not its distance from the origin.
  for (auto i = std::size_t{0}; i < n; i++) {
    const auto cur = GMANVector(ring.front(), ring[i]);
    const auto next = GMANVector(ring.front(), ring[(i + 1) % n]);
    sum = GMANVector(sum.getX() + (cur.getY() - next.getY()) * (cur.getZ() + next.getZ()),
                     sum.getY() + (cur.getZ() - next.getZ()) * (cur.getX() + next.getX()),
                     sum.getZ() + (cur.getX() - next.getX()) * (cur.getY() + next.getY()));
  }
  return sum;
}

bool isDegeneratePolygon(std::vector<GMANPoint> const& ring) {
  if (ring.size() < 3) {
    return true;
  }
  const auto extent = boundingBoxExtent(ring);
  if (extent == (Real)0.0) {
    return true; // every vertex identical: degenerate by definition
  }
  auto normal = newellNormal(ring);
  return gman::magnitude(normal) < kDegeneracyTolerance * extent * extent;
}

GMANDictionary& standardDictionary() {
  static auto d = GMANDictionary();
  return d;
}

std::vector<std::pair<Real, Real>> polygonTexCoords(GMANParameterList const& pl, Real const* p, std::size_t count) {
  auto* sArr = gman::floatArray(pl, RI_S);
  auto* tArr = gman::floatArray(pl, RI_T);
  auto* stArr = gman::floatArray(pl, RI_ST);

  auto coords = std::vector<std::pair<Real, Real>>(count);
  for (auto i = std::size_t{0}; i < count; i++) {
    auto s = p[3 * i];
    auto t = p[3 * i + 1];
    if (stArr) {
      s = stArr[2 * i];
      t = stArr[2 * i + 1];
    }
    if (sArr) {
      s = sArr[i];
    }
    if (tArr) {
      t = tArr[i];
    }
    coords[i] = {s, t};
  }
  return coords;
}

std::vector<GMANVector> cameraSpacePointNormals(GMANParameterList const& parameters, std::size_t pointCount,
                                                GMANTransform const& t) {
  const auto storage = parameters.storageClass(RI_N);
  if (!storage) {
    return {};
  }
  if (*storage != GMANTokenEntry::VERTEX && *storage != GMANTokenEntry::VARYING) {
    warning("Polygon \"N\" is {}, not vertex or varying: shading flat.", storageClassName(*storage));
    return {};
  }
  const auto n = parameters.floats(RI_N);
  if (n.size() != 3 * pointCount) {
    warning("Polygon \"N\" holds {} floats, {} expected for {} points: shading flat.", n.size(), 3 * pointCount,
            pointCount);
    return {};
  }
  const auto placement = gman::InvertibleMatrix::of(t.interpolate(0.0));
  if (!placement) {
    return {};
  }

  auto normals = std::vector<GMANVector>(pointCount);
  for (auto i = std::size_t{0}; i < pointCount; i++) {
    normals[i] = gman::transformNormal(*placement, GMANVector(n[3 * i], n[3 * i + 1], n[3 * i + 2]));
    normals[i] = gman::normalized(normals[i]).value_or(normals[i]);
  }
  return normals;
}

std::optional<GMANColor> PolygonColors::at(std::size_t face, std::size_t point) const {
  switch (spread) {
  case Spread::none:
    return std::nullopt;
  case Spread::constant:
    if (values.empty()) {
      return std::nullopt;
    }
    return values.front();
  case Spread::uniform:
    if (face >= values.size()) {
      return std::nullopt;
    }
    return values[face];
  case Spread::point:
    if (point >= values.size()) {
      return std::nullopt;
    }
    return values[point];
  }
  return std::nullopt;
}

PolygonColors polygonColors(GMANParameterList const& parameters, std::string_view token, std::size_t pointCount,
                            std::size_t faceCount) {
  const auto storage = parameters.storageClass(token);
  if (!storage) {
    return {};
  }
  if (*storage == GMANTokenEntry::FACEVARYING) {
    warning("Polygon \"{}\" is facevarying, not constant, uniform, vertex or varying: shading with the attribute "
            "colour.",
            token);
    return {};
  }

  auto colors = PolygonColors();
  auto count = pointCount;
  colors.spread = PolygonColors::Spread::point;
  if (*storage == GMANTokenEntry::CONSTANT) {
    colors.spread = PolygonColors::Spread::constant;
    count = 1;
  } else if (*storage == GMANTokenEntry::UNIFORM) {
    colors.spread = PolygonColors::Spread::uniform;
    count = faceCount;
  }

  const auto floats = parameters.floats(token);
  if (floats.size() != 3 * count) {
    warning("Polygon \"{}\" holds {} floats, {} expected: shading with the attribute colour.", token, floats.size(),
            3 * count);
    return {};
  }
  colors.values.reserve(count);
  for (auto i = std::size_t{0}; i < count; i++) {
    colors.values.emplace_back(floats[3 * i], floats[3 * i + 1], floats[3 * i + 2]);
  }
  return colors;
}

} // namespace gman
