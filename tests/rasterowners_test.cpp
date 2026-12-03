/* SPDX-License-Identifier: LGPL-2.1-or-later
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

/*
 * A GMANObject owns every body, surface, face and vertex it holds, and frees
 * each when it goes. A replacement operator new and operator delete
 * (rasterownersallocator.cpp) count allocations and frees apart: after one
 * warm-up build, which loads the default shader and fills every process cache,
 * a PointsPolygons mesh of two faces and a sphere, built through
 * GMANRasterPrimitiveFactory and destroyed, free exactly the blocks they
 * allocated.
 *
 * Each parent's append returns the child it stored, in the order added, at an
 * address that survives the parent's growth, and an empty owner adds nothing.
 * Every corner of every face the factory builds is a vertex its object owns,
 * and a mesh holds one body per face.
 *
 * AddressSanitizer replaces allocation below that override, so the counting
 * checks skip under it and print so; the build and destruction still run under
 * it.
 *
 * Revert check: make GMANSurface's destruction release its faces, or
 * GMANObject's release its vertices, and the balance assertion goes red.
 */

#include <cstddef>
#include <cstdio>
#include <iterator>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanattributes.h"
#include "gmanbody.h"
#include "gmancolor.h"
#include "gmandictionary.h"
#include "gmanface.h"
#include "gmanobject.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpolygonmesh.h"
#include "gmanpolygonmeshfactory.h"
#include "gmanprimitive.h"
#include "gmanrasterprimitivefactory.h"
#include "gmansurface.h"
#include "gmantransform.h"
#include "gmanvertex.h"
#include "ri.h"

#if defined(__SANITIZE_ADDRESS__)
#define GMAN_ADDRESS_SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define GMAN_ADDRESS_SANITIZED 1
#endif
#endif
#ifndef GMAN_ADDRESS_SANITIZED
#define GMAN_ADDRESS_SANITIZED 0
#endif

// Defined in rasterownersallocator.cpp, alongside the replacement operator
// new/delete they count.
long rasterownersAllocationCount();
long rasterownersFreeCount();

namespace {

constexpr auto kGrowth = 64;

gman::Owned<GMANPrimitive> twoFaceMesh(GMANRasterPrimitiveFactory& factory) {
  auto p = std::vector<RtFloat>{0, 0, 0, 1, 0, 0, 2, 0, 0, 0, 1, 0, 1, 1, 0, 2, 1, 0};
  const auto nverts = std::vector<RtInt>{4, 4};
  const auto verts = std::vector<RtInt>{0, 1, 4, 3, 1, 2, 5, 4};
  auto dictionary = GMANDictionary();
  RtToken tokens[1] = {RI_P};
  RtPointer parms[1] = {p.data()};
  const auto mesh = gman::pointsPolygonsMesh((RtInt)nverts.size(), nverts.data(), verts.data(), dictionary, 1, tokens,
                                             parms, nullptr);
  check(mesh.has_value(), "the factory builds a two-face mesh");
  if (!mesh.has_value()) {
    return nullptr;
  }
  const auto options = GMANOptions();
  const auto attr = GMANAttributes();
  const auto transform = GMANTransform();
  return factory.getRSPolygonMesh(*mesh, options, attr, transform);
}

gman::Owned<GMANPrimitive> sphere(GMANRasterPrimitiveFactory& factory) {
  const auto options = GMANOptions();
  const auto attr = GMANAttributes();
  const auto transform = GMANTransform();
  return factory.getRSSphere(RtFloat{1}, RtFloat{-1}, RtFloat{1}, RtFloat{360}, GMANParameterList(), options, attr,
                             transform);
}

void buildAndDestroy() {
  auto factory = GMANRasterPrimitiveFactory();
  const auto mesh = twoFaceMesh(factory);
  const auto ball = sphere(factory);
  check(mesh != nullptr && ball != nullptr, "the factory builds a mesh and a sphere");
}

void checkAllocationBalance(bool holds, std::string const& what) {
#if GMAN_ADDRESS_SANITIZED
  (void)holds;
  std::printf("skip: %s (ASan-built)\n", what.c_str());
#else
  check(holds, what);
#endif
}

void testObjectFreesEveryNodeItHolds() {
  buildAndDestroy();
  const auto allocatedBefore = rasterownersAllocationCount();
  const auto freedBefore = rasterownersFreeCount();
  buildAndDestroy();
  const auto allocated = rasterownersAllocationCount() - allocatedBefore;
  const auto freed = rasterownersFreeCount() - freedBefore;
  checkAllocationBalance(allocated > 0, "building a mesh and a sphere allocates");
  checkAllocationBalance(allocated == freed, "a mesh and a sphere free every block they allocate (allocated " +
                                                 std::to_string(allocated) + ", freed " + std::to_string(freed) + ")");
}

template <typename Parent, typename Add, typename Children, typename Make>
void checkAppend(std::string const& what, Parent& parent, Add add, Children children, Make make) {
  auto* const first = add(parent, make());
  auto* const second = add(parent, make());
  check(first != nullptr && second != nullptr && first != second, what + ": append returns the child it stored");

  const auto range = children(parent);
  check(range.size() == 2 && &range[0] == first && &range[1] == second,
        what + ": the range reads the children in the order added");

  for (auto i = 0; i < kGrowth; ++i) {
    add(parent, make());
  }
  const auto grown = children(parent);
  check(grown.size() == kGrowth + 2 && &grown[0] == first && &grown[1] == second,
        what + ": a child keeps its address as the parent grows");

  check(add(parent, nullptr) == nullptr && children(parent).size() == kGrowth + 2,
        what + ": an empty owner adds nothing");
}

void testAppendsOwnTheirChildren() {
  auto object = GMANObject();
  checkAppend(
      "object bodies", object, [](GMANObject& o, gman::Owned<GMANBody> body) { return o.addBody(std::move(body)); },
      [](GMANObject const& o) { return o.bodies(); }, [] { return gman::make<GMANBody>(GMANColor(), GMANColor()); });
  checkAppend(
      "object vertices", object,
      [](GMANObject& o, gman::Owned<GMANVertex> vertex) { return o.addVertex(std::move(vertex)); },
      [](GMANObject const& o) { return o.vertices(); }, [] { return gman::make<GMANVertex>(); });

  auto body = GMANBody(GMANColor(), GMANColor());
  checkAppend(
      "body surfaces", body,
      [](GMANBody& b, gman::Owned<GMANSurface> surface) { return b.addSurface(std::move(surface)); },
      [](GMANBody const& b) { return b.surfaces(); }, [] { return gman::make<GMANSurface>(nullptr); });

  auto surface = GMANSurface(nullptr);
  checkAppend(
      "surface faces", surface, [](GMANSurface& s, gman::Owned<GMANFace> face) { return s.addFace(std::move(face)); },
      [](GMANSurface const& s) { return s.faces(); },
      [] {
        GMANVertex* corners[GMAN_NFACE_VERTS] = {};
        return gman::make<GMANFace>(corners, nullptr);
      });
}

std::size_t countFaces(GMANObject const& object) {
  auto count = std::size_t{0};
  for (auto const& body : object.bodies()) {
    for (auto const& surface : body.surfaces()) {
      count += (std::size_t)std::ranges::distance(surface.faces());
    }
  }
  return count;
}

void checkCornersBorrow(std::string const& label, GMANPrimitive const* primitive) {
  const auto* object = dynamic_cast<GMANObject const*>(primitive);
  check(object != nullptr, label + ": the factory builds an object");
  if (object == nullptr) {
    return;
  }
  auto owned = std::set<GMANVertex const*>();
  for (auto const& vertex : object->vertices()) {
    owned.insert(&vertex);
  }
  auto borrowed = true;
  for (auto const& body : object->bodies()) {
    for (auto const& surface : body.surfaces()) {
      for (auto const& face : surface.faces()) {
        for (auto k = 0; k < GMAN_NFACE_VERTS; ++k) {
          borrowed = borrowed && owned.contains(face.getVertex(k));
        }
      }
    }
  }
  check(countFaces(*object) > 0, label + ": the object holds faces");
  check(borrowed, label + ": every corner of every face is a vertex the object owns");
}

void testCornersBorrowTheObjectsVertices() {
  auto factory = GMANRasterPrimitiveFactory();
  const auto mesh = twoFaceMesh(factory);
  const auto ball = sphere(factory);
  checkCornersBorrow("mesh", mesh.get());
  checkCornersBorrow("sphere", ball.get());
}

void testMeshHoldsABodyPerFace() {
  auto factory = GMANRasterPrimitiveFactory();
  const auto mesh = twoFaceMesh(factory);
  const auto* object = dynamic_cast<GMANObject const*>(mesh.get());
  check(object != nullptr, "mesh: the factory builds an object");
  if (object == nullptr) {
    return;
  }
  auto oneSurfaceEach = true;
  for (auto const& body : object->bodies()) {
    oneSurfaceEach = oneSurfaceEach && std::ranges::distance(body.surfaces()) == 1;
  }
  check(std::ranges::distance(object->bodies()) == 2, "mesh: one body per face");
  check(oneSurfaceEach, "mesh: each body holds one surface");
}

} // namespace

int main() {
  testObjectFreesEveryNodeItHolds();
  testAppendsOwnTheirChildren();
  testCornersBorrowTheObjectsVertices();
  testMeshHoldsABodyPerFace();
  return checkSummary("an object owns and frees every body, surface, face and vertex it holds");
}
