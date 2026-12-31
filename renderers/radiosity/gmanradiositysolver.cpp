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
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <numbers>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "gmancolor.h"
#include "gmanemitter.h"
#include "gmanerror.h"
#include "gmanlightsourcemgr.h"
#include "gmanlog.h"
#include "gmannormal.h"
#include "gmanparallel.h"
#include "gmanpoint.h"
#include "gmanprogresspace.h"
#include "gmanradiositygrouping.h"
#include "gmanradiositymesh.h"
#include "gmanradiositysolver.h"
#include "gmanray.h"
#include "gmanraybvh.h"
#include "gmanrayoccluder.h"
#include "gmanraypolygon.h"
#include "gmanrayprimitive.h"
#include "gmanreal.h"
#include "gmanrenderprogress.h"
#include "gmansampling.h"
#include "gmanshaderenvironment.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

// The transmission walk stops this fraction of the segment short of the
// shooter or lamp, keeping a flat shooter's own plane out of it.
constexpr double kShooterClearance = 1e-4;

// The clearance is at least this fraction of the segment's largest
// coordinate: the occluder's own self-shadow offset ceiling, by which its
// walk moves the origin off the receiver without shortening the walk.
constexpr double kClearanceFloor = 3e-5;

// Node grouping pairs nodes whose projections lie within this fraction
// of the scene's largest coordinate: ten times sameNode's own reach, so
// every pair it joins is a candidate.
constexpr double kNodeSearchScale = 1e-5;

constexpr gman::Real kPercentWhole = 100;

// Ends a line of the shooting that another step follows, so that its time reads as the shooting's alone.
constexpr std::string_view kThenDimSurfaces{", then the dim surfaces"};

// The sample2D seed of every draw on a lamp.
constexpr std::uint32_t kLampSeed = 0x8d3a51c7u;

// A point is covered on one side when a walk along its normal there, this share of the element size
// long, passes less than kOpenTransmission of the light in every channel.
constexpr gman::Real kCoverWalkShare{0.02};
constexpr gman::Real kOpenTransmission{0.5};

// A receiving point takes every sample of a shooter nearer than kAllSamplesReaches of its reach, and
// one sample of one farther than kOneSampleReaches.
constexpr gman::Real kAllSamplesReaches{2};
constexpr gman::Real kOneSampleReaches{4};

// The spots where a ray tests whether a point is exposed, in self-shadow offsets along the two tangents of
// its surface. Three lie kSpotReach out, clear of the rounding at an edge, and a third of a turn apart, so
// that from a point on a straight edge one leads into the surface. The point itself comes last, for a
// surface too small or too curved for the three to reach.
constexpr auto kSpotReach = gman::Real{16};
constexpr auto kSpotSide = kSpotReach / 2 * std::numbers::sqrt3_v<gman::Real>;
constexpr std::array<std::array<gman::Real, 2>, 4> kSpots{
    {{kSpotReach, 0}, {-kSpotReach / 2, kSpotSide}, {-kSpotReach / 2, -kSpotSide}, {0, 0}}};

// The samples each receiving point takes of a shooter's 4 x 4, numbered row by row, the one it takes
// alone first. No two points share a sample. Each point's four hold one of every row and column, and
// so do the four taken alone. The two points on one side of the middle along an axis take lone samples
// that average to the middle along it, so along neither axis do the lone samples' places follow the
// points'.
constexpr std::size_t kGridSamples = 16;
constexpr std::array<std::array<std::size_t, 4>, gman::kReceivingPoints> kQuarters{
    {{1, 7, 8, 14}, {15, 0, 6, 9}, {10, 3, 5, 12}, {4, 2, 11, 13}}};

std::size_t sideIndex(std::size_t element, GMANRadiositySide side) {
  return 2 * element + static_cast<std::size_t>(side);
}

// sqrt(samples), when samples is a perfect square with an even root.
std::size_t sampleRoot(std::size_t samples) {
  auto const root = static_cast<std::size_t>(std::llround(std::sqrt(static_cast<double>(samples))));
  if (samples == 0 || root * root != samples || root % 2 != 0) {
    throw GMANError(RIE_RANGE, RIE_ERROR, "samples must be a perfect square with an even root");
  }
  return root;
}

double maxChannel(GMANColor const& c) {
  return std::fmax(std::fmax((double)c.getRed(), (double)c.getGreen()), (double)c.getBlue());
}

bool isPolygon(GMANRayPrimitive const* primitive) { return dynamic_cast<GMANRayPolygon const*>(primitive) != nullptr; }

bool isFinite(GMANColor const& c) {
  return std::isfinite(c.getRed()) && std::isfinite(c.getGreen()) && std::isfinite(c.getBlue());
}

// The distance a walk of length distance stops short of its far end, from the
// largest coordinate of its two ends.
gman::WideReal shooterClearance(gman::WideReal distance, gman::WideReal receiverScale, gman::WideReal targetScale) {
  return std::fmax(kShooterClearance * distance, kClearanceFloor * std::fmax(receiverScale, targetScale));
}

// The centre, in [0, 1], of cell index of a subgrid root cells wide.
double subgridCentre(std::size_t index, std::size_t root) { return ((double)index + 0.5) / (double)root; }

// Whether a draw on a lamp yields light: a positive finite pdf and a lit finite Cl.
bool yieldsLight(gman::EmitterSample const& draw) {
  return draw.pdf > 0 && std::isfinite(draw.pdf) && !gman::isBlack(draw.Cl) && isFinite(draw.Cl);
}

// Adds the draw at uv on lamp to the side of point that faces it: Cl |cos| T / (pi pdf), T the
// transmission of env's occluder over a walk that ends short of the lamp.
void addLampDraw(gman::Emitter const& lamp, gman::RadiositySample const& point, gman::Sample2D const& uv,
                 GMANSurfaceEnv const& env, std::array<GMANColor, 2>& sides) {
  const auto draw = gman::sample(lamp, point.P, uv.u1, uv.u2);
  if (!yieldsLight(draw)) {
    return;
  }
  const auto distance = gman::magnitude(GMANVector(point.P, draw.shadowTarget));
  const auto clearance =
      shooterClearance(distance, gman::maxAbsCoordinate(point.P), gman::maxAbsCoordinate(draw.shadowTarget));
  const auto reach = static_cast<gman::Real>(std::fmax(distance - clearance, 0.0));
  const auto arriving =
      draw.Cl * env.occluder->transmission(*lamp.light, point.P, draw.wi, point.N, reach, env.surfaceMagnitude);

  const auto cosine = point.N.dot(draw.wi);
  const auto weight = std::fabs(cosine) / (std::numbers::pi_v<gman::Real> * draw.pdf);
  auto& side = sides[cosine > 0 ? 0 : 1];
  side = side + weight * arriving;
}

// Whether a walk of length from point along a unit vector passes enough light to leave the point open.
bool isOpen(GMANRayOccluder const& occluder, gman::RadiositySample const& point, GMANVector const& along,
            gman::Real length, gman::Real surfaceMagnitude) {
  const auto light = GMANLight(GMAN_LIGHT_POINT, gman::kWhite, point.P, GMANVector());
  const auto passed = occluder.transmission(light, point.P, along, point.N, length, surfaceMagnitude);
  return maxChannel(passed) >= kOpenTransmission;
}

// The area of each of points, those of one element, that is open on side: 0 where the point is covered.
std::vector<gman::Real> openAreas(GMANRadiosityMesh const& mesh, std::vector<gman::RadiositySample> const& points,
                                  std::size_t side, GMANRayOccluder const& occluder) {
  const auto walk = mesh.getElementSize() * kCoverWalkShare;
  auto areas = std::vector<gman::Real>(points.size());
  for (auto k = std::size_t{0}; k < points.size(); ++k) {
    const auto outward = side == 0 ? points[k].N : -points[k].N;
    if (isOpen(occluder, points[k], outward, walk, points[k].primitive->getMagnitude())) {
      areas[k] = points[k].weight;
    }
  }
  return areas;
}

gman::WideReal total(std::vector<gman::Real> const& areas) {
  return std::accumulate(areas.begin(), areas.end(), gman::WideReal{0});
}

// Whether, from just off the side of point's surface that outward names, a ray meets the point's own
// primitive first. The first of kSpots whose ray reaches that primitive decides. The point itself is the
// last of them, since a ray onto it can meet a neighbour across an edge. A point whose primitive none of
// those rays reaches is exposed.
bool isExposed(GMANRayBVH const& bvh, gman::RadiositySample const& point, GMANVector const& outward) {
  auto const& own = *point.primitive;
  const auto lifted = gman::offsetOrigin(point.P, outward, outward, own.getMagnitude());
  const auto offset = gman::magnitude(GMANVector(point.P, lifted));
  const auto frame = gman::tangentFrame(outward);
  for (auto const& spot : kSpots) {
    const auto start = lifted + frame.toWorld(GMANVector(spot[0], spot[1], 0)) * offset;
    const auto ray = GMANRay(start, -outward, RI_EPSILON, 2 * offset);
    auto hit = GMANHit();
    auto const* met = static_cast<GMANRayPrimitive const*>(nullptr);
    if (bvh.nearestHit(ray, hit, met) && (met == &own || own.intersect(ray, hit))) {
      return met == &own;
    }
  }
  return true;
}

// areas, one for each of points, with 0 for each point hidden on side.
std::vector<gman::Real> exposedAreas(GMANRayBVH const& bvh, std::vector<gman::RadiositySample> const& points,
                                     std::size_t side, std::vector<gman::Real> areas) {
  for (auto k = std::size_t{0}; k < points.size(); ++k) {
    const auto outward = side == 0 ? points[k].N : -points[k].N;
    if (areas[k] > 0 && !isExposed(bvh, points[k], outward)) {
      areas[k] = 0;
    }
  }
  return areas;
}

// The shares of points, the samples or receiving points of one element. On each side the points open
// there, or every point where none is open, are the candidates; the exposed ones among them share the
// mean by area, or all of them where none is exposed. Points of no area have no share.
gman::RadiositySideShares sideShares(GMANRadiosityMesh const& mesh, std::vector<gman::RadiositySample> const& points,
                                     GMANRayOccluder const& occluder) {
  auto shares = gman::RadiositySideShares{std::vector<std::array<gman::Real, 2>>(points.size()), {}, {}};
  auto areas = std::vector<gman::Real>();
  for (auto const& point : points) {
    areas.push_back(point.weight);
  }
  const auto area = total(areas);
  if (!(area > 0)) {
    return shares;
  }

  for (auto side = std::size_t{0}; side < 2; ++side) {
    const auto open = openAreas(mesh, points, side, occluder);
    const auto anyOpen = total(open) > 0;
    auto const& candidates = anyOpen ? open : areas;
    const auto exposed = exposedAreas(occluder.getBVH(), points, side, candidates);
    const auto exposedArea = total(exposed);
    auto const& averaged = exposedArea > 0 ? exposed : candidates;
    const auto averagedArea = total(averaged);
    for (auto k = std::size_t{0}; k < points.size(); ++k) {
      shares.ofPoint[k][side] = static_cast<gman::Real>(averaged[k] / averagedArea);
    }
    shares.open[side] = anyOpen ? static_cast<gman::Real>(exposedArea / area) : gman::Real{0};
    shares.exposed[side] = static_cast<gman::Real>(exposedArea / total(candidates));
  }
  return shares;
}

// The receiving points of element, of true area area, and their shares.
gman::RadiosityElementReceivers elementReceivers(GMANRadiosityMesh const& mesh, std::size_t element, gman::Real area,
                                                 GMANRayOccluder const& occluder) {
  const auto points = gman::placeRadiositySamples(mesh, element, area, gman::kReceivingPoints);
  auto receivers = gman::RadiosityElementReceivers{{}, sideShares(mesh, points, occluder)};
  for (auto const& point : points) {
    receivers.points.push_back({point.P, point.N, point.primitive->getMagnitude()});
  }
  return receivers;
}

// H_d on the front and back of element: on each side the mean, by the shares of its points there, of
// the ray tracer's own diffuse() at each point and of Cl |cos| T / (pi pdf) for one draw on each lamp
// there, on the side of the point that faces the draw. The lamp that element belongs to adds nothing.
std::array<GMANColor, 2> directIrradiance(GMANRadiosityMesh const& mesh, std::size_t element, gman::Real area,
                                          std::vector<gman::RadiositySample> const& points,
                                          gman::RadiositySideShares const& shares,
                                          std::vector<gman::Emitter> const& lamps, GMANRayOccluder const& occluder) {
  if (!(area > 0)) {
    return {};
  }

  auto const* primitive = mesh.getElementPrimitive(element);
  auto env = GMANSurfaceEnv{};
  env.lights = primitive->getAppearance().lights;
  env.occluder = &occluder;
  const auto own = gman::emitterIndex(lamps, primitive);

  auto direct = std::array<GMANColor, 2>{};
  const auto count = static_cast<std::uint32_t>(points.size());
  for (auto k = std::uint32_t{0}; k < count; ++k) {
    auto const& point = points[k];
    env.P = point.P;
    env.Ng = GMANNormal(point.N.getX(), point.N.getY(), point.N.getZ());
    env.surfaceMagnitude = point.primitive->getMagnitude();
    auto sides = std::array<GMANColor, 2>{env.diffuse(point.N), env.diffuse(-point.N)};
    for (auto lamp = std::size_t{0}; lamp < lamps.size(); ++lamp) {
      if (lamp == own) {
        continue;
      }
      const auto uv = gman::sample2D(kLampSeed, static_cast<int>(element), static_cast<int>(lamp), k, count, 0u);
      addLampDraw(lamps[lamp], point, uv, env, sides);
    }
    direct[0] = direct[0] + shares.ofPoint[k][0] * sides[0];
    direct[1] = direct[1] + shares.ofPoint[k][1] * sides[1];
  }
  return direct;
}

// Each node's sameNode group root, the lowest node index in its group:
// candidate pairs come from a sweep over the nodes' projections, and the
// mesh's own sameNode decides each.
std::vector<std::size_t> nodeGroupRoots(GMANRadiosityMesh const& mesh) {
  const auto count = mesh.getNodeCount();
  auto extent = gman::WideReal{0};
  for (auto element = std::size_t{0}; element < mesh.getElementCount(); ++element) {
    extent = std::max(extent, gman::WideReal{mesh.getElementPrimitive(element)->getMagnitude()});
  }
  for (auto node = std::size_t{0}; node < count; ++node) {
    extent = std::max(extent, gman::maxAbsCoordinate(mesh.getNode(node).position));
  }
  const auto window = kNodeSearchScale * extent;

  auto order = std::vector<std::pair<double, std::size_t>>();
  order.reserve(count);
  for (auto node = std::size_t{0}; node < count; ++node) {
    order.push_back({gman::nodeGroupSweepProjection(mesh.getNode(node).position), node});
  }
  std::sort(order.begin(), order.end());

  auto parent = std::vector<std::size_t>(count);
  for (auto node = std::size_t{0}; node < count; ++node) {
    parent[node] = node;
  }
  for (auto i = std::size_t{0}; i < count; ++i) {
    for (auto j = i + 1; j < count && order[j].first - order[i].first <= window; ++j) {
      if (mesh.sameNode(order[i].second, order[j].second)) {
        gman::uniteGroups(parent, order[i].second, order[j].second);
      }
    }
  }

  auto roots = std::vector<std::size_t>(count);
  for (auto node = std::size_t{0}; node < count; ++node) {
    roots[node] = gman::findGroupRoot(parent, node);
  }
  return roots;
}

// Per node side, the mean indirect over every element touching the node's
// group, weighted by A_i times the open and exposed share of the element's
// receiving points there, or by A_i alone where nothing there is both, summed in
// element order.
std::vector<GMANColor> nodeIndirectMeans(GMANRadiosityMesh const& mesh, std::vector<std::size_t> const& roots,
                                         std::vector<gman::Real> const& areas,
                                         std::vector<gman::RadiosityElementReceivers> const& receivers,
                                         std::vector<GMANColor> const& indirect) {
  const auto nodeCount = mesh.getNodeCount();
  auto groupElements = std::vector<std::vector<std::size_t>>(nodeCount);
  for (auto element = std::size_t{0}; element < mesh.getElementCount(); ++element) {
    for (const auto corner : mesh.getElement(element).corners) {
      auto& members = groupElements[roots[corner]];
      if (members.empty() || members.back() != element) {
        members.push_back(element);
      }
    }
  }

  auto means = std::vector<GMANColor>(2 * nodeCount);
  for (auto node = std::size_t{0}; node < nodeCount; ++node) {
    auto const& members = groupElements[roots[node]];
    for (auto side = std::size_t{0}; side < 2; ++side) {
      const auto anyOpen =
          std::ranges::any_of(members, [&](std::size_t element) { return receivers[element].shares.open[side] > 0; });
      auto weight = gman::WideReal{0};
      auto sum = std::array<double, 3>{0, 0, 0};
      for (const auto element : members) {
        auto const& value = indirect[2 * element + side];
        const auto openShare = anyOpen ? receivers[element].shares.open[side] : gman::Real{1};
        const auto area = gman::WideReal{areas[element]} * openShare;
        weight += area;
        sum[0] += area * value.getRed();
        sum[1] += area * value.getGreen();
        sum[2] += area * value.getBlue();
      }
      if (weight > 0) {
        means[2 * node + side] =
            GMANColor((gman::Real)(sum[0] / weight), (gman::Real)(sum[1] / weight), (gman::Real)(sum[2] / weight));
      }
    }
  }
  return means;
}

std::size_t oppositeSide(std::size_t side) { return side ^ std::size_t{1}; }

// Every side's first shot, its bounce rho * H_d and its glow tau * H_d of the opposite side, each H_d
// scaled by the exposed share of the side it lands on, and the scene's total direct power, the sum of
// max-channel(bounce + glow) A_i.
gman::WideReal initializeUnshot(std::vector<GMANColor> const& reflectance, std::vector<GMANColor> const& transmittance,
                                std::vector<GMANColor> const& direct, std::vector<gman::Real> const& areas,
                                std::vector<gman::RadiosityElementReceivers> const& receivers,
                                std::vector<gman::RadiosityShot>& unshot) {
  auto directPower = gman::WideReal{0};
  for (auto side = std::size_t{0}; side < unshot.size(); ++side) {
    const auto element = side / 2;
    const auto opposite = oppositeSide(side);
    auto const& exposed = receivers[element].shares.exposed;
    unshot[side] = {exposed[side % 2] * reflectance[element] * direct[side],
                    exposed[opposite % 2] * transmittance[element] * direct[opposite]};
    directPower += maxChannel(unshot[side].radiosity()) * areas[element];
  }
  return directPower;
}

GMANError lightNotFinite() { return GMANError(RIE_MATH, RIE_ERROR, "the light is not finite"); }

// The unshot power over which each side shoots again once the solve has converged: kBounceShare of its
// light, the largest channel of its H_d, glow and H_ind together, times its area. Light under Real's
// epsilon times the brightest side's counts as that much. Light that leaks into a sealed shape is that
// faint, and would take thousands of shots. GMANError where the brightest side's light is not finite,
// which would leave every side under its power.
std::vector<gman::WideReal> leastPowers(GMANRadiositySolution const& solution) {
  auto light = std::vector<gman::WideReal>(2 * solution.getElementCount());
  for (auto side = std::size_t{0}; side < light.size(); ++side) {
    const auto element = side / 2;
    const auto face = static_cast<GMANRadiositySide>(side % 2);
    light[side] = maxChannel(solution.getDirect(element, face) + solution.getGlow(element, face) +
                             solution.getIndirect(element, face));
  }
  const auto brightest = std::ranges::max(light);
  if (!std::isfinite(brightest)) {
    throw lightNotFinite();
  }
  const auto faintest = std::numeric_limits<gman::Real>::epsilon() * brightest;

  auto powers = std::vector<gman::WideReal>(light.size());
  for (auto side = std::size_t{0}; side < light.size(); ++side) {
    powers[side] = GMANRadiositySolver::kBounceShare * std::max(light[side], faintest) * solution.getArea(side / 2);
  }
  return powers;
}

// The sides of one round's shots, and the summed unshot power before them over every side, those left
// out of the round included.
struct RadiosityRound {
  std::vector<std::size_t> sides;
  gman::WideReal unshotPower = 0;
};

// Up to limit of the sides whose unshot power, max-channel(unshot) * A_i, is over their leastPower, those
// of largest power first, ties broken by lowest side index (lowest element, then front).
RadiosityRound pickRound(std::vector<gman::RadiosityShot> const& unshot, std::vector<gman::Real> const& areas,
                         std::vector<gman::WideReal> const& leastPower, std::size_t limit) {
  auto round = RadiosityRound();
  auto powers = std::vector<gman::WideReal>(unshot.size());
  for (auto side = std::size_t{0}; side < unshot.size(); ++side) {
    powers[side] = maxChannel(unshot[side].radiosity()) * areas[side / 2];
    round.unshotPower += powers[side];
    if (powers[side] > leastPower[side]) {
      round.sides.push_back(side);
    }
  }

  const auto size = std::min(limit, round.sides.size());
  const auto end = round.sides.begin() + static_cast<std::ptrdiff_t>(size);
  std::partial_sort(round.sides.begin(), end, round.sides.end(), [&](std::size_t a, std::size_t b) {
    return powers[a] > powers[b] || (powers[a] == powers[b] && a < b);
  });
  round.sides.resize(size);
  return round;
}

// The distance from centre to the farthest of samples.
gman::Real farthestDistance(GMANPoint const& centre, std::vector<gman::RadiositySample> const& samples) {
  auto farthest = gman::Real{0};
  for (auto const& sample : samples) {
    farthest = std::max(farthest, gman::magnitude(GMANVector(centre, sample.P)));
  }
  return farthest;
}

// A quarter of samples for each receiving point, as kQuarters lists them. A clipped element has fewer
// samples than a full grid, in the same order, and gives those at the same fractions of its list.
std::array<gman::RadiosityQuarter, gman::kReceivingPoints>
sampleQuarters(std::vector<gman::RadiositySample> const& samples) {
  auto quarters = std::array<gman::RadiosityQuarter, gman::kReceivingPoints>{};
  for (auto q = std::size_t{0}; q < quarters.size(); ++q) {
    for (auto k = std::size_t{0}; k < quarters[q].size(); ++k) {
      quarters[q][k] = samples[kQuarters[q][k] * samples.size() / kGridSamples];
    }
  }
  return quarters;
}

gman::WideReal heightAlong(GMANVector const& normal, GMANPoint const& point) {
  return gman::WideReal{normal.getX()} * point.getX() + gman::WideReal{normal.getY()} * point.getY() +
         gman::WideReal{normal.getZ()} * point.getZ();
}

// The plane of the samples of an element cut from a polygon, which share one normal, shooting from
// side.
gman::RadiosityPlane shootingPlane(std::vector<gman::RadiositySample> const& samples, GMANRadiositySide side) {
  const auto outward = side == GMANRadiositySide::front ? samples.front().N : -samples.front().N;
  auto height = heightAlong(outward, samples.front().P);
  for (auto const& sample : samples) {
    height = std::min(height, heightAlong(outward, sample.P));
  }
  return {outward, height};
}

// The samples, those at one point of one face joined into one of their summed share: one disc there,
// whose F stays at most 1, where several small ones would sum past it.
std::vector<gman::RadiositySample> joinedSamples(std::vector<gman::RadiositySample> const& samples) {
  auto joined = std::vector<gman::RadiositySample>();
  for (auto const& sample : samples) {
    const auto same = std::ranges::find_if(joined, [&](gman::RadiositySample const& other) {
      return other.primitive == sample.primitive && other.P == sample.P;
    });
    if (same == joined.end()) {
      joined.push_back(sample);
    } else {
      same->weight += sample.weight;
    }
  }
  return joined;
}

// The shooter of side, its element of true area area, sending shot.
gman::RadiosityShooter shooterOf(GMANRadiosityMesh const& mesh, std::size_t side, gman::Real area, std::size_t samples,
                                 gman::RadiosityShot const& shot) {
  const auto element = side / 2;
  auto const face = static_cast<GMANRadiositySide>(side % 2);
  const auto shootsItself = mesh.getElement(element).grouped || !isPolygon(mesh.getElementPrimitive(element));
  auto points = gman::placeRadiositySamples(mesh, element, area, samples);
  const auto centre = mesh.getElement(element).centre;
  const auto quarters = sampleQuarters(points);
  const auto reach = farthestDistance(centre, points);
  auto plane = std::optional<gman::RadiosityPlane>();
  if (!shootsItself) {
    plane = shootingPlane(points, face);
  }
  return {.element = element,
          .side = face,
          .shootsItself = shootsItself,
          .samples = joinedSamples(points),
          .quarters = quarters,
          .centre = centre,
          .area = area,
          .reach = reach,
          .plane = plane,
          .shot = shot};
}

// The shooters of sides, in their order, each taking what its side has yet to send.
std::vector<gman::RadiosityShooter> takeShooters(GMANRadiosityMesh const& mesh, std::vector<std::size_t> const& sides,
                                                 std::vector<gman::Real> const& areas, std::size_t samples,
                                                 std::vector<gman::RadiosityShot>& unshot) {
  auto shooters = std::vector<gman::RadiosityShooter>();
  shooters.reserve(sides.size());
  for (const auto side : sides) {
    shooters.push_back(shooterOf(mesh, side, areas[side / 2], samples, std::exchange(unshot[side], {})));
  }
  return shooters;
}

// The bounce light that the surfaces have absorbed: over every side, the largest channel of its H_ind,
// times its exposed area, times what rho + tau leaves of 1 in their largest channel, never below 0.
gman::WideReal absorbedPower(std::vector<GMANColor> const& indirect, std::vector<GMANColor> const& reflectance,
                             std::vector<GMANColor> const& transmittance, std::vector<gman::Real> const& areas,
                             std::vector<gman::RadiosityElementReceivers> const& receivers) {
  auto absorbed = gman::WideReal{0};
  for (auto side = std::size_t{0}; side < indirect.size(); ++side) {
    const auto element = side / 2;
    const auto scattered = maxChannel(reflectance[element] + transmittance[element]);
    const auto kept = std::max(1 - scattered, gman::WideReal{0});
    const auto exposed = receivers[element].shares.exposed[side % 2];
    absorbed += maxChannel(indirect[side]) * areas[element] * exposed * kept;
  }
  return absorbed;
}

std::chrono::duration<gman::Real> secondsSince(std::chrono::steady_clock::time_point start) {
  return std::chrono::steady_clock::now() - start;
}

std::chrono::seconds wholeSeconds(std::chrono::duration<gman::Real> duration) {
  return std::chrono::duration_cast<std::chrono::seconds>(duration);
}

std::string elapsedSince(std::chrono::steady_clock::time_point start) {
  return gman::formatDuration(wholeSeconds(secondsSince(start)));
}

// Due once interval has passed since it was last marked, or since it began.
class Heartbeat {
public:
  explicit Heartbeat(std::chrono::duration<gman::Real> interval)
      : interval(interval), last(std::chrono::steady_clock::now()) {}

  bool due() const { return secondsSince(last) >= interval; }

  void mark() { last = std::chrono::steady_clock::now(); }

private:
  std::chrono::duration<gman::Real> interval;
  std::chrono::steady_clock::time_point last;
};

// Logs a solve's shooting progress when enabled. It is read before each round.
// A line may follow a round on each new whole-percent high-water mark of how far
// the logarithm of the progress has travelled from its first value to 0, since
// unshot power can rise over a round, and whenever a heartbeat has passed since
// the last line; gman::ProgressPace drops the lines that are not due. Progress is
// the unshot power over the amount that stops the solve, falling to 1. The fall
// of its logarithm, the seconds and the shots a round takes are
// gman::latestHalfSlope's of the readings. A line that gives the shots left, and
// the closing line of a shooting that converged, end kThenDimSurfaces.
class ShootingProgress {
public:
  ShootingProgress(bool enabled, gman::Real directPower, std::chrono::duration<gman::Real> heartbeat)
      : enabled(enabled), directPower(directPower), beat(heartbeat) {}

  void noDirectPower() const {
    if (enabled) {
      debug("Radiosity: direct light misses every diffuse surface; skipping the solve");
    }
  }

  void started(std::size_t elements, std::size_t sides, std::size_t shotLimit) {
    if (!enabled) {
      return;
    }
    shotCap = shotLimit;
    start = std::chrono::steady_clock::now();
    pace = gman::ProgressPace(start);
    beat.mark();
    debug("Radiosity: shooting {} elements, {} sides, at most {} shots", elements, sides, shotCap);
  }

  void shotsFired(std::size_t shots, gman::Real unshotPower, gman::Real progress) {
    if (!enabled) {
      return;
    }
    logProgressAfter.push_back(std::log(std::max(progress, gman::Real{1})));
    secondsAfter.push_back(secondsSince(start).count());
    shotsAfter.push_back(static_cast<gman::Real>(shots));
    if (shots == 0) {
      return;
    }
    const auto travelled =
        std::clamp(1 - logProgressAfter.back() / logProgressAfter.front(), gman::Real{0}, gman::Real{1});
    const auto percent = static_cast<int>(travelled * kPercentWhole);
    const auto overdue = beat.due();
    if (percent <= highWater && !overdue) {
      return;
    }
    highWater = std::max(highWater, percent);
    const auto passed = pace.passesStride(highWater);
    if (logShooting(shots, unshotPower / directPower, passed || overdue)) {
      beat.mark();
    }
  }

  void stopped(std::size_t shots, bool atShotCap) const {
    if (!enabled) {
      return;
    }
    const auto reason = std::string_view(atShotCap ? "stopped at the shot cap" : "converged");
    const auto next = atShotCap ? std::string_view() : kThenDimSurfaces;
    pace.closingLine(
        std::format("Radiosity: {} after {} shots, {} elapsed{}", reason, shots, elapsedSince(start), next));
  }

  void averaged(std::chrono::steady_clock::time_point since) const {
    if (enabled) {
      gman::ProgressPace(since).closingLine(std::format("Radiosity: node averages in {}", elapsedSince(since)));
    }
  }

private:
  // How a shooting line ends, and the time left it gives, if it gives one.
  struct Estimate {
    std::string words;
    std::optional<std::chrono::seconds> left;
  };

  // Returns whether the line was written.
  bool logShooting(std::size_t shots, gman::Real unshotFraction, bool wanted) {
    const auto elapsed = std::chrono::duration<gman::Real>(secondsAfter.back());
    const auto perShot = gman::latestHalfSlope(secondsAfter) / gman::latestHalfSlope(shotsAfter);
    const auto estimate = timeLeft(shots, perShot);
    return pace.line(
        std::format("Radiosity: {}% ({} shots at {:.3g} s/shot, {:.3g} of the direct power unshot), {} elapsed, {}",
                    highWater, shots, perShot, unshotFraction, gman::formatDuration(wholeSeconds(elapsed)),
                    estimate.words),
        wanted, estimate.left);
  }

  // The time left to whichever comes first of convergence and the shot cap.
  Estimate timeLeft(std::size_t shots, gman::Real perShot) const {
    const auto fall = -gman::latestHalfSlope(logProgressAfter);
    if (!(fall > 0)) {
      return {"estimating time left", std::nullopt};
    }
    const auto roundsToConverge = logProgressAfter.back() / fall;
    const auto toConverge = roundsToConverge * gman::latestHalfSlope(shotsAfter);
    const auto toCap = static_cast<gman::Real>(shotCap - shots);
    const auto remaining = std::min(toConverge, toCap);
    const auto left = std::chrono::seconds{static_cast<std::int64_t>(remaining * perShot)};
    if (toConverge > toCap) {
      return {std::format("~{} left until the shot cap ends the solve at this rate", gman::formatDuration(left)), left};
    }
    return {std::format("~{} left for ~{} more shots{}", gman::formatDuration(left), std::llround(remaining),
                        kThenDimSurfaces),
            left};
  }

  bool enabled;
  gman::Real directPower;
  Heartbeat beat;
  gman::ProgressPace pace;
  int highWater = 0;
  std::size_t shotCap = 0;
  std::vector<gman::Real> logProgressAfter;
  std::vector<gman::Real> secondsAfter;
  std::vector<gman::Real> shotsAfter;
  std::chrono::steady_clock::time_point start;
};

// Logs the finish of the dim surfaces when enabled: its shots so far once per
// heartbeat, and all of them when done, as gman::ProgressPace writes a line in
// progress and a closing line. No line gives a time left, since light that
// reaches a dark room late starts new shots.
class FinishProgress {
public:
  FinishProgress(bool enabled, std::size_t solveShots, std::chrono::duration<gman::Real> heartbeat)
      : enabled(enabled), solveShots(solveShots), beat(heartbeat), start(std::chrono::steady_clock::now()),
        pace(start) {}

  void shotsFired(std::size_t shots) {
    if (!enabled || !beat.due()) {
      return;
    }
    const auto text = std::format("Radiosity: dim surfaces, {} more shots in {}, time left unknown", shots - solveShots,
                                  elapsedSince(start));
    if (pace.line(text, true, std::nullopt)) {
      beat.mark();
    }
  }

  void finished(std::size_t shots, bool atShotCap) const {
    if (!enabled) {
      return;
    }
    const auto reason = std::string_view(atShotCap ? "stopped at the shot cap" : "converged");
    pace.closingLine(std::format("Radiosity: dim surfaces {} after {} more shots in {}", reason, shots - solveShots,
                                 elapsedSince(start)));
  }

private:
  bool enabled;
  std::size_t solveShots;
  Heartbeat beat;
  std::chrono::steady_clock::time_point start;
  gman::ProgressPace pace;
};

// Logs the elements whose direct light is found, once per heartbeat when
// enabled, and the whole count when done, as gman::ProgressPace writes a
// closing line.
class ReceiverProgress {
public:
  ReceiverProgress(bool enabled, std::chrono::duration<gman::Real> heartbeat)
      : enabled(enabled), beat(heartbeat), start(std::chrono::steady_clock::now()) {}

  void found(std::size_t done, std::size_t total) {
    if (!enabled || !beat.due()) {
      return;
    }
    beat.mark();
    logWrite(LOGLVL_VERBOSE,
             std::format("Radiosity: direct light at {} of {} elements, {} elapsed", done, total, elapsedSince(start)));
  }

  void finished(std::size_t total) const {
    if (enabled) {
      gman::ProgressPace(start).closingLine(
          std::format("Radiosity: direct light at {} elements in {}", total, elapsedSince(start)));
    }
  }

private:
  bool enabled;
  Heartbeat beat;
  std::chrono::steady_clock::time_point start;
};

// Logs one LOGLVL_DEBUG line per shot, after its round, when that level is on:
// its number, the shooter's side index, its share of the unshot power before the
// round, that unshot power as a fraction of the direct power, and the round's
// seconds over its shots. Reads the clock only when on.
class ShotTrace {
public:
  ShotTrace() : enabled(logEnabled(LOGLVL_DEBUG)) {}

  void begin() {
    if (enabled) {
      start = std::chrono::steady_clock::now();
    }
  }

  void fired(std::size_t shotsBefore, RadiosityRound const& round, std::vector<gman::RadiosityShooter> const& shooters,
             std::vector<gman::Real> const& areas, gman::Real directPower) const {
    if (!enabled) {
      return;
    }
    const auto unshotFraction = static_cast<gman::Real>(round.unshotPower) / directPower;
    const auto seconds = secondsSince(start).count() / static_cast<gman::Real>(shooters.size());
    auto number = shotsBefore;
    for (auto const& shooter : shooters) {
      const auto share = maxChannel(shooter.shot.radiosity()) * areas[shooter.element] / round.unshotPower;
      debug("Radiosity: trace: shot {} side {} share {:.3g} unshot {:.6g} seconds {:.4g}", ++number,
            sideIndex(shooter.element, shooter.side), share, unshotFraction, seconds);
    }
  }

private:
  bool enabled;
  std::chrono::steady_clock::time_point start;
};

// Throws unless values has one color per element, each channel in [0, 1]; quantity names the
// values in the message.
void checkPerElementColors(GMANRadiosityMesh const& mesh, std::vector<GMANColor> const& values,
                           std::string_view quantity) {
  if (values.size() != mesh.getElementCount()) {
    const auto message = std::format("one {} per element", quantity);
    throw GMANError(RIE_CONSISTENCY, RIE_ERROR, message.c_str());
  }
  for (auto const& value : values) {
    for (const auto channel : {value.getRed(), value.getGreen(), value.getBlue()}) {
      if (!(channel >= 0 && channel <= 1)) {
        const auto message = std::format("a surface's {} is outside [0, 1]", quantity);
        throw GMANError(RIE_RANGE, RIE_ERROR, message.c_str());
      }
    }
  }
}

} // namespace

namespace gman {

RadiosityReceiver radiosityReceiver(GMANRadiosityMesh const& mesh, std::size_t element) {
  auto point = GMANRadiositySurfacePoint();
  if (!mesh.surfacePoint(element, 0.5, 0.5, point)) {
    point.P = mesh.getElement(element).centre;
    point.N = mesh.getElement(element).normal;
    point.primitive = mesh.getElementPrimitive(element);
  }
  return {point.P, point.N, point.primitive->getMagnitude()};
}

Real radiosityElementArea(GMANRadiosityMesh const& mesh, std::size_t element, std::size_t samples) {
  const auto root = sampleRoot(samples);
  if (isPolygon(mesh.getElementPrimitive(element))) {
    return mesh.getElement(element).area;
  }
  auto sum = double{0};
  for (auto b = std::size_t{0}; b < root; ++b) {
    for (auto a = std::size_t{0}; a < root; ++a) {
      auto point = GMANRadiositySurfacePoint();
      if (mesh.surfacePoint(element, subgridCentre(a, root), subgridCentre(b, root), point)) {
        sum += point.density;
      }
    }
  }
  return (Real)(sum / (double)samples);
}

std::vector<RadiositySample> placeRadiositySamples(GMANRadiosityMesh const& mesh, std::size_t element, Real area,
                                                   std::size_t samples) {
  const auto root = sampleRoot(samples);
  auto placed = std::vector<RadiositySample>();
  auto densities = std::vector<double>();
  auto total = double{0};
  for (auto b = std::size_t{0}; b < root; ++b) {
    for (auto a = std::size_t{0}; a < root; ++a) {
      auto point = GMANRadiositySurfacePoint();
      if (!mesh.surfacePoint(element, subgridCentre(a, root), subgridCentre(b, root), point)) {
        continue;
      }
      placed.push_back({point.P, point.N, 0, point.primitive});
      densities.push_back(point.density);
      total += point.density;
    }
  }

  if (placed.empty() || total <= 0) {
    const auto receiver = radiosityReceiver(mesh, element);
    return {{receiver.P, receiver.N, area, mesh.getElementPrimitive(element)}};
  }
  for (auto k = std::size_t{0}; k < placed.size(); ++k) {
    placed[k].weight = (Real)((double)area * densities[k] / total);
  }
  return placed;
}

} // namespace gman

namespace {

// One shooter sample's form-factor contribution to receiver: the arrival
// side its segment reaches, and the per-channel geometric term times
// transmission, in plain doubles.
struct RadiositySampleContribution {
  std::size_t arrival = 0;
  double red = 0, green = 0, blue = 0;
};

// Fills contribution for one sample. False when the segment has zero
// length, does not leave the shooter on its shooting side, or lies exactly
// in the receiver's plane.
bool sampleFormFactorContribution(GMANRayOccluder const& occluder, gman::RadiosityReceiver const& receiver,
                                  gman::RadiositySample const& sample, double shootingSign, double receiverScale,
                                  RadiositySampleContribution& contribution) {
  const auto rx = double{receiver.P.getX()};
  const auto ry = double{receiver.P.getY()};
  const auto rz = double{receiver.P.getZ()};
  const auto nx = double{receiver.N.getX()};
  const auto ny = double{receiver.N.getY()};
  const auto nz = double{receiver.N.getZ()};
  const auto sx = double{sample.P.getX()};
  const auto sy = double{sample.P.getY()};
  const auto sz = double{sample.P.getZ()};
  auto dx = sx - rx;
  auto dy = sy - ry;
  auto dz = sz - rz;
  const auto distanceSquared = dx * dx + dy * dy + dz * dz;
  if (distanceSquared <= 0) {
    return false;
  }
  const auto distance = std::sqrt(distanceSquared);
  dx /= distance;
  dy /= distance;
  dz /= distance;

  // Positive when the segment leaves the shooter on its shooting side.
  const auto cosShooter =
      -shootingSign * ((double)sample.N.getX() * dx + (double)sample.N.getY() * dy + (double)sample.N.getZ() * dz);
  const auto cosReceiver = nx * dx + ny * dy + nz * dz;
  if (cosShooter <= 0 || cosReceiver == 0) {
    return false;
  }
  contribution.arrival = static_cast<std::size_t>(cosReceiver > 0 ? GMANRadiositySide::front : GMANRadiositySide::back);

  const auto clearance = shooterClearance(distance, receiverScale, gman::maxAbsCoordinate(sample.P));
  const auto light = GMANLight(GMAN_LIGHT_POINT, gman::kWhite, sample.P, GMANVector());
  const auto direction = GMANVector((gman::Real)dx, (gman::Real)dy, (gman::Real)dz);
  const auto transmission =
      occluder.transmission(light, receiver.P, direction, receiver.N, (gman::Real)std::fmax(distance - clearance, 0.0),
                            receiver.surfaceMagnitude);

  const auto weight = double{sample.weight};
  const auto geometric = weight * std::fabs(cosReceiver) * cosShooter / (std::numbers::pi * distanceSquared + weight);
  contribution.red = geometric * transmission.getRed();
  contribution.green = geometric * transmission.getGreen();
  contribution.blue = geometric * transmission.getBlue();
  return true;
}

} // namespace

namespace gman {

std::array<GMANColor, 2> radiosityFormFactors(GMANRayOccluder const& occluder, RadiosityReceiver const& receiver,
                                              std::span<RadiositySample const> shooter,
                                              GMANRadiositySide shootingSide) {
  const auto shootingSign = shootingSide == GMANRadiositySide::front ? 1.0 : -1.0;
  const auto receiverScale = gman::maxAbsCoordinate(receiver.P);
  double sums[2][3] = {{0, 0, 0}, {0, 0, 0}};

  auto contribution = RadiositySampleContribution();
  for (auto const& sample : shooter) {
    if (!sampleFormFactorContribution(occluder, receiver, sample, shootingSign, receiverScale, contribution)) {
      continue;
    }
    sums[contribution.arrival][0] += contribution.red;
    sums[contribution.arrival][1] += contribution.green;
    sums[contribution.arrival][2] += contribution.blue;
  }

  return {GMANColor((Real)sums[0][0], (Real)sums[0][1], (Real)sums[0][2]),
          GMANColor((Real)sums[1][0], (Real)sums[1][1], (Real)sums[1][2])};
}

Real latestHalfSlope(std::span<Real const> after) {
  const auto last = after.size() - 1;
  const auto first = last / 2;
  return (after[last] - after[first]) / static_cast<Real>(last - first);
}

} // namespace gman

namespace {

// The samples of shooter that receiving point number q, at point, takes: all of them near the
// shooter, its own quarter farther off and one of that quarter beyond.
std::span<gman::RadiositySample const> takenSamples(gman::RadiosityShooter const& shooter, std::size_t q,
                                                    GMANPoint const& point) {
  const auto distance = gman::magnitude(GMANVector(point, shooter.centre));
  if (distance < kAllSamplesReaches * shooter.reach) {
    return shooter.samples;
  }
  const auto quarter = std::span<gman::RadiositySample const>(shooter.quarters[q]);
  if (distance <= kOneSampleReaches * shooter.reach) {
    return quarter;
  }
  return quarter.first(1);
}

// F(point <- shooter) for receiving point number q: the sum over the samples it takes, scaled from
// the area they stand for to the shooter's.
std::array<GMANColor, 2> pointFormFactors(GMANRayOccluder const& occluder, gman::RadiosityReceiver const& point,
                                          gman::RadiosityShooter const& shooter, std::size_t q) {
  const auto taken = takenSamples(shooter, q, point.P);
  auto takenArea = gman::WideReal{0};
  for (auto const& sample : taken) {
    takenArea += sample.weight;
  }
  const auto factors = gman::radiosityFormFactors(occluder, point, taken, shooter.side);
  if (!(takenArea > 0)) {
    return factors;
  }
  const auto scale = static_cast<gman::Real>(shooter.area / takenArea);
  return {scale * factors[0], scale * factors[1]};
}

// Whether point lies on plane or behind it, where no segment from a sample leaves the shooting side.
bool isBehind(std::optional<gman::RadiosityPlane> const& plane, GMANPoint const& point) {
  return plane && heightAlong(plane->outward, point) <= plane->height;
}

// F(element <- shooter) on each side, the mean of its receiving points' by their shares there.
std::array<GMANColor, 2> elementFormFactors(GMANRayOccluder const& occluder,
                                            gman::RadiosityElementReceivers const& receivers,
                                            gman::RadiosityShooter const& shooter) {
  auto factors = std::array<GMANColor, 2>{};
  for (auto q = std::size_t{0}; q < receivers.points.size(); ++q) {
    auto const& share = receivers.shares.ofPoint[q];
    if ((share[0] == 0 && share[1] == 0) || isBehind(shooter.plane, receivers.points[q].P)) {
      continue;
    }
    const auto atPoint = pointFormFactors(occluder, receivers.points[q], shooter, q);
    factors[0] = factors[0] + share[0] * atPoint[0];
    factors[1] = factors[1] + share[1] * atPoint[1];
  }
  return factors;
}

} // namespace

GMANRadiositySolution GMANRadiositySolver::makeEmptySolution(std::size_t elementCount, std::size_t nodeCount) {
  auto solution = GMANRadiositySolution();
  solution.areas.resize(elementCount);
  solution.direct.resize(2 * elementCount);
  solution.glow.assign(2 * elementCount, GMANColor());
  solution.indirect.assign(2 * elementCount, GMANColor());
  solution.nodeIndirect.assign(2 * nodeCount, GMANColor());
  return solution;
}

void GMANRadiositySolver::initializeReceivers(GMANRadiosityMesh const& mesh, GMANRayOccluder const& occluder,
                                              std::vector<gman::Emitter> const& lamps, std::size_t samples, int workers,
                                              GMANRadiositySolution& solution,
                                              std::vector<gman::RadiosityElementReceivers>& receivers, bool progress,
                                              std::chrono::duration<gman::Real> heartbeat) {
  auto receiverProgress = ReceiverProgress(progress, heartbeat);
  gman::parallelFor(
      static_cast<int>(receivers.size()),
      [&](int index, int) {
        const auto element = static_cast<std::size_t>(index);
        solution.areas[element] = gman::radiosityElementArea(mesh, element, samples);
        receivers[element] = elementReceivers(mesh, element, solution.areas[element], occluder);
        const auto points = gman::placeRadiositySamples(mesh, element, solution.areas[element], samples);
        const auto shares = sideShares(mesh, points, occluder);
        receivers[element].shares.exposed = shares.exposed;
        const auto direct = directIrradiance(mesh, element, solution.areas[element], points, shares, lamps, occluder);
        solution.direct[sideIndex(element, GMANRadiositySide::front)] = direct[0];
        solution.direct[sideIndex(element, GMANRadiositySide::back)] = direct[1];
      },
      workers, [&](int done) { receiverProgress.found(static_cast<std::size_t>(done), receivers.size()); });
  receiverProgress.finished(receivers.size());
}

void GMANRadiositySolver::fireRound(GMANRayOccluder const& occluder,
                                    std::vector<gman::RadiosityElementReceivers> const& receivers,
                                    std::vector<GMANColor> const& reflectance,
                                    std::vector<GMANColor> const& transmittance,
                                    std::vector<gman::RadiosityShooter> const& shooters,
                                    GMANRadiositySolution& solution, std::vector<gman::RadiosityShot>& unshot,
                                    int workers) {
  gman::parallelFor(
      static_cast<int>(receivers.size()),
      [&](int index, int) {
        auto const receiver = static_cast<std::size_t>(index);
        auto const front = 2 * receiver;
        // Neighbouring receivers share a cache line, so the sums are local and stored once.
        auto indirect = std::array{solution.indirect[front], solution.indirect[front + 1]};
        auto glow = std::array{solution.glow[front], solution.glow[front + 1]};
        auto bounce = std::array{unshot[front].bounce, unshot[front + 1].bounce};
        auto const& exposed = receivers[receiver].shares.exposed;
        for (auto const& shooter : shooters) {
          if (receiver == shooter.element && !shooter.shootsItself) {
            continue;
          }
          const auto factors = elementFormFactors(occluder, receivers[receiver], shooter);
          const auto radiosity = shooter.shot.radiosity();
          for (auto arrival = std::size_t{0}; arrival < 2; ++arrival) {
            indirect[arrival] = indirect[arrival] + shooter.shot.bounce * factors[arrival];
            glow[arrival] = glow[arrival] + shooter.shot.glow * factors[arrival];
            const auto gained = exposed[arrival] * radiosity * factors[arrival];
            bounce[arrival] = bounce[arrival] + reflectance[receiver] * gained;
            auto& through = bounce[oppositeSide(arrival)];
            through = through + transmittance[receiver] * gained;
          }
        }
        for (auto arrival = std::size_t{0}; arrival < 2; ++arrival) {
          solution.indirect[front + arrival] = indirect[arrival];
          solution.glow[front + arrival] = glow[arrival];
          unshot[front + arrival].bounce = bounce[arrival];
        }
      },
      workers);
}

GMANRadiositySolution GMANRadiositySolver::solve(GMANRadiosityMesh const& mesh, GMANRayOccluder const& occluder,
                                                 std::vector<GMANColor> const& reflectance, std::size_t samples,
                                                 int workers, bool progress,
                                                 std::chrono::duration<gman::Real> heartbeat) const {
  const auto opaque = std::vector<GMANColor>(mesh.getElementCount());
  return solve(mesh, occluder, reflectance, opaque, samples, workers, progress, heartbeat);
}

GMANRadiositySolution GMANRadiositySolver::solve(GMANRadiosityMesh const& mesh, GMANRayOccluder const& occluder,
                                                 std::vector<GMANColor> const& reflectance,
                                                 std::vector<GMANColor> const& transmittance, std::size_t samples,
                                                 int workers, bool progress,
                                                 std::chrono::duration<gman::Real> heartbeat) const {
  return solve(mesh, occluder, reflectance, transmittance, std::vector<gman::Emitter>(), samples, workers, progress,
               heartbeat);
}

GMANRadiositySolution GMANRadiositySolver::solve(GMANRadiosityMesh const& mesh, GMANRayOccluder const& occluder,
                                                 std::vector<GMANColor> const& reflectance,
                                                 std::vector<GMANColor> const& transmittance,
                                                 std::vector<gman::Emitter> const& lamps, std::size_t samples,
                                                 int workers, bool progress,
                                                 std::chrono::duration<gman::Real> heartbeat) const {
  checkPerElementColors(mesh, reflectance, "reflectance");
  checkPerElementColors(mesh, transmittance, "transmittance");
  sampleRoot(samples);

  const auto elementCount = mesh.getElementCount();
  const auto sideCount = 2 * elementCount;
  auto solution = makeEmptySolution(elementCount, mesh.getNodeCount());

  auto receivers = std::vector<gman::RadiosityElementReceivers>(elementCount);
  initializeReceivers(mesh, occluder, lamps, samples, workers, solution, receivers, progress, heartbeat);

  auto unshot = std::vector<gman::RadiosityShot>(sideCount);
  const auto directPower =
      initializeUnshot(reflectance, transmittance, solution.direct, solution.areas, receivers, unshot);
  auto shooting = ShootingProgress(progress, static_cast<gman::Real>(directPower), heartbeat);
  if (directPower <= 0) {
    shooting.noDirectPower();
    return solution;
  }

  const auto shotCap = kMaxShotsPerSide * sideCount;
  shooting.started(elementCount, sideCount, shotCap);
  auto trace = ShotTrace();
  // At the cap a round still holds one side, to tell whether any is left to shoot.
  const auto pick = [&](std::vector<gman::WideReal> const& leastPower) {
    const auto limit = std::clamp(shotCap - solution.shotCount, std::size_t{1}, kShotsPerRound);
    return pickRound(unshot, solution.areas, leastPower, limit);
  };
  const auto fire = [&](RadiosityRound const& round) {
    trace.begin();
    const auto shooters = takeShooters(mesh, round.sides, solution.areas, samples, unshot);
    fireRound(occluder, receivers, reflectance, transmittance, shooters, solution, unshot, workers);
    trace.fired(solution.shotCount, round, shooters, solution.areas, static_cast<gman::Real>(directPower));
    solution.shotCount += shooters.size();
  };

  const auto zeroLeast = std::vector<gman::WideReal>(sideCount);
  for (;;) {
    const auto round = pick(zeroLeast);
    const auto absorbed = absorbedPower(solution.indirect, reflectance, transmittance, solution.areas, receivers);
    const auto stopPower = std::max(kConvergence * directPower, kBounceShare * absorbed);
    shooting.shotsFired(solution.shotCount, static_cast<gman::Real>(round.unshotPower),
                        static_cast<gman::Real>(round.unshotPower / stopPower));
    if (round.unshotPower <= stopPower) {
      break;
    }
    if (solution.shotCount == shotCap) {
      solution.shotCapReached = true;
      break;
    }

    // Unshot power above the stop belongs to some side unless it is not finite.
    if (round.sides.empty()) {
      throw lightNotFinite();
    }
    fire(round);
  }
  shooting.stopped(solution.shotCount, solution.shotCapReached);

  // The stop above is the whole scene's, which leaves a dim room beside a bright surface short of its
  // bounce light.
  if (!solution.shotCapReached) {
    auto finish = FinishProgress(progress, solution.shotCount, heartbeat);
    for (;;) {
      const auto round = pick(leastPowers(solution));
      if (round.sides.empty()) {
        break;
      }
      if (solution.shotCount == shotCap) {
        solution.shotCapReached = true;
        break;
      }
      fire(round);
      finish.shotsFired(solution.shotCount);
    }
    finish.finished(solution.shotCount, solution.shotCapReached);
  }
  const auto finalizeStart = std::chrono::steady_clock::now();
  solution.nodeIndirect = nodeIndirectMeans(mesh, nodeGroupRoots(mesh), solution.areas, receivers, solution.indirect);
  shooting.averaged(finalizeStart);
  return solution;
}
