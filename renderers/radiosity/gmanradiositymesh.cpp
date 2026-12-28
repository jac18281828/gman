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
#include <map>
#include <numeric>
#include <optional>
#include <utility>
#include <vector>

#include "gmaninvertiblematrix.h"
#include "gmanmatrix4.h"
#include "gmanpoint.h"
#include "gmanprimitive.h"
#include "gmanprimitives.h"
#include "gmanradiositygrouping.h"
#include "gmanradiositymesh.h"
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
#include "gmanreal.h"
#include "gmanvector.h"
#include "gmanworld.h"

namespace {

// No element occupies this polygon cell: clipping found it entirely
// outside.
constexpr std::size_t kNoElement = static_cast<std::size_t>(-1);

// A clipped cell's own net area at or under this is a sliver too small to
// divide safely for a centroid, or a hole's own subtraction erasing the
// cell outright; either way it gets no element, the same fate a cell
// entirely outside the outer loop meets.
constexpr double kMinPolygonCellArea = 1e-12;

// A ceiling on how many nu/nv relaxation rounds chooseParametricResolution
// takes, sized well above the worst case its own seven quadrics need.
// A full sphere -- the deepest coupling among them, since only its u (not
// its v) resolution depends on the other axis's own row sampling -- settles
// in 3: one round resolves v correctly (u independent of it) while u still
// sits at its pole-degenerate first guess, the next corrects u against that
// settled v, the third confirms nothing moved. Kept a fixed constant rather
// than tied to kMaxDivisions, so it stays a round count, not another factor
// of N, and the whole search stays within O(N^2 log N).
constexpr std::size_t kMaxResolutionRounds = 6;

// Two nodes of one primitive are the same node within this fraction of
// its GMANBBox::magnitude: wide enough for a closed quadric's u = 0
// and u = 1 seam and a pole's row, which differ only by float rounding,
// and far below any element edge.
constexpr double kSameNodeScale = 1e-6;

// The sweep window's slack over the tolerance, relative to the nodes'
// extent: double rounding in two projections, far below any tolerance.
constexpr double kSweepSlack = 1e-12;

// A quadric's density central difference reaches this fraction of its
// cell to either side, balancing truncation, which grows with the step,
// against float getLocation's rounding, which shrinks with it: both stay
// under 1e-4 relative across a cell spanning 0.4 rad or less.
constexpr double kDensityStep = 0.05;

// A face joins a group whose first face has a unit normal with a dot product above this with its own.
// It is clear of the cosine of 45 degrees, the angle between the facets of an eight-sided tube.
constexpr gman::Real kGroupAgreement{0.75};

// The weight a hit's own group takes beside its trilinear one: above 0 where the eight cells miss that
// group, and above a perpendicular group's, whose dot product rounds to about 1e-8 in place of 0.
constexpr gman::Real kOwnGroupWeight{1e-3};

// A group's points lie at the inner corners of a lattice this many steps across its box each way,
// which holds the centres of a 4 x 4 and of a 2 x 2 subgrid.
constexpr std::size_t kLatticeSteps = 8;
constexpr std::size_t kInnerCorners = kLatticeSteps - 1;

// A group's box is turned by the world's x axis, or by its y axis where the cosine between x and the
// group's normal is above this.
constexpr gman::Real kAlongNormal{0.9};

// A face's point is drawn this share of the way to the face's middle, so that one on an edge lies on
// that face to a ray's test as long as the shift stays above the rounding of the coordinates.
constexpr gman::Real kOffEdge{1e-2};

using Point2 = std::array<double, 2>;

gman::Real length(GMANVector const& v) { return (gman::Real)std::sqrt(v.dot(v)); }

gman::Real pointDistance(GMANPoint const& a, GMANPoint const& b) { return length(GMANVector(a, b)); }

// The floor of each coordinate of a position in cells.
std::array<gman::Real, 3> cellBelow(GMANPoint const& position) {
  return {std::floor(position.getX()), std::floor(position.getY()), std::floor(position.getZ())};
}

// The (nu + 1) x (nv + 1) camera-space node positions of a parametric
// primitive's own getLocation, through objectToCamera, row-major in v
// (index j * (nu + 1) + i).
struct ParametricGrid {
  std::size_t nu = 1;
  std::size_t nv = 1;
  std::vector<GMANPoint> positions;
};

ParametricGrid buildParametricGrid(GMANParametric const& parametric, GMANMatrix4 const& objectToCamera, std::size_t nu,
                                   std::size_t nv) {
  auto grid = ParametricGrid();
  grid.nu = nu;
  grid.nv = nv;
  grid.positions.resize((nu + 1) * (nv + 1));
  for (auto j = std::size_t{0}; j <= nv; ++j) {
    const auto v = (double)j / (double)nv;
    for (auto i = std::size_t{0}; i <= nu; ++i) {
      const auto u = (double)i / (double)nu;
      grid.positions[j * (nu + 1) + i] = gman::transformPoint(objectToCamera, parametric.getLocation(u, v));
    }
  }
  return grid;
}

// An endpoint-to-endpoint distance alone reads as ~0 both for a true pole
// (getLocation constant across the whole edge) and for a periodic seam
// sampled too coarsely to see its own real extent (u = 0 meeting u = 1 at
// nu == 1 on a full sweep, camera space still visiting every point in
// between). Folding in the edge's own midpoint tells them apart without
// deciding which case this is: a pole's midpoint sits at that same ~0
// distance too, so it still measures as settled, while a wraparound's
// midpoint is far from both ends, so twice its own half-edge distance
// measures the real extent the naive endpoint distance missed.
gman::Real effectiveEdgeLength(GMANPoint const& p0, GMANPoint const& p1, GMANPoint const& mid) {
  const auto halfA = pointDistance(p0, mid);
  const auto halfB = pointDistance(mid, p1);
  return std::max(pointDistance(p0, p1), std::max(halfA, halfB) * (gman::Real)2.0);
}

void maxGridEdgeLengths(GMANParametric const& parametric, GMANMatrix4 const& objectToCamera, ParametricGrid const& grid,
                        gman::Real& maxU, gman::Real& maxV) {
  const auto nu = grid.nu;
  const auto nv = grid.nv;
  auto at = [&](std::size_t i, std::size_t j) -> GMANPoint const& { return grid.positions[j * (nu + 1) + i]; };

  maxU = 0;
  for (auto j = std::size_t{0}; j <= nv; ++j) {
    const auto v = (double)j / (double)nv;
    for (auto i = std::size_t{0}; i < nu; ++i) {
      const auto uMid = ((double)i + 0.5) / (double)nu;
      const auto mid = gman::transformPoint(objectToCamera, parametric.getLocation(uMid, v));
      maxU = std::max(maxU, effectiveEdgeLength(at(i, j), at(i + 1, j), mid));
    }
  }

  maxV = 0;
  for (auto i = std::size_t{0}; i <= nu; ++i) {
    const auto u = (double)i / (double)nu;
    for (auto j = std::size_t{0}; j < nv; ++j) {
      const auto vMid = ((double)j + 0.5) / (double)nv;
      const auto mid = gman::transformPoint(objectToCamera, parametric.getLocation(u, vMid));
      maxV = std::max(maxV, effectiveEdgeLength(at(i, j), at(i, j + 1), mid));
    }
  }
}

// A primitive's own true edge length only shrinks, or holds, as its axis's
// division count grows -- a chord tightens toward its arc as it shortens.
// resolveAxisCount leans on that to find the smallest count in [1, cap]
// whose own measure is at or under threshold: double the guess
// until measure holds or the cap is hit, then bisect the last doubling
// step down to the exact smallest count that holds. O(log count) calls to
// measure, against one per unit step.
template <class Measure> std::size_t resolveAxisCount(std::size_t cap, gman::Real threshold, Measure measure) {
  auto hi = std::size_t{1};
  auto hiHolds = measure(hi) <= threshold;
  while (!hiHolds && hi < cap) {
    hi = hi > cap / 2 ? cap : hi * 2;
    hiHolds = measure(hi) <= threshold;
  }
  if (!hiHolds) {
    return cap;
  }
  auto lo = hi / 2;
  while (hi - lo > 1) {
    const auto mid = lo + (hi - lo) / 2;
    if (measure(mid) <= threshold) {
      hi = mid;
    } else {
      lo = mid;
    }
  }
  return hi;
}

// The smallest (nu, nv), capped at GMANRadiosityMesh::kMaxDivisions each,
// whose own real grid keeps every edge at or under maxEdgeLength. Growing
// nv only ever reveals a larger true maxU, and symmetrically for nu against
// maxV, so resolving nu then nv, each against the other's latest count, is a
// monotone relaxation that climbs to its fixed point in a handful of rounds
// rather than one step per unit.
ParametricGrid chooseParametricResolution(GMANParametric const& parametric, GMANMatrix4 const& objectToCamera,
                                          gman::Real maxEdgeLength) {
  const auto cap = GMANRadiosityMesh::kMaxDivisions;
  auto nu = std::size_t{1};
  auto nv = std::size_t{1};

  for (auto round = std::size_t{0}; round < kMaxResolutionRounds; ++round) {
    const auto prevNu = nu;
    const auto prevNv = nv;

    nu = resolveAxisCount(cap, maxEdgeLength, [&](std::size_t candidate) {
      const auto grid = buildParametricGrid(parametric, objectToCamera, candidate, nv);
      auto maxU = gman::Real{0};
      auto maxV = gman::Real{0};
      maxGridEdgeLengths(parametric, objectToCamera, grid, maxU, maxV);
      return maxU;
    });

    nv = resolveAxisCount(cap, maxEdgeLength, [&](std::size_t candidate) {
      const auto grid = buildParametricGrid(parametric, objectToCamera, nu, candidate);
      auto maxU = gman::Real{0};
      auto maxV = gman::Real{0};
      maxGridEdgeLengths(parametric, objectToCamera, grid, maxU, maxV);
      return maxV;
    });

    if (nu == prevNu && nv == prevNv) {
      break;
    }
  }

  return buildParametricGrid(parametric, objectToCamera, nu, nv);
}

// Appends grid's own (nu + 1) x (nv + 1) node positions to nodes, each
// node's normal from getNormal through objectToCamera's inverse transpose.
void appendParametricNodes(GMANParametric const& parametric, gman::InvertibleMatrix const& objectToCamera,
                           ParametricGrid const& grid, std::vector<GMANRadiosityNode>& nodes) {
  const auto nu = grid.nu;
  const auto nv = grid.nv;
  for (auto j = std::size_t{0}; j <= nv; ++j) {
    const auto v = (double)j / (double)nv;
    for (auto i = std::size_t{0}; i <= nu; ++i) {
      const auto u = (double)i / (double)nu;
      const auto objNormal = parametric.getNormal(u, v);
      auto normal = gman::transformNormal(objectToCamera, objNormal);
      normal = gman::normalized(normal).value_or(normal);

      auto node = GMANRadiosityNode();
      node.position = grid.positions[j * (nu + 1) + i];
      node.normal = normal;
      node.inside = true;
      nodes.push_back(node);
    }
  }
}

// Tries one quadric class's own getObjectToCamera, false for anything else.
template <class Quadric>
bool tryQuadricObjectToCamera(GMANPrimitive const* primitive, std::optional<gman::InvertibleMatrix>& placement) {
  auto const* p = dynamic_cast<Quadric const*>(primitive);
  if (!p) {
    return false;
  }
  placement = p->getObjectToCamera();
  return true;
}

// Fetches the shutter-open placement from whichever of the seven quadric
// classes primitive actually is, tried once per type. Returns false for
// anything else, including a GMANRayPolygon, which has no such matrix.
// placement is empty for a quadric whose placement will not invert.
bool getQuadricObjectToCamera(GMANPrimitive const* primitive, std::optional<gman::InvertibleMatrix>& placement) {
  return tryQuadricObjectToCamera<GMANRaySphere>(primitive, placement) ||
         tryQuadricObjectToCamera<GMANRayCylinder>(primitive, placement) ||
         tryQuadricObjectToCamera<GMANRayCone>(primitive, placement) ||
         tryQuadricObjectToCamera<GMANRayDisk>(primitive, placement) ||
         tryQuadricObjectToCamera<GMANRayParaboloid>(primitive, placement) ||
         tryQuadricObjectToCamera<GMANRayHyperboloid>(primitive, placement) ||
         tryQuadricObjectToCamera<GMANRayTorus>(primitive, placement);
}

// The first edge long enough to define a direction -- isDegenerate()
// having already ruled out a polygon with none -- normalized.
GMANVector firstEdgeDirection(std::vector<GMANPoint> const& loop) {
  constexpr gman::Real kMinEdgeLength = (gman::Real)1e-9;
  const auto n = loop.size();
  for (auto i = std::size_t{0}; i < n; ++i) {
    const auto edge = GMANVector(loop[i], loop[(i + 1) % n]);
    const auto len = length(edge);
    if (len > kMinEdgeLength) {
      return edge / len;
    }
  }
  return GMANVector(1, 0, 0);
}

// A polygon's own orthonormal in-plane basis: e0 along its first
// non-degenerate edge, e1 completing a right-handed frame with its plane
// normal, both anchored at its first vertex.
struct PolygonBasis {
  GMANPoint origin;
  GMANVector e0;
  GMANVector e1;
};

PolygonBasis computePolygonBasis(std::vector<GMANPoint> const& loop, GMANVector const& normal) {
  auto basis = PolygonBasis();
  basis.origin = loop[0];
  basis.e0 = firstEdgeDirection(loop);
  basis.e1 = normal.cross(basis.e0);
  basis.e1 = gman::normalized(basis.e1).value_or(basis.e1);
  return basis;
}

// A polygon's own vertices in basis's (s, t) coordinates, and their
// bounding extent -- double precision throughout, so a polygon's own tight
// area tolerance below measures geometry, not accumulated float rounding
// across many cells.
struct PolygonExtent {
  std::vector<Point2> loopST;
  double sMin = 0, sMax = 0, tMin = 0, tMax = 0;
};

PolygonExtent projectPolygonExtent(std::vector<GMANPoint> const& loop, PolygonBasis const& basis) {
  auto extent = PolygonExtent();
  extent.loopST.resize(loop.size());
  for (auto i = std::size_t{0}; i < loop.size(); ++i) {
    const auto rel = GMANVector(basis.origin, loop[i]);
    const auto s = (double)rel.dot(basis.e0);
    const auto t = (double)rel.dot(basis.e1);
    extent.loopST[i] = {s, t};
    if (i == 0) {
      extent.sMin = extent.sMax = s;
      extent.tMin = extent.tMax = t;
    } else {
      extent.sMin = std::min(extent.sMin, s);
      extent.sMax = std::max(extent.sMax, s);
      extent.tMin = std::min(extent.tMin, t);
      extent.tMax = std::max(extent.tMax, t);
    }
  }
  return extent;
}

// A hole loop's own vertices in basis's (s, t) coordinates -- the same
// projection projectPolygonExtent applies to the outer loop, without the
// extent: a hole is assumed inside the outer loop's own bounds, so it
// contributes no grid sizing of its own.
std::vector<Point2> projectLoopST(std::vector<GMANPoint> const& loop, PolygonBasis const& basis) {
  auto loopST = std::vector<Point2>(loop.size());
  for (auto i = std::size_t{0}; i < loop.size(); ++i) {
    const auto rel = GMANVector(basis.origin, loop[i]);
    loopST[i] = {(double)rel.dot(basis.e0), (double)rel.dot(basis.e1)};
  }
  return loopST;
}

// A polygon's own grid resolution and step, once its extent is known: the
// smallest counts, capped, that keep a cell's own edge at or under
// maxEdgeLength.
struct PolygonGrid {
  std::size_t nu = 1;
  std::size_t nv = 1;
  double duStep = 0;
  double dvStep = 0;
};

std::size_t resolutionFromExtent(gman::Real extent, gman::Real maxEdgeLength) {
  if (extent <= (gman::Real)0) {
    return 1;
  }
  const auto raw = std::ceil((double)(extent / maxEdgeLength));
  if (!(raw >= 1.0)) {
    return 1;
  }
  if (raw >= (double)GMANRadiosityMesh::kMaxDivisions) {
    return GMANRadiosityMesh::kMaxDivisions;
  }
  return (std::size_t)raw;
}

std::size_t cellOf(double position, std::size_t cells) {
  if (!(position > 0.0)) {
    return 0;
  }
  if (position >= (double)cells) {
    return cells - 1;
  }
  return (std::size_t)position;
}

// Even-odd containment of (s, t) in loopST's own ring, in the polygon's
// in-plane basis.
bool insidePolygonST(std::vector<Point2> const& loopST, double s, double t) {
  auto inside = false;
  const auto n = loopST.size();
  for (std::size_t i = 0, j = n - 1; i < n; j = i++) {
    const auto si = loopST[i][0];
    const auto ti = loopST[i][1];
    const auto sj = loopST[j][0];
    const auto tj = loopST[j][1];
    if ((ti > t) != (tj > t)) {
      const auto sCross = si + (sj - si) * (t - ti) / (tj - ti);
      if (s < sCross) {
        inside = !inside;
      }
    }
  }
  return inside;
}

Point2 clipIntersection(Point2 const& a, Point2 const& b, int axis, double bound) {
  const auto da = a[axis] - bound;
  const auto db = b[axis] - bound;
  const auto t = da / (da - db);
  return {a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t};
}

// Sutherland-Hodgman against one half-plane (axis >= bound, or axis <=
// bound when keepAbove is false). Only the clip window need be convex --
// each grid cell here -- for this to give the correct signed area and
// centroid; the subject polygon (an outer loop or a hole) can be concave.
std::vector<Point2> clipHalfPlane(std::vector<Point2> const& poly, int axis, double bound, bool keepAbove) {
  auto out = std::vector<Point2>();
  const auto n = poly.size();
  if (n == 0) {
    return out;
  }
  for (auto i = std::size_t{0}; i < n; ++i) {
    auto const& curr = poly[i];
    auto const& prev = poly[(i + n - 1) % n];
    const auto currIn = keepAbove ? curr[axis] >= bound : curr[axis] <= bound;
    const auto prevIn = keepAbove ? prev[axis] >= bound : prev[axis] <= bound;
    if (currIn != prevIn) {
      out.push_back(clipIntersection(prev, curr, axis, bound));
    }
    if (currIn) {
      out.push_back(curr);
    }
  }
  return out;
}

std::vector<Point2> clipCellAgainstPolygon(std::vector<Point2> const& loopST, double sLo, double sHi, double tLo,
                                           double tHi) {
  auto result = loopST;
  result = clipHalfPlane(result, 0, sLo, true);
  result = clipHalfPlane(result, 0, sHi, false);
  result = clipHalfPlane(result, 1, tLo, true);
  result = clipHalfPlane(result, 1, tHi, false);
  return result;
}

// The shoelace signed area and raw (undivided) first moments of a
// (possibly clockwise) simple 2D polygon: momentX/momentY are 6 * area *
// centroid, sign and all, so a caller can subtract one loop's moment from
// another's before ever dividing by an area that might itself be near
// zero.
void polygon2DAreaAndMoments(std::vector<Point2> const& poly, double& signedArea, double& momentX, double& momentY) {
  signedArea = 0;
  momentX = 0;
  momentY = 0;
  const auto n = poly.size();
  for (auto i = std::size_t{0}; i < n; ++i) {
    auto const& a = poly[i];
    auto const& b = poly[(i + 1) % n];
    const auto cross = a[0] * b[1] - b[0] * a[1];
    signedArea += cross;
    momentX += (a[0] + b[0]) * cross;
    momentY += (a[1] + b[1]) * cross;
  }
  signedArea *= 0.5;
}

// One loop's own contribution to a cell's net area and moment: loopST
// clipped against the cell, then reduced to a magnitude-only area and a
// moment carrying the same sign convention as area * centroid regardless
// of loopST's own winding, so an outer loop's and a hole's own
// contributions add and subtract correctly no matter how each was wound.
struct ClippedMoments {
  double area = 0;
  double momentX = 0;
  double momentY = 0;
};

ClippedMoments clipCellMoments(std::vector<Point2> const& loopST, double sLo, double sHi, double tLo, double tHi) {
  const auto clipped = clipCellAgainstPolygon(loopST, sLo, sHi, tLo, tHi);
  auto signedArea = double{0};
  auto sumX = double{0};
  auto sumY = double{0};
  polygon2DAreaAndMoments(clipped, signedArea, sumX, sumY);
  const auto sign = signedArea < 0.0 ? -1.0 : 1.0;
  return {std::fabs(signedArea), sign * sumX, sign * sumY};
}

PolygonGrid choosePolygonGrid(PolygonExtent const& extent, gman::Real maxEdgeLength) {
  auto grid = PolygonGrid();
  const auto extentU = std::max(extent.sMax - extent.sMin, 0.0);
  const auto extentV = std::max(extent.tMax - extent.tMin, 0.0);
  grid.nu = resolutionFromExtent((gman::Real)extentU, maxEdgeLength);
  grid.nv = resolutionFromExtent((gman::Real)extentV, maxEdgeLength);
  grid.duStep = extentU / (double)grid.nu;
  grid.dvStep = extentV / (double)grid.nv;
  return grid;
}

// A polygon's basis and loops, and the grid that cuts its extent into cells no longer than a given
// length.
struct PolygonLayout {
  PolygonBasis basis;
  PolygonExtent extent;
  PolygonGrid grid;
  std::vector<std::vector<Point2>> holesST;
};

PolygonLayout layOut(GMANRayPolygon const& polygon, gman::Real maxEdgeLength) {
  auto layout = PolygonLayout();
  layout.basis = computePolygonBasis(polygon.getOuterLoop(), polygon.getPlaneNormal());
  layout.extent = projectPolygonExtent(polygon.getOuterLoop(), layout.basis);
  layout.grid = choosePolygonGrid(layout.extent, maxEdgeLength);
  for (auto const& hole : polygon.getHoles()) {
    layout.holesST.push_back(projectLoopST(hole, layout.basis));
  }
  return layout;
}

// Appends a polygon's own (nu + 1) x (nv + 1) grid nodes -- every one of
// them, inside the polygon or not, flagged accordingly, so a clipped
// cell's own four corners are always there to interpolate between. A node
// is inside only within the outer loop and outside every hole.
void appendPolygonNodes(PolygonBasis const& basis, PolygonExtent const& extent, PolygonGrid const& grid,
                        std::vector<std::vector<Point2>> const& holesST, GMANVector const& normal,
                        std::vector<GMANRadiosityNode>& nodes) {
  for (auto j = std::size_t{0}; j <= grid.nv; ++j) {
    const auto t = extent.tMin + grid.dvStep * (double)j;
    for (auto i = std::size_t{0}; i <= grid.nu; ++i) {
      const auto s = extent.sMin + grid.duStep * (double)i;
      auto inside = insidePolygonST(extent.loopST, s, t);
      for (auto const& holeST : holesST) {
        if (inside && insidePolygonST(holeST, s, t)) {
          inside = false;
        }
      }

      auto node = GMANRadiosityNode();
      node.position = basis.origin + basis.e0 * (gman::Real)s + basis.e1 * (gman::Real)t;
      node.normal = normal;
      node.inside = inside;
      nodes.push_back(node);
    }
  }
}

// Clips each grid cell against the outer loop and against every hole, and
// appends an element for every cell whose net area (outer minus holes)
// clears kMinPolygonCellArea -- its own net area and centroid, so the
// kept elements sum to the outer loop's own area minus its holes', up to
// rounding. A cell the outer loop's own clip finds outside, or a hole's
// own subtraction erases, is dropped; cellToElement stays kNoElement
// there.
void appendPolygonElements(PolygonBasis const& basis, PolygonExtent const& extent, PolygonGrid const& grid,
                           std::vector<std::vector<Point2>> const& holesST, GMANVector const& normal,
                           std::size_t nodeOffset, std::vector<GMANRadiosityElement>& elements,
                           std::vector<std::size_t>& cellToElement) {
  for (auto j = std::size_t{0}; j < grid.nv; ++j) {
    const auto tLo = extent.tMin + grid.dvStep * (double)j;
    const auto tHi = tLo + grid.dvStep;
    for (auto i = std::size_t{0}; i < grid.nu; ++i) {
      const auto sLo = extent.sMin + grid.duStep * (double)i;
      const auto sHi = sLo + grid.duStep;

      auto net = clipCellMoments(extent.loopST, sLo, sHi, tLo, tHi);
      for (auto const& holeST : holesST) {
        const auto hole = clipCellMoments(holeST, sLo, sHi, tLo, tHi);
        net.area -= hole.area;
        net.momentX -= hole.momentX;
        net.momentY -= hole.momentY;
      }
      if (net.area <= kMinPolygonCellArea) {
        continue; // outside the outer loop, or a hole erased the cell
      }

      const auto cx = net.momentX / (6.0 * net.area);
      const auto cy = net.momentY / (6.0 * net.area);

      const auto corners = std::array<std::size_t, 4>{
          nodeOffset + j * (grid.nu + 1) + i,
          nodeOffset + j * (grid.nu + 1) + i + 1,
          nodeOffset + (j + 1) * (grid.nu + 1) + i + 1,
          nodeOffset + (j + 1) * (grid.nu + 1) + i,
      };

      auto element = GMANRadiosityElement();
      element.area = (gman::Real)net.area;
      element.normal = normal;
      element.centre = basis.origin + basis.e0 * (gman::Real)cx + basis.e1 * (gman::Real)cy;
      element.corners = corners;

      const auto cell = j * grid.nu + i;
      cellToElement[cell] = elements.size();
      elements.push_back(element);
    }
  }
}

// The mean of loop's corners.
GMANPoint meanCorner(std::vector<GMANPoint> const& loop) {
  auto sum = GMANPoint();
  for (auto const& corner : loop) {
    sum = sum + corner;
  }
  return sum * (gman::Real{1} / static_cast<gman::Real>(loop.size()));
}

// A face's area, the length of its summed fan triangles, so that a concave face's cancel.
gman::Real faceArea(std::vector<GMANPoint> const& loop) {
  auto sum = GMANVector();
  for (auto k = std::size_t{2}; k < loop.size(); ++k) {
    sum = sum + GMANVector(loop[0], loop[k - 1]).cross(GMANVector(loop[0], loop[k]));
  }
  return length(sum) * gman::Real{0.5};
}

// A face with no hole, of some area, that dices to a single cell.
bool isSmallFace(GMANRayPolygon const& face, gman::Real maxEdgeLength) {
  if (face.isDegenerate() || !face.getHoles().empty()) {
    return false;
  }
  const auto grid = layOut(face, maxEdgeLength).grid;
  return grid.nu == 1 && grid.nv == 1 && faceArea(face.getOuterLoop()) > 0;
}

// A basis of the plane through origin across a unit normal, turned with the grid of cells: e1 runs
// along the cut that a wall of the grid makes in the plane.
PolygonBasis gridBasis(GMANPoint const& origin, GMANVector const& normal, GMANMatrix4 const& toWorld) {
  // The transpose takes a world axis to the normal of its walls in camera space.
  const auto toCamera = GMANMatrix4(toWorld.transposed());
  const auto x = gman::transformDirection(toCamera, GMANVector(1, 0, 0));
  const auto y = gman::transformDirection(toCamera, GMANVector(0, 1, 0));
  const auto wall = std::fabs(x.dot(normal)) > kAlongNormal * length(x) ? y : x;
  const auto cut = normal.cross(wall);
  const auto e1 = gman::normalized(cut).value_or(cut);
  return {origin, e1.cross(normal), e1};
}

// The surface point of face where the line from point along a unit vector meets the face's plane.
GMANRadiositySurfacePoint pointOnFace(GMANRayPolygon const& face, GMANPoint const& point, GMANVector const& along,
                                      gman::Real density) {
  const auto normal = face.getPlaneNormal();
  const auto inward = point + GMANVector(point, meanCorner(face.getOuterLoop())) * kOffEdge;
  const auto distance = GMANVector(inward, face.getOuterLoop()[0]).dot(normal) / along.dot(normal);
  return {inward + along * distance, normal, density, &face};
}

// The point of the place (s, t) of basis, from a group's faces and their outlines in basis. The
// faces whose outlines hold the place lie over one another there, and the turn-th of them, counted
// round, gives the point. Where none does, a lone face answers nothing, as a cut polygon's cell
// does, and several faces give the middle of the nearest.
std::optional<GMANRadiositySurfacePoint> placePoint(std::vector<GMANRayPolygon const*> const& faces,
                                                    std::vector<std::vector<Point2>> const& outlines,
                                                    PolygonBasis const& basis, Point2 const& place,
                                                    GMANRadiosityElement const& element, std::size_t turn) {
  const auto [s, t] = place;
  const auto there = basis.origin + basis.e0 * static_cast<gman::Real>(s) + basis.e1 * static_cast<gman::Real>(t);
  auto over = std::vector<GMANRadiositySurfacePoint>();
  for (auto f = std::size_t{0}; f < faces.size(); ++f) {
    if (insidePolygonST(outlines[f], s, t)) {
      over.push_back(pointOnFace(*faces[f], there, element.normal, element.area));
    }
  }
  if (!over.empty()) {
    return over[turn % over.size()];
  }
  if (faces.size() == 1) {
    return std::nullopt;
  }
  auto const* nearest = *std::ranges::min_element(
      faces, {}, [&](GMANRayPolygon const* face) { return pointDistance(there, meanCorner(face->getOuterLoop())); });
  return pointOnFace(*nearest, meanCorner(nearest->getOuterLoop()), nearest->getPlaneNormal(), element.area);
}

double pointDistanceDouble(GMANPoint const& a, GMANPoint const& b) {
  const auto dx = (double)b.getX() - (double)a.getX();
  const auto dy = (double)b.getY() - (double)a.getY();
  const auto dz = (double)b.getZ() - (double)a.getZ();
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}

std::array<double, 3> pointDifference(GMANPoint const& hi, GMANPoint const& lo, double span) {
  return {((double)hi.getX() - (double)lo.getX()) / span, ((double)hi.getY() - (double)lo.getY()) / span,
          ((double)hi.getZ() - (double)lo.getZ()) / span};
}

double crossMagnitude(std::array<double, 3> const& a, std::array<double, 3> const& b) {
  const auto x = a[1] * b[2] - a[2] * b[1];
  const auto y = a[2] * b[0] - a[0] * b[2];
  const auto z = a[0] * b[1] - a[1] * b[0];
  return std::sqrt(x * x + y * y + z * z);
}

} // namespace

// Per-primitive dicing state locate() needs: which grid a hit's own
// primitive belongs to, and how to turn (hit.u, hit.v) or a hit point into
// a cell within it.
struct GMANRadiosityMesh::PrimitiveMesh {
  GMANPrimitive const* primitive = nullptr;
  GMANRayPrimitive const* rayPrimitive = nullptr;
  bool isPolygon = false;

  std::size_t nu = 0;
  std::size_t nv = 0;
  std::size_t nodeOffset = 0;
  std::size_t elementOffset = 0;

  // Dense over nu * nv, index j * nu + i: the element index that cell
  // holds. Always populated for a quadric; kNoElement for a polygon cell
  // clipping dropped entirely.
  std::vector<std::size_t> cellToElement;

  // Polygon only: the in-plane basis and grid origin a hit point projects
  // through to find its own cell.
  GMANPoint basisOrigin;
  GMANVector basisE0;
  GMANVector basisE1;
  double uMin = 0;
  double vMin = 0;
  double duStep = 0;
  double dvStep = 0;

  // The record that places a point on polygon, laid out as layout, with no element in any cell.
  static PrimitiveMesh ofPolygon(GMANRayPolygon const& polygon, PolygonLayout const& layout) {
    auto mesh = PrimitiveMesh();
    mesh.primitive = &polygon;
    mesh.rayPrimitive = &polygon;
    mesh.isPolygon = true;
    mesh.nu = layout.grid.nu;
    mesh.nv = layout.grid.nv;
    mesh.basisOrigin = layout.basis.origin;
    mesh.basisE0 = layout.basis.e0;
    mesh.basisE1 = layout.basis.e1;
    mesh.uMin = layout.extent.sMin;
    mesh.vMin = layout.extent.tMin;
    mesh.duStep = layout.grid.duStep;
    mesh.dvStep = layout.grid.dvStep;
    mesh.cellToElement.assign(mesh.nu * mesh.nv, kNoElement);
    mesh.planeNormal = polygon.getPlaneNormal();
    mesh.outerST = layout.extent.loopST;
    mesh.holesST = layout.holesST;
    return mesh;
  }

  // Polygon only: the plane normal and the loops, in the same (s, t)
  // basis, that surfacePoint tests containment against.
  GMANVector planeNormal;
  std::vector<Point2> outerST;
  std::vector<std::vector<Point2>> holesST;

  // Quadric only: the surface and its placement surfacePoint evaluates.
  GMANParametric const* parametric = nullptr;
  gman::InvertibleMatrix objectToCamera;
};

struct GMANRadiosityMesh::ElementCell {
  std::size_t primitiveMesh = 0;
  std::size_t i = 0;
  std::size_t j = 0;
  std::optional<std::size_t> group{};
};

// The faces of one mesh, in mesh order, that share an element.
struct GMANRadiosityMesh::Group {
  std::size_t mesh = 0; // the meshCells index of the faces' mesh
  std::size_t element = 0;
  std::vector<GMANRayPolygon const*> faces{};
  // The point at each inner corner of the group's lattice, row by row.
  std::vector<std::optional<GMANRadiositySurfacePoint>> points{};
};

GMANRadiosityMesh::GMANRadiosityMesh() = default;
GMANRadiosityMesh::~GMANRadiosityMesh() = default;
GMANRadiosityMesh::GMANRadiosityMesh(GMANRadiosityMesh&&) noexcept = default;
GMANRadiosityMesh& GMANRadiosityMesh::operator=(GMANRadiosityMesh&&) noexcept = default;

GMANRadiosityElement GMANRadiosityMesh::buildFacetElement(std::array<std::size_t, 4> const& corners) const {
  auto const& p0 = nodes[corners[0]].position;
  auto const& p1 = nodes[corners[1]].position;
  auto const& p2 = nodes[corners[2]].position;
  auto const& p3 = nodes[corners[3]].position;

  // The quad's two triangles, split along the (corner 0, corner 2)
  // diagonal. A pole cell -- p0 == p1 or p0 == p3, say -- degrades one
  // triangle's own area to zero on its own, so a one-triangle pole cell
  // falls out of the general two-triangle formula with no special case.
  const auto areaVec1 = GMANVector(p0, p1).cross(GMANVector(p0, p2)) * (gman::Real)0.5;
  const auto areaVec2 = GMANVector(p0, p2).cross(GMANVector(p0, p3)) * (gman::Real)0.5;
  const auto area1 = length(areaVec1);
  const auto area2 = length(areaVec2);
  const auto totalArea = area1 + area2;

  const auto areaVecSum = areaVec1 + areaVec2;
  const auto cornerNormalSum =
      nodes[corners[0]].normal + nodes[corners[1]].normal + nodes[corners[2]].normal + nodes[corners[3]].normal;

  auto element = GMANRadiosityElement();
  element.area = totalArea;
  element.corners = corners;

  const auto areaVecLength = length(areaVecSum);
  if (areaVecLength > (gman::Real)0) {
    auto normal = areaVecSum / areaVecLength;
    if (normal.dot(cornerNormalSum) < (gman::Real)0) {
      normal = -normal;
    }
    element.normal = normal;
  } else {
    const auto cornerNormalLength = length(cornerNormalSum);
    element.normal = cornerNormalLength > (gman::Real)0 ? cornerNormalSum / cornerNormalLength : GMANVector(0, 0, 0);
  }

  const auto centroid1 = (p0 + p1 + p2) * (gman::Real)(1.0 / 3.0);
  const auto centroid2 = (p0 + p2 + p3) * (gman::Real)(1.0 / 3.0);
  if (totalArea > (gman::Real)0) {
    element.centre = (centroid1 * area1 + centroid2 * area2) * ((gman::Real)1.0 / totalArea);
  } else {
    element.centre = ((p0 + p1) + (p2 + p3)) * (gman::Real)0.25;
  }

  return element;
}

void GMANRadiosityMesh::appendParametricElements(std::size_t nu, std::size_t nv, std::size_t nodeOffset,
                                                 std::vector<std::size_t>& cellToElement) {
  for (auto j = std::size_t{0}; j < nv; ++j) {
    for (auto i = std::size_t{0}; i < nu; ++i) {
      const auto corners = std::array<std::size_t, 4>{
          nodeOffset + j * (nu + 1) + i,
          nodeOffset + j * (nu + 1) + i + 1,
          nodeOffset + (j + 1) * (nu + 1) + i + 1,
          nodeOffset + (j + 1) * (nu + 1) + i,
      };
      const auto cell = j * nu + i;
      cellToElement[cell] = elements.size();
      elements.push_back(buildFacetElement(corners));
    }
  }
}

void GMANRadiosityMesh::diceParametric(GMANPrimitive const* primitive, GMANParametric const& parametric,
                                       gman::InvertibleMatrix const& objectToCamera, gman::Real maxEdgeLength) {
  const auto grid = chooseParametricResolution(parametric, objectToCamera.forward(), maxEdgeLength);
  const auto nu = grid.nu;
  const auto nv = grid.nv;
  if (nu == kMaxDivisions || nv == kMaxDivisions) {
    ++cappedCount;
  }
  const auto nodeOffset = nodes.size();
  const auto elementOffset = elements.size();
  appendParametricNodes(parametric, objectToCamera, grid, nodes);

  auto mesh = PrimitiveMesh();
  mesh.primitive = primitive;
  mesh.rayPrimitive = dynamic_cast<GMANRayPrimitive const*>(primitive);
  mesh.isPolygon = false;
  mesh.nu = nu;
  mesh.nv = nv;
  mesh.nodeOffset = nodeOffset;
  mesh.elementOffset = elementOffset;
  mesh.cellToElement.resize(nu * nv);
  mesh.parametric = &parametric;
  mesh.objectToCamera = objectToCamera;

  appendParametricElements(nu, nv, nodeOffset, mesh.cellToElement);

  primitiveMeshes.push_back(std::move(mesh));
  finishPrimitiveMesh();
}

void GMANRadiosityMesh::dicePolygon(GMANRayPolygon const& polygon, gman::Real maxEdgeLength) {
  if (polygon.isDegenerate()) {
    // Its own intersect() misses it too, so locate() has no use for it
    // here: zero elements, not a skip.
    return;
  }

  const auto layout = layOut(polygon, maxEdgeLength);
  if (layout.grid.nu == kMaxDivisions || layout.grid.nv == kMaxDivisions) {
    ++cappedCount;
  }

  const auto normal = polygon.getPlaneNormal();
  const auto nodeOffset = nodes.size();
  const auto elementOffset = elements.size();
  appendPolygonNodes(layout.basis, layout.extent, layout.grid, layout.holesST, normal, nodes);

  auto mesh = PrimitiveMesh::ofPolygon(polygon, layout);
  mesh.nodeOffset = nodeOffset;
  mesh.elementOffset = elementOffset;
  appendPolygonElements(layout.basis, layout.extent, layout.grid, layout.holesST, normal, nodeOffset, elements,
                        mesh.cellToElement);

  primitiveMeshes.push_back(std::move(mesh));
  finishPrimitiveMesh();
}

GMANPoint GMANRadiosityMesh::gridPosition(GMANPoint const& point) const {
  return gman::transformPoint(toWorld, point) * (gman::Real{1} / cellSize);
}

void GMANRadiosityMesh::joinGroup(std::size_t mesh, GMANRayPolygon const& face) {
  auto const& loop = face.getOuterLoop();
  auto& here = meshCells[mesh][cellBelow(gridPosition(meanCorner(loop)))];
  const auto alike = std::ranges::find_if(here, [&](std::size_t group) {
    return groups[group].faces.front()->getPlaneNormal().dot(face.getPlaneNormal()) > kGroupAgreement;
  });
  const auto begins = alike == here.end();
  const auto group = begins ? groups.size() : *alike;
  if (begins) {
    here.push_back(group);
    groups.push_back({.mesh = mesh, .element = elements.size()});
    elements.emplace_back();
  }

  groups[group].faces.push_back(&face);
  ownerOf.try_emplace(&face, Owner{group, true});
}

void GMANRadiosityMesh::finishGroup(std::size_t group) {
  auto middle = gman::Vector<gman::WideReal>();
  auto facing = gman::Vector<gman::WideReal>();
  auto total = gman::WideReal{0};
  for (auto const* face : groups[group].faces) {
    const auto area = gman::WideReal{faceArea(face->getOuterLoop())};
    total += area;
    middle = middle + gman::Vector<gman::WideReal>(GMANVector(meanCorner(face->getOuterLoop()))) * area;
    facing = facing + gman::Vector<gman::WideReal>(face->getPlaneNormal()) * area;
  }

  const auto index = groups[group].element;
  const auto node = nodes.size();
  auto& element = elements[index];
  element.area = static_cast<gman::Real>(total);
  element.centre = GMANVector(middle / total);
  element.normal = GMANVector(gman::normalized(facing).value_or(facing));
  element.corners = {node, node, node, node};
  element.grouped = true;
  nodes.push_back({element.centre, element.normal, true});
  nodeGroups.push_back(node);
  elementCells[index].group = group;
  placePoints(groups[group]);
}

void GMANRadiosityMesh::placePoints(Group& group) const {
  auto const& element = elements[group.element];
  auto const& first = group.faces.front()->getOuterLoop();
  const auto basis = group.faces.size() == 1 ? computePolygonBasis(first, element.normal)
                                             : gridBasis(element.centre, element.normal, toWorld);
  auto outlines = std::vector<std::vector<Point2>>();
  auto vertices = std::vector<GMANPoint>();
  for (auto const* face : group.faces) {
    outlines.push_back(projectLoopST(face->getOuterLoop(), basis));
    vertices.insert(vertices.end(), face->getOuterLoop().begin(), face->getOuterLoop().end());
  }
  const auto box = projectPolygonExtent(vertices, basis);

  group.points.resize(kInnerCorners * kInnerCorners);
  for (auto k = std::size_t{0}; k < group.points.size(); ++k) {
    const auto row = k / kInnerCorners + 1;
    const auto column = k % kInnerCorners + 1;
    const auto place = Point2{std::lerp(box.sMin, box.sMax, column / gman::WideReal{kLatticeSteps}),
                              std::lerp(box.tMin, box.tMax, row / gman::WideReal{kLatticeSteps})};
    // Faces over one another take turns by diagonal bands, which give two of them half each.
    const auto turn = (row + column) / (kLatticeSteps / 2);
    group.points[k] = placePoint(group.faces, outlines, basis, place, element, turn);
  }
}

void GMANRadiosityMesh::diceMesh(GMANRayPolygonMesh const& mesh, gman::Real maxEdgeLength) {
  const auto firstGroup = groups.size();
  const auto cells = meshCells.size();
  meshCells.emplace_back();
  for (auto i = std::size_t{0}; i < mesh.getFaceCount(); ++i) {
    auto const& face = mesh.getFace(i);
    if (isSmallFace(face, maxEdgeLength)) {
      joinGroup(cells, face);
    } else {
      dicePolygon(face, maxEdgeLength);
    }
  }

  // A group gathers faces until its mesh ends.
  elementCells.resize(elements.size());
  for (auto group = firstGroup; group < groups.size(); ++group) {
    finishGroup(group);
  }
}

bool GMANRadiosityMesh::diceOne(GMANPrimitive const* primitive, gman::Real maxEdgeLength) {
  if (auto const* polygon = dynamic_cast<GMANRayPolygon const*>(primitive)) {
    dicePolygon(*polygon, maxEdgeLength);
    return true;
  }
  if (auto const* mesh = dynamic_cast<GMANRayPolygonMesh const*>(primitive)) {
    diceMesh(*mesh, maxEdgeLength);
    return true;
  }

  auto objectToCamera = std::optional<gman::InvertibleMatrix>();
  if (!getQuadricObjectToCamera(primitive, objectToCamera)) {
    return false;
  }
  auto const* parametric = dynamic_cast<GMANParametric const*>(primitive);
  if (!parametric) {
    return false; // every quadric above is also GMANParametric; defensive
  }

  if (!objectToCamera) {
    // Its own intersect() misses it too (the same object-space
    // round trip fails there), so it has no surface left to dice.
    return false;
  }

  diceParametric(primitive, *parametric, *objectToCamera, maxEdgeLength);
  return true;
}

void GMANRadiosityMesh::build(GMANWorld const& world, gman::Real maxEdgeLength, GMANMatrix4 const& cameraToWorld) {
  nodes.clear();
  elements.clear();
  primitiveMeshes.clear();
  ownerOf.clear();
  elementCells.clear();
  nodeGroups.clear();
  groups.clear();
  meshCells.clear();
  elementSize = maxEdgeLength;
  toWorld = cameraToWorld;
  cellSize = maxEdgeLength * length(gman::transformDirection(cameraToWorld, GMANVector(1, 0, 0)));
  skippedCount = 0;
  cappedCount = 0;

  for (auto const& primitive : world) {
    if (!dynamic_cast<GMANRayPrimitive const*>(&primitive)) {
      ++skippedCount;
      continue;
    }
    if (!diceOne(&primitive, maxEdgeLength)) {
      ++skippedCount;
    }
  }
}

void GMANRadiosityMesh::blendGroups(Group const& own, GMANHit const& hit, TakeNode const& take) const {
  auto normal = gman::normalized(hit.shadingNormal.value_or(hit.normal)).value_or(hit.normal);
  if (normal.dot(hit.normal) < 0) {
    normal = -normal;
  }

  auto ownWeight = kOwnGroupWeight;

  // The cells whose centres surround the point are the corners of a cube of cells that starts half a
  // cell before it.
  const auto at = gridPosition(hit.point) + GMANPoint(-0.5f, -0.5f, -0.5f);
  const auto low = cellBelow(at);
  auto const& cells = meshCells[own.mesh];
  for (auto around = std::size_t{0}; around < 8; ++around) {
    auto cell = low;
    auto trilinear = gman::Real{1};
    for (auto axis = std::size_t{0}; axis < cell.size(); ++axis) {
      const auto past = at[axis] - low[axis];
      const auto upper = ((around >> axis) & 1) != 0;
      cell[axis] += upper ? gman::Real{1} : gman::Real{0};
      trilinear *= upper ? past : 1 - past;
    }
    const auto found = cells.find(cell);
    if (found == cells.end()) {
      continue;
    }
    for (const auto group : found->second) {
      auto const& element = elements[groups[group].element];
      const auto agreement = std::max(element.normal.dot(normal), gman::Real{0});
      const auto square = agreement * agreement;
      const auto weight = trilinear * square * square;
      if (groups[group].element == own.element) {
        ownWeight += weight;
      } else if (weight > 0) {
        take(element.corners[0], weight);
      }
    }
  }
  take(elements[own.element].corners[0], ownWeight);
}

bool GMANRadiosityMesh::locate(GMANHit const& hit, GMANRadiosityLocation& location) const {
  location.corners.clear();
  location.weights.clear();
  const auto element = visitNodes(hit, [&](std::size_t node, gman::Real weight) {
    location.corners.push_back(node);
    location.weights.push_back(weight);
  });
  if (!element) {
    return false;
  }

  location.element = *element;
  const auto total = std::accumulate(location.weights.begin(), location.weights.end(), gman::Real{0});
  for (auto& weight : location.weights) {
    weight /= total;
  }
  return true;
}

std::optional<std::size_t> GMANRadiosityMesh::visitNodes(GMANHit const& hit, TakeNode const& take) const {
  const auto found = ownerOf.find(hit.primitive);
  if (found == ownerOf.end()) {
    return std::nullopt;
  }
  const auto index = found->second.index;
  if (found->second.isGroup) {
    blendGroups(groups[index], hit, take);
    return groups[index].element;
  }
  auto const& mesh = primitiveMeshes[index];

  double s, t;
  double originU, originV, stepU, stepV;
  if (mesh.isPolygon) {
    const auto rel = GMANVector(mesh.basisOrigin, hit.point);
    s = (double)rel.dot(mesh.basisE0);
    t = (double)rel.dot(mesh.basisE1);
    originU = mesh.uMin;
    originV = mesh.vMin;
    stepU = mesh.duStep;
    stepV = mesh.dvStep;
  } else {
    s = (double)std::clamp(hit.u, (gman::Real)0, (gman::Real)1);
    t = (double)std::clamp(hit.v, (gman::Real)0, (gman::Real)1);
    originU = 0;
    originV = 0;
    stepU = 1.0 / (double)mesh.nu;
    stepV = 1.0 / (double)mesh.nv;
  }

  const auto fu = (s - originU) / stepU;
  const auto fv = (t - originV) / stepV;

  const auto i = cellOf(fu, mesh.nu);
  const auto j = cellOf(fv, mesh.nv);

  const auto elementIndex = mesh.cellToElement[j * mesh.nu + i];
  if (elementIndex == kNoElement) {
    return std::nullopt;
  }

  const auto localU = std::clamp((gman::Real)(fu - (double)i), (gman::Real)0, (gman::Real)1);
  const auto localV = std::clamp((gman::Real)(fv - (double)j), (gman::Real)0, (gman::Real)1);

  auto const& corners = elements[elementIndex].corners;
  take(corners[0], (1 - localU) * (1 - localV));
  take(corners[1], localU * (1 - localV));
  take(corners[2], localU * localV);
  take(corners[3], (1 - localU) * localV);
  return elementIndex;
}

GMANRayPrimitive const* GMANRadiosityMesh::getElementPrimitive(std::size_t element) const {
  auto const& cell = elementCells[element];
  if (cell.group) {
    return groups[*cell.group].faces.front();
  }
  return primitiveMeshes[cell.primitiveMesh].rayPrimitive;
}

bool GMANRadiosityMesh::polygonSurfacePoint(PrimitiveMesh const& mesh, ElementCell const& cell, double s, double t,
                                            GMANRadiositySurfacePoint& point) const {
  const auto planeS = mesh.uMin + mesh.duStep * ((double)cell.i + s);
  const auto planeT = mesh.vMin + mesh.dvStep * ((double)cell.j + t);
  if (!insidePolygonST(mesh.outerST, planeS, planeT)) {
    return false;
  }
  for (auto const& holeST : mesh.holesST) {
    if (insidePolygonST(holeST, planeS, planeT)) {
      return false;
    }
  }
  point.P = mesh.basisOrigin + mesh.basisE0 * (gman::Real)planeS + mesh.basisE1 * (gman::Real)planeT;
  point.N = mesh.planeNormal;
  point.density = (gman::Real)(mesh.duStep * mesh.dvStep);
  return true;
}

GMANRadiositySurfacePoint GMANRadiosityMesh::quadricSurfacePoint(PrimitiveMesh const& mesh, ElementCell const& cell,
                                                                 double s, double t) const {
  const auto nu = (double)mesh.nu;
  const auto nv = (double)mesh.nv;
  const auto u = ((double)cell.i + s) / nu;
  const auto v = ((double)cell.j + t) / nv;
  auto const location = [&](double atU, double atV) {
    return gman::transformPoint(mesh.objectToCamera, mesh.parametric->getLocation(atU, atV));
  };

  auto found = GMANRadiositySurfacePoint();
  found.P = location(u, v);
  found.N = gman::transformNormal(mesh.objectToCamera, mesh.parametric->getNormal(u, v));
  found.N = gman::normalized(found.N).value_or(found.N);

  // The stencil stays inside the primitive's own [0, 1]^2, one-sided at
  // its border.
  const auto uLo = std::max(u - kDensityStep / nu, 0.0);
  const auto uHi = std::min(u + kDensityStep / nu, 1.0);
  const auto vLo = std::max(v - kDensityStep / nv, 0.0);
  const auto vHi = std::min(v + kDensityStep / nv, 1.0);
  const auto dPdu = pointDifference(location(uHi, v), location(uLo, v), uHi - uLo);
  const auto dPdv = pointDifference(location(u, vHi), location(u, vLo), vHi - vLo);
  found.density = (gman::Real)(crossMagnitude(dPdu, dPdv) / (nu * nv));
  return found;
}

bool GMANRadiosityMesh::surfacePoint(std::size_t element, double s, double t, GMANRadiositySurfacePoint& point) const {
  auto const& cell = elementCells[element];
  if (cell.group) {
    const auto row = cellOf(kLatticeSteps * t - 0.5, kInnerCorners);
    const auto column = cellOf(kLatticeSteps * s - 0.5, kInnerCorners);
    auto const& found = groups[*cell.group].points[row * kInnerCorners + column];
    point = found.value_or(point);
    return found.has_value();
  }
  auto const& mesh = primitiveMeshes[cell.primitiveMesh];
  auto found = GMANRadiositySurfacePoint();

  if (mesh.isPolygon) {
    if (!polygonSurfacePoint(mesh, cell, s, t, found)) {
      return false;
    }
  } else {
    found = quadricSurfacePoint(mesh, cell, s, t);
  }

  if (found.N.dot(found.N) == (gman::Real)0) {
    found.N = elements[element].normal;
  }
  found.primitive = mesh.rayPrimitive;
  point = found;
  return true;
}

bool GMANRadiosityMesh::sameNode(std::size_t a, std::size_t b) const { return nodeGroups[a] == nodeGroups[b]; }

// Common tail of diceParametric and dicePolygon.
void GMANRadiosityMesh::finishPrimitiveMesh() {
  ownerOf.try_emplace(primitiveMeshes.back().primitive, Owner{primitiveMeshes.size() - 1, false});
  recordElementCells();
  groupCoincidentNodes();
}

void GMANRadiosityMesh::recordElementCells() {
  const auto meshIndex = primitiveMeshes.size() - 1;
  auto const& mesh = primitiveMeshes.back();
  elementCells.resize(elements.size());
  for (auto cell = std::size_t{0}; cell < mesh.cellToElement.size(); ++cell) {
    const auto element = mesh.cellToElement[cell];
    if (element == kNoElement) {
      continue;
    }
    elementCells[element] = {meshIndex, cell % mesh.nu, cell / mesh.nu};
  }
}

void GMANRadiosityMesh::groupCoincidentNodes() {
  auto const& mesh = primitiveMeshes.back();
  const auto begin = mesh.nodeOffset;
  const auto count = nodes.size() - begin;
  const auto magnitude = (double)mesh.rayPrimitive->getMagnitude();
  const auto tolerance = kSameNodeScale * magnitude;
  auto extent = 0.0;
  for (auto local = std::size_t{0}; local < count; ++local) {
    extent = std::max(extent, gman::maxAbsCoordinate(nodes[begin + local].position));
  }
  const auto window = tolerance + kSweepSlack * extent;

  auto order = std::vector<std::pair<double, std::size_t>>();
  order.reserve(count);
  for (auto local = std::size_t{0}; local < count; ++local) {
    order.push_back({gman::nodeGroupSweepProjection(nodes[begin + local].position), local});
  }
  std::sort(order.begin(), order.end());

  auto parent = std::vector<std::size_t>(count);
  for (auto local = std::size_t{0}; local < count; ++local) {
    parent[local] = local;
  }
  for (auto i = std::size_t{0}; i < count; ++i) {
    auto const& a = nodes[begin + order[i].second].position;
    for (auto j = static_cast<std::size_t>(i + 1); j < count && order[j].first - order[i].first <= window; ++j) {
      if (pointDistanceDouble(a, nodes[begin + order[j].second].position) <= tolerance) {
        gman::uniteGroups(parent, order[i].second, order[j].second);
      }
    }
  }

  nodeGroups.resize(nodes.size());
  for (auto local = std::size_t{0}; local < count; ++local) {
    nodeGroups[begin + local] = begin + gman::findGroupRoot(parent, local);
  }
}
