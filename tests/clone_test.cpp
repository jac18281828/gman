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
 * A primitive's clone keeps its source's dynamic type, outlives its source,
 * answers every ray its source answers alike and shares no owned node with
 * it. A GMANObject clone holds a copy of every body, surface, face and
 * vertex, each face borrowing the clone's own vertices. A GMANRayPolygonMesh
 * clone holds copies of its faces, each pointing at the clone, and a face
 * cloned alone belongs to no mesh. A GMANBlobby or GMANSubdivisionMesh copy
 * keeps arrays of its own.
 */

#include <array>
#include <cstddef>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <typeinfo>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanattributes.h"
#include "gmanbody.h"
#include "gmancolor.h"
#include "gmandictionary.h"
#include "gmanerror.h"
#include "gmanface.h"
#include "gmanmatrix4.h"
#include "gmanobject.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanpolygonmesh.h"
#include "gmanpolygonmeshfactory.h"
#include "gmanprimitive.h"
#include "gmanprimitives.h"
#include "gmanrasterprimitivefactory.h"
#include "gmanray.h"
#include "gmanraycone.h"
#include "gmanraycylinder.h"
#include "gmanraydisk.h"
#include "gmanrayhyperboloid.h"
#include "gmanrayparaboloid.h"
#include "gmanraypolygon.h"
#include "gmanraypolygonmesh.h"
#include "gmanrayprimitive.h"
#include "gmanraysphere.h"
#include "gmanraytorus.h"
#include "gmansurface.h"
#include "gmantransform.h"
#include "gmanvector.h"
#include "gmanvertex.h"
#include "gmanworld.h"
#include "maketransform.h"
#include "ri.h"

namespace {

constexpr std::size_t kForeign = std::numeric_limits<std::size_t>::max();
constexpr int kFanSide = 9;
constexpr RtFloat kFanStep = 0.375;
constexpr RtFloat kFanReach = 1.5;
constexpr RtFloat kFanDepth = 4.0;

// Reach the borrowed links a clone must rewire, which GMANFace and
// GMANSurface keep protected.
struct ChainPeek : GMANFace {
  using GMANFace::parentSurf;
};

struct SurfacePeek : GMANSurface {
  using GMANSurface::parentBody;
};

GMANSurface const* surfaceOf(GMANFace const& face) { return face.*(&ChainPeek::parentSurf); }

GMANBody const* bodyOf(GMANSurface const& surface) { return surface.*(&SurfacePeek::parentBody); }

using Triple = std::array<RtFloat, 3>;

Triple triple(GMANPoint const& p) { return {p.getX(), p.getY(), p.getZ()}; }

Triple triple(GMANVector const& v) { return {v.getX(), v.getY(), v.getZ()}; }

Triple triple(GMANColor const& c) { return {c.getRed(), c.getGreen(), c.getBlue()}; }

Triple triple(GMANAlpha const& a) { return {a.getRed(), a.getGreen(), a.getBlue()}; }

struct RayAnswer {
  bool hit = false;
  RtFloat t = 0.0;
  Triple point{};
  Triple normal{};

  friend bool operator==(RayAnswer const&, RayAnswer const&) = default;
};

std::vector<RayAnswer> fanAnswers(GMANRayPrimitive const& primitive) {
  auto answers = std::vector<RayAnswer>();
  for (auto row = 0; row < kFanSide; ++row) {
    for (auto column = 0; column < kFanSide; ++column) {
      const auto x = -kFanReach + RtFloat(column) * kFanStep;
      const auto y = -kFanReach + RtFloat(row) * kFanStep;
      const auto ray = GMANRay(GMANPoint(0.0, 0.0, 0.0), GMANVector(x, y, kFanDepth));
      auto hit = GMANHit();
      auto answer = RayAnswer();
      answer.hit = primitive.intersect(ray, hit);
      if (answer.hit) {
        answer.t = hit.t;
        answer.point = triple(hit.point);
        answer.normal = triple(hit.normal);
      }
      answers.push_back(answer);
    }
  }
  return answers;
}

std::size_t hitCount(std::vector<RayAnswer> const& answers) {
  auto hits = std::size_t{0};
  for (auto const& answer : answers) {
    if (answer.hit) {
      ++hits;
    }
  }
  return hits;
}

bool sameType(GMANPrimitive const& a, GMANPrimitive const& b) { return typeid(a) == typeid(b); }

bool sameBox(GMANBBox const& a, GMANBBox const& b) {
  return triple(a.getMin()) == triple(b.getMin()) && triple(a.getMax()) == triple(b.getMax());
}

GMANTransform placement() {
  const auto matrix = GMANMatrix4(gman::rot<RtFloat>(25.0, 1.0, 0.0, 0.0) * gman::trans<RtFloat>(0.3, -0.2, 4.0));
  return makeTransform(matrix);
}

struct RayCase {
  std::string name;
  gman::Owned<GMANRayPrimitive> source;
};

std::vector<GMANPoint> trianglePoints(RtFloat z, RtFloat shift) {
  return {GMANPoint(-1.0 + shift, -1.0, z), GMANPoint(1.0 + shift, -1.0, z), GMANPoint(shift, 1.0, z + 0.5)};
}

gman::Owned<GMANRayPolygonMesh> twoFaceMesh() {
  auto faces = std::vector<gman::Owned<GMANRayPolygon>>();
  faces.push_back(gman::make<GMANRayPolygon>(trianglePoints(4.0, -0.5), GMANParameterList()));
  faces.push_back(gman::make<GMANRayPolygon>(trianglePoints(4.5, 0.5), GMANParameterList()));
  return gman::make<GMANRayPolygonMesh>(std::move(faces));
}

std::vector<RayCase> rayCases() {
  const auto none = GMANParameterList();
  const auto at = placement();
  RtPoint hyperboloidStart = {1.0, 0.0, -1.0};
  RtPoint hyperboloidEnd = {0.5, 0.5, 1.0};

  auto cases = std::vector<RayCase>();
  cases.push_back({"GMANRayCone", gman::make<GMANRayCone>(1.5, 1.0, 360.0, none, at)});
  cases.push_back({"GMANRayCylinder", gman::make<GMANRayCylinder>(1.0, -1.0, 1.0, 360.0, none, at)});
  cases.push_back({"GMANRayDisk", gman::make<GMANRayDisk>(0.5, 1.5, 360.0, none, at)});
  cases.push_back(
      {"GMANRayHyperboloid", gman::make<GMANRayHyperboloid>(hyperboloidStart, hyperboloidEnd, 360.0, none, at)});
  cases.push_back({"GMANRayParaboloid", gman::make<GMANRayParaboloid>(1.0, 0.0, 1.5, 360.0, none, at)});
  cases.push_back({"GMANRaySphere", gman::make<GMANRaySphere>(1.0, -1.0, 1.0, 360.0, none, at)});
  cases.push_back({"GMANRayTorus", gman::make<GMANRayTorus>(1.0, 0.3, 0.0, 360.0, 360.0, none, at)});
  cases.push_back({"GMANRayPolygon", gman::make<GMANRayPolygon>(trianglePoints(4.0, 0.0), none)});
  cases.push_back({"GMANRayPolygonMesh", twoFaceMesh()});
  return cases;
}

void checkRayCloneKeepsItsType(RayCase const& rayCase) {
  const auto clone = rayCase.source->clone();
  check(clone != nullptr, "C1: " + rayCase.name + " clones");
  if (clone == nullptr) {
    return;
  }
  check(sameType(*clone, *rayCase.source), "C1: " + rayCase.name + " clone keeps its type");
  check(sameBox(clone->getBBox(), rayCase.source->getBBox()), "C1: " + rayCase.name + " clone keeps its box");
}

void checkRayCloneOutlivesItsSource(RayCase rayCase) {
  const auto before = fanAnswers(*rayCase.source);
  check(before.size() >= 64, "C2: " + rayCase.name + " fan holds at least 64 rays");
  check(hitCount(before) > 0, "C2: " + rayCase.name + " fan crosses the primitive");
  const auto clone = rayCase.source->clone();
  rayCase.source.reset();
  auto const* const ray = dynamic_cast<GMANRayPrimitive const*>(clone.get());
  check(ray != nullptr, "C2: " + rayCase.name + " clone is a ray primitive");
  if (ray == nullptr) {
    return;
  }
  check(fanAnswers(*ray) == before, "C2: " + rayCase.name + " clone answers every ray its source answered");
}

void checkFaceCloneBelongsToNoMesh() {
  auto mesh = twoFaceMesh();
  auto const& face = mesh->getFace(0);
  check(face.getMesh() == mesh.get(), "C3: a mesh's face names its mesh");
  const auto clone = face.clone();
  auto const* const copy = dynamic_cast<GMANRayPolygon const*>(clone.get());
  check(copy != nullptr, "C1: a mesh's face clones to a GMANRayPolygon");
  if (copy == nullptr) {
    return;
  }
  check(sameType(*clone, face), "C1: a mesh's face clone keeps its type");
  check(sameBox(clone->getBBox(), face.getBBox()), "C1: a mesh's face clone keeps its box");
  check(copy->getMesh() == nullptr, "C3: a mesh's face cloned alone answers getMesh() with null");
  check(face.getMesh() == mesh.get(), "C3: cloning a face leaves its source in its mesh");

  const auto before = fanAnswers(face);
  check(hitCount(before) > 0, "C2: a mesh's face fan crosses the face");
  const auto survivor = face.clone();
  mesh.reset();
  auto const* const alone = dynamic_cast<GMANRayPrimitive const*>(survivor.get());
  check(alone != nullptr && fanAnswers(*alone) == before, "C2: a mesh's face clone answers as its source did");
}

void checkMeshCloneOwnsItsFaces() {
  auto source = twoFaceMesh();
  const auto sourceFaceCount = source->getFaceCount();
  const auto clone = source->clone();
  auto const* const copy = dynamic_cast<GMANRayPolygonMesh const*>(clone.get());
  check(copy != nullptr, "C3: a mesh clones to a GMANRayPolygonMesh");
  if (copy == nullptr) {
    return;
  }
  check(copy->getFaceCount() == sourceFaceCount, "C3: a mesh clone holds as many faces as its source");
  for (auto i = std::size_t{0}; i < copy->getFaceCount() && i < sourceFaceCount; ++i) {
    check(&copy->getFace(i) != &source->getFace(i), "C3: a mesh clone shares no face with its source");
    check(copy->getFace(i).getMesh() == copy, "C3: each face of a mesh clone names the clone");
    check(source->getFace(i).getMesh() == source.get(), "C3: each face of the source still names the source");
  }
}

struct VertexRecord {
  Triple location;
  Triple normal;
  Triple color;
  Triple alpha;

  friend bool operator==(VertexRecord const&, VertexRecord const&) = default;
};

struct FaceRecord {
  std::array<std::size_t, GMAN_NFACE_VERTS> corners;
  Triple normal;
  Triple color;
  RtInt sides;
  std::string orientation;

  friend bool operator==(FaceRecord const&, FaceRecord const&) = default;
};

struct ObjectRecord {
  std::vector<VertexRecord> vertices;
  std::vector<Triple> reflectances;
  std::vector<Triple> emittances;
  std::vector<std::size_t> shape;
  std::vector<FaceRecord> faces;

  friend bool operator==(ObjectRecord const&, ObjectRecord const&) = default;
};

ObjectRecord record(GMANObject const& object) {
  auto result = ObjectRecord();
  auto position = std::map<GMANVertex const*, std::size_t>();
  for (auto const& vertex : object.vertices()) {
    position.emplace(&vertex, result.vertices.size());
    result.vertices.push_back({triple(vertex.getLocation()), triple(vertex.getNormal()), triple(vertex.getColor()),
                               triple(vertex.getAlpha())});
  }
  for (auto const& body : object.bodies()) {
    result.reflectances.push_back(triple(body.getReflectance()));
    result.emittances.push_back(triple(body.getEmittance()));
    result.shape.push_back(body.surfaces().size());
    for (auto const& surface : body.surfaces()) {
      result.shape.push_back(surface.faces().size());
      for (auto const& face : surface.faces()) {
        auto entry = FaceRecord();
        for (auto i = 0; i < GMAN_NFACE_VERTS; ++i) {
          const auto found = position.find(face.getVertex(i));
          entry.corners[i] = found == position.end() ? kForeign : found->second;
        }
        entry.normal = triple(face.getNormal());
        entry.color = triple(face.getColor());
        entry.sides = face.getSides();
        entry.orientation = face.getOrientation();
        result.faces.push_back(entry);
      }
    }
  }
  return result;
}

struct NodeAddresses {
  std::set<void const*> vertices;
  std::set<void const*> bodies;
  std::set<void const*> surfaces;
  std::set<void const*> faces;
};

NodeAddresses addresses(GMANObject const& object) {
  auto result = NodeAddresses();
  for (auto const& vertex : object.vertices()) {
    result.vertices.insert(&vertex);
  }
  for (auto const& body : object.bodies()) {
    result.bodies.insert(&body);
    for (auto const& surface : body.surfaces()) {
      result.surfaces.insert(&surface);
      for (auto const& face : surface.faces()) {
        result.faces.insert(&face);
      }
    }
  }
  return result;
}

bool disjoint(std::set<void const*> const& a, std::set<void const*> const& b) {
  for (auto const* const node : a) {
    if (b.contains(node)) {
      return false;
    }
  }
  return true;
}

void checkObjectSharesNoNodes(GMANObject const& source, GMANObject const& clone, std::string const& label) {
  const auto sourceNodes = addresses(source);
  const auto cloneNodes = addresses(clone);
  check(disjoint(sourceNodes.vertices, cloneNodes.vertices), "C3: " + label + " clone shares no vertex");
  check(disjoint(sourceNodes.bodies, cloneNodes.bodies), "C3: " + label + " clone shares no body");
  check(disjoint(sourceNodes.surfaces, cloneNodes.surfaces), "C3: " + label + " clone shares no surface");
  check(disjoint(sourceNodes.faces, cloneNodes.faces), "C3: " + label + " clone shares no face");

  auto cornersOwned = true;
  auto parentsOwned = true;
  for (auto const& body : clone.bodies()) {
    for (auto const& surface : body.surfaces()) {
      parentsOwned = parentsOwned && bodyOf(surface) == &body;
      for (auto const& face : surface.faces()) {
        parentsOwned = parentsOwned && surfaceOf(face) == &surface;
        for (auto i = 0; i < GMAN_NFACE_VERTS; ++i) {
          cornersOwned = cornersOwned && cloneNodes.vertices.contains(face.getVertex(i));
        }
      }
    }
  }
  check(cornersOwned, "C3: every face corner of " + label + " clone is one of the clone's vertices");
  check(parentsOwned, "C3: every face and surface of " + label + " clone names its own owner");
}

void checkObjectClone(GMANObject const& source, gman::Owned<GMANObject> owner, std::string const& label) {
  const auto before = record(source);
  const auto sourceBox = source.getBBox();
  const auto neighbour = gman::make<GMANObject>();
  owner->setNext(neighbour.get());
  const auto clone = source.clone();
  auto* const copy = dynamic_cast<GMANObject*>(clone.get());
  check(copy != nullptr, "C1: " + label + " clones to a GMANObject");
  if (copy == nullptr) {
    return;
  }
  check(owner->getNext() == neighbour.get(), "C3: " + label + " source links to its next instance");
  check(copy->getNext() == nullptr, "C3: " + label + " clone's instance link is null");
  check(sameType(*clone, source), "C1: " + label + " clone keeps its type");
  check(sameBox(clone->getBBox(), sourceBox), "C1: " + label + " clone keeps its box");
  check(!before.faces.empty(), "C2: " + label + " holds faces");
  checkObjectSharesNoNodes(source, *copy, label);
  owner.reset();
  check(record(*copy) == before, "C2: " + label + " clone holds what its source held, after the source died");
}

gman::Owned<GMANObject> rasterObject(gman::Owned<GMANPrimitive> primitive) {
  auto* const object = dynamic_cast<GMANObject*>(primitive.get());
  if (object == nullptr) {
    return nullptr;
  }
  primitive.release();
  return gman::Owned<GMANObject>(object);
}

gman::Owned<GMANObject> factoryPolygonObject() {
  auto p = std::vector<RtFloat>{-1, -1, 0, 1, -1, 0, 1, 1, 0, -1, 1, 0};
  auto dictionary = GMANDictionary();
  RtToken tokens[1] = {RI_P};
  RtPointer parms[1] = {p.data()};
  const auto mesh = gman::polygonMesh(4, dictionary, 1, tokens, parms, nullptr);
  if (!mesh.has_value()) {
    return nullptr;
  }
  auto factory = GMANRasterPrimitiveFactory();
  auto options = GMANOptions();
  auto attributes = GMANAttributes();
  return rasterObject(factory.getRSPolygonMesh(*mesh, options, attributes, placement()));
}

gman::Owned<GMANObject> factorySphereObject() {
  auto factory = GMANRasterPrimitiveFactory();
  auto options = GMANOptions();
  auto attributes = GMANAttributes();
  return rasterObject(
      factory.getRSSphere(1.0, -1.0, 1.0, 360.0, GMANParameterList(), options, attributes, placement()));
}

GMANColor rgb(RtFloat red, RtFloat green, RtFloat blue) { return GMANColor(red, green, blue); }

gman::Owned<GMANObject> handBuiltObject() {
  auto object = gman::make<GMANObject>();
  auto vertex = std::array<GMANVertex*, 6>{};
  for (auto i = 0; i < 6; ++i) {
    const auto step = RtFloat(i);
    vertex[i] = object->addVertex(gman::make<GMANVertex>());
    vertex[i]->setLocation(GMANPoint(step, step * step * RtFloat{0.5}, -step));
    vertex[i]->setNormal(GMANVector(RtFloat{0.0}, RtFloat{0.0}, RtFloat{1.0} + step * RtFloat{0.25}));
    vertex[i]->setColor(rgb(step * RtFloat{0.1}, 0.2, 0.3));
    vertex[i]->setAlpha(GMANAlpha(RtFloat{0.5} + step * RtFloat{0.05}));
  }

  auto* const first = object->addBody(gman::make<GMANBody>(rgb(0.1, 0.2, 0.3), rgb(0.4, 0.5, 0.6)));
  auto* const firstSurface = first->addSurface(gman::make<GMANSurface>(first));
  GMANVertex* forward[GMAN_NFACE_VERTS] = {vertex[0], vertex[1], vertex[2], vertex[3]};
  auto* const forwardFace = firstSurface->addFace(gman::make<GMANFace>(forward, firstSurface));
  forwardFace->setColor(rgb(0.9, 0.8, 0.7));
  forwardFace->setSides(1);
  forwardFace->setOrientation(RI_INSIDE);
  forwardFace->calcNormal();
  forwardFace->calcArea();

  auto* const secondSurface = first->addSurface(gman::make<GMANSurface>(first));
  GMANVertex* shifted[GMAN_NFACE_VERTS] = {vertex[2], vertex[3], vertex[4], vertex[5]};
  auto* const shiftedFace = secondSurface->addFace(gman::make<GMANFace>(shifted, secondSurface));
  shiftedFace->setColor(rgb(0.3, 0.6, 0.9));
  shiftedFace->calcNormal();
  shiftedFace->calcArea();

  auto* const second = object->addBody(gman::make<GMANBody>(rgb(0.7, 0.6, 0.5), rgb(0.3, 0.2, 0.1)));
  auto* const thirdSurface = second->addSurface(gman::make<GMANSurface>(second));
  GMANVertex* reversed[GMAN_NFACE_VERTS] = {vertex[5], vertex[4], vertex[3], vertex[2]};
  auto* const reversedFace = thirdSurface->addFace(gman::make<GMANFace>(reversed, thirdSurface));
  reversedFace->setColor(rgb(0.2, 0.4, 0.6));
  reversedFace->setSides(2);
  reversedFace->setOrientation(RI_OUTSIDE);
  reversedFace->calcNormal();
  reversedFace->calcArea();
  return object;
}

void checkObjectClones() {
  auto polygon = factoryPolygonObject();
  check(polygon != nullptr, "C1: the raster factory builds a GMANObject from a polygon mesh");
  if (polygon != nullptr) {
    auto const& object = *polygon;
    checkObjectClone(object, std::move(polygon), "the raster polygon mesh");
  }
  auto sphere = factorySphereObject();
  check(sphere != nullptr, "C1: the raster factory builds a GMANObject from a sphere");
  if (sphere != nullptr) {
    auto const& object = *sphere;
    checkObjectClone(object, std::move(sphere), "the raster sphere");
  }
  auto built = handBuiltObject();
  auto const& object = *built;
  checkObjectClone(object, std::move(built), "the hand-built object");
}

class AlphaPrimitive : public GMANPrimitive {
public:
  gman::Owned<GMANPrimitive> clone() const override { return gman::make<AlphaPrimitive>(*this); }
};

class BetaPrimitive : public GMANPrimitive {
public:
  gman::Owned<GMANPrimitive> clone() const override { return gman::make<BetaPrimitive>(*this); }
};

class GammaPrimitive : public GMANPrimitive {
public:
  gman::Owned<GMANPrimitive> clone() const override { return gman::make<GammaPrimitive>(*this); }
};

std::vector<GMANPrimitive const*> entries(GMANWorld const& world) {
  auto walked = std::vector<GMANPrimitive const*>();
  for (auto const& primitive : world) {
    walked.push_back(&primitive);
  }
  return walked;
}

bool sameTypes(std::vector<GMANPrimitive const*> const& a, std::vector<GMANPrimitive const*> const& b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (auto i = std::size_t{0}; i < a.size(); ++i) {
    if (!sameType(*a[i], *b[i])) {
      return false;
    }
  }
  return true;
}

bool shareAnEntry(std::vector<GMANPrimitive const*> const& a, std::vector<GMANPrimitive const*> const& b) {
  for (auto const* const entry : a) {
    for (auto const* const other : b) {
      if (entry == other) {
        return true;
      }
    }
  }
  return false;
}

void checkWorldClone(bool frozen) {
  const auto label = std::string(frozen ? "a frozen" : "an open") + " world";
  auto source = GMANWorld();
  source.add(gman::make<AlphaPrimitive>());
  source.add(gman::make<BetaPrimitive>());
  source.add(gman::make<GammaPrimitive>());
  const auto sourceEntries = entries(source);
  if (frozen) {
    source.freeze();
  }

  auto copy = source.clone();
  const auto copyEntries = entries(copy);
  check(copyEntries.size() == sourceEntries.size(), "C5: " + label + " clones into as many entries");
  check(sameTypes(copyEntries, sourceEntries), "C5: " + label + " clones into the same types in the same order");
  check(!shareAnEntry(copyEntries, sourceEntries), "C5: " + label + " clones into entries of their own");
  check(!copy.frozen(), "C5: the clone of " + label + " is open");
  check(source.frozen() == frozen, "C5: cloning leaves " + label + " as frozen as it was");
  check(entries(source) == sourceEntries, "C5: cloning leaves the entries of " + label + " as they were");

  auto accepted = true;
  try {
    copy.add(gman::make<AlphaPrimitive>());
  } catch (GMANError const&) {
    accepted = false;
  }
  check(accepted && entries(copy).size() == sourceEntries.size() + 1, "C5: the clone of " + label + " accepts add");

  source = GMANWorld();
  check(entries(copy).size() == sourceEntries.size() + 1 && sameType(*entries(copy)[1], BetaPrimitive()),
        "C5: the clone of " + label + " holds its entries after the source died");
}

void checkEmptyWorldClone() {
  const auto source = GMANWorld();
  auto copy = source.clone();
  check(entries(copy).empty() && !copy.frozen(), "C5: an empty world clones to an empty open world");
  copy.add(gman::make<AlphaPrimitive>());
  check(entries(copy).size() == 1, "C5: the clone of an empty world accepts add");
}

class TestBlobby : public GMANBlobby {
public:
  using GMANBlobby::GMANBlobby;

  RtInt leafCount() const { return nleaf; }
  RtInt codeCount() const { return ncode; }
  RtInt floatCount() const { return nfloat; }
  RtInt stringCount() const { return nstrings; }
  std::vector<RtInt> const& codes() const { return code; }
  std::vector<RtFloat> const& floatValues() const { return floats; }
  std::vector<std::string> const& stringValues() const { return strings; }
};

class TestSubdivisionMesh : public GMANSubdivisionMesh {
public:
  using GMANSubdivisionMesh::GMANSubdivisionMesh;

  RtToken schemeName() const { return scheme; }
  RtInt faceCount() const { return nfaces; }
  RtInt tagCount() const { return ntags; }
  std::vector<RtInt> const& faceSizes() const { return nvertices; }
  std::vector<RtInt> const& faceVertices() const { return vertices; }
  std::vector<GMANSubdivisionTag> const& tagList() const { return tags; }
};

void checkBlobbyHolds(TestBlobby const& blobby, std::string const& label) {
  const auto expectedCode = std::vector<RtInt>{1001, 0, 1001, 1, 1002, 2, 0, 1};
  const auto expectedFloats = std::vector<RtFloat>{RtFloat{0.5}, RtFloat{2.5}, RtFloat{-1.25}};
  const auto expectedStrings = std::vector<std::string>{"first", "second"};
  check(blobby.leafCount() == 3, label + ": leaf count");
  check(blobby.codeCount() == 8, label + ": code count");
  check(blobby.codes() == expectedCode, label + ": codes");
  check(blobby.floatCount() == 3, label + ": float count");
  check(blobby.floatValues() == expectedFloats, label + ": floats");
  check(blobby.stringCount() == 2, label + ": string count");
  check(blobby.stringValues() == expectedStrings, label + ": strings");
}

void checkMeshHolds(TestSubdivisionMesh const& mesh, std::string const& label) {
  const auto expectedSizes = std::vector<RtInt>{4, 3};
  const auto expectedVertices = std::vector<RtInt>{0, 1, 2, 3, 3, 2, 4};
  check(std::string(mesh.schemeName()) == "catmull-clark", label + ": scheme");
  check(mesh.faceCount() == 2, label + ": face count");
  check(mesh.faceSizes() == expectedSizes, label + ": face sizes");
  check(mesh.faceVertices() == expectedVertices, label + ": vertices");
  check(mesh.tagCount() == 2, label + ": tag count");
  check(mesh.tagList().size() == 2, label + ": tags held");
  if (mesh.tagList().size() != 2) {
    return;
  }
  const auto expectedCreaseInts = std::vector<RtInt>{2};
  const auto expectedCreaseFloats = std::vector<RtFloat>{RtFloat{3.5}};
  const auto expectedHoleFloats = std::vector<RtFloat>{RtFloat{1.5}, RtFloat{2.5}};
  auto const& crease = mesh.tagList()[0];
  auto const& hole = mesh.tagList()[1];
  check(std::string(crease.name()) == "crease", label + ": tag 0 name");
  check(crease.intArgs() == expectedCreaseInts, label + ": tag 0 int args");
  check(crease.floatArgs() == expectedCreaseFloats, label + ": tag 0 float args");
  check(std::string(hole.name()) == "hole", label + ": tag 1 name");
  check(hole.intArgs().empty(), label + ": tag 1 int args");
  check(hole.floatArgs() == expectedHoleFloats, label + ": tag 1 float args");
}

void checkCopiedArraysAreOwned() {
  const auto none = GMANParameterList();

  RtInt code[] = {1001, 0, 1001, 1, 1002, 2, 0, 1};
  RtFloat floatValues[] = {RtFloat{0.5}, RtFloat{2.5}, RtFloat{-1.25}};
  char first[] = "first";
  char second[] = "second";
  RtString strings[] = {first, second};
  auto blobbySource = gman::make<TestBlobby>(3, 8, code, 3, floatValues, 2, strings, none);
  auto blobbyCopy = gman::make<TestBlobby>(*blobbySource);
  check(blobbyCopy->codes().data() != blobbySource->codes().data(), "C4: a blobby copy's code array is its own");
  check(blobbyCopy->floatValues().data() != blobbySource->floatValues().data(),
        "C4: a blobby copy's float array is its own");
  check(blobbyCopy->stringValues().data() != blobbySource->stringValues().data(),
        "C4: a blobby copy's string array is its own");
  blobbySource.reset();
  checkBlobbyHolds(*blobbyCopy, "C4: a blobby copy outlives its source");

  RtInt nverts[] = {4, 3};
  RtInt verts[] = {0, 1, 2, 3, 3, 2, 4};
  RtToken tags[] = {"crease", "hole"};
  RtInt numargs[] = {1, 1, 0, 2};
  RtInt intArgs[] = {2};
  RtFloat floatArgs[] = {RtFloat{3.5}, RtFloat{1.5}, RtFloat{2.5}};
  auto meshSource =
      gman::make<TestSubdivisionMesh>("catmull-clark", 2, nverts, verts, 2, tags, numargs, intArgs, floatArgs, none);
  auto meshCopy = gman::make<TestSubdivisionMesh>(*meshSource);
  check(meshCopy->faceSizes().data() != meshSource->faceSizes().data(), "C4: a mesh copy's face-size array is its own");
  check(meshCopy->faceVertices().data() != meshSource->faceVertices().data(),
        "C4: a mesh copy's vertex array is its own");
  check(meshCopy->tagList().data() != meshSource->tagList().data(), "C4: a mesh copy's tag array is its own");
  meshSource.reset();
  checkMeshHolds(*meshCopy, "C4: a mesh copy outlives its source");
}

} // namespace

int main() {
  for (auto& rayCase : rayCases()) {
    checkRayCloneKeepsItsType(rayCase);
    checkRayCloneOutlivesItsSource(std::move(rayCase));
  }
  checkFaceCloneBelongsToNoMesh();
  checkMeshCloneOwnsItsFaces();
  checkObjectClones();
  checkWorldClone(false);
  checkWorldClone(true);
  checkEmptyWorldClone();
  checkCopiedArraysAreOwned();
  return checkSummary("clone holds");
}
