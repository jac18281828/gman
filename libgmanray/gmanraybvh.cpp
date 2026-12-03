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

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

#include "gmanbbox.h"
#include "gmanlog.h"
#include "gmanmath.h"
#include "gmanpoint.h"
#include "gmanray.h"
#include "gmanraybbox.h"
#include "gmanraybvh.h"
#include "gmanraypolygonmesh.h"
#include "gmanrayprimitive.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "ri.h"

namespace {

constexpr std::size_t kBinCount = 16;

constexpr RtFloat kMinDirectionLength = (RtFloat)0.5;

bool traceable(GMANRay const& ray) {
  auto const& origin = ray.getOrigin();
  auto const& direction = ray.getDirection();
  RtFloat const components[6] = {origin.getX(),    origin.getY(),    origin.getZ(),
                                 direction.getX(), direction.getY(), direction.getZ()};
  for (const auto component : components) {
    if (!std::isfinite(component)) {
      return false;
    }
  }
  const auto lengthSquared =
      direction.getX() * direction.getX() + direction.getY() * direction.getY() + direction.getZ() * direction.getZ();
  if (!(lengthSquared >= kMinDirectionLength * kMinDirectionLength)) {
    return false;
  }
  return ray.getTMin() <= ray.getTMax();
}

RtFloat axisValue(GMANPoint const& p, int axis) { return axis == 0 ? p.getX() : axis == 1 ? p.getY() : p.getZ(); }

std::size_t binOf(RtFloat centroid, RtFloat low, RtFloat extent) {
  const auto scaled = (centroid - low) / extent * (RtFloat)kBinCount;
  return (std::size_t)GMANMin(GMANMax(scaled, (RtFloat)0.0), (RtFloat)(kBinCount - 1));
}

struct Bin {
  std::size_t count = 0;
  GMANBBox bounds;

  void add(GMANBBox const& box) { merge({1, box}); }

  void merge(Bin const& other) {
    if (other.count == 0) {
      return;
    }
    bounds = count == 0 ? other.bounds : bounds.unionWith(other.bounds);
    count += other.count;
  }

  RtFloat weightedArea() const { return count == 0 ? (RtFloat)0.0 : bounds.surfaceArea() * (RtFloat)count; }
};

} // namespace

std::size_t GMANRayBVH::childCapacity(std::size_t depth) {
  const auto levelsBelowChild = kMaxTreeDepth - depth - 1;
  if (levelsBelowChild + 2 >= std::numeric_limits<std::size_t>::digits) {
    return std::numeric_limits<std::size_t>::max();
  }
  return kLeafSize << levelsBelowChild;
}

void GMANRayBVH::Node::setBounds(GMANBBox const& bounds) {
  bbox = bounds;
  const auto min = bounds.getMin();
  const auto max = bounds.getMax();
  lo = {min.getX(), min.getY(), min.getZ()};
  hi = {max.getX(), max.getY(), max.getZ()};
}

GMANRayBVH::PreparedRay::PreparedRay(GMANRay const& ray)
    : origin{ray.getOrigin().getX(), ray.getOrigin().getY(), ray.getOrigin().getZ()}, inverseDirection{}, parallel{},
      tMin(ray.getTMin()), tMax(ray.getTMax()) {
  auto const& rayDirection = ray.getDirection();
  RtFloat const direction[3] = {rayDirection.getX(), rayDirection.getY(), rayDirection.getZ()};
  for (auto axis = std::size_t{0}; axis < 3; ++axis) {
    const auto inverse = (RtFloat)1.0 / direction[axis];
    parallel[axis] = !std::isfinite(inverse);
    if (!parallel[axis]) {
      inverseDirection[axis] = inverse;
    }
  }
}

bool GMANRayBVH::PreparedRay::overlaps(Node const& node, RtFloat limit, RtFloat& entryOut) const {
  auto entry = tMin;
  auto exit = limit;
  for (auto axis = std::size_t{0}; axis < 3; ++axis) {
    if (parallel[axis]) {
      if (origin[axis] < node.lo[axis] || origin[axis] > node.hi[axis]) {
        entryOut = entry;
        return false;
      }
      continue;
    }
    auto t0 = (node.lo[axis] - origin[axis]) * inverseDirection[axis];
    auto t1 = (node.hi[axis] - origin[axis]) * inverseDirection[axis];
    if (t0 > t1)
      std::swap(t0, t1);
    entry = GMANMax(entry, t0);
    exit = GMANMin(exit, t1);
  }
  entryOut = entry;
  return entry <= exit;
}

RtFloat GMANRayBVH::Search::limit(PreparedRay const& ray) const { return found ? GMANMin(ray.tMax, hit.t) : ray.tMax; }

bool GMANRayBVH::Search::entersBox(PreparedRay const& ray, Node const& node, RtFloat& entry) const {
  if (boxTests) {
    ++*boxTests;
  }
  return ray.overlaps(node, limit(ray), entry);
}

void GMANRayBVH::build(GMANWorld const& world) {
  primitives.clear();
  nodes.clear();
  rootIndex = -1;
  deepestLeaf = 0;

  auto index = std::size_t{0};
  auto nanBoxCount = std::size_t{0};
  // Builds one Entry from a ray primitive and appends it, unless its box
  // carries a NaN bound, keeping the insertion order build()'s own
  // tie-break in testLeaf relies on. A lambda local to build() rather than
  // a free function: Entry is private, and a member function's own scope is
  // what gives this the access it needs.
  auto addEntry = [this, &index, &nanBoxCount](GMANRayPrimitive const* primitive) {
    auto entry = Entry();
    entry.primitive = primitive;
    entry.bbox = primitive->getBBox();
    if (entry.bbox.hasNaN()) {
      ++nanBoxCount;
      return;
    }
    entry.centroid = entry.bbox.centroid();
    entry.insertionIndex = index++;
    primitives.push_back(entry);
  };

  for (auto const& primitive : world.ofType<GMANRayPrimitive>()) {
    // A mesh contributes each of its own faces as its own entry in place
    // of itself: a house-sized mesh then culls per face, at no cost to the
    // exported interface, which still sees one primitive per request.
    auto const* mesh = dynamic_cast<GMANRayPolygonMesh const*>(&primitive);
    if (mesh) {
      for (auto i = std::size_t{0}; i < mesh->getFaceCount(); ++i) {
        addEntry(&mesh->getFace(i));
      }
      continue;
    }

    addEntry(&primitive);
  }

  if (nanBoxCount > 0) {
    warning("GMANRayBVH::build: {} primitive(s) with a NaN bounding box left out of the tree.", nanBoxCount);
  }

  if (primitives.empty()) {
    return;
  }
  rootIndex = buildRange(0, primitives.size(), 0);
}

GMANBBox GMANRayBVH::rangeBounds(std::size_t start, std::size_t count) const {
  auto boxMin = primitives[start].bbox.getMin();
  auto boxMax = primitives[start].bbox.getMax();
  for (std::size_t i = start + 1; i < start + count; ++i) {
    boxMin = gman::pointMin(boxMin, primitives[i].bbox.getMin());
    boxMax = gman::pointMax(boxMax, primitives[i].bbox.getMax());
  }
  return GMANBBox(boxMin, boxMax);
}

GMANBBox GMANRayBVH::centroidBounds(std::size_t start, std::size_t count) const {
  auto centroidMin = primitives[start].centroid;
  auto centroidMax = centroidMin;
  for (std::size_t i = start + 1; i < start + count; ++i) {
    centroidMin = gman::pointMin(centroidMin, primitives[i].centroid);
    centroidMax = gman::pointMax(centroidMax, primitives[i].centroid);
  }
  return GMANBBox(centroidMin, centroidMax);
}

int GMANRayBVH::splitAxis(std::size_t start, std::size_t count) const {
  const auto centroids = centroidBounds(start, count);
  const auto centroidMin = centroids.getMin();
  const auto centroidMax = centroids.getMax();
  RtFloat const extent[3] = {centroidMax.getX() - centroidMin.getX(), centroidMax.getY() - centroidMin.getY(),
                             centroidMax.getZ() - centroidMin.getZ()};
  auto axis = 0;
  if (extent[1] > extent[axis])
    axis = 1;
  if (extent[2] > extent[axis])
    axis = 2;
  return axis;
}

std::size_t GMANRayBVH::splitAtMedian(std::size_t start, std::size_t count) {
  const auto axis = splitAxis(start, count);
  const auto mid = start + count / 2;
  std::nth_element(
      primitives.begin() + (long)start, primitives.begin() + (long)mid, primitives.begin() + (long)(start + count),
      [axis](Entry const& a, Entry const& b) { return axisValue(a.centroid, axis) < axisValue(b.centroid, axis); });
  return mid;
}

GMANRayBVH::SplitPlane GMANRayBVH::cheapestPlane(int axis, GMANBBox const& centroids, std::size_t start,
                                                 std::size_t count, std::size_t capacity) const {
  const auto low = axisValue(centroids.getMin(), axis);
  const auto extent = axisValue(centroids.getMax(), axis) - low;
  auto best = SplitPlane();
  if (!(extent > (RtFloat)0.0) || !std::isfinite(extent)) {
    return best;
  }
  auto bins = std::array<Bin, kBinCount>();
  for (std::size_t i = start; i < start + count; ++i) {
    bins[binOf(axisValue(primitives[i].centroid, axis), low, extent)].add(primitives[i].bbox);
  }

  // upperCost[plane] prices the bins above plane, the one between bin
  // plane and bin plane + 1.
  std::array<RtFloat, kBinCount - 1> upperCost;
  auto upper = Bin();
  for (std::size_t plane = kBinCount - 1; plane-- > 0;) {
    upper.merge(bins[plane + 1]);
    upperCost[plane] = upper.weightedArea();
  }

  auto lower = Bin();
  for (auto plane = std::size_t{0}; plane + 1 < kBinCount; ++plane) {
    lower.merge(bins[plane]);
    const auto upperCount = count - lower.count;
    if (lower.count == 0 || upperCount == 0 || GMANMax(lower.count, upperCount) > capacity) {
      continue;
    }
    const auto cost = lower.weightedArea() + upperCost[plane];
    if (std::isfinite(cost) && cost < best.cost) {
      best = {cost, axis, plane, low, extent};
    }
  }
  return best;
}

bool GMANRayBVH::splitBySurfaceArea(std::size_t start, std::size_t count, std::size_t depth, std::size_t& mid) {
  const auto centroids = centroidBounds(start, count);
  const auto capacity = childCapacity(depth);
  auto best = SplitPlane();
  for (auto axis = int{0}; axis < 3; ++axis) {
    const auto candidate = cheapestPlane(axis, centroids, start, count, capacity);
    if (candidate.cost < best.cost) {
      best = candidate;
    }
  }
  if (best.axis < 0) {
    return false;
  }

  auto const middle = std::partition(
      primitives.begin() + (long)start, primitives.begin() + (long)(start + count), [&](Entry const& entry) {
        return binOf(axisValue(entry.centroid, best.axis), best.low, best.extent) <= best.bin;
      });
  mid = (std::size_t)(middle - primitives.begin());
  return true;
}

int GMANRayBVH::buildRange(std::size_t start, std::size_t count, std::size_t depth) {
  auto node = Node();
  node.setBounds(rangeBounds(start, count));

  if (count <= kLeafSize) {
    node.leaf = true;
    node.primStart = start;
    node.primCount = count;
    deepestLeaf = std::max(deepestLeaf, depth);
    nodes.push_back(node);
    return (int)nodes.size() - 1;
  }

  auto mid = std::size_t{0};
  if (!splitBySurfaceArea(start, count, depth, mid)) {
    mid = splitAtMedian(start, count);
  }

  const auto left = buildRange(start, mid - start, depth + 1);
  const auto right = buildRange(mid, start + count - mid, depth + 1);

  node.leaf = false;
  node.left = left;
  node.right = right;
  nodes.push_back(node);
  return (int)nodes.size() - 1;
}

void GMANRayBVH::testLeaf(Node const& node, GMANRay const& ray, Search& search) const {
  for (std::size_t i = node.primStart; i < node.primStart + node.primCount; ++i) {
    auto const& e = primitives[i];
    auto candidate = GMANHit();
    if (search.primitiveTests) {
      ++*search.primitiveTests;
    }
    if (!e.primitive->intersect(ray, candidate)) {
      continue;
    }
    const auto better = !search.found || candidate.t < search.hit.t ||
                        (candidate.t == search.hit.t && e.insertionIndex < search.bestInsertionIndex);
    if (better) {
      search.hit = candidate;
      search.hitPrimitive = e.primitive;
      search.bestInsertionIndex = e.insertionIndex;
      search.found = true;
    }
  }
}

void GMANRayBVH::pushChildren(Node const& node, PreparedRay const& ray, Search const& search,
                              std::array<StackEntry, kMaxStackCapacity>& stack, std::size_t& stackSize) const {
  RtFloat leftEntry = 0.0, rightEntry = 0.0;
  const auto leftHit = search.entersBox(ray, nodes[(std::size_t)node.left], leftEntry);
  const auto rightHit = search.entersBox(ray, nodes[(std::size_t)node.right], rightEntry);

  // The nearer child -- by actual box-entry distance, not tree
  // structure -- goes on top of the (LIFO) stack, so it pops, and so is
  // visited, first.
  if (leftHit && rightHit) {
    if (leftEntry <= rightEntry) {
      stack[stackSize++] = {node.right, rightEntry};
      stack[stackSize++] = {node.left, leftEntry};
    } else {
      stack[stackSize++] = {node.left, leftEntry};
      stack[stackSize++] = {node.right, rightEntry};
    }
  } else if (leftHit) {
    stack[stackSize++] = {node.left, leftEntry};
  } else if (rightHit) {
    stack[stackSize++] = {node.right, rightEntry};
  }
}

bool GMANRayBVH::nearestHit(GMANRay const& ray, GMANHit& hit, GMANRayPrimitive const*& hitPrimitive,
                            std::size_t* primitiveTests) const {
  return nearestHit(ray, hit, hitPrimitive, primitiveTests, nullptr);
}

bool GMANRayBVH::nearestHit(GMANRay const& ray, GMANHit& hit, GMANRayPrimitive const*& hitPrimitive,
                            std::size_t* primitiveTests, std::size_t* boxTests) const {
  if (rootIndex < 0 || !traceable(ray)) {
    return false;
  }

  const auto prepared = PreparedRay(ray);
  auto search = Search();
  search.primitiveTests = primitiveTests;
  search.boxTests = boxTests;

  auto rootEntry = RtFloat{0.0};
  if (!search.entersBox(prepared, nodes[(std::size_t)rootIndex], rootEntry)) {
    return false;
  }

  // A local, fixed-capacity stack: nearestHit's whole traversal state
  // lives here, so two calls against the same tree run independently --
  // re-entrant, with no shared mutable state of its own, and no heap
  // allocation. kMaxStackCapacity's own comment proves no tree build()
  // makes ever needs more room than this holds.
  auto stack = std::array<StackEntry, kMaxStackCapacity>();
  auto stackSize = std::size_t{0};
  stack[stackSize++] = {rootIndex, rootEntry};

  while (stackSize > 0) {
    const auto pending = stack[--stackSize];
    if (pending.entry > search.limit(prepared)) {
      continue;
    }

    auto const& node = nodes[(std::size_t)pending.node];
    if (node.leaf) {
      testLeaf(node, ray, search);
    } else {
      pushChildren(node, prepared, search, stack, stackSize);
    }
  }

  if (search.found) {
    hit = search.hit;
    hitPrimitive = search.hitPrimitive;
  }
  return search.found;
}
