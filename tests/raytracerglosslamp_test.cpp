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
 * The direct light of GMANRayTracer::shadeHit on a glossy surface under area
 * emitters. Over 1,024 camera samples of 4 draws each, the red channel keeps
 * the mean of the quadrature of the view's eval over each emitter, with little
 * noise: a coat over a matte base and a ggx lobe under a disk, the coat behind
 * a sheet of half opacity, under two disks and under a half-clear sphere that
 * emits inward, and a ggx lobe far from a wide disk, a wide square and a square
 * of two coincident faces that emit to opposite sides. A coat on the inner face
 * of the emitter it lies on reads that emitter's radiance alone.
 */

#include <cmath>
#include <cstdint>
#include <format>
#include <memory>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanemitter.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanray.h"
#include "gmanraybvh.h"
#include "gmanraydisk.h"
#include "gmanrayoccluder.h"
#include "gmanraypolygon.h"
#include "gmanraypolygonmesh.h"
#include "gmanraysphere.h"
#include "gmanraytracerenderer.h"
#include "gmanreal.h"
#include "gmanshading.h"
#include "gmansurfaceshader.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "maketransform.h"
#include "ri.h"
#include "shadingtesthelpers.h"

namespace {

using namespace shadingtest;

constexpr int kSamples = 1024;
constexpr int kGridY = 7;
constexpr std::uint32_t kDraws = 4;
constexpr int kSteps = 200;
constexpr double kRadiance = 5.0;
constexpr double kSheetOpacity = 0.5;
constexpr double kShellOpacity = 0.5;
constexpr double kEyeDistance = 4.0;

// The mirror cases: the ray meets the receiver at (0, 0, 5), 30 degrees off its normal, and a lamp sits kReach along
// the mirror direction.
constexpr double kReceiverZ = 5.0;
constexpr double kSin = 0.5;
constexpr double kCos = 0.5 * std::numbers::sqrt3;
constexpr double kReach = 3.0;
constexpr double kLampX = kReach * kSin;
constexpr double kLampZ = kReceiverZ - kReach * kCos;
constexpr double kLampRadius = 0.8;
constexpr double kPairRadius = 0.5;
constexpr double kPairOffset = 0.55;

// The far cases: the receiver is far down the view and a wide lamp is near the camera.
constexpr double kFarZ = 50.0;
constexpr double kFarLampX = 0.7;
constexpr double kFarLampY = 0.3;
constexpr double kFarLampZ = 0.4;
constexpr double kFarHalf = 3.0;
constexpr double kFarTilt = 0.2;

enum class Surface { coat, ggx, sharpGgx };

class Flat : public GMANSurfaceShader {
public:
  GMANColor computeCi(GMANSurfaceEnv const& /*se*/) const override { return gman::kBlack; }
  GMANColor computeOi(GMANSurfaceEnv const& se) const override { return se.Os; }
};

class Glossy : public Flat {
public:
  explicit Glossy(Surface surface) : surface(surface) {}

  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override {
    auto builder = gman::BSDFBuilder(se.N);
    switch (surface) {
    case Surface::coat:
      builder.addLambert(colour(0.1, 0.1, 0.1));
      builder.addCoat(gman::kWhite, real(0.04), real(1.5));
      break;
    case Surface::ggx:
      builder.addGGX(colour(0.8, 0.8, 0.8), real(0.04));
      break;
    case Surface::sharpGgx:
      builder.addGGX(colour(0.8, 0.8, 0.8), real(0.01));
      break;
    }
    return builder.build();
  }

  bool definesBSDF() const override { return true; }

private:
  Surface surface;
};

GMANLight const& lampLight() {
  static const auto light =
      GMANLight(GMAN_LIGHT_AREA, colour(kRadiance, kRadiance, kRadiance), GMANPoint(), GMANVector());
  return light;
}

gman::Appearance receiving(Surface surface) {
  auto appearance = gman::Appearance();
  appearance.shader = std::make_shared<Glossy>(surface);
  appearance.Cs = gman::kWhite;
  appearance.Os = gman::kWhite;
  return appearance;
}

gman::Appearance emitting(double opacity) {
  auto appearance = gman::Appearance();
  appearance.shader = std::make_shared<Flat>();
  appearance.Os = colour(opacity, opacity, opacity);
  appearance.areaLight = &lampLight();
  return appearance;
}

gman::Owned<GMANRayDisk> diskAt(double x, double y, double z, double radius, gman::Appearance const& appearance) {
  auto place = GMANMatrix4();
  place = place * gman::trans<gman::Real>(real(x), real(y), real(z));
  auto disk = gman::make<GMANRayDisk>(real(0.0), real(radius), real(360.0), GMANParameterList(), makeTransform(place));
  disk->setAppearance(appearance);
  return disk;
}

// A sphere that emits inward.
gman::Owned<GMANRaySphere> shellAt(double x, double y, double z, double radius, gman::Appearance const& appearance) {
  auto place = GMANMatrix4();
  place = place * gman::trans<gman::Real>(real(x), real(y), real(z));
  auto sphere = gman::make<GMANRaySphere>(real(radius), real(-radius), real(radius), real(-360.0), GMANParameterList(),
                                          makeTransform(place));
  sphere->setAppearance(appearance);
  return sphere;
}

// A square lamp that faces the receiver, behind a face of the same corners that emits away from it where twoSided.
gman::Owned<GMANRayPolygonMesh> farSquare(bool twoSided) {
  const auto corner = [](double x, double y) {
    return pt(kFarLampX + kFarHalf * x, kFarLampY + kFarHalf * y, kFarLampZ + kFarTilt * kFarHalf * x);
  };
  const auto face = [](std::vector<GMANPoint> const& loop) {
    return gman::make<GMANRayPolygon>(loop, GMANParameterList());
  };
  auto faces = std::vector<gman::Owned<GMANRayPolygon>>();
  if (twoSided) {
    faces.push_back(face({corner(-1, 1), corner(1, 1), corner(1, -1), corner(-1, -1)}));
  }
  faces.push_back(face({corner(-1, -1), corner(1, -1), corner(1, 1), corner(-1, 1)}));
  auto mesh = gman::make<GMANRayPolygonMesh>(std::move(faces));
  mesh->setAppearance(emitting(1.0));
  return mesh;
}

// The hit of one ray on a world, under the area emitters of the world.
class Stage {
public:
  Stage(gman::WorldBuilder&& builder, GMANRay const& ray) : world(std::move(builder).freeze()), ray(ray) {
    bvh.build(world);
    lights.emitters = gman::emitters(world);
    std::erase_if(lights.emitters, [](gman::Emitter const& e) { return e.shape == nullptr; });
    lights.drawsPerEmitter = kDraws;
    found = bvh.nearestHit(ray, hit, primitive);
  }

  bool hasHit() const { return found; }

  gman::SurfacePoint point() const { return gman::hitSurfacePoint(ray, hit); }

  gman::BSDFView view() const {
    const auto surface = point();
    return gman::bsdf(primitive->getAppearance(), surface, identity).toward(-surface.I);
  }

  double red(int gridX) const {
    auto sample = GMANAreaLightSample(lights, gridX, kGridY);
    const auto tracer = GMANRayTracer(bvh, occluder, identity, gman::kBlack, 0, nullptr, &sample);
    return tracer.shadeHit(*primitive, ray, hit).Ci.getRed();
  }

private:
  GMANWorld world;
  GMANRay ray;
  GMANRayBVH bvh;
  GMANRayOccluder occluder = GMANRayOccluder(bvh);
  GMANMatrix4 identity;
  GMANAreaLights lights;
  GMANHit hit;
  GMANRayPrimitive const* primitive = nullptr;
  bool found = false;
};

// A direction toward an emitter and the solid angle about it per unit of the parameter square.
struct Patch {
  GMANVector wi;
  double solidAngle;
};

// The red of view's eval over the directions that patch gives on the unit square, by the midpoint rule.
template <class Parameterization> double integral(gman::BSDFView const& view, Parameterization const& patch) {
  auto sum = 0.0;
  for (auto a = 0; a < kSteps; ++a) {
    for (auto b = 0; b < kSteps; ++b) {
      const auto at = patch((a + 0.5) / kSteps, (b + 0.5) / kSteps);
      sum += view.eval(at.wi).getRed() * at.solidAngle;
    }
  }
  return sum * kRadiance / (kSteps * kSteps);
}

// The patch at (x, y, z) of an area element per unit square, seen from p, on a surface of unit normal (nx, 0, nz).
Patch patchAt(GMANPoint const& p, double x, double y, double z, double nx, double nz, double element) {
  const auto to = vec(x - p.getX(), y - p.getY(), z - p.getZ());
  const auto squared = static_cast<double>(to.dot(to));
  const auto wi = gman::normalized(to).value_or(to);
  return {wi, std::fabs(nx * wi.getX() + nz * wi.getZ()) * element / squared};
}

double diskIntegral(Stage const& stage, double x, double y, double z, double radius) {
  const auto p = stage.point().P;
  return integral(stage.view(), [&](double a, double b) {
    const auto r = radius * a;
    const auto phi = 2.0 * std::numbers::pi * b;
    return patchAt(p, x + r * std::cos(phi), y + r * std::sin(phi), z, 0.0, 1.0, r * radius * 2.0 * std::numbers::pi);
  });
}

// Over the cone that a sphere centred at (x, 0, z) subtends from the hit.
double sphereIntegral(Stage const& stage, double x, double z, double radius) {
  const auto p = stage.point().P;
  const auto axis = vec(x - p.getX(), 0.0, z - p.getZ());
  const auto distance = static_cast<double>(gman::magnitude(axis));
  const auto cosMax = std::sqrt(1.0 - radius * radius / (distance * distance));
  const auto w = gman::normalized(axis).value_or(axis);
  const auto u = vec(0.0, 1.0, 0.0);
  const auto v = w.cross(u);
  return integral(stage.view(), [&](double a, double b) {
    const auto cosT = 1.0 - a * (1.0 - cosMax);
    const auto sinT = std::sqrt(1.0 - cosT * cosT);
    const auto phi = 2.0 * std::numbers::pi * b;
    const auto wi = w * real(cosT) + u * real(sinT * std::cos(phi)) + v * real(sinT * std::sin(phi));
    return Patch{wi, 2.0 * std::numbers::pi * (1.0 - cosMax)};
  });
}

double squareIntegral(Stage const& stage) {
  const auto p = stage.point().P;
  const auto slant = std::sqrt(1.0 + kFarTilt * kFarTilt);
  return integral(stage.view(), [&](double a, double b) {
    const auto across = kFarHalf * (2.0 * a - 1.0);
    return patchAt(p, kFarLampX + across, kFarLampY + kFarHalf * (2.0 * b - 1.0), kFarLampZ + kFarTilt * across,
                   -kFarTilt / slant, 1.0 / slant, 4.0 * kFarHalf * kFarHalf * slant);
  });
}

// The mean of the camera samples within meanBound of expected, and their root mean square error within noiseBound of
// it, both as shares of expected.
void checkReadings(std::string const& what, Stage const& stage, double expected, double meanBound, double noiseBound) {
  auto sum = 0.0;
  auto square = 0.0;
  for (auto s = 0; s < kSamples; ++s) {
    const auto got = stage.red(s);
    sum += got;
    square += (got - expected) * (got - expected);
  }
  const auto miss = sum / kSamples / expected - 1.0;
  const auto noise = std::sqrt(square / kSamples) / expected;
  check(expected > 0.0 && std::fabs(miss) <= meanBound,
        std::format("{}: the mean misses {:.5f} by {:+.2f}%, within {:.0f}%", what, expected, 100.0 * miss,
                    100.0 * meanBound));
  check(noise <= noiseBound, std::format("{}: the noise is {:.3f}, at most {}", what, noise, noiseBound));
}

GMANRay mirrorRay() {
  return GMANRay(pt(-kEyeDistance * kSin, 0.0, kReceiverZ - kEyeDistance * kCos), vec(kSin, 0.0, kCos), RI_EPSILON,
                 RI_INFINITY);
}

gman::WorldBuilder receiverAt(double z, Surface surface) {
  auto builder = gman::WorldBuilder();
  builder.add(diskAt(0.0, 0.0, z, 2.0, receiving(surface)));
  return builder;
}

void checkDisk(std::string const& what, Surface surface) {
  auto builder = receiverAt(kReceiverZ, surface);
  builder.add(diskAt(kLampX, 0.0, kLampZ, kLampRadius, emitting(1.0)));
  const auto stage = Stage(std::move(builder), mirrorRay());
  check(stage.hasHit(), what + ": setup, the ray hits the receiver");
  if (stage.hasHit()) {
    checkReadings(what, stage, diskIntegral(stage, kLampX, 0.0, kLampZ, kLampRadius), 0.01, 0.2);
  }
}

void checkSheet() {
  const auto what = std::string("a coat behind a sheet");
  auto builder = receiverAt(kReceiverZ, Surface::coat);
  builder.add(diskAt(kLampX, 0.0, kLampZ, kLampRadius, emitting(1.0)));
  auto glass = gman::Appearance();
  glass.shader = std::make_shared<Flat>();
  glass.Cs = gman::kWhite;
  glass.Os = colour(kSheetOpacity, kSheetOpacity, kSheetOpacity);
  builder.add(diskAt(0.5 * kLampX, 0.0, 0.5 * (kReceiverZ + kLampZ), kLampRadius, glass));
  const auto stage = Stage(std::move(builder), mirrorRay());
  check(stage.hasHit(), what + ": setup, the ray hits the receiver");
  if (stage.hasHit()) {
    const auto expected = (1.0 - kSheetOpacity) * diskIntegral(stage, kLampX, 0.0, kLampZ, kLampRadius);
    checkReadings(what, stage, expected, 0.01, 0.2);
  }
}

void checkTwoDisks() {
  const auto what = std::string("a coat under two disks");
  auto builder = receiverAt(kReceiverZ, Surface::coat);
  builder.add(diskAt(kLampX, -kPairOffset, kLampZ, kPairRadius, emitting(1.0)));
  builder.add(diskAt(kLampX, kPairOffset, kLampZ, kPairRadius, emitting(1.0)));
  const auto stage = Stage(std::move(builder), mirrorRay());
  check(stage.hasHit(), what + ": setup, the ray hits the receiver");
  if (stage.hasHit()) {
    const auto expected = diskIntegral(stage, kLampX, -kPairOffset, kLampZ, kPairRadius) +
                          diskIntegral(stage, kLampX, kPairOffset, kLampZ, kPairRadius);
    checkReadings(what, stage, expected, 0.04, 0.4);
  }
}

// The far inner face emits toward the receiver through the near face, which covers it.
void checkShell() {
  const auto what = std::string("a coat under a sphere that emits inward");
  auto builder = receiverAt(kReceiverZ, Surface::coat);
  builder.add(shellAt(kLampX, 0.0, kLampZ, kLampRadius, emitting(kShellOpacity)));
  const auto stage = Stage(std::move(builder), mirrorRay());
  check(stage.hasHit(), what + ": setup, the ray hits the receiver");
  if (stage.hasHit()) {
    const auto expected = (1.0 - kShellOpacity) * sphereIntegral(stage, kLampX, kLampZ, kLampRadius);
    checkReadings(what, stage, expected, 0.02, 0.3);
  }
}

enum class Lamp { disk, square, twoSidedSquare };

void checkFar(std::string const& what, Lamp lamp, double noiseBound) {
  auto builder = receiverAt(kFarZ, Surface::sharpGgx);
  if (lamp == Lamp::disk) {
    builder.add(diskAt(kFarLampX, kFarLampY, kFarLampZ, kFarHalf, emitting(1.0)));
  } else {
    builder.add(farSquare(lamp == Lamp::twoSidedSquare));
  }
  auto toLamp = vec(kFarLampX, kFarLampY, kFarLampZ - kFarZ);
  toLamp = gman::normalized(toLamp).value_or(toLamp);
  const auto wo = vec(-toLamp.getX(), -toLamp.getY(), toLamp.getZ());
  const auto eye = pt(kEyeDistance * wo.getX(), kEyeDistance * wo.getY(), kFarZ + kEyeDistance * wo.getZ());
  const auto stage = Stage(std::move(builder), GMANRay(eye, -wo, RI_EPSILON, RI_INFINITY));
  check(stage.hasHit(), what + ": setup, the ray hits the receiver");
  if (stage.hasHit()) {
    const auto expected =
        lamp == Lamp::disk ? diskIntegral(stage, kFarLampX, kFarLampY, kFarLampZ, kFarHalf) : squareIntegral(stage);
    checkReadings(what, stage, expected, 0.01, noiseBound);
  }
}

// A coat on the inner face of a sphere that emits inward, hit from within.
void checkInnerFace() {
  const auto what = std::string("a coat on the inner face of its own emitter");
  auto appearance = receiving(Surface::coat);
  appearance.areaLight = &lampLight();
  auto builder = gman::WorldBuilder();
  builder.add(shellAt(0.0, 0.0, 0.0, kReach, appearance));
  const auto stage =
      Stage(std::move(builder), GMANRay(pt(0.0, 0.0, 0.0), vec(kSin, 0.0, kCos), RI_EPSILON, RI_INFINITY));
  check(stage.hasHit(), what + ": setup, the ray hits the sphere");
  if (!stage.hasHit()) {
    return;
  }
  auto others = 0;
  for (auto s = 0; s < kSamples; ++s) {
    if (stage.red(s) != kRadiance) {
      ++others;
    }
  }
  check(others == 0, std::format("{}: {} samples read other than the radiance", what, others));
}

} // namespace

int main() {
  checkDisk("a coat under a disk", Surface::coat);
  checkDisk("a ggx lobe under a disk", Surface::ggx);
  checkSheet();
  checkTwoDisks();
  checkShell();
  checkFar("a ggx lobe far from a disk", Lamp::disk, 0.2);
  checkFar("a ggx lobe far from a square", Lamp::square, 0.25);
  checkFar("a ggx lobe far from a two-sided square", Lamp::twoSidedSquare, 0.25);
  checkInnerFace();
  return checkSummary("raytracerglosslamp: a glossy surface under an area light keeps its mean with little noise");
}
