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
 * A dome light is shadowed wherever diffuse() runs with an occluder whose
 * domeLightSamples() is positive. A Lambert surface under radiance L reflects
 * its albedo times L times V, where V is the cosine-weighted fraction of the
 * dome light that is visible about the shading normal. The test measures V in
 * process and compares it with the closed form for a floor point beside a
 * vertical wall of height h and half-width W, with d the distance from the
 * plane of the wall and x the position along it:
 *
 *   s = sqrt(d^2 + h^2), Fc(a) = (atan(a / d) - (d / s) atan(a / s)) / 2 pi,
 *   V = 1 - Fc(W - x) - Fc(W + x).
 *
 * The result of c shadow rays must lie within 5 sigma of the closed form, with
 * sigma = sqrt(V (1 - V) / c) times the scale of the result, a bound that a
 * stratified pattern stays under. The mean of n results must lie within
 * 5 sqrt(sum sigma^2) / n. Each check prints its worst point in sigma and its
 * mean residual.
 *
 * In core, the result is exactly L for a convex sphere and for an open floor.
 * It is the closed form for a floor beside an opaque wall and for a floor
 * beside a wall of Os 0.5. With 1 ray and with 3 rays it is a whole multiple of
 * L / c. Two evaluations of one point are bit-identical. A normal bent from N
 * has a result between 0 and L. gman::shade passes the dome light to an
 * occluder whose domeLightSamples() is 4 (with and without a shadow origin) and
 * to one whose domeLightSamples() is 0. The GMANRadiositySolver result is the
 * closed form on the up-facing side of a floor and L on its open back. The ray
 * tracer result is rho L on a sphere and rho L V on every pixel of a floor
 * beside a wall, with and without an area light under the floor.
 *
 * Option "raytracer" "integer lightsamples" sets the number of dome light rays.
 * A warning is logged for an invalid value, and the default applies. Option
 * "raytracer" "integer arealightsamples" sets no count. One warning that names
 * lightsamples is logged when a frame names it. The image is the same at any
 * worker count. With the radiosity pass on, the indirect term uses the ray count
 * of lightsamples.
 */

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <numbers>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "check.h"
#include "exposurescene.h"
#include "gmancolor.h"
#include "gmanemitter.h"
#include "gmanframebuffer.h"
#include "gmanlightsourcemgr.h"
#include "gmanlog.h"
#include "gmanmath.h"
#include "gmanmatrix4.h"
#include "gmanocclude.h"
#include "gmanoptions.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanradiositymesh.h"
#include "gmanradiositysolver.h"
#include "gmanray.h"
#include "gmanraybvh.h"
#include "gmanraydisk.h"
#include "gmanrayoccluder.h"
#include "gmanraypolygon.h"
#include "gmanraysphere.h"
#include "gmanraytracerenderer.h"
#include "gmanshaderenvironment.h"
#include "gmanshading.h"
#include "gmantexture.h"
#include "gmantransform.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "maketransform.h"
#include "pathtracerscene.h"
#include "ri.h"

namespace {

constexpr double kSigmas = 5.0;
constexpr double kLiftFadeEnd = 0.1;
constexpr double kLiftFadeTolerance = 1.0e-6;
constexpr std::uint32_t kProbeRays = 1024;
constexpr std::uint32_t kFrameRays = 256;
constexpr std::uint32_t kOneRay = 1;
constexpr std::uint32_t kThreeRays = 3;
constexpr std::uint32_t kStubRays = 4;
constexpr std::uint32_t kFewRays = 4;
constexpr std::uint32_t kPatternRays = 16;

constexpr RtFloat kRadianceRed = 0.8f;
constexpr RtFloat kRadianceGreen = 0.5f;
constexpr RtFloat kRadianceBlue = 0.2f;
constexpr RtFloat kReflectance = 0.6f;
constexpr RtFloat kHalfOpacity = 0.5f;
constexpr RtFloat kBendDegrees = 40.0f;
constexpr RtFloat kPatternX = 0.25f;
constexpr RtFloat kPatternY = 0.5f;
constexpr RtFloat kPatternZ = -1.0f;
constexpr RtFloat kPatternStep = 0.5f;

constexpr RtFloat kCoreHalfWidth = 4.0f;
constexpr RtFloat kCoreHeight = 2.0f;
constexpr double kCoreDistances[] = {1.0, 1.5, 2.0, 3.0, 4.0};
constexpr double kCoreOffsets[] = {0.0, 1.0, 2.5, 3.5, 5.0};
constexpr std::size_t kLeastProbes = 16;
constexpr double kNearestRatio = 0.5;
constexpr double kFarthestRatio = 2.0;

constexpr RtFloat kSphereRadius = 1.0f;
constexpr RtFloat kSphereAimX = 0.3f;
constexpr RtFloat kSphereAimY = 0.2f;
constexpr RtFloat kSphereAimFrom = -5.0f;
constexpr RtFloat kFloorAimX = 0.3f;
constexpr RtFloat kFloorAimZ = -0.7f;

constexpr RtFloat kSolverHalfWidth = 6.0f;
constexpr RtFloat kSolverDepth = 4.0f;
constexpr RtFloat kSolverElementEdge = 1.0f;

constexpr int kFrameResolution = 48;
constexpr RtFloat kFrameWallHalfWidth = 6.0f;
constexpr RtFloat kFrameWallHeight = 6.0f;
constexpr RtFloat kPixelCentre = 0.5f;
constexpr std::size_t kLeastFramePixels = 400;
constexpr RtFloat kEmitterTiltDegrees = 90.0f;
constexpr RtFloat kEmitterY = -6.0f;
constexpr RtFloat kEmitterZ = 9.0f;
constexpr RtFloat kEmitterRadius = 3.0f;
constexpr RtFloat kEmitterRadiance = 20.0f;
constexpr RtFloat kEmitterProbeX = 1.0f;
constexpr RtFloat kEmitterProbeU = 0.3f;
constexpr RtFloat kEmitterProbeV = 0.7f;

constexpr int kOptionResolution = 24;
constexpr int kThreeWorkers = 3;
constexpr int kOneWorker = 1;

constexpr int kPassResolution = 24;
constexpr RtFloat kPassElementSize = 2.8f;
constexpr RtFloat kPassReflectance = 0.5f;
constexpr double kPassLeastDifference = 1e-4;

const auto kUp = GMANVector(0.0f, 1.0f, 0.0f);
const auto kUpNormal = GMANNormal(0.0f, 1.0f, 0.0f);
const auto kTiltedNormal = GMANNormal(0.9805807f, 0.1961161f, 0.0f);

constexpr char const* kRenderLog = "domelightshadow_render.log";
constexpr char const* kUnsupportedWarning =
    "gmanraytracer: Option \"raytracer\" \"arealightsamples\" is no longer supported; use \"lightsamples\".";
constexpr char const* kInvalidWarning = "gmanraytracer: Option \"raytracer\" \"lightsamples\" must be an integer of "
                                        "at least 1; using 4 for area lights and 16 for the dome.";

GMANColor radiance() { return GMANColor(kRadianceRed, kRadianceGreen, kRadianceBlue); }

GMANLight domeLight() { return GMANLight(GMAN_LIGHT_DOME, radiance(), GMANPoint(), GMANVector()); }

double domeChannel(int c) { return channel(radiance(), c); }

double fromStrip(double a, double d, double h) {
  const auto s = std::sqrt(d * d + h * h);
  return (std::atan(a / d) - (d / s) * std::atan(a / s)) / (2.0 * std::numbers::pi);
}

double visibleFraction(double d, double h, double halfWidth, double x) {
  return 1.0 - fromStrip(halfWidth - x, d, h) - fromStrip(halfWidth + x, d, h);
}

bool sameColor(GMANColor const& a, GMANColor const& b) {
  const RtFloat left[3] = {a.getRed(), a.getGreen(), a.getBlue()};
  const RtFloat right[3] = {b.getRed(), b.getGreen(), b.getBlue()};
  return std::memcmp(left, right, sizeof(left)) == 0;
}

bool colorNear(GMANColor const& a, GMANColor const& b, double tolerance) {
  for (auto c = 0; c < 3; ++c) {
    if (std::fabs(channel(a, c) - channel(b, c)) > tolerance) {
      return false;
    }
  }
  return true;
}

struct Reading {
  double value;
  double expected;
  double sigma;
};

Reading readingOf(double value, double expected, double scale, double visible, std::uint32_t rays) {
  return {value, expected, scale * std::sqrt(visible * (1.0 - visible) / static_cast<double>(rays))};
}

void checkReadings(std::string const& label, std::vector<Reading> const& readings) {
  auto worst = 0.0;
  auto residual = 0.0;
  auto variance = 0.0;
  for (auto const& reading : readings) {
    worst = std::fmax(worst, std::fabs(reading.value - reading.expected) / reading.sigma);
    residual += reading.value - reading.expected;
    variance += reading.sigma * reading.sigma;
  }
  const auto count = static_cast<double>(readings.size());
  const auto meanResidual = residual / count;
  const auto meanSigma = std::sqrt(variance) / count;
  std::printf("%s: %zu readings, worst point %.2f sigma, mean residual %+.3e (%+.2f sigma of the mean)\n",
              label.c_str(), readings.size(), worst, meanResidual, meanResidual / meanSigma);
  check(!readings.empty(), label + ": there are readings");
  check(worst <= kSigmas, label + ": every reading is within 5 sigma of its closed form");
  check(std::fabs(meanResidual) <= kSigmas * meanSigma,
        label + ": the mean residual is within 5 sigma of the mean of 0");
}

struct Probe {
  double distance;
  double offset;
  double visible;
};

std::vector<Probe> coreProbes() {
  auto probes = std::vector<Probe>();
  for (auto const distance : kCoreDistances) {
    for (auto const offset : kCoreOffsets) {
      probes.push_back({distance, offset, visibleFraction(distance, kCoreHeight, kCoreHalfWidth, offset)});
    }
  }
  return probes;
}

GMANPoint floorPoint(Probe const& probe) {
  return GMANPoint(static_cast<RtFloat>(probe.offset), 0.0f, static_cast<RtFloat>(-probe.distance));
}

gman::Owned<GMANRayPolygon> polygonOf(std::vector<GMANPoint> corners, gman::Appearance const& look) {
  auto polygon = gman::make<GMANRayPolygon>(std::move(corners), GMANParameterList());
  polygon->setAppearance(look);
  return polygon;
}

gman::Appearance opacityOf(RtFloat opacity) {
  auto look = gman::Appearance();
  look.Os = GMANColor(opacity, opacity, opacity);
  return look;
}

std::vector<GMANPoint> coreWall() {
  return {GMANPoint(-kCoreHalfWidth, 0.0f, 0.0f), GMANPoint(-kCoreHalfWidth, kCoreHeight, 0.0f),
          GMANPoint(kCoreHalfWidth, kCoreHeight, 0.0f), GMANPoint(kCoreHalfWidth, 0.0f, 0.0f)};
}

std::vector<GMANPoint> coreFloor() {
  return {GMANPoint(-kSolverHalfWidth, 0.0f, -kSolverDepth), GMANPoint(-kSolverHalfWidth, 0.0f, 0.0f),
          GMANPoint(kSolverHalfWidth, 0.0f, 0.0f), GMANPoint(kSolverHalfWidth, 0.0f, -kSolverDepth)};
}

struct Scene {
  GMANWorld world;
  GMANRayBVH bvh;

  explicit Scene(GMANWorld frozen) : world(std::move(frozen)) { bvh.build(world); }
};

Scene wallScene(RtFloat opacity) {
  auto builder = gman::WorldBuilder();
  builder.add(polygonOf(coreWall(), opacityOf(opacity)));
  return Scene(std::move(builder).freeze());
}

Scene floorScene() {
  auto builder = gman::WorldBuilder();
  builder.add(polygonOf(coreFloor(), opacityOf(1.0f)));
  return Scene(std::move(builder).freeze());
}

GMANSurfaceEnv envAt(GMANPoint const& point, GMANVector const& up, GMANLight const& dome,
                     gman::Occluder const& occluder) {
  auto env = GMANSurfaceEnv();
  env.P = point;
  env.N = GMANNormal(up.getX(), up.getY(), up.getZ());
  env.Ng = env.N;
  env.lights = {&dome};
  env.occluder = &occluder;
  return env;
}

void checkOpenPoints() {
  const auto dome = domeLight();

  auto builder = gman::WorldBuilder();
  builder.add(gman::make<GMANRaySphere>(kSphereRadius, -kSphereRadius, kSphereRadius, 360.0f, GMANParameterList()));
  const auto sphere = Scene(std::move(builder).freeze());
  const auto occluder = GMANRayOccluder(sphere.bvh);
  const auto ray = GMANRay(GMANPoint(kSphereAimX, kSphereAimY, kSphereAimFrom), GMANVector(0.0f, 0.0f, 1.0f),
                           RI_EPSILON, RI_INFINITY);
  auto hit = GMANHit();
  auto const* primitive = static_cast<GMANRayPrimitive const*>(nullptr);
  check(sphere.bvh.nearestHit(ray, hit, primitive), "convex sphere setup: the ray meets the sphere");
  const auto point = gman::hitSurfacePoint(ray, hit);
  const auto normal = GMANVector(point.N.getX(), point.N.getY(), point.N.getZ());
  auto onSphere = envAt(point.P, normal, dome, occluder);
  onSphere.Ng = point.Ng;
  onSphere.surfaceMagnitude = point.surfaceMagnitude;
  check(sameColor(onSphere.diffuse(normal), radiance()), "diffuse() at a point on a convex sphere is L exactly");

  const auto floor = floorScene();
  const auto open = GMANRayOccluder(floor.bvh);
  const auto onFloor = envAt(GMANPoint(kFloorAimX, 0.0f, kFloorAimZ), kUp, dome, open);
  check(sameColor(onFloor.diffuse(kUp), radiance()), "diffuse() at an open floor point is L exactly");
}

void checkClosedForm() {
  check(std::fabs(visibleFraction(1.0, 1.0, 4.0, 0.0) - 0.85504) < 1e-5,
        "closed form: d = h = 1, W = 4, x = 0 is 0.85504");
  check(std::fabs(visibleFraction(1.0, 2.0, 4.0, 3.5) - 0.80414) < 1e-5,
        "closed form: d = 1, h = 2, W = 4, x = 3.5 is 0.80414");
  check(std::fabs(visibleFraction(1.0, 1.0, 2.0, 3.0) - 0.982907) < 1e-6,
        "closed form: d = h = 1, W = 2, x = 3 is 0.982907");
  const auto probes = coreProbes();
  const auto [nearest, farthest] = std::minmax_element(
      probes.begin(), probes.end(), [](Probe const& a, Probe const& b) { return a.distance < b.distance; });
  check(probes.size() >= kLeastProbes && nearest->distance / kCoreHeight == kNearestRatio &&
            farthest->distance / kCoreHeight == kFarthestRatio,
        "core probes: at least 16 floor points, d / h from 0.5 to 2");
}

void checkWall(std::string const& label, RtFloat opacity) {
  const auto scene = wallScene(opacity);
  const auto occluder = GMANRayOccluder(scene.bvh, kProbeRays);
  const auto dome = domeLight();
  const auto probes = coreProbes();
  for (auto c = 0; c < 3; ++c) {
    auto readings = std::vector<Reading>();
    for (auto const& probe : probes) {
      const auto env = envAt(floorPoint(probe), kUp, dome, occluder);
      const auto expected = domeChannel(c) * (1.0 - (1.0 - probe.visible) * opacity);
      readings.push_back(readingOf(channel(env.diffuse(kUp), c), expected, domeChannel(c), probe.visible, kProbeRays));
    }
    checkReadings(label + ", " + channelName(c), readings);
  }
}

void checkWholeMultiples() {
  const auto scene = wallScene(1.0f);
  const auto dome = domeLight();
  const auto probes = coreProbes();
  auto between = false;
  for (auto const rays : {kOneRay, kThreeRays}) {
    const auto occluder = GMANRayOccluder(scene.bvh, rays);
    auto worst = 0.0;
    for (auto const& probe : probes) {
      const auto env = envAt(floorPoint(probe), kUp, dome, occluder);
      const auto reading = env.diffuse(kUp);
      for (auto c = 0; c < 3; ++c) {
        const auto count = channel(reading, c) * static_cast<double>(rays) / domeChannel(c);
        worst = std::fmax(worst, std::fabs(count - std::round(count)));
        between = between || (rays == kThreeRays && c == 0 && count > kFloatTolerance &&
                              count < static_cast<double>(rays) - kFloatTolerance);
      }
    }
    std::printf("%u shadow rays: worst distance from a whole multiple of L / c %.3e\n", rays, worst);
    check(worst <= kFloatTolerance, std::to_string(rays) + " shadow rays give whole multiples of L / c");
  }
  check(between, "3 shadow rays give a result strictly between 0 and L at some point");
}

void checkConstructorCounts() {
  const auto scene = wallScene(1.0f);
  const auto matrix = GMANMatrix4();
  check(GMANRayOccluder(scene.bvh).domeLightSamples() == gman::kDefaultDomeLightSamples,
        "a bvh-only occluder has the default dome light count");
  check(GMANRayOccluder(scene.bvh, kThreeRays).domeLightSamples() == kThreeRays,
        "a bvh-only occluder has the dome light count it was built with");
  check(GMANRayOccluder(scene.bvh, matrix).domeLightSamples() == gman::kDefaultDomeLightSamples,
        "a shading occluder has the default dome light count");
  check(GMANRayOccluder(scene.bvh, matrix, kThreeRays).domeLightSamples() == kThreeRays,
        "a shading occluder has the dome light count it was built with");
}

void checkDeterminism() {
  const auto scene = wallScene(1.0f);
  const auto occluder = GMANRayOccluder(scene.bvh);
  const auto dome = domeLight();
  const auto probes = coreProbes();
  auto identical = true;
  for (auto const& probe : probes) {
    const auto env = envAt(floorPoint(probe), kUp, dome, occluder);
    identical = identical && sameColor(env.diffuse(kUp), env.diffuse(kUp));
  }
  check(identical, "diffuse() at every probe point is bit-identical across two evaluations");
}

void checkBentNormal() {
  const auto scene = floorScene();
  const auto occluder = GMANRayOccluder(scene.bvh);
  const auto dome = domeLight();
  const auto env = envAt(GMANPoint(kFloorAimX, 0.0f, kFloorAimZ), kUp, dome, occluder);
  const auto bend = GMANRadians(kBendDegrees);
  const auto bent = env.diffuse(GMANVector(std::sin(bend), std::cos(bend), 0.0f));
  auto between = true;
  for (auto c = 0; c < 3; ++c) {
    between = between && channel(bent, c) > 0.0 && channel(bent, c) < domeChannel(c);
  }
  std::printf("bent normal: reads (%.6f, %.6f, %.6f) of L = (%.1f, %.1f, %.1f)\n", channel(bent, 0), channel(bent, 1),
              channel(bent, 2), domeChannel(0), domeChannel(1), domeChannel(2));
  check(between, "under an open sky a normal bent from N has a result strictly between 0 and L");
  check(sameColor(env.diffuse(kUp), radiance()), "under an open sky a normal parallel to N has the result L");
  check(sameColor(env.diffuse(GMANVector(0.0f, 2.0f, 0.0f)), radiance()),
        "under an open sky a longer normal parallel to N has the result L");
}

class StubOccluder : public gman::Occluder {
public:
  explicit StubOccluder(std::uint32_t rays) : rays(rays) {}

  GMANColor transmission(GMANLight const& /*light*/, GMANPoint const& P, GMANVector const& towardLight,
                         GMANVector const& /*Ng*/, RtFloat distance, RtFloat /*surfaceMagnitude*/) const override {
    ++calls;
    infinite = infinite && distance == RI_INFINITY;
    origins.push_back(P);
    directions.push_back(towardLight);
    return GMANColor(0.0f, 0.0f, 0.0f);
  }

  std::uint32_t domeLightSamples() const override { return rays; }

  mutable std::uint32_t calls = 0;
  mutable bool infinite = true;
  mutable std::vector<GMANPoint> origins;
  mutable std::vector<GMANVector> directions;

private:
  std::uint32_t rays;
};

using Directions = std::vector<GMANVector>;

Directions directionsAt(GMANPoint const& point) {
  const auto dome = domeLight();
  const auto stub = StubOccluder(kPatternRays);
  const auto env = envAt(point, kUp, dome, stub);
  static_cast<void>(env.diffuse(kUp));
  return stub.directions;
}

bool sameDirections(Directions const& a, Directions const& b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (auto i = std::size_t{0}; i < a.size(); ++i) {
    if (a[i].getX() != b[i].getX() || a[i].getY() != b[i].getY() || a[i].getZ() != b[i].getZ()) {
      return false;
    }
  }
  return true;
}

void checkPointPatterns() {
  const auto base = GMANPoint(kPatternX, kPatternY, kPatternZ);
  const auto first = directionsAt(base);
  check(first.size() == kPatternRays,
        "point patterns: a point draws as many directions as the occluder's domeLightSamples()");
  check(sameDirections(first, directionsAt(base)), "point patterns: one point draws the same directions twice");

  const auto moved = std::vector<std::pair<char const*, GMANPoint>>{
      {"z", GMANPoint(kPatternX, kPatternY, kPatternZ + kPatternStep)},
      {"x", GMANPoint(kPatternX + kPatternStep, kPatternY, kPatternZ)},
      {"y", GMANPoint(kPatternX, kPatternY + kPatternStep, kPatternZ)},
  };
  for (auto const& [axis, point] : moved) {
    const auto label = std::string("point patterns: points that differ only in ") + axis;
    const auto drawn = directionsAt(point);
    check(!sameDirections(first, drawn), label + " draw different directions");
    check(sameDirections(drawn, directionsAt(point)), label + " each draw the same directions twice");
  }
}

double liftWeight(GMANVector const& towardLight) {
  const auto length = std::sqrt(static_cast<double>(towardLight.getX()) * towardLight.getX() +
                                static_cast<double>(towardLight.getY()) * towardLight.getY() +
                                static_cast<double>(towardLight.getZ()) * towardLight.getZ());
  const auto cosine = towardLight.getY() / length;
  if (cosine <= 0.0) {
    return 1.0;
  }
  if (cosine >= kLiftFadeEnd) {
    return 0.0;
  }
  return 1.0 - cosine / kLiftFadeEnd;
}

bool startsAtItsFade(GMANPoint const& origin, GMANVector const& towardLight, GMANPoint const& hit,
                     GMANPoint const& shadowOrigin) {
  const auto weight = liftWeight(towardLight);
  if (weight == 1.0) {
    return origin == shadowOrigin;
  }
  if (weight == 0.0) {
    return origin == hit;
  }
  for (auto axis = std::size_t{0}; axis < 3; ++axis) {
    const auto expected = hit[axis] + weight * (shadowOrigin[axis] - hit[axis]);
    if (std::fabs(origin[axis] - expected) > kLiftFadeTolerance) {
      return false;
    }
  }
  return true;
}

void checkShadeLeg(std::uint32_t rays, bool withOrigin, GMANNormal const& shading, char const* normalName) {
  const auto dome = domeLight();
  const auto look = matteAppearance(0.0f, 1.0f, kReflectance, {&dome});
  const auto lit = GMANColor(kReflectance * kRadianceRed, kReflectance * kRadianceGreen, kReflectance * kRadianceBlue);
  const auto shadowOrigin = GMANPoint(0.0f, 0.1f, 0.0f);
  const auto stub = StubOccluder(rays);
  auto point = gman::SurfacePoint();
  point.N = shading;
  point.Ng = kUpNormal;
  point.I = GMANVector(0.0f, -1.0f, 0.0f);
  if (withOrigin) {
    point.shadowOrigin = shadowOrigin;
  }
  const auto result = gman::shade(look, point, GMANMatrix4(), &stub, nullptr, nullptr);
  const auto label = std::to_string(rays) + " dome light samples " + (withOrigin ? "with" : "without") +
                     " a shadow origin, " + normalName;
  if (rays == 0) {
    check(colorNear(result.Ci, lit, kFloatTolerance), "shade, " + label + ": the matte colour is Kd Cs L");
    check(stub.calls == 0, "shade, " + label + ": the occluder is not called");
    return;
  }
  check(colorNear(result.Ci, GMANColor(0.0f, 0.0f, 0.0f), kFloatTolerance),
        "shade, " + label + ": a black transmission gives black");
  check(stub.calls == rays && stub.infinite, "shade, " + label + ": one transmission per direction, at infinity");
  auto routed = stub.origins.size() == stub.directions.size();
  for (auto i = std::size_t{0}; routed && i < stub.origins.size(); ++i) {
    if (withOrigin) {
      routed = startsAtItsFade(stub.origins[i], stub.directions[i], point.P, shadowOrigin);
    } else {
      routed = stub.origins[i].getY() == 0.0f;
    }
  }
  check(routed, "shade, " + label + ": every direction starts at the origin its fade selects");
}

void checkShade() {
  for (auto const rays : {kStubRays, std::uint32_t{0}}) {
    for (auto const withOrigin : {false, true}) {
      checkShadeLeg(rays, withOrigin, kUpNormal, "an upright shading normal");
    }
  }
  checkShadeLeg(kStubRays, true, kTiltedNormal, "a tilted shading normal");
}

void checkRadiositySolver() {
  const auto dome = domeLight();
  auto look = opacityOf(1.0f);
  look.lights = {&dome};
  auto builder = gman::WorldBuilder();
  auto floorOwner = polygonOf(coreFloor(), look);
  auto* const floorPrimitive = floorOwner.get();
  builder.add(std::move(floorOwner));
  builder.add(polygonOf(coreWall(), look));
  const auto scene = Scene(std::move(builder).freeze());
  const auto occluder = GMANRayOccluder(scene.bvh, kProbeRays);

  auto mesh = GMANRadiosityMesh();
  mesh.build(scene.world, kSolverElementEdge);
  const auto count = mesh.getElementCount();
  const auto reflectance = std::vector<GMANColor>(count, GMANColor(0.0f, 0.0f, 0.0f));
  const auto solution = GMANRadiositySolver().solve(mesh, occluder, reflectance);

  auto up = std::vector<std::vector<Reading>>(3);
  auto openBelow = true;
  auto floorElements = std::size_t{0};
  for (auto element = std::size_t{0}; element < count; ++element) {
    if (mesh.getElementPrimitive(element) != floorPrimitive) {
      continue;
    }
    ++floorElements;
    const auto receiver = gman::radiosityReceiver(mesh, element);
    const auto upSide = receiver.N.getY() > 0.0f ? GMANRadiositySide::front : GMANRadiositySide::back;
    const auto downSide = upSide == GMANRadiositySide::front ? GMANRadiositySide::back : GMANRadiositySide::front;
    const auto visible = visibleFraction(-static_cast<double>(receiver.P.getZ()), kCoreHeight, kCoreHalfWidth,
                                         static_cast<double>(receiver.P.getX()));
    const auto above = solution.getDirect(element, upSide);
    for (auto c = 0; c < 3; ++c) {
      up[static_cast<std::size_t>(c)].push_back(
          readingOf(channel(above, c), domeChannel(c) * visible, domeChannel(c), visible, kProbeRays));
    }
    openBelow = openBelow && colorNear(solution.getDirect(element, downSide), radiance(), kFloatTolerance);
  }
  check(floorElements >= kLeastProbes, "radiosity setup: the floor meshes into at least 16 elements");
  for (auto c = 0; c < 3; ++c) {
    checkReadings(std::string("radiosity direct, up-facing side, ") + channelName(c), up[static_cast<std::size_t>(c)]);
  }
  check(openBelow, "radiosity direct: the open back side of every floor element is L");
}

GMANWorld floorAndWall(gman::Appearance const& look, GMANLight const* emitter) {
  auto builder = gman::WorldBuilder();
  auto floor = buildFloor();
  floor->setAppearance(look);
  builder.add(std::move(floor));
  auto wall = wallAtDepth(kFloorZMax, kFrameWallHalfWidth, kFloorY, kFloorY + kFrameWallHeight);
  wall->setAppearance(look);
  builder.add(std::move(wall));
  if (emitter != nullptr) {
    auto place = GMANMatrix4();
    place = place * gman::rot<RtFloat>(GMANRadians(180.0f), 1.0f, 0.0f, 0.0f);
    place = place * gman::rot<RtFloat>(GMANRadians(kEmitterTiltDegrees), 1.0f, 0.0f, 0.0f);
    place = place * gman::trans<RtFloat>(0.0f, kEmitterY, kEmitterZ);
    auto disk = gman::make<GMANRayDisk>(0.0f, kEmitterRadius, 360.0f, GMANParameterList(), makeTransform(place));
    auto emitting = opacityOf(1.0f);
    emitting.areaLight = emitter;
    disk->setAppearance(emitting);
    builder.add(std::move(disk));
  }
  return std::move(builder).freeze();
}

GMANOptions frameOptions(int resolution, std::optional<int> rays) {
  auto options = exposureOptions(resolution, 1, 1);
  if (rays) {
    options.setNamedOption("raytracer", "lightsamples", std::vector<int>{*rays});
  }
  return options;
}

void checkFurnace() {
  const auto dome = domeLight();
  auto sphere = sphereOnAxis(kAmbientSphereRadius, kAmbientSphereDepth);
  sphere->setAppearance(matteAppearance(0.0f, 1.0f, kReflectance, {&dome}));
  auto builder = gman::WorldBuilder();
  builder.add(std::move(sphere));
  const auto world = std::move(builder).freeze();

  const auto options = exposureOptions(kAmbientResolution, 1, 1);
  auto frameBuffer = GMANFrameBuffer(kAmbientResolution, kAmbientResolution, options.getBackground());
  renderRayTracer(world, options, frameBuffer);

  for (auto c = 0; c < 3; ++c) {
    auto values = std::vector<double>();
    for (auto y = 0; y < kAmbientResolution; ++y) {
      for (auto x = 0; x < kAmbientResolution; ++x) {
        if (fullyCovered(frameBuffer, x, y)) {
          values.push_back(channel(frameBuffer.getPixel(x, y), c));
        }
      }
    }
    check(values.size() >= kMinCoveredPixels,
          std::string("furnace, ") + channelName(c) + ": enough pixels are covered");
    if (values.empty()) {
      continue;
    }
    const auto expected = static_cast<double>(kReflectance) * domeChannel(c);
    const auto error = largestRelativeError(values, expected);
    std::printf("furnace, %s: expected %.6f; worst pixel error %.3g over %zu pixels\n", channelName(c), expected, error,
                values.size());
    check(error <= kFloatTolerance, std::string("furnace, ") + channelName(c) + ": every pixel is rho L");
  }
}

void checkFloorFrame(std::string const& label, GMANWorld const& world, GMANOptions const& options) {
  auto frameBuffer = GMANFrameBuffer(kFrameResolution, kFrameResolution, options.getBackground());
  renderRayTracer(world, options, frameBuffer);
  auto view = exposureView(kFrameResolution);

  auto readings = std::vector<std::vector<Reading>>(3);
  for (auto y = 0; y < kFrameResolution; ++y) {
    for (auto x = 0; x < kFrameResolution; ++x) {
      if (!pixelMeasured(view, x, y)) {
        continue;
      }
      auto floorX = 0.0;
      auto floorZ = 0.0;
      const auto centre =
          view.cameraRay(static_cast<RtFloat>(x) + kPixelCentre, static_cast<RtFloat>(y) + kPixelCentre);
      if (!intersectFloorPlane(centre, floorX, floorZ)) {
        continue;
      }
      const auto visible =
          visibleFraction(static_cast<double>(kFloorZMax) - floorZ, kFrameWallHeight, kFrameWallHalfWidth, floorX);
      for (auto c = 0; c < 3; ++c) {
        const auto scale = static_cast<double>(kReflectance) * domeChannel(c);
        readings[static_cast<std::size_t>(c)].push_back(
            readingOf(channel(frameBuffer.getPixel(x, y), c), scale * visible, scale, visible, kFrameRays));
      }
    }
  }
  check(readings[0].size() >= kLeastFramePixels, label + ": at least 400 floor pixels are measured");
  for (auto c = 0; c < 3; ++c) {
    checkReadings(label + ", " + channelName(c), readings[static_cast<std::size_t>(c)]);
  }
}

void checkRayTracerWall() {
  const auto dome = domeLight();
  const auto look = matteAppearance(0.0f, 1.0f, kReflectance, {&dome});
  const auto options = frameOptions(kFrameResolution, static_cast<int>(kFrameRays));
  checkFloorFrame("ray tracer floor beside a wall", floorAndWall(look, nullptr), options);
}

void checkRayTracerWallWithAreaLight() {
  const auto dome = domeLight();
  const auto emitted = GMANLight(GMAN_LIGHT_AREA, GMANColor(kEmitterRadiance, kEmitterRadiance, kEmitterRadiance),
                                 GMANPoint(), GMANVector());
  const auto look = matteAppearance(0.0f, 1.0f, kReflectance, {&dome});
  const auto world = floorAndWall(look, &emitted);

  auto ambientLights = std::vector<GMANLight const*>();
  auto const emitters = gman::emitters(world, &ambientLights);
  const auto area = std::ranges::find_if(emitters, [](gman::Emitter const& e) { return e.shape != nullptr; });
  check(emitters.size() == 2 && area != emitters.end(),
        "area light frame setup: gman::emitters returns the dome light and one area emitter");
  if (area != emitters.end()) {
    const auto onFloor = GMANPoint(kEmitterProbeX, kFloorY, kEmitterZ);
    const auto drawn = gman::sample(*area, onFloor, kEmitterProbeU, kEmitterProbeV);
    check(drawn.pdf > 0.0f && drawn.Cl.getRed() > 0.0f,
          "area light frame setup: the emitter under the floor lights the floor's points, so each shades with a draw");
  }
  checkFloorFrame("ray tracer floor beside a wall, area light under the floor", world,
                  frameOptions(kFrameResolution, static_cast<int>(kFrameRays)));
}

using Pixels = std::vector<GMANColor>;

Pixels pixelsOf(GMANFrameBuffer const& frameBuffer) {
  auto pixels = Pixels();
  for (auto y = 0; y < frameBuffer.getHeight(); ++y) {
    for (auto x = 0; x < frameBuffer.getWidth(); ++x) {
      pixels.push_back(frameBuffer.getPixel(x, y));
    }
  }
  return pixels;
}

bool samePixels(Pixels const& a, Pixels const& b) {
  if (a.size() != b.size() || a.empty()) {
    return false;
  }
  for (auto i = std::size_t{0}; i < a.size(); ++i) {
    if (!sameColor(a[i], b[i])) {
      return false;
    }
  }
  return true;
}

double largestDifference(Pixels const& a, Pixels const& b) {
  auto largest = 0.0;
  for (auto i = std::size_t{0}; i < a.size() && i < b.size(); ++i) {
    for (auto c = 0; c < 3; ++c) {
      largest = std::fmax(largest, std::fabs(channel(a[i], c) - channel(b[i], c)));
    }
  }
  return largest;
}

std::string readFile(std::string const& path) {
  auto in = std::ifstream(path, std::ios::binary);
  auto contents = std::ostringstream();
  contents << in.rdbuf();
  return contents.str();
}

std::size_t occurrences(std::string const& text, std::string const& needle) {
  auto count = std::size_t{0};
  for (auto at = text.find(needle); at != std::string::npos; at = text.find(needle, at + needle.size())) {
    ++count;
  }
  return count;
}

struct Rendered {
  Pixels pixels;
  std::string log;
};

Rendered renderLogged(GMANWorld const& world, GMANOptions const& options, int resolution, int workers = 0) {
  std::remove(kRenderLog);
  setLogFile(kRenderLog);
  setScreenOutput(false);
  setLogLevel(LOGLVL_VERBOSE);

  auto frameBuffer = GMANFrameBuffer(resolution, resolution, options.getBackground());
  auto view = exposureView(resolution);
  auto renderer = GMANRaytraceRenderer();
  renderer.setWorkers(workers);
  renderer.render(world, &frameBuffer, &view, options, GMANAttributes());

  setLogLevel(LOGLVL_WARNING);
  setLogFile("/dev/null");
  setScreenOutput(true);
  return {pixelsOf(frameBuffer), readFile(kRenderLog)};
}

struct OptionVariant {
  char const* label;
  std::optional<GMANOptions::NamedOptionValue> lightsamples;
  std::optional<GMANOptions::NamedOptionValue> arealightsamples;
};

Rendered renderVariant(GMANWorld const& world, OptionVariant const& variant) {
  auto options = frameOptions(kOptionResolution, std::nullopt);
  if (variant.lightsamples) {
    options.setNamedOption("raytracer", "lightsamples", *variant.lightsamples);
  }
  if (variant.arealightsamples) {
    options.setNamedOption("raytracer", "arealightsamples", *variant.arealightsamples);
  }
  return renderLogged(world, options, kOptionResolution);
}

GMANOptions::NamedOptionValue integers(std::vector<int> values) { return values; }

void checkOption() {
  const auto dome = domeLight();
  const auto look = matteAppearance(0.0f, 1.0f, kReflectance, {&dome});
  const auto world = floorAndWall(look, nullptr);

  const auto variants = std::vector<OptionVariant>{
      {"absent", std::nullopt, std::nullopt},
      {"sixteen", integers({16}), std::nullopt},
      {"four", integers({4}), std::nullopt},
      {"zero", integers({0}), std::nullopt},
      {"negative", integers({-3}), std::nullopt},
      {"empty", integers({}), std::nullopt},
      {"float", GMANOptions::NamedOptionValue{std::vector<RtFloat>{8.0f}}, std::nullopt},
      {"arealightsamples 16", std::nullopt, integers({16})},
      {"arealightsamples 64", std::nullopt, integers({64})},
  };
  auto rendered = std::vector<Rendered>();
  for (auto const& variant : variants) {
    rendered.push_back(renderVariant(world, variant));
  }
  auto const& absent = rendered[0];

  check(samePixels(rendered[1].pixels, absent.pixels), "option: lightsamples 16 renders as an absent option does");
  check(!samePixels(rendered[2].pixels, rendered[1].pixels), "option: lightsamples 4 renders differently from 16");
  for (auto i = std::size_t{3}; i < 7; ++i) {
    const auto label = std::string("option: lightsamples ") + variants[i].label;
    check(samePixels(rendered[i].pixels, absent.pixels), label + " renders as an absent option does");
    check(occurrences(rendered[i].log, kInvalidWarning) == 1, label + " logs the invalid-value warning once");
    check(occurrences(rendered[i].log, kUnsupportedWarning) == 0, label + " logs no unsupported-option warning");
  }
  for (auto i = std::size_t{7}; i < rendered.size(); ++i) {
    const auto label = std::string("option: ") + variants[i].label;
    check(samePixels(rendered[i].pixels, absent.pixels),
          label + " alone renders the dome light frame as an absent option does");
    check(occurrences(rendered[i].log, kUnsupportedWarning) == 1, label + " logs the unsupported-option warning once");
    check(occurrences(rendered[i].log, "arealightsamples") == 1, label + " logs one line that names the option");
    check(occurrences(rendered[i].log, kInvalidWarning) == 0, label + " logs no invalid-value warning");
    check(occurrences(rendered[i].log, "gmanraytracer: lightsamples area 4, dome 16") == 1,
          label + " logs area 4, dome 16");
  }
  check(occurrences(absent.log, "arealightsamples") == 0 && occurrences(absent.log, kInvalidWarning) == 0,
        "option: an absent option logs no warning");

  check(occurrences(absent.log, "gmanraytracer: lightsamples area 4, dome 16") == 1,
        "option: absent logs area 4, dome 16");
  check(occurrences(rendered[1].log, "gmanraytracer: lightsamples area 16, dome 16") == 1,
        "option: lightsamples 16 logs area 16, dome 16");
  check(occurrences(rendered[2].log, "gmanraytracer: lightsamples area 4, dome 4") == 1,
        "option: lightsamples 4 logs area 4, dome 4");

  const auto options = frameOptions(kOptionResolution, static_cast<int>(kFewRays));
  const auto serial = renderLogged(world, options, kOptionResolution, kOneWorker);
  const auto threaded = renderLogged(world, options, kOptionResolution, kThreeWorkers);
  check(samePixels(serial.pixels, threaded.pixels),
        "option: the dome light frame is byte-identical at 1 and 3 workers");
}

Pixels indirectOf(GMANWorld const& world, int rays) {
  auto options = frameOptions(kPassResolution, rays);
  const auto direct = renderLogged(world, options, kPassResolution);
  options.setIndirectPass("radiosity");
  options.setRadiosityElementSize(kPassElementSize);
  const auto bounced = renderLogged(world, options, kPassResolution);
  auto indirect = Pixels();
  for (auto i = std::size_t{0}; i < bounced.pixels.size(); ++i) {
    indirect.push_back(bounced.pixels[i] - direct.pixels[i]);
  }
  return indirect;
}

void checkRadiosityPassCount() {
  const auto dome = domeLight();
  const auto look = matteAppearance(1.0f, 1.0f, kPassReflectance, {&dome});
  const auto world = floorAndWall(look, nullptr);
  const auto one = indirectOf(world, 1);
  const auto sixteen = indirectOf(world, static_cast<int>(gman::kDefaultDomeLightSamples));
  const auto reach = largestDifference(sixteen, Pixels(sixteen.size()));
  const auto spread = largestDifference(one, sixteen);
  std::printf("radiosity pass: largest indirect term at 16 rays %.6f; largest difference between 1 and 16 rays %.6f\n",
              reach, spread);
  check(reach > kPassLeastDifference, "radiosity pass setup: the pass loads and adds an indirect term");
  check(spread > kPassLeastDifference, "radiosity pass: the indirect term differs between lightsamples 1 and 16");
}

} // namespace

int main() {
  checkClosedForm();
  checkOpenPoints();
  checkWall("opaque wall", 1.0f);
  checkWall("wall of Os 0.5", kHalfOpacity);
  checkWholeMultiples();
  checkConstructorCounts();
  checkDeterminism();
  checkBentNormal();
  checkShade();
  checkPointPatterns();
  checkRadiositySolver();
  checkFurnace();
  checkRayTracerWall();
  checkRayTracerWallWithAreaLight();
  checkOption();
  checkRadiosityPassCount();
  return checkSummary("a dome light is shadowed by the ray tracer and the radiosity pass, as the closed form says");
}
