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

// H_d on the front and back of element: the mean over points, weighted by their areas, of the ray
// tracer's own diffuse() at each point and of Cl |cos| T / (pi pdf) for one draw on each lamp there,
// on the side of the point that faces the draw. The lamp that element belongs to adds nothing.
std::array<GMANColor, 2> directIrradiance(GMANRadiosityMesh const& mesh, std::size_t element, gman::Real area,
                                          std::vector<gman::RadiositySample> const& points,
                                          std::vector<gman::Emitter> const& lamps, GMANRayOccluder const& occluder) {
  if (!(area > 0)) {
    return {};
  }

  auto const* primitive = mesh.getElementPrimitive(element);
  auto env = GMANSurfaceEnv{};
  env.lights = primitive->getAppearance().lights;
  env.occluder = &occluder;
  env.surfaceMagnitude = primitive->getMagnitude();
  const auto own = gman::emitterIndex(lamps, primitive);

  auto direct = std::array<GMANColor, 2>{};
  const auto count = static_cast<std::uint32_t>(points.size());
  for (auto k = std::uint32_t{0}; k < count; ++k) {
    auto const& point = points[k];
    env.P = point.P;
    env.Ng = GMANNormal(point.N.getX(), point.N.getY(), point.N.getZ());
    auto sides = std::array<GMANColor, 2>{env.diffuse(point.N), env.diffuse(-point.N)};
    for (auto lamp = std::size_t{0}; lamp < lamps.size(); ++lamp) {
      if (lamp == own) {
        continue;
      }
      const auto uv = gman::sample2D(kLampSeed, static_cast<int>(element), static_cast<int>(lamp), k, count, 0u);
      addLampDraw(lamps[lamp], point, uv, env, sides);
    }
    const auto share = point.weight / area;
    direct[0] = direct[0] + share * sides[0];
    direct[1] = direct[1] + share * sides[1];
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

// Every side's first shot, its bounce rho * H_d and its glow tau * H_d of the opposite side, and the
// scene's total direct power, the sum of max-channel(bounce + glow) A_i.
gman::WideReal initializeUnshot(std::vector<GMANColor> const& reflectance, std::vector<GMANColor> const& transmittance,
                                std::vector<GMANColor> const& direct, std::vector<gman::Real> const& areas,
                                std::vector<gman::RadiosityShot>& unshot) {
  auto directPower = gman::WideReal{0};
  for (auto side = std::size_t{0}; side < unshot.size(); ++side) {
    const auto element = side / 2;
    unshot[side] = {reflectance[element] * direct[side], transmittance[element] * direct[oppositeSide(side)]};
    directPower += maxChannel(unshot[side].radiosity()) * areas[element];
  }
  return directPower;
}

// The sides of one round's shots, and the summed unshot power over every side before them.
struct RadiosityRound {
  std::vector<std::size_t> sides;
  gman::WideReal unshotPower = 0;
};

// Up to limit of the sides with unshot power, max-channel(unshot) * A_i, those of largest power first,
// ties broken by lowest side index (lowest element, then front).
RadiosityRound pickRound(std::vector<gman::RadiosityShot> const& unshot, std::vector<gman::Real> const& areas,
                         std::size_t limit) {
  auto round = RadiosityRound();
  auto powers = std::vector<gman::WideReal>(unshot.size());
  for (auto side = std::size_t{0}; side < unshot.size(); ++side) {
    powers[side] = maxChannel(unshot[side].radiosity()) * areas[side / 2];
    round.unshotPower += powers[side];
    if (powers[side] > 0) {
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

// What each of sides has yet to send, in their order, leaving them with nothing.
std::vector<gman::RadiosityShot> takeShots(std::vector<std::size_t> const& sides,
                                           std::vector<gman::RadiosityShot>& unshot) {
  auto shots = std::vector<gman::RadiosityShot>();
  shots.reserve(sides.size());
  for (const auto side : sides) {
    shots.push_back(std::exchange(unshot[side], {}));
  }
  return shots;
}

// The bounce light that the surfaces have absorbed: over every side, the largest channel of its H_ind,
// times its area, times what rho + tau leaves of 1 in their largest channel, never below 0.
gman::WideReal absorbedPower(std::vector<GMANColor> const& indirect, std::vector<GMANColor> const& reflectance,
                             std::vector<GMANColor> const& transmittance, std::vector<gman::Real> const& areas) {
  auto absorbed = gman::WideReal{0};
  for (auto side = std::size_t{0}; side < indirect.size(); ++side) {
    const auto element = side / 2;
    const auto scattered = maxChannel(reflectance[element] + transmittance[element]);
    const auto kept = std::max(1 - scattered, gman::WideReal{0});
    absorbed += maxChannel(indirect[side]) * areas[element] * kept;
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

// Logs a solve's shooting progress when enabled, read before each round: after a
// round, on each new whole-percent high-water mark of how far the logarithm of
// the progress has travelled from its first value to 0, since unshot power can
// rise over a round, and whenever the heartbeat is due. Progress is the unshot
// power over the amount that stops the solve, falling to 1. The fall of its
// logarithm, the seconds and the shots a round takes are gman::latestHalfSlope's
// of the readings.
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
    if (percent <= highWater && !beat.due()) {
      return;
    }
    highWater = std::max(highWater, percent);
    beat.mark();
    logShooting(shots, unshotPower / directPower);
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
    const auto elapsed = std::chrono::duration<gman::Real>(secondsAfter.back());
    const auto perShot = gman::latestHalfSlope(secondsAfter) / gman::latestHalfSlope(shotsAfter);
    logWrite(
        LOGLVL_VERBOSE,
        std::format("Radiosity: {}% ({} shots at {:.3g} s/shot, {:.3g} of the direct power unshot), {} elapsed, {}",
                    highWater, shots, perShot, unshotFraction, gman::formatDuration(wholeSeconds(elapsed)),
                    timeLeft(shots, perShot)));
  }

  // How a shooting line ends: the time left to whichever comes first of
  // convergence and the shot cap.
  std::string timeLeft(std::size_t shots, gman::Real perShot) const {
    const auto fall = -gman::latestHalfSlope(logProgressAfter);
    if (!(fall > 0)) {
      return "estimating time left";
    }
    const auto roundsToConverge = logProgressAfter.back() / fall;
    const auto toConverge = roundsToConverge * gman::latestHalfSlope(shotsAfter);
    const auto toCap = static_cast<gman::Real>(shotCap - shots);
    const auto remaining = std::min(toConverge, toCap);
    const auto left = std::chrono::seconds{static_cast<std::int64_t>(remaining * perShot)};
    if (toConverge > toCap) {
      return std::format("~{} left until the shot cap ends the solve at this rate", gman::formatDuration(left));
    }
    return std::format("~{} left for ~{} more shots", gman::formatDuration(left), std::llround(remaining));
  }

  bool enabled;
  gman::Real directPower;
  Heartbeat beat;
  int highWater = 0;
  std::size_t shotCap = 0;
  std::vector<gman::Real> logProgressAfter;
  std::vector<gman::Real> secondsAfter;
  std::vector<gman::Real> shotsAfter;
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

  void fired(std::size_t shotsBefore, RadiosityRound const& round, std::vector<gman::RadiosityShot> const& shots,
             std::vector<gman::Real> const& areas, gman::Real directPower) const {
    if (!enabled) {
      return;
    }
    const auto unshotFraction = static_cast<gman::Real>(round.unshotPower) / directPower;
    const auto seconds = secondsSince(start).count() / static_cast<gman::Real>(shots.size());
    for (auto shot = std::size_t{0}; shot < shots.size(); ++shot) {
      const auto side = round.sides[shot];
      const auto share = maxChannel(shots[shot].radiosity()) * areas[side / 2] / round.unshotPower;
      debug("Radiosity: trace: shot {} side {} share {:.3g} unshot {:.6g} seconds {:.4g}", shotsBefore + shot + 1, side,
            share, unshotFraction, seconds);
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

// A shot's side of a round: its element, the face it shoots from and that face's samples.
struct RadiosityShooter {
  std::size_t element = 0;
  GMANRadiositySide side = GMANRadiositySide::front;
  bool shootsItself = false;
  std::vector<gman::RadiositySample> samples;
};

RadiosityShooter placeShooter(GMANRadiosityMesh const& mesh, std::size_t shooterSide, gman::Real area,
                              std::size_t samples) {
  const auto element = shooterSide / 2;
  auto const side = static_cast<GMANRadiositySide>(shooterSide % 2);
  const auto shootsItself = !isPolygon(mesh.getElementPrimitive(element));
  return {element, side, shootsItself, gman::placeRadiositySamples(mesh, element, area, samples)};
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

Real latestHalfSlope(std::span<Real const> after) {
  const auto last = after.size() - 1;
  const auto first = last / 2;
  return (after[last] - after[first]) / static_cast<Real>(last - first);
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
                                              std::vector<gman::RadiosityReceiver>& receivers, bool progress,
                                              std::chrono::duration<gman::Real> heartbeat) {
  auto receiverProgress = ReceiverProgress(progress, heartbeat);
  gman::parallelFor(
      static_cast<int>(receivers.size()),
      [&](int index, int) {
        const auto element = static_cast<std::size_t>(index);
        receivers[element] = gman::radiosityReceiver(mesh, element);
        solution.areas[element] = gman::radiosityElementArea(mesh, element, samples);
        const auto points = gman::placeRadiositySamples(mesh, element, solution.areas[element], samples);
        const auto direct = directIrradiance(mesh, element, solution.areas[element], points, lamps, occluder);
        solution.direct[sideIndex(element, GMANRadiositySide::front)] = direct[0];
        solution.direct[sideIndex(element, GMANRadiositySide::back)] = direct[1];
      },
      workers, [&](int done) { receiverProgress.found(static_cast<std::size_t>(done), receivers.size()); });
  receiverProgress.finished(receivers.size());
}

void GMANRadiositySolver::fireRound(GMANRadiosityMesh const& mesh, GMANRayOccluder const& occluder,
                                    std::vector<gman::RadiosityReceiver> const& receivers,
                                    std::vector<GMANColor> const& reflectance,
                                    std::vector<GMANColor> const& transmittance, std::size_t samples,
                                    std::vector<std::size_t> const& sides,
                                    std::vector<gman::RadiosityShot> const& shots, GMANRadiositySolution& solution,
                                    std::vector<gman::RadiosityShot>& unshot, int workers) {
  auto shooters = std::vector<RadiosityShooter>();
  shooters.reserve(sides.size());
  for (const auto side : sides) {
    shooters.push_back(placeShooter(mesh, side, solution.areas[side / 2], samples));
  }
  gman::parallelFor(
      static_cast<int>(receivers.size()),
      [&](int index, int) {
        auto const receiver = static_cast<std::size_t>(index);
        for (auto k = std::size_t{0}; k < shooters.size(); ++k) {
          auto const& shooter = shooters[k];
          if (receiver == shooter.element && !shooter.shootsItself) {
            continue;
          }
          const auto factors = gman::radiosityFormFactors(occluder, receivers[receiver], shooter.samples, shooter.side);
          const auto radiosity = shots[k].radiosity();
          for (auto arrival = std::size_t{0}; arrival < 2; ++arrival) {
            const auto side = 2 * receiver + arrival;
            solution.indirect[side] = solution.indirect[side] + shots[k].bounce * factors[arrival];
            solution.glow[side] = solution.glow[side] + shots[k].glow * factors[arrival];
            const auto gained = radiosity * factors[arrival];
            unshot[side].bounce = unshot[side].bounce + reflectance[receiver] * gained;
            auto& through = unshot[oppositeSide(side)].bounce;
            through = through + transmittance[receiver] * gained;
          }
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

  auto receivers = std::vector<gman::RadiosityReceiver>(elementCount);
  initializeReceivers(mesh, occluder, lamps, samples, workers, solution, receivers, progress, heartbeat);

  auto unshot = std::vector<gman::RadiosityShot>(sideCount);
  const auto directPower = initializeUnshot(reflectance, transmittance, solution.direct, solution.areas, unshot);
  auto shooting = ShootingProgress(progress, static_cast<gman::Real>(directPower), heartbeat);
  if (directPower <= 0) {
    shooting.noDirectPower();
    return solution;
  }

  const auto shotCap = kMaxShotsPerSide * sideCount;
  shooting.started(elementCount, sideCount, shotCap);
  auto trace = ShotTrace();
  for (;;) {
    const auto roundLimit = std::min(kShotsPerRound, shotCap - solution.shotCount);
    const auto round = pickRound(unshot, solution.areas, roundLimit);
    const auto absorbed = absorbedPower(solution.indirect, reflectance, transmittance, solution.areas);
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
      throw GMANError(RIE_MATH, RIE_ERROR, "the light is not finite");
    }

    trace.begin();
    const auto shots = takeShots(round.sides, unshot);
    fireRound(mesh, occluder, receivers, reflectance, transmittance, samples, round.sides, shots, solution, unshot,
              workers);
    trace.fired(solution.shotCount, round, shots, solution.areas, static_cast<gman::Real>(directPower));
    solution.shotCount += shots.size();
  }

  shooting.stopped(solution.shotCount, solution.shotCapReached);
  const auto finalizeStart = std::chrono::steady_clock::now();
  solution.nodeIndirect = nodeIndirectMeans(mesh, nodeGroupRoots(mesh), solution.areas, solution.indirect);
  shooting.averaged(finalizeStart);
  return solution;
}
