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

#pragma once

#include <array>
#include <cstddef>
#include <limits>
#include <vector>

#include "gman/rayexport.h"
#include "gmanbbox.h"
#include "gmanpoint.h"
#include "gmanray.h"
#include "gmanrayprimitive.h"
#include "gmanreal.h"
#include "gmanworld.h"

namespace gman {

// A box built from RtFloat corner transforms can, by a few ULP, fall just
// inside a hit a double-precision intersector computes (the torus solves
// its quartic in double). The BVH pads each primitive's box outward by an
// epsilon scaled to the box's own largest coordinate magnitude -- with an
// absolute floor for a box near the origin -- so this rounding gap excludes
// no real hit, while the primitive keeps its exact bounds.
// gmanrayoccluder.cpp's kSelfShadowOffsetCeiling/kSelfShadowOffsetFloor
// are the precedent for this shape.
constexpr Real kBBoxPadScale = (Real)3.0e-5;
constexpr Real kBBoxPadFloor = (Real)1.0e-9;

} // namespace gman

/*
 * A bounding volume hierarchy over every GMANRayPrimitive a world
 * holds, so nearestHit finds the nearest ray-primitive hit by pruning
 * subtrees a ray's own interval clears, rather than testing every
 * primitive in turn. build() discards any tree a prior call built and
 * walks the world once, splitting each range of primitives by binned
 * surface-area heuristic over their own bboxes: 16 bins over the range's
 * centroid extent on each axis, the cheapest split by box area times
 * primitive count winning, the lower axis then the lower bin on a tie. A
 * range with no centroid extent, no split of finite cost, or no split whose
 * children both fit within the levels left, splits at the object median
 * instead, and no tree grows deeper than the traversal stack holds.
 * nearestHit then traverses the tree it built, touching only that tree and
 * a local stack -- const, re-entrant, no shared mutable state of its own,
 * the same contract GMANRayPrimitive::intersect and
 * GMANRayOccluder::transmission keep, which is what lets a caller invoke
 * any of the three from concurrent gman::parallelFor workers.
 * GMANRAY_EXPORT, along with GMANRayOccluder: the path tracer's own API.
 */
class GMANRAY_EXPORT GMANRayBVH {
public:
  // Discards any tree a prior call built, then walks world once, keeping
  // each GMANRayPrimitive by its own insertion order for nearestHit's
  // tie-break -- except a polygon mesh primitive, which contributes each of
  // its own faces as its own entry instead of the mesh itself, so a mesh
  // culls per face. A primitive that is not a GMANRayPrimitive is skipped;
  // GMANRayPrimitiveFactory's factories guarantee every primitive this
  // renderer's world holds is already one, the polygon mesh type included.
  // The tree holds pointers into world and stays valid while world does. The
  // build is serial and draws no random number: the same primitives in the
  // same order give the same tree.
  void build(GMANWorld const& world);

  // Finds the nearest hit within ray's own [tmin, tmax]. On a hit,
  // writes it through hit/hitPrimitive and returns true; on a miss,
  // leaves both untouched and returns false. An untraceable ray misses:
  // one with a non-finite origin or direction component, a direction
  // shorter than half a unit, a NaN tmin or tmax, or tmin above tmax. On an
  // exact t tie between two candidates, the earlier-inserted primitive wins,
  // regardless of traversal order. primitiveTests, when non-null, is
  // incremented once per primitive-level intersect() call this traversal
  // makes (hit or miss) -- an out-parameter rather than a member, so two
  // calls stay re-entrant.
  bool nearestHit(GMANRay const& ray, GMANHit& hit, GMANRayPrimitive const*& hitPrimitive,
                  std::size_t* primitiveTests = nullptr) const;

  // The same search, also incrementing boxTests, when non-null, once per
  // node-box test the traversal makes, the root's included.
  bool nearestHit(GMANRay const& ray, GMANHit& hit, GMANRayPrimitive const*& hitPrimitive, std::size_t* primitiveTests,
                  std::size_t* boxTests) const;

  // The depth of the deepest leaf, the root at 0; an empty tree reports 0.
  // Always below the bit width of std::size_t.
  std::size_t treeDepth() const { return deepestLeaf; }

private:
  // One primitive, its own camera-space bbox padded by kBBoxPadScale and
  // kBBoxPadFloor and that box's centroid cached at build() time, and the
  // order it was added in.
  struct Entry {
    GMANRayPrimitive const* primitive = nullptr;
    GMANBBox bbox = GMANBBox::unbounded();
    GMANPoint centroid;
    std::size_t insertionIndex = 0;
  };

  // A leaf (leaf true) holds [primStart, primStart + primCount) of
  // primitives, tested directly against intersect() with no further box
  // test; an internal node (leaf false) holds two child indices into
  // nodes. bbox is always the union of what the node holds.
  struct Node {
    GMANBBox bbox = GMANBBox::unbounded();
    std::array<gman::Real, 3> lo = {};
    std::array<gman::Real, 3> hi = {};
    bool leaf = false;
    int left = -1;
    int right = -1;
    std::size_t primStart = 0;
    std::size_t primCount = 0;

    void setBounds(GMANBBox const& bounds);
  };

  struct PreparedRay {
    std::array<gman::Real, 3> origin;
    std::array<gman::Real, 3> inverseDirection;
    std::array<bool, 3> parallel;
    gman::Real tMin;
    gman::Real tMax;

    explicit PreparedRay(GMANRay const& ray);

    // The ray's slab test against node's box, clamped to [tMin, limit]:
    // entry narrows to the box's own intersection with that interval, and
    // the box overlaps it exactly when entry <= exit. A parallel axis, one
    // whose direction component has no finite reciprocal (zero of either
    // sign, or a denormal under about 2.9e-39), takes no reciprocal (an
    // infinite one would fold an origin exactly on that axis's near face
    // into 0 * infinity) and instead tests the origin's fixed coordinate
    // against [lo, hi] directly: outside it, the box is missed regardless of
    // the other axes; inside it, the axis imposes no constraint.
    bool overlaps(Node const& node, gman::Real limit, gman::Real& entry) const;
  };

  struct StackEntry {
    int node = -1;
    gman::Real entry = 0.0;
  };

  // nearestHit's own running state, threaded through testLeaf and
  // pushChildren rather than held on the class: a local to each call, so
  // two calls against the same tree each have their own.
  struct Search {
    bool found = false;
    GMANHit hit;
    GMANRayPrimitive const* hitPrimitive = nullptr;
    std::size_t bestInsertionIndex = 0;
    std::size_t* primitiveTests = nullptr;
    std::size_t* boxTests = nullptr;

    gman::Real limit(PreparedRay const& ray) const;
    bool entersBox(PreparedRay const& ray, Node const& node, gman::Real& entry) const;
  };

  // Every leaf holds at most this many primitives -- pinned, not left to
  // construction's discretion, so a visited leaf's own intersect() count
  // is exact rather than approximate.
  static constexpr std::size_t kLeafSize = 4;

  // No leaf lies deeper than this: buildRange lets a split take a child
  // only when the child holds few enough primitives for a median split to
  // finish within the levels left (see childCapacity), so a depth-d node
  // holds at most kLeafSize << (kMaxTreeDepth - d) primitives, and
  // the root, with at most what a std::size_t holds, fits.
  static constexpr std::size_t kMaxTreeDepth = std::numeric_limits<std::size_t>::digits - 1;

  // nearestHit's own local traversal stack holds at most this many
  // entries. A node at depth d is popped with at most one pending sibling
  // per level above it, d in all, and pushes two children, so the stack
  // peaks at d + 2 entries. An internal node lies above a leaf, so d is
  // at most kMaxTreeDepth - 1 = digits - 2, and the stack needs at most
  // digits entries; the capacity of digits + 1 leaves one to spare.
  static constexpr std::size_t kMaxStackCapacity = std::numeric_limits<std::size_t>::digits + 1;

  std::vector<Entry> primitives;
  std::vector<Node> nodes;
  int rootIndex = -1;
  std::size_t deepestLeaf = 0;

  // Builds the subtree over primitives[start, start + count), reordering
  // that range in place around the split splitBySurfaceArea or, failing
  // that, splitAtMedian picks, and returns its node's index in nodes. depth
  // is the subtree root's depth below the tree's root.
  int buildRange(std::size_t start, std::size_t count, std::size_t depth);

  // The most primitives a child of a node at depth may hold and still
  // finish, split at medians, within kMaxTreeDepth levels.
  static std::size_t childCapacity(std::size_t depth);

  // One candidate binned split: the plane after bin, on axis, over the
  // centroid extent [low, low + extent]. An axis of -1 and an infinite cost
  // mean no candidate.
  struct SplitPlane {
    gman::Real cost = std::numeric_limits<gman::Real>::infinity();
    int axis = -1;
    std::size_t bin = 0;
    gman::Real low = 0.0;
    gman::Real extent = 0.0;
  };

  // Partitions primitives[start, start + count) around the cheapest binned
  // surface-area split whose children both fit childCapacity(depth), and
  // writes the first index of the upper half to mid. Returns false, leaving
  // mid alone, when no axis has centroid extent, no split has finite cost, or
  // no split leaves both children within childCapacity(depth).
  bool splitBySurfaceArea(std::size_t start, std::size_t count, std::size_t depth, std::size_t& mid);

  // The cheapest plane on axis, the lowest on a tie, whose children both
  // hold at most capacity primitives; no candidate when the centroids have
  // no finite extent along axis or no plane has finite cost.
  SplitPlane cheapestPlane(int axis, GMANBBox const& centroids, std::size_t start, std::size_t count,
                           std::size_t capacity) const;

  // Partitions primitives[start, start + count) at the object median along
  // splitAxis and returns the first index of the upper half.
  std::size_t splitAtMedian(std::size_t start, std::size_t count);

  // The box spanning primitives[start, start + count)'s own centroids.
  GMANBBox centroidBounds(std::size_t start, std::size_t count) const;

  // The union of primitives[start, start + count)'s own boxes.
  GMANBBox rangeBounds(std::size_t start, std::size_t count) const;

  // The axis along which primitives[start, start + count)'s own
  // centroids have the greatest extent -- splitAtMedian's split axis.
  int splitAxis(std::size_t start, std::size_t count) const;

  // Tests every primitive node (a leaf) holds against ray, updating
  // search with the nearest (ties keeping the earlier-inserted
  // primitive) and counting each intersect() call.
  void testLeaf(Node const& node, GMANRay const& ray, Search& search) const;

  // Tests node's two children against ray (clamped to search's own best
  // hit so far) and pushes whichever overlap onto stack (stack[0,
  // stackSize) already held, stackSize entries) with their box-entry
  // distances, farther-entry child first so the nearer one -- by actual
  // box-entry distance, not tree structure -- pops, and so is visited,
  // first. Writes past stackSize with no bounds check: kMaxStackCapacity's
  // own comment proves every write here lands inside the array.
  void pushChildren(Node const& node, PreparedRay const& ray, Search const& search,
                    std::array<StackEntry, kMaxStackCapacity>& stack, std::size_t& stackSize) const;
};
