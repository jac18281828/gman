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
#include <numbers>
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
#include "gmanradiositygrouping.h"
#include "gmanradiositymesh.h"
#include "gmanradiositysolver.h"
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

constexpr gman::Real kProgressTarget = static_cast<gman::Real>(GMANRadiositySolver::kConvergence);

// The fewest points a log-log line is fitted through.
constexpr std::size_t kMinFitPoints = 3;

// The sample2D seed of every draw on a lamp.
constexpr std::uint32_t kLampSeed = 0x8d3a51c7u;

std::size_t sideIndex(std::size_t element, GMANRadiositySide side) {
  return 2 * element + static_cast<std::size_t>(side);
}

// sqrt(samples), when samples is a perfect square with an even root.
std::size_t sampleRoot(std::size_t samples) {
  auto const root = static_cast<std::size_t>(std::llround(std::sqrt(static_cast<double>(samples))));
  if (samples == 0 || root * root != samples || root % 2 != 0) {
    throw GMANError(RIE_RANGE, RIE_ERROR, "radiosity: samples must be a perfect square with an even root");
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

// H_d on each side of a receiver: the ray tracer's own diffuse() there.
std::array<GMANColor, 2> directIrradiance(gman::RadiosityReceiver const& receiver,
                                          std::vector<GMANLight const*> const& lights,
                                          GMANRayOccluder const& occluder) {
  auto env = GMANSurfaceEnv{};
  env.P = receiver.P;
  env.Ng = GMANNormal(receiver.N.getX(), receiver.N.getY(), receiver.N.getZ());
  env.lights = lights;
  env.occluder = &occluder;
  env.surfaceMagnitude = receiver.surfaceMagnitude;
  return {env.diffuse(receiver.N), env.diffuse(-receiver.N)};
}

// Whether a draw on a lamp yields light: a positive finite pdf and a lit finite Cl.
bool yieldsLight(gman::EmitterSample const& draw) {
  return draw.pdf > 0 && std::isfinite(draw.pdf) && !gman::isBlack(draw.Cl) && isFinite(draw.Cl);
}

// The light of a draw on lamp that reaches point: Cl times occluder's
// transmission over a walk that ends short of the lamp.
GMANColor arrivingLight(gman::Emitter const& lamp, gman::EmitterSample const& draw, gman::RadiositySample const& point,
                        gman::Real surfaceMagnitude, GMANRayOccluder const& occluder) {
  const auto distance = gman::magnitude(GMANVector(point.P, draw.shadowTarget));
  const auto clearance =
      shooterClearance(distance, gman::maxAbsCoordinate(point.P), gman::maxAbsCoordinate(draw.shadowTarget));
  const auto reach = static_cast<gman::Real>(std::fmax(distance - clearance, 0.0));
  return draw.Cl * occluder.transmission(*lamp.light, point.P, draw.wi, point.N, reach, surfaceMagnitude);
}

// What lamps add to the H_d of the front and back of element: the mean over
// points, weighted by their areas, of Cl |cos| T / (pi pdf) for one draw on each
// lamp at each point, on the side of the point that faces the draw. own, the lamp
// that element belongs to, adds nothing.
std::array<GMANColor, 2> lampIrradiance(std::vector<gman::Emitter> const& lamps, GMANRayOccluder const& occluder,
                                        std::vector<gman::RadiositySample> const& points, int element,
                                        std::optional<std::size_t> own, gman::Real surfaceMagnitude) {
  auto area = gman::Real{0};
  for (auto const& point : points) {
    area += point.weight;
  }
  if (!(area > 0)) {
    return {};
  }

  auto front = GMANColor();
  auto back = GMANColor();
  const auto count = static_cast<std::uint32_t>(points.size());
  for (auto lamp = std::size_t{0}; lamp < lamps.size(); ++lamp) {
    if (lamp == own) {
      continue;
    }
    for (auto k = std::uint32_t{0}; k < count; ++k) {
      auto const& point = points[k];
      const auto uv = gman::sample2D(kLampSeed, element, static_cast<int>(lamp), k, count, 0u);
      const auto draw = gman::sample(lamps[lamp], point.P, uv.u1, uv.u2);
      if (!yieldsLight(draw)) {
        continue;
      }
      const auto cosine = point.N.dot(draw.wi);
      const auto weight = point.weight / area * std::fabs(cosine) / (std::numbers::pi_v<gman::Real> * draw.pdf);
      auto& side = cosine > 0 ? front : back;
      side = side + weight * arrivingLight(lamps[lamp], draw, point, surfaceMagnitude, occluder);
    }
  }
  return {front, back};
}

// Each node's sameNode group root, the lowest node index in its group:
// candidate pairs come from a sweep over the nodes' projections, and the
// mesh's own sameNode decides each.
std::vector<std::size_t> nodeGroupRoots(GMANRadiosityMesh const& mesh, double largestMagnitude) {
  const auto count = mesh.getNodeCount();
  auto extent = largestMagnitude;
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

// Per node side, the A_i-weighted mean indirect over every element
// touching the node's group, summed in element order.
std::vector<GMANColor> nodeIndirectMeans(GMANRadiosityMesh const& mesh, std::vector<std::size_t> const& roots,
                                         std::vector<gman::Real> const& areas, std::vector<GMANColor> const& indirect) {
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
      auto weight = double{0};
      auto sum = std::array<double, 3>{0, 0, 0};
      for (const auto element : members) {
        auto const& value = indirect[2 * element + side];
        const auto area = double{areas[element]};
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

// The glow that each side has to shoot: tau times the H_d of its opposite side.
std::vector<GMANColor> transmittedDirect(std::vector<GMANColor> const& transmittance,
                                         std::vector<GMANColor> const& direct) {
  auto transmitted = std::vector<GMANColor>(direct.size());
  for (auto side = std::size_t{0}; side < transmitted.size(); ++side) {
    transmitted[side] = transmittance[side / 2] * direct[oppositeSide(side)];
  }
  return transmitted;
}

// B = rho * H_d plus the transmitted direct light as the starting unshot
// radiosity of every side, and the scene's total direct power, the sum of
// max-channel(B) A_i.
double initializeUnshot(std::vector<GMANColor> const& reflectance, std::vector<GMANColor> const& direct,
                        std::vector<GMANColor> const& transmitted, std::vector<gman::Real> const& areas,
                        std::vector<GMANColor>& unshot) {
  auto directPower = double{0};
  for (auto side = std::size_t{0}; side < unshot.size(); ++side) {
    unshot[side] = reflectance[side / 2] * direct[side] + transmitted[side];
    directPower += maxChannel(unshot[side]) * areas[side / 2];
  }
  return directPower;
}

// The side of largest unshot power, max-channel(unshot) * A_i, ties broken
// by lowest side index (lowest element, then front); and the summed unshot
// power over every side.
struct RadiosityShooterPick {
  std::size_t side = 0;
  double totalUnshotPower = 0;
};

RadiosityShooterPick pickShooterSide(std::vector<GMANColor> const& unshot, std::vector<gman::Real> const& areas) {
  auto pick = RadiosityShooterPick();
  auto largest = double{-1};
  for (auto side = std::size_t{0}; side < unshot.size(); ++side) {
    const auto power = maxChannel(unshot[side]) * areas[side / 2];
    pick.totalUnshotPower += power;
    if (power > largest) {
      largest = power;
      pick.side = side;
    }
  }
  return pick;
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

// Logs a solve's shooting progress when enabled, once shots begin: on each
// new whole-percent high-water mark of how far log(unshot / direct) has
// travelled toward log(kConvergence), since unshot power can rise between
// shots, and whenever the heartbeat is due. The time left is the shots left,
// from gman::predictedShotsToConverge over the unshot fraction after every
// shot, at the mean seconds a shot has cost.
class ShootingProgress {
public:
  ShootingProgress(bool enabled, gman::Real directPower, std::chrono::duration<gman::Real> heartbeat)
      : enabled(enabled), directPower(directPower), beat(heartbeat) {}

  void noDirectPower() const {
    if (enabled) {
      logWrite(LOGLVL_VERBOSE, "Radiosity: direct light misses every diffuse surface; skipping the solve");
    }
  }

  void started(std::size_t elements, std::size_t sides, std::size_t shotLimit) {
    if (!enabled) {
      return;
    }
    shotCap = shotLimit;
    start = std::chrono::steady_clock::now();
    beat.mark();
    logWrite(LOGLVL_VERBOSE,
             std::format("Radiosity: shooting {} elements, {} sides, at most {} shots", elements, sides, shotCap));
  }

  void shotsFired(std::size_t shots, gman::Real unshotPower) {
    if (!enabled) {
      return;
    }
    const auto unshotFraction = unshotPower / directPower;
    unshotAfter.push_back(unshotFraction);
    if (shots == 0) {
      return;
    }
    const auto travelled =
        std::clamp(std::log(unshotFraction) / std::log(kProgressTarget), gman::Real{0}, gman::Real{1});
    const auto percent = static_cast<int>(travelled * kPercentWhole);
    if (percent <= highWater && !beat.due()) {
      return;
    }
    highWater = std::max(highWater, percent);
    beat.mark();
    logShooting(shots, unshotFraction);
  }

  void stopped(std::size_t shots, bool atShotCap) const {
    if (!enabled) {
      return;
    }
    const auto reason = std::string_view(atShotCap ? "stopped at the shot cap" : "converged");
    logWrite(LOGLVL_VERBOSE,
             std::format("Radiosity: {} after {} shots, {} elapsed", reason, shots, elapsedSince(start)));
  }

  void averaged(std::chrono::steady_clock::time_point since) const {
    if (enabled) {
      logWrite(LOGLVL_VERBOSE, std::format("Radiosity: node averages in {}", elapsedSince(since)));
    }
  }

private:
  void logShooting(std::size_t shots, gman::Real unshotFraction) const {
    const auto elapsed = secondsSince(start);
    const auto perShot = elapsed.count() / static_cast<gman::Real>(shots);
    const auto head =
        std::format("{}% ({} shots at {:.3g} s/shot, {:.3g} of the direct power unshot), {} elapsed", highWater, shots,
                    perShot, unshotFraction, gman::formatDuration(wholeSeconds(elapsed)));
    const auto predicted = gman::predictedShotsToConverge(unshotAfter, kProgressTarget);
    if (!predicted) {
      logWrite(LOGLVL_VERBOSE, std::format("Radiosity: {}, estimating time left", head));
      return;
    }
    const auto total = std::min(*predicted, static_cast<gman::Real>(shotCap));
    const auto remaining = std::max(total - static_cast<gman::Real>(shots), gman::Real{0});
    const auto left = std::chrono::seconds{static_cast<std::int64_t>(remaining * perShot)};
    logWrite(LOGLVL_VERBOSE, std::format("Radiosity: {}, ~{} left for ~{} more shots", head, gman::formatDuration(left),
                                         std::llround(remaining)));
  }

  bool enabled;
  gman::Real directPower;
  Heartbeat beat;
  int highWater = 0;
  std::size_t shotCap = 0;
  std::vector<gman::Real> unshotAfter;
  std::chrono::steady_clock::time_point start;
};

// Logs the elements whose direct light is found, once per heartbeat when
// enabled, and the whole count when done.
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
      logWrite(LOGLVL_VERBOSE, std::format("Radiosity: direct light at {} elements in {}", total, elapsedSince(start)));
    }
  }

private:
  bool enabled;
  Heartbeat beat;
  std::chrono::steady_clock::time_point start;
};

// Adds what lamps bring to each element's two sides to direct, element by
// element through gman::parallelFor, each body writing its own element's sides.
void addLampLight(GMANRadiosityMesh const& mesh, GMANRayOccluder const& occluder,
                  std::vector<gman::Emitter> const& lamps, std::size_t samples,
                  std::vector<gman::RadiosityReceiver> const& receivers, std::vector<gman::Real> const& areas,
                  std::vector<GMANColor>& direct, int workers, ReceiverProgress& progress) {
  if (lamps.empty()) {
    return;
  }
  gman::parallelFor(
      static_cast<int>(receivers.size()),
      [&](int index, int) {
        const auto element = static_cast<std::size_t>(index);
        const auto points = gman::placeRadiositySamples(mesh, element, areas[element], samples);
        const auto own = gman::emitterIndex(lamps, mesh.getElementPrimitive(element));
        const auto lit = lampIrradiance(lamps, occluder, points, index, own, receivers[element].surfaceMagnitude);
        for (auto side = std::size_t{0}; side < lit.size(); ++side) {
          direct[2 * element + side] = direct[2 * element + side] + lit[side];
        }
      },
      workers, [&](int done) { progress.found(static_cast<std::size_t>(done), receivers.size()); });
}

// Logs one LOGLVL_DEBUG line per shot fired when that level is on: its number,
// the shooter's side index, its share of the unshot power before it, that
// unshot power as a fraction of the direct power, and the seconds the shot
// took. Reads the clock only when on.
class ShotTrace {
public:
  ShotTrace() : enabled(logEnabled(LOGLVL_DEBUG)) {}

  void begin() {
    if (enabled) {
      start = std::chrono::steady_clock::now();
    }
  }

  void fired(std::size_t number, RadiosityShooterPick const& pick, GMANColor const& shot,
             std::vector<gman::Real> const& areas, gman::Real directPower) const {
    if (!enabled) {
      return;
    }
    const auto share = maxChannel(shot) * areas[pick.side / 2] / pick.totalUnshotPower;
    debug("Radiosity: trace: shot {} side {} share {:.3g} unshot {:.6g} seconds {:.4g}", number, pick.side, share,
          static_cast<gman::Real>(pick.totalUnshotPower) / directPower, secondsSince(start).count());
  }

private:
  bool enabled;
  std::chrono::steady_clock::time_point start;
};

GMANColor nonNegative(GMANColor const& c) {
  const auto zero = gman::Real{0};
  return GMANColor(std::max(c.getRed(), zero), std::max(c.getGreen(), zero), std::max(c.getBlue(), zero));
}

// H_ind = H - H_d - glow per side.
std::vector<GMANColor> computeIndirect(std::vector<GMANColor> const& irradiance, std::vector<GMANColor> const& direct,
                                       std::vector<GMANColor> const& glow) {
  auto indirect = std::vector<GMANColor>(irradiance.size());
  for (auto side = std::size_t{0}; side < indirect.size(); ++side) {
    indirect[side] = nonNegative(irradiance[side] - direct[side] - glow[side]);
  }
  return indirect;
}

// Throws unless values has one color per element, each channel in [0, 1]; quantity names the
// values in the message.
void checkPerElementColors(GMANRadiosityMesh const& mesh, std::vector<GMANColor> const& values,
                           std::string_view quantity) {
  if (values.size() != mesh.getElementCount()) {
    const auto message = std::format("radiosity: one {} per element", quantity);
    throw GMANError(RIE_CONSISTENCY, RIE_ERROR, message.c_str());
  }
  for (auto const& value : values) {
    for (const auto channel : {value.getRed(), value.getGreen(), value.getBlue()}) {
      if (!(channel >= 0 && channel <= 1)) {
        const auto message = std::format("radiosity: {} channels lie in [0, 1]", quantity);
        throw GMANError(RIE_RANGE, RIE_ERROR, message.c_str());
      }
    }
  }
}

} // namespace

namespace gman {

RadiosityReceiver radiosityReceiver(GMANRadiosityMesh const& mesh, std::size_t element) {
  auto receiver = RadiosityReceiver();
  auto point = GMANRadiositySurfacePoint();
  if (mesh.surfacePoint(element, 0.5, 0.5, point)) {
    receiver.P = point.P;
    receiver.N = point.N;
  } else {
    receiver.P = mesh.getElement(element).centre;
    receiver.N = mesh.getElement(element).normal;
  }
  auto const* primitive = mesh.getElementPrimitive(element);
  receiver.surfaceMagnitude = primitive->getMagnitude();
  return receiver;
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
      placed.push_back({point.P, point.N, 0});
      densities.push_back(point.density);
      total += point.density;
    }
  }

  if (placed.empty() || total <= 0) {
    const auto receiver = radiosityReceiver(mesh, element);
    return {{receiver.P, receiver.N, area}};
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
                                              std::vector<RadiositySample> const& shooter,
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

} // namespace gman

namespace {

// A least-squares line through (ln k, ln u - origin) over the trailing half
// of the unshot fractions, origin being the first point's ln u so that a flat
// curve fits a slope of exactly 0. Holds the means of the points it ran
// through and its slope.
struct LogLogFit {
  gman::Real origin = 0;
  gman::Real meanX = 0;
  gman::Real meanY = 0;
  gman::Real slope = 0;
};

std::optional<LogLogFit> fitTrailingHalf(std::span<gman::Real const> unshotAfter) {
  const auto shots = unshotAfter.size() - 1;
  auto fit = LogLogFit();
  auto xs = std::vector<gman::Real>();
  auto ys = std::vector<gman::Real>();
  for (auto k = std::max(std::size_t{1}, (shots + 1) / 2); k <= shots; ++k) {
    if (!(unshotAfter[k] > 0) || !std::isfinite(unshotAfter[k])) {
      continue;
    }
    if (xs.empty()) {
      fit.origin = std::log(unshotAfter[k]);
    }
    xs.push_back(std::log(static_cast<gman::Real>(k)));
    ys.push_back(std::log(unshotAfter[k]) - fit.origin);
  }
  if (xs.size() < kMinFitPoints) {
    return std::nullopt;
  }

  const auto count = static_cast<gman::Real>(xs.size());
  for (auto i = std::size_t{0}; i < xs.size(); ++i) {
    fit.meanX += xs[i] / count;
    fit.meanY += ys[i] / count;
  }
  auto sumXY = gman::Real{0};
  auto sumXX = gman::Real{0};
  for (auto i = std::size_t{0}; i < xs.size(); ++i) {
    sumXY += (xs[i] - fit.meanX) * (ys[i] - fit.meanY);
    sumXX += (xs[i] - fit.meanX) * (xs[i] - fit.meanX);
  }
  fit.slope = sumXY / sumXX;
  return fit;
}

} // namespace

namespace gman {

std::optional<Real> predictedShotsToConverge(std::span<Real const> unshotAfter, Real target) {
  if (unshotAfter.empty()) {
    return std::nullopt;
  }
  const auto shots = static_cast<Real>(unshotAfter.size() - 1);
  if (unshotAfter.back() <= target) {
    return shots;
  }

  const auto fit = fitTrailingHalf(unshotAfter);
  if (!fit || !(fit->slope < 0) || !std::isfinite(fit->slope)) {
    return std::nullopt;
  }
  const auto logShots = fit->meanX + (std::log(target) - fit->origin - fit->meanY) / fit->slope;
  return std::max(std::exp(logShots), shots);
}

} // namespace gman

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
                                              std::vector<gman::RadiosityReceiver>& receivers,
                                              std::vector<bool>& shootsItself, double& largestMagnitude, bool progress,
                                              std::chrono::duration<gman::Real> heartbeat) {
  auto receiverProgress = ReceiverProgress(progress, heartbeat);
  for (auto element = std::size_t{0}; element < receivers.size(); ++element) {
    auto const* primitive = mesh.getElementPrimitive(element);
    receivers[element] = gman::radiosityReceiver(mesh, element);
    solution.areas[element] = gman::radiosityElementArea(mesh, element, samples);
    shootsItself[element] = !isPolygon(primitive);
    largestMagnitude = std::max(largestMagnitude, (double)receivers[element].surfaceMagnitude);

    const auto direct = directIrradiance(receivers[element], primitive->getAppearance().lights, occluder);
    solution.direct[sideIndex(element, GMANRadiositySide::front)] = direct[0];
    solution.direct[sideIndex(element, GMANRadiositySide::back)] = direct[1];

    receiverProgress.found(element + 1, receivers.size());
  }
  addLampLight(mesh, occluder, lamps, samples, receivers, solution.areas, solution.direct, workers, receiverProgress);
  receiverProgress.finished(receivers.size());
}

void GMANRadiositySolver::fireShot(GMANRadiosityMesh const& mesh, GMANRayOccluder const& occluder,
                                   std::vector<gman::RadiosityReceiver> const& receivers,
                                   std::vector<bool> const& shootsItself, std::vector<GMANColor> const& reflectance,
                                   std::vector<GMANColor> const& transmittance, std::size_t samples,
                                   std::size_t shooterSide, Shot const& shot, GMANRadiositySolution& solution,
                                   std::vector<GMANColor>& unshot, int workers) {
  const auto element = shooterSide / 2;
  auto const shootingSide = static_cast<GMANRadiositySide>(shooterSide % 2);
  const auto shooterSamples = gman::placeRadiositySamples(mesh, element, solution.areas[element], samples);
  gman::parallelFor(
      static_cast<int>(receivers.size()),
      [&](int index, int) {
        auto const receiver = static_cast<std::size_t>(index);
        if (receiver == element && !shootsItself[element]) {
          return;
        }
        const auto factors = gman::radiosityFormFactors(occluder, receivers[receiver], shooterSamples, shootingSide);
        for (auto arrival = std::size_t{0}; arrival < 2; ++arrival) {
          const auto gained = shot.radiosity * factors[arrival];
          solution.irradiance[2 * receiver + arrival] = solution.irradiance[2 * receiver + arrival] + gained;
          solution.glow[2 * receiver + arrival] = solution.glow[2 * receiver + arrival] + shot.glow * factors[arrival];
          unshot[2 * receiver + arrival] = unshot[2 * receiver + arrival] + reflectance[receiver] * gained;
          const auto opposite = 1 - arrival;
          unshot[2 * receiver + opposite] = unshot[2 * receiver + opposite] + transmittance[receiver] * gained;
        }
      },
      workers);
}

void GMANRadiositySolver::finalizeIndirect(GMANRadiosityMesh const& mesh, double largestMagnitude,
                                           GMANRadiositySolution& solution) {
  solution.indirect = computeIndirect(solution.irradiance, solution.direct, solution.glow);
  solution.nodeIndirect =
      nodeIndirectMeans(mesh, nodeGroupRoots(mesh, largestMagnitude), solution.areas, solution.indirect);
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

  auto receivers = std::vector<gman::RadiosityReceiver>(elementCount);
  auto shootsItself = std::vector<bool>(elementCount);
  auto largestMagnitude = double{0};
  initializeReceivers(mesh, occluder, lamps, samples, workers, solution, receivers, shootsItself, largestMagnitude,
                      progress, heartbeat);

  solution.irradiance = solution.direct;
  auto unshot = std::vector<GMANColor>(sideCount);
  auto unshotGlow = transmittedDirect(transmittance, solution.direct);
  const auto directPower = initializeUnshot(reflectance, solution.direct, unshotGlow, solution.areas, unshot);
  auto shooting = ShootingProgress(progress, static_cast<gman::Real>(directPower), heartbeat);
  if (directPower <= 0) {
    shooting.noDirectPower();
    return solution;
  }

  const auto shotCap = kMaxShotsPerSide * sideCount;
  shooting.started(elementCount, sideCount, shotCap);
  auto trace = ShotTrace();
  for (;;) {
    const auto pick = pickShooterSide(unshot, solution.areas);
    shooting.shotsFired(solution.shotCount, static_cast<gman::Real>(pick.totalUnshotPower));
    if (pick.totalUnshotPower <= kConvergence * directPower) {
      break;
    }
    if (solution.shotCount == shotCap) {
      solution.shotCapReached = true;
      break;
    }

    const auto shot = Shot{unshot[pick.side], unshotGlow[pick.side]};
    trace.begin();
    unshot[pick.side] = GMANColor();
    unshotGlow[pick.side] = GMANColor();
    fireShot(mesh, occluder, receivers, shootsItself, reflectance, transmittance, samples, pick.side, shot, solution,
             unshot, workers);
    ++solution.shotCount;
    trace.fired(solution.shotCount, pick, shot.radiosity, solution.areas, static_cast<gman::Real>(directPower));
  }

  shooting.stopped(solution.shotCount, solution.shotCapReached);
  const auto finalizeStart = std::chrono::steady_clock::now();
  finalizeIndirect(mesh, largestMagnitude, solution);
  shooting.averaged(finalizeStart);
  return solution;
}
