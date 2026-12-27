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
 * The gather of GMANRayTracer::shadeHit. A Lambert receiver of reflectance rho,
 * facing a distant light of intensity I through a diffuse transmitter of
 * transmittance Kt, reads rho * Kt * I from a sheet that fills its hemisphere.
 * Only the light that arrives on the far side of a sheet the light lights is
 * gathered, at the sheet's coverage, and only for a shader that defines its
 * BSDF. A surface in front of a sheet passes the sheet's glow as it passes a
 * shadow ray. Each light's gather is of that light. A light's whole gather is
 * added where its shadow ray crosses a sheet, past an opaque blocker too, for
 * an area light where the ray of any of its draws does. Otherwise, in a scene
 * that holds a sheet, the share of the shadow rays that end black is added, for
 * an area light those of the draws that the receiver reflects. Light through
 * two opaque sheets in series is dropped. A gather draws patterns of its own,
 * which move no draw of an area light. Option "raytracer" "integer
 * gathersamples" sets its directions, 16 by default, apart from the draws that
 * lightsamples sets, and at 0 the shadow ray passes the sheet's light straight
 * on.
 *
 * Under an indirect pass, a hit whose BSDF passes light diffusely adds what it
 * passes of the pass's irradiance on its far side. In a scene that holds a
 * sheet, at a count above 0, a hit under a pass gathers once for every light:
 * each sheet's own lights and every area emitter, whatever the hit's lights,
 * facing and shadow rays. Each sheet's glow passes through the coverage of the
 * sheets before it, and a hit that trace() reaches reads as the same hit shaded
 * directly.
 */

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanemitter.h"
#include "gmanindirectpass.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanray.h"
#include "gmanraybvh.h"
#include "gmanraydisk.h"
#include "gmanrayoccluder.h"
#include "gmanraytracerenderer.h"
#include "gmanreal.h"
#include "gmanshaderenvironment.h"
#include "gmanshading.h"
#include "gmansurfaceshader.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "maketransform.h"
#include "ri.h"
#include "shadingtesthelpers.h"

namespace {

using namespace shadingtest;

constexpr double kRelative = 1.0e-4;
constexpr double kRho = 0.6;
constexpr double kKt = 0.5;
constexpr double kReceiverZ = 5.0;
constexpr double kReceiverRadius = 2.0;
constexpr double kSheetZ = -1.0;
// Between the sheet and the camera ray's origin, which the ray to the receiver does not meet.
constexpr double kCardZ = -0.5;
// A thousand times wider than the 6 units between the sheet and the receiver.
constexpr double kWideRadius = 3000.0;
// Covers half the receiver's cosine-weighted hemisphere.
constexpr double kFiniteRadius = 6.0;
constexpr double kFifthCoverageRadius = 3.0;
constexpr int kDrawsPerEmitter = 64;
constexpr int kGridX = 3;
constexpr int kGridY = 5;
constexpr int kCameraSamples = 16;
// A sheet this faint is crossed and adds no glow that kRelative resolves.
constexpr double kFaintKt = 1.0e-6;
// Radians that leave part of an emitter on the z axis behind the receiver.
constexpr double kTilt = 75.0 * std::numbers::pi / 180.0;
constexpr double kCardRoll = 20.0 * std::numbers::pi / 180.0;
// Camera samples enough to bring the mean of 4 directions each within kMeanTolerance of its closed form.
constexpr int kMeanSamples = 1024;
constexpr double kMeanTolerance = 0.01;
constexpr double kMaxRelativeDeviation = 0.3;
constexpr double kMaxBlackShare = 0.01;
// The axis of the disk sheet beside the shadow ray, and its radius.
constexpr double kBesideAxis = 14.0;
constexpr double kBesideRadius = 8.0;
// Camera samples of 64 directions each bring the mean within this of its closed form.
constexpr double kBesideTolerance = 0.001;
constexpr double kFacingAwayTolerance = 0.01;

// A Lambert lobe, a diffuse transmission lobe and a mirror lobe, each grey and each added only when its weight is
// above 0. computeCi is black and definesBSDF() true.
class LobeShader : public GMANSurfaceShader {
public:
  LobeShader(double lambert, double transmission, double mirror = 0.0)
      : lambert(lambert), transmission(transmission), mirror(mirror) {}

  GMANColor computeCi(GMANSurfaceEnv const& /*se*/) const override { return gman::kBlack; }
  GMANColor computeOi(GMANSurfaceEnv const& se) const override { return se.Os; }

  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override {
    auto builder = gman::BSDFBuilder(se.N);
    if (lambert > 0.0) {
      builder.addLambert(colour(lambert, lambert, lambert));
    }
    if (transmission > 0.0) {
      builder.addDiffuseTransmission(colour(transmission, transmission, transmission));
    }
    if (mirror > 0.0) {
      builder.addMirror(colour(mirror, mirror, mirror));
    }
    return builder.build();
  }

  bool definesBSDF() const override { return true; }

private:
  double lambert;
  double transmission;
  double mirror;
};

// The Lambert receiver, whose computeCi returns what it traces toward the card at tracedTo.
class TracingShader : public LobeShader {
public:
  explicit TracingShader(GMANVector const& direction) : LobeShader(kRho, 0.0), direction(direction) {}

  GMANColor computeCi(GMANSurfaceEnv const& se) const override { return se.trace(direction, gman::kWhite); }

private:
  GMANVector direction;
};

// A quarter of the light of the illuminance loop, which the default Lambert lobe of Cs does not reflect.
// definesBSDF() is false.
class LoopShader : public GMANSurfaceShader {
public:
  GMANColor computeCi(GMANSurfaceEnv const& se) const override {
    return se.Os * se.diffuse(se.faceforward(se.N, se.I, se.Ng)) * real(0.25);
  }
  GMANColor computeOi(GMANSurfaceEnv const& se) const override { return se.Os; }
};

// Passes diffusely kKt of the light in the colour Cs.
class TintedSheet : public LobeShader {
public:
  TintedSheet() : LobeShader(0.0, 0.0) {}

  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override {
    auto builder = gman::BSDFBuilder(se.N);
    builder.addDiffuseTransmission(se.Cs * real(kKt));
    return builder.build();
  }
};

// Answers front to a query along the camera ray, toward I, and behind to one against it, toward -I, and counts the
// latter.
class SidedPass : public gman::IndirectPass {
public:
  SidedPass(GMANColor const& front, GMANColor const& behind) : front(front), behind(behind) {}

  void prepare(GMANWorld const& /*world*/, GMANRayOccluder const& /*occluder*/,
               GMANOptions const& /*options*/) override {}

  GMANColor irradiance(GMANHit const& /*hit*/, GMANVector const& I) const override {
    if (I.getZ() > 0.0f) {
      return front;
    }
    ++farQueries;
    return behind;
  }

  int farSideQueries() const { return farQueries; }

private:
  GMANColor front;
  GMANColor behind;
  mutable int farQueries = 0;
};

// A disk about centre, or its first sweep degrees, rolled by roll radians about its z axis and then turned by turn
// radians about its y axis.
struct Surface {
  std::shared_ptr<GMANSurfaceShader const> shader;
  GMANPoint centre;
  double radius = 1.0;
  std::vector<GMANLight const*> lights;
  double turn = 0.0;
  double opacity = 1.0;
  GMANLight const* areaLight = nullptr;
  double sweep = 360.0;
  double roll = 0.0;
  double tint = 1.0;
};

gman::Owned<GMANRayDisk> diskOf(Surface const& surface) {
  auto place = GMANMatrix4();
  place = place * gman::rot<gman::Real>(real(surface.roll), real(0.0), real(0.0), real(1.0)) *
          gman::rot<gman::Real>(real(surface.turn), real(0.0), real(1.0), real(0.0)) *
          gman::trans<gman::Real>(surface.centre.getX(), surface.centre.getY(), surface.centre.getZ());
  auto disk = gman::make<GMANRayDisk>(real(0.0), real(surface.radius), real(surface.sweep), GMANParameterList(),
                                      makeTransform(place));
  auto appearance = gman::Appearance();
  appearance.shader = surface.shader;
  appearance.Cs = colour(surface.tint, surface.tint, surface.tint);
  appearance.Os = colour(surface.opacity, surface.opacity, surface.opacity);
  appearance.lights = surface.lights;
  appearance.areaLight = surface.areaLight;
  disk->setAppearance(appearance);
  return disk;
}

// The first surface is the receiver, hit by a ray from the origin along +z.
class Scene {
public:
  explicit Scene(std::vector<Surface> const& surfaces, std::uint32_t gatherSamples = kDrawsPerEmitter,
                 bool diffuseTransmitters = true) {
    auto builder = gman::WorldBuilder();
    for (auto const& surface : surfaces) {
      auto disk = diskOf(surface);
      primitives.push_back(disk.get());
      builder.add(std::move(disk));
    }
    world = std::move(builder).freeze();
    bvh.build(world);
    areaLights.emitters = gman::emitters(world);
    std::erase_if(areaLights.emitters, [](gman::Emitter const& e) { return e.shape == nullptr; });
    areaLights.drawsPerEmitter = kDrawsPerEmitter;
    areaLights.gatherSamples = gatherSamples;
    areaLights.diffuseTransmitters = diffuseTransmitters;
    found = bvh.nearestHit(ray, hit, primitive) && primitive == primitives.front();
    check(found, "setup: the ray hits the receiver");
  }

  GMANAreaLightSample sample(int gridX = kGridX) const { return GMANAreaLightSample(areaLights, gridX, kGridY); }

  gman::Shading shadeHit(GMANAreaLightSample* bound) const {
    const auto tracer = GMANRayTracer(bvh, occluder, identity, gman::kBlack, 0, nullptr, bound);
    return tracer.shadeHit(*primitive, ray, hit);
  }

  // The hit of the camera sample in column gridX of the sample grid.
  gman::Shading shadeHit(int gridX = kGridX) const {
    auto own = sample(gridX);
    return shadeHit(&own);
  }

  // The same hit under pass.
  gman::Shading shadeUnder(gman::IndirectPass const& pass, int gridX = kGridX) const {
    auto own = sample(gridX);
    return shadeUnder(pass, &own);
  }

  gman::Shading shadeUnder(gman::IndirectPass const& pass, GMANAreaLightSample* bound) const {
    const auto tracer = GMANRayTracer(bvh, occluder, identity, gman::kBlack, 0, &pass, bound);
    return tracer.shadeHit(*primitive, ray, hit);
  }

  // The colour that trace() gives the hit under pass, along the camera ray.
  GMANColor traceUnder(gman::IndirectPass const& pass) const {
    auto own = sample();
    const auto tracer = GMANRayTracer(bvh, occluder, identity, gman::kBlack, 0, &pass, &own);
    return tracer.trace(ray.getOrigin(), ray.getDirection(), vec(0.0, 0.0, 1.0), gman::Real{0}, gman::kWhite);
  }

  // Whether the hit's shading under pass casts a gather ray.
  bool gathersUnder(gman::IndirectPass const& pass) const {
    auto own = sample();
    shadeUnder(pass, &own);
    return own.claimGather() > 0;
  }

  // gman::shade's answer at the hit, with the occluder the tracer shades through.
  gman::Shading shade() const { return gman::shade(primitive->getAppearance(), point(), identity, &occluder); }

  gman::SurfacePoint point() const { return gman::hitSurfacePoint(ray, hit); }

  bool holdsDiffuseTransmitter() const { return gman::holdsDiffuseTransmitter(world, identity); }

  // Whether the hit's shading casts a gather ray.
  bool gathers() const {
    auto own = sample();
    shadeHit(&own);
    return own.claimGather() > 0;
  }

  // How many directions of the hit's first gather first meet surfaces[index].
  int gatherDrawsReaching(std::size_t index) const {
    const auto surface = point();
    const auto view = gman::bsdf(primitive->getAppearance(), surface, identity).toward(-surface.I);
    auto own = sample();
    const auto dimension = own.claimGather();
    auto reached = 0;
    for (auto i = std::uint32_t{0}; i < kDrawsPerEmitter; ++i) {
      const auto uv = own.gatherPoint(dimension, i);
      const auto draw = view.sample(uv.u1, uv.u2);
      const auto origin = gman::offsetOrigin(surface.P, surface.Ng, draw.wi, surface.surfaceMagnitude);
      auto next = GMANHit();
      auto const* met = static_cast<GMANRayPrimitive const*>(nullptr);
      if (bvh.nearestHit(GMANRay(origin, draw.wi, RI_EPSILON, RI_INFINITY), next, met) && met == primitives[index]) {
        ++reached;
      }
    }
    return reached;
  }

  GMANRayPrimitive const& receiver() const { return *primitive; }
  bool hasHit() const { return found; }

private:
  std::vector<GMANRayPrimitive const*> primitives;
  GMANRayBVH bvh;
  GMANMatrix4 identity;
  GMANRayOccluder occluder = GMANRayOccluder(bvh, identity);
  GMANWorld world;
  GMANAreaLights areaLights;
  GMANRay ray = GMANRay(GMANPoint(), vec(0.0, 0.0, 1.0), RI_EPSILON, RI_INFINITY);
  GMANHit hit;
  GMANRayPrimitive const* primitive = nullptr;
  bool found = false;
};

// A distant light along +z, the receiver's normal, onto the far side of every sheet at kSheetZ.
struct Lamps {
  GMANLight distant = GMANLight(GMAN_LIGHT_DISTANT, colour(2.0, 1.5, 1.0), GMANPoint(), vec(0.0, 0.0, 1.0));
};

std::shared_ptr<GMANSurfaceShader const> lambertShader() { return std::make_shared<LobeShader>(kRho, 0.0); }

// A sheet that reflects and transmits, as translucent does.
std::shared_ptr<GMANSurfaceShader const> sheetShader() { return std::make_shared<LobeShader>(0.4, kKt); }

Surface receiverWith(std::shared_ptr<GMANSurfaceShader const> const& shader,
                     std::vector<GMANLight const*> const& lights, double opacity = 1.0) {
  return {shader, pt(0.0, 0.0, kReceiverZ), kReceiverRadius, lights, 0.0, opacity};
}

Surface sheetOf(double radius, std::vector<GMANLight const*> const& lights, double opacity = 1.0) {
  return {sheetShader(), pt(0.0, 0.0, kSheetZ), radius, lights, 0.0, opacity};
}

std::string describe(GMANColor const& c) { return std::format("({}, {}, {})", c.getRed(), c.getGreen(), c.getBlue()); }

bool isNear(GMANColor const& actual, GMANColor const& expected) {
  const auto channelNear = [](double a, double e) { return std::fabs(a - e) <= kRelative * std::fabs(e); };
  return channelNear(actual.getRed(), expected.getRed()) && channelNear(actual.getGreen(), expected.getGreen()) &&
         channelNear(actual.getBlue(), expected.getBlue());
}

void checkColour(std::string const& what, GMANColor const& actual, GMANColor const& expected) {
  check(isNear(actual, expected), what + ": " + describe(actual) + ", expected " + describe(expected));
}

// factor times the light of lamps.distant.
GMANColor lampTimes(double factor) {
  const auto intensity = Lamps().distant.getCl();
  return colour(factor * intensity.getRed(), factor * intensity.getGreen(), factor * intensity.getBlue());
}

void checkWideSheet() {
  const auto lamps = Lamps();
  const auto lit = std::vector<GMANLight const*>{&lamps.distant};
  const auto opaque = Scene({receiverWith(lambertShader(), lit), sheetOf(kWideRadius, lit)});
  const auto half = Scene({receiverWith(lambertShader(), lit, 0.5), sheetOf(kWideRadius, lit)});
  if (!opaque.hasHit() || !half.hasHit()) {
    return;
  }
  checkColour("behind a wide sheet, rho * Kt * I", opaque.shadeHit().Ci, lampTimes(kRho * kKt));
  const auto shading = half.shadeHit();
  checkColour("a receiver of Os 0.5 behind a wide sheet, half of it", shading.Ci, lampTimes(0.5 * kRho * kKt));
  check(sameColor(shading.Oi, colour(0.5, 0.5, 0.5)), "Oi is computeOi's answer");
}

void checkSheetOfHalfCoverage() {
  const auto lamps = Lamps();
  const auto lit = std::vector<GMANLight const*>{&lamps.distant};
  const auto scene = Scene({receiverWith(lambertShader(), lit), sheetOf(kWideRadius, lit, 0.5)});
  if (scene.hasHit()) {
    checkColour("behind a wide sheet of Os 0.5, rho * I * ((1 - Os) + Os * Kt)", scene.shadeHit().Ci,
                lampTimes(kRho * (0.5 + 0.5 * kKt)));
  }
}

void checkCardBeforeTheSheet() {
  const auto lamps = Lamps();
  const auto lit = std::vector<GMANLight const*>{&lamps.distant};
  const auto black = std::make_shared<LobeShader>(0.0, 0.0);
  const auto card = [&black](double opacity) {
    return Surface{black, pt(0.0, 0.0, kCardZ), kWideRadius, {}, 0.0, opacity};
  };
  const auto clear = Scene({receiverWith(lambertShader(), lit), sheetOf(kWideRadius, lit), card(0.0)});
  const auto half = Scene({receiverWith(lambertShader(), lit), sheetOf(kWideRadius, lit), card(0.5)});
  if (!clear.hasHit() || !half.hasHit()) {
    return;
  }
  checkColour("behind a card of Os 0 and a wide sheet, rho * Kt * I", clear.shadeHit().Ci, lampTimes(kRho * kKt));
  checkColour("behind a card of Os 0.5 and a wide sheet, half of it", half.shadeHit().Ci, lampTimes(0.5 * kRho * kKt));
}

// The straight shadow ray passes a quarter of rho * I, and the gather adds c * Kt * (1 - c) * I from each sheet.
void checkTwoSheetsOfHalfCoverage() {
  const auto lamps = Lamps();
  const auto lit = std::vector<GMANLight const*>{&lamps.distant};
  const auto farther = Surface{sheetShader(), pt(0.0, 0.0, kSheetZ - 1.0), kWideRadius, lit, 0.0, 0.5};
  const auto scene = Scene({receiverWith(lambertShader(), lit), sheetOf(kWideRadius, lit, 0.5), farther});
  if (scene.hasHit()) {
    checkColour("behind two wide sheets of Os 0.5, rho * I * ((1 - Os)^2 + 2 * (1 - Os) * Os * Kt)",
                scene.shadeHit().Ci, lampTimes(kRho * (0.25 + 0.5 * kKt)));
  }
}

void checkOpaqueBehindTheSheet() {
  const auto lamps = Lamps();
  const auto lit = std::vector<GMANLight const*>{&lamps.distant};
  const auto wall =
      Surface{std::make_shared<LobeShader>(0.5, 0.0), pt(0.0, 0.0, kSheetZ - 1.0), kWideRadius + 1.0, lit};
  const auto scene = Scene({receiverWith(lambertShader(), lit), sheetOf(kWideRadius, lit), wall});
  if (scene.hasHit()) {
    const auto Ci = scene.shadeHit().Ci;
    check(gman::isBlack(Ci), "an opaque disk between the sheet and the light leaves black: " + describe(Ci));
  }
}

void checkSheetWithoutTheLight() {
  const auto lamps = Lamps();
  const auto lit = std::vector<GMANLight const*>{&lamps.distant};
  const auto scene = Scene({receiverWith(lambertShader(), lit), sheetOf(kWideRadius, {})});
  if (scene.hasHit()) {
    const auto Ci = scene.shadeHit().Ci;
    check(gman::isBlack(Ci), "a sheet whose lights do not hold the light passes none of it: " + describe(Ci));
  }
}

// A disk beside the finite sheet, tilted so that the light lights the side it turns toward the receiver.
void checkLitSideAddsNothing() {
  const auto what = std::string("a second sheet lit on the side it turns toward the receiver");
  const auto lamps = Lamps();
  const auto lit = std::vector<GMANLight const*>{&lamps.distant};
  const auto beside = Surface{sheetShader(), pt(11.0, 0.0, 1.0), 5.0, lit, std::atan(2.0)};
  const auto alone = Scene({receiverWith(lambertShader(), lit), sheetOf(kFiniteRadius, lit)});
  const auto with = Scene({receiverWith(lambertShader(), lit), sheetOf(kFiniteRadius, lit), beside});
  if (!alone.hasHit() || !with.hasHit()) {
    return;
  }
  check(with.gatherDrawsReaching(2) > 0, what + ": gather directions reach it");
  auto next = GMANHit();
  auto probe = GMANRayBVH();
  auto builder = gman::WorldBuilder();
  builder.add(diskOf(beside));
  const auto world = std::move(builder).freeze();
  probe.build(world);
  const auto from = pt(0.0, 0.0, kReceiverZ);
  const auto toward = gman::normalized(GMANVector(from, beside.centre)).value_or(GMANVector());
  auto const* met = static_cast<GMANRayPrimitive const*>(nullptr);
  check(probe.nearestHit(GMANRay(from, toward, RI_EPSILON, RI_INFINITY), next, met), what + ": the probe meets it");
  const auto facing = next.normal.dot(-toward) > 0.0f ? next.normal : -next.normal;
  check(facing.getZ() < 0.0f, what + ": the side toward the receiver is lit");

  const auto expected = alone.shadeHit().Ci;
  check(!gman::isBlack(expected), what + ": the finite sheet lights the receiver");
  const auto actual = with.shadeHit().Ci;
  check(sameColor(actual, expected), what + " changes no bit: " + describe(actual) + " against " + describe(expected));
}

void checkSheetBesideTheShadowRayAddsNothing() {
  const auto what = std::string("a sheet the shadow ray misses");
  const auto lamps = Lamps();
  const auto lit = std::vector<GMANLight const*>{&lamps.distant};
  const auto beside = Surface{sheetShader(), pt(14.0, 0.0, kSheetZ), 8.0, lit};
  const auto alone = Scene({receiverWith(lambertShader(), lit)});
  const auto with = Scene({receiverWith(lambertShader(), lit), beside});
  if (!alone.hasHit() || !with.hasHit()) {
    return;
  }
  check(with.gatherDrawsReaching(1) > 0, what + ": the receiver's directions reach it");
  checkColour(what + ": rho * I without it", alone.shadeHit().Ci, lampTimes(kRho));
  check(sameColor(with.shadeHit().Ci, alone.shadeHit().Ci), what + " adds nothing");
}

void checkTwoOpaqueSheetsInSeries() {
  const auto lamps = Lamps();
  const auto lit = std::vector<GMANLight const*>{&lamps.distant};
  const auto farther = Surface{sheetShader(), pt(0.0, 0.0, kSheetZ - 1.0), kWideRadius, lit};
  const auto scene = Scene({receiverWith(lambertShader(), lit), sheetOf(kWideRadius, lit), farther});
  if (scene.hasHit()) {
    const auto Ci = scene.shadeHit().Ci;
    check(gman::isBlack(Ci), "two opaque sheets in series leave black: " + describe(Ci));
  }
}

void checkEachLampGathersItsOwnLight() {
  const auto lamps = Lamps();
  const auto other = GMANLight(GMAN_LIGHT_DISTANT, colour(0.5, 1.0, 2.0), GMANPoint(), vec(0.0, 0.0, 1.0));
  const auto lit = std::vector<GMANLight const*>{&lamps.distant, &other};
  const auto scene = Scene({receiverWith(lambertShader(), lit), sheetOf(kWideRadius, lit)});
  if (scene.hasHit()) {
    checkColour("behind a wide sheet under two distant lights, rho * Kt * (I1 + I2)", scene.shadeHit().Ci,
                lampTimes(kRho * kKt) + colour(0.5, 1.0, 2.0) * real(kRho * kKt));
  }
}

void checkShaderWithoutBSDF() {
  const auto what = std::string("a shader without definesBSDF() behind a sheet");
  const auto lamps = Lamps();
  const auto lit = std::vector<GMANLight const*>{&lamps.distant};
  const auto scene = Scene({receiverWith(std::make_shared<LoopShader>(), lit), sheetOf(kWideRadius, lit)});
  if (!scene.hasHit()) {
    return;
  }
  const auto expected = scene.shade();
  check(!gman::isBlack(expected.Ci), what + " is lit");
  const auto actual = scene.shadeHit();
  check(sameColor(actual.Ci, expected.Ci) && sameColor(actual.Oi, expected.Oi),
        what + " is gman::shade's answer: " + describe(actual.Ci) + " against " + describe(expected.Ci));
}

void checkUnboundTracerGathersNothing() {
  const auto lamps = Lamps();
  const auto lit = std::vector<GMANLight const*>{&lamps.distant};
  const auto scene = Scene({receiverWith(lambertShader(), lit), sheetOf(kWideRadius, lit)});
  if (scene.hasHit()) {
    const auto Ci = scene.shadeHit(nullptr).Ci;
    check(gman::isBlack(Ci), "a tracer with no sample has no draw count and gathers nothing: " + describe(Ci));
  }
}

// A half mirror: its delta draws are the business of trace(), so the gather is the Lambert lobe's alone.
void checkMirrorDrawsGatherNothing() {
  const auto lamps = Lamps();
  const auto lit = std::vector<GMANLight const*>{&lamps.distant};
  const auto shader = std::make_shared<LobeShader>(0.5, 0.0, 0.5);
  const auto scene = Scene({receiverWith(shader, lit), sheetOf(kWideRadius, lit)});
  if (scene.hasHit()) {
    checkColour("a mirror lobe's draws gather nothing", scene.shadeHit().Ci, lampTimes(0.5 * kKt));
  }
}

// Two lights alike would double one light's reading bit for bit if their gathers drew one pattern. They are point
// lights, whose light on the sheet differs from point to point.
void checkGathersDrawDistinctPatterns() {
  const auto first = GMANLight(GMAN_LIGHT_POINT, colour(200.0, 150.0, 100.0), pt(0.0, 0.0, -8.0), GMANVector());
  const auto second = first;
  const auto one = std::vector<GMANLight const*>{&first};
  const auto two = std::vector<GMANLight const*>{&first, &second};
  const auto single = Scene({receiverWith(lambertShader(), one), sheetOf(kFiniteRadius, one)});
  const auto pair = Scene({receiverWith(lambertShader(), two), sheetOf(kFiniteRadius, two)});
  if (!single.hasHit() || !pair.hasHit()) {
    return;
  }
  const auto once = single.shadeHit().Ci;
  const auto both = pair.shadeHit().Ci;
  check(!gman::isBlack(once) && !sameColor(both, once + once),
        "two gathers of one sample draw distinct patterns: " + describe(both) + " is not twice " + describe(once));
}

struct Emitting {
  GMANColor radiance = colour(5.0, 5.0, 5.0);
  GMANLight light = GMANLight(GMAN_LIGHT_AREA, radiance, GMANPoint(), GMANVector());

  Surface surface(GMANPoint const& centre, double radius) const {
    // The disk emits toward +z.
    auto disk = Surface{std::make_shared<LobeShader>(0.0, 0.0), centre, radius, {}};
    disk.areaLight = &light;
    return disk;
  }
};

void checkEachEmitterGathersItsOwnLight() {
  const auto what = std::string("a red and a green area light behind a wide sheet");
  const auto red = Emitting{colour(5.0, 0.0, 0.0)};
  const auto green = Emitting{colour(0.0, 5.0, 0.0)};
  const auto scene =
      Scene({receiverWith(lambertShader(), {}), sheetOf(kWideRadius, {}),
             red.surface(pt(-2.0, 0.0, kSheetZ - 2.0), 1.5), green.surface(pt(2.0, 0.0, kSheetZ - 2.0), 1.5)});
  if (scene.hasHit()) {
    const auto Ci = scene.shadeHit().Ci;
    check(Ci.getRed() > 0.0f && Ci.getGreen() > 0.0f, what + " light both channels: " + describe(Ci));
  }
}

// A disk so wide that about the z axis it covers x < 0 of the plane at z.
Surface halfPlane(std::shared_ptr<GMANSurfaceShader const> const& shader, double z) {
  return {shader, pt(-kWideRadius, 0.0, z), kWideRadius, {}};
}

// The half x < 0 of a disk that hides the emitter's half behind the sheet from the receiver.
Surface halfCard() {
  auto card = Surface{std::make_shared<LobeShader>(0.5, 0.0), pt(0.0, 0.0, kCardZ), 3.5, {}};
  card.sweep = 180.0;
  card.roll = std::numbers::pi / 2.0;
  return card;
}

// A wide disk on the shadow ray toward the lamp and every emitter here, behind the origin of the camera ray.
Surface blocker() { return {std::make_shared<LobeShader>(0.5, 0.0), pt(0.0, 0.0, kCardZ), 3.5, {}}; }

// A sheet beside every shadow ray, which the receiver's directions reach past a blocker.
Surface sideSheet(std::vector<GMANLight const*> const& lights) {
  return {sheetShader(), pt(kBesideAxis, 0.0, kSheetZ), kBesideRadius, lights};
}

void checkBlockedLampGathers() {
  const auto what = std::string("a lamp whose shadow ray ends black");
  const auto lamps = Lamps();
  const auto lit = std::vector<GMANLight const*>{&lamps.distant};
  const auto surfaces = std::vector<Surface>{receiverWith(lambertShader(), lit), sideSheet(lit), blocker()};
  const auto bare = Scene({receiverWith(lambertShader(), lit), blocker()});
  const auto scene = Scene(surfaces);
  const auto opaque = Scene(surfaces, kDrawsPerEmitter, false);
  if (!bare.hasHit() || !scene.hasHit() || !opaque.hasHit()) {
    return;
  }
  check(gman::isBlack(bare.shadeHit().Ci), what + ": the disk blocks the lamp");
  const auto Ci = scene.shadeHit().Ci;
  check(!gman::isBlack(Ci), what + " gathers the sheet beside it: " + describe(Ci));
  check(!opaque.gathers() && gman::isBlack(opaque.shadeHit().Ci),
        what + " casts no gather ray in a scene that holds no diffuse transmitter");
}

void checkBlockedEmitterGathers() {
  const auto what = std::string("an area light whose every shadow ray ends black");
  const auto emitting = Emitting();
  const auto emitter = emitting.surface(pt(0.0, 0.0, kSheetZ - 2.0), 4.0);
  const auto surfaces = std::vector<Surface>{receiverWith(lambertShader(), {}), sideSheet({}), blocker(), emitter};
  const auto bare = Scene({receiverWith(lambertShader(), {}), blocker(), emitter});
  const auto scene = Scene(surfaces);
  const auto opaque = Scene(surfaces, kDrawsPerEmitter, false);
  if (!bare.hasHit() || !scene.hasHit() || !opaque.hasHit()) {
    return;
  }
  check(gman::isBlack(bare.shadeHit().Ci), what + ": the disk hides the emitter");
  const auto Ci = scene.shadeHit().Ci;
  check(!gman::isBlack(Ci), what + " gathers the sheet beside it: " + describe(Ci));
  check(!opaque.gathers() && gman::isBlack(opaque.shadeHit().Ci),
        what + " casts no gather ray in a scene that holds no diffuse transmitter");
}

// A sheet of kFaintKt over the emitter's half x < 0: the draws there cross it and end black, and its own glow is
// negligible. The side sheet gives the glow. Where any draw crosses, the gather is whole.
void checkCrossedDrawsAddTheWholeGather(std::string const& what, std::vector<Surface> const& inFront) {
  const auto emitting = Emitting();
  const auto emitter = emitting.surface(pt(0.0, 0.0, kSheetZ - 2.0), 4.0);
  const auto receiver = receiverWith(lambertShader(), {});
  auto direct = std::vector<Surface>{receiver, halfPlane(std::make_shared<LobeShader>(0.5, 0.0), kSheetZ), emitter};
  auto crossed = std::vector<Surface>{receiver, halfPlane(std::make_shared<LobeShader>(0.0, kFaintKt), kSheetZ),
                                      sideSheet({}), emitter};
  direct.insert(direct.end(), inFront.begin(), inFront.end());
  crossed.insert(crossed.end(), inFront.begin(), inFront.end());
  const auto without = Scene(direct);
  const auto with = Scene(crossed);
  const auto whole = Scene({receiver, sideSheet({}), blocker(), emitter});
  if (!without.hasHit() || !with.hasHit() || !whole.hasHit()) {
    return;
  }
  for (auto gridX = 0; gridX < kCameraSamples; ++gridX) {
    const auto lit = without.shadeHit(gridX).Ci;
    const auto gathered = whole.shadeHit(gridX).Ci;
    check(!gman::isBlack(lit) && !gman::isBlack(gathered), what + ": direct light and a glow to add");
    checkColour(std::format("{}: camera sample {} adds the whole gather", what, gridX), with.shadeHit(gridX).Ci,
                lit + gathered);
  }
}

// The draws on one emitter that the receiver reflects, and those of them that a card in the plane z = kCardZ hides.
struct Cast {
  int responding = 0;
  int black = 0;
};

Cast castOf(Scene const& scene, int gridX, std::uint32_t emitter,
            std::function<bool(double x, double y)> const& hidden) {
  const auto point = scene.point();
  const auto view = gman::bsdf(scene.receiver().getAppearance(), point, GMANMatrix4()).toward(-point.I);
  auto own = scene.sample(gridX);
  const auto site = own.claimShadingPoint();
  auto cast = Cast();
  for (auto i = std::uint32_t{0}; i < kDrawsPerEmitter; ++i) {
    const auto draw = own.drawOn(point.P, site, emitter, i);
    if (!draw) {
      continue;
    }
    auto const& target = draw->getPosition();
    const auto toward = gman::normalized(GMANVector(point.P, target)).value_or(GMANVector());
    if (gman::isBlack(view.eval(toward))) {
      continue;
    }
    ++cast.responding;
    const auto along = (kReceiverZ - kCardZ) / (kReceiverZ - target.getZ());
    if (hidden(along * target.getX(), along * target.getY())) {
      ++cast.black;
    }
  }
  return cast;
}

// No shadow ray crosses the side sheet, so its glow is added by the share of the responding draws that the card
// hides. The receiver is tilted until part of the emitter lies behind it, where the draws are not reflected.
void checkGatherSharesTheBlackDraws(double sweep, std::function<bool(double x, double y)> const& hidden) {
  const auto what = std::format("an area light behind a card of {} degrees", sweep);
  const auto emitting = Emitting();
  const auto emitter = emitting.surface(pt(0.0, 0.0, kSheetZ - 2.0), 4.0);
  auto receiver = receiverWith(lambertShader(), {});
  receiver.turn = -kTilt;
  auto card = Surface{std::make_shared<LobeShader>(0.5, 0.0), pt(0.0, 0.0, kCardZ), 3.5, {}};
  card.sweep = sweep;
  const auto alone = Scene({receiver, card, emitter});
  const auto with = Scene({receiver, card, sideSheet({}), emitter});
  // Some draws cross the faint sheet behind the blocker, so this gather is whole whatever the black draws number.
  const auto whole = Scene(
      {receiver, sideSheet({}), blocker(), halfPlane(std::make_shared<LobeShader>(0.0, kFaintKt), kSheetZ), emitter});
  if (!alone.hasHit() || !with.hasHit() || !whole.hasHit()) {
    return;
  }
  for (auto gridX = 0; gridX < kCameraSamples; ++gridX) {
    const auto cast = castOf(alone, gridX, 0, hidden);
    check(cast.responding < kDrawsPerEmitter && cast.black > 0 && cast.black < cast.responding,
          std::format("{}: {} of {} draws respond and {} are hidden", what, cast.responding, kDrawsPerEmitter,
                      cast.black));
    const auto share = real(static_cast<double>(cast.black) / cast.responding);
    const auto gathered = whole.shadeHit(gridX).Ci;
    check(!gman::isBlack(gathered), what + ": a glow to add");
    checkColour(
        std::format("{}: camera sample {} adds {} of {} of the gather", what, gridX, cast.black, cast.responding),
        with.shadeHit(gridX).Ci, alone.shadeHit(gridX).Ci + gathered * share);
  }
}

void checkEachEmitterSharesItsOwnBlackDraws() {
  const auto what = std::string("a red and a green area light behind a rolled half card");
  const auto red = Emitting{colour(5.0, 0.0, 0.0)};
  const auto green = Emitting{colour(0.0, 5.0, 0.0)};
  const auto redDisk = red.surface(pt(-2.0, 0.0, kSheetZ - 2.0), 1.5);
  const auto greenDisk = green.surface(pt(2.0, 0.0, kSheetZ - 2.0), 1.5);
  const auto receiver = receiverWith(lambertShader(), {});
  auto card = halfCard();
  card.roll = kCardRoll;
  const auto faint = Surface{std::make_shared<LobeShader>(0.0, kFaintKt), pt(0.0, 0.0, kSheetZ), 3.5, {}};
  const auto alone = Scene({receiver, card, redDisk, greenDisk});
  const auto with = Scene({receiver, card, sideSheet({}), redDisk, greenDisk});
  const auto whole = Scene({receiver, sideSheet({}), blocker(), faint, redDisk, greenDisk});
  if (!alone.hasHit() || !with.hasHit() || !whole.hasHit()) {
    return;
  }
  const auto hidden = [](double x, double y) { return y * std::cos(kCardRoll) > x * std::sin(kCardRoll); };
  for (auto gridX = 0; gridX < kCameraSamples; ++gridX) {
    const auto redCast = castOf(alone, gridX, 0, hidden);
    const auto greenCast = castOf(alone, gridX, 1, hidden);
    check(redCast.black > 0 && redCast.black < redCast.responding && greenCast.black > 0 &&
              greenCast.black < greenCast.responding &&
              redCast.black * greenCast.responding != greenCast.black * redCast.responding,
          std::format("{}: {} of {} red and {} of {} green draws are hidden", what, redCast.black, redCast.responding,
                      greenCast.black, greenCast.responding));
    const auto shares = colour(static_cast<double>(redCast.black) / redCast.responding,
                               static_cast<double>(greenCast.black) / greenCast.responding, 0.0);
    const auto gathered = whole.shadeHit(gridX).Ci;
    check(gathered.getRed() > 0.0f && gathered.getGreen() > 0.0f, what + ": a glow of each light to add");
    checkColour(std::format("{}: camera sample {} adds each light's share of its glow", what, gridX),
                with.shadeHit(gridX).Ci, alone.shadeHit(gridX).Ci + gathered * shares);
  }
}

void checkAttenuatedDrawsAddNothing() {
  const auto what = std::string("an area light behind a card of Os 0.5");
  const auto emitting = Emitting();
  const auto emitter = emitting.surface(pt(0.0, 0.0, kSheetZ - 2.0), 4.0);
  auto card = blocker();
  card.opacity = 0.5;
  const auto bare = Scene({receiverWith(lambertShader(), {}), emitter});
  const auto scene = Scene({receiverWith(lambertShader(), {}), sideSheet({}), card, emitter});
  if (!bare.hasHit() || !scene.hasHit()) {
    return;
  }
  checkColour(what + ": every draw arrives at half", scene.shadeHit().Ci, bare.shadeHit().Ci * real(0.5));
  check(!scene.gathers(), what + " casts no gather ray");
}

void checkUnblockedEmitterGathersNothing() {
  const auto emitting = Emitting();
  const auto emitter = emitting.surface(pt(0.0, 0.0, kSheetZ - 2.0), 4.0);
  const auto scene = Scene({receiverWith(lambertShader(), {}), sideSheet({}), emitter});
  if (scene.hasHit()) {
    check(!scene.gathers(), "an area light with no shadow ray black or crossing casts no gather ray");
  }
}

// The crossing alone gathers, with no word of a diffuse transmitter in the scene.
void checkCrossingPastAnOpaqueBlocker() {
  const auto lamps = Lamps();
  const auto lit = std::vector<GMANLight const*>{&lamps.distant};
  const auto scene =
      Scene({receiverWith(lambertShader(), lit), sheetOf(kWideRadius, lit), blocker()}, kDrawsPerEmitter, false);
  if (scene.hasHit()) {
    const auto Ci = scene.shadeHit().Ci;
    check(!gman::isBlack(Ci), "a sheet behind a blocker on the shadow ray is crossed and gathered: " + describe(Ci));
  }
}

// The finite sheet covers half of the receiver's cosine-weighted hemisphere.
void checkGatherCounts() {
  const auto lamps = Lamps();
  const auto lit = std::vector<GMANLight const*>{&lamps.distant};
  const auto surfaces = std::vector<Surface>{receiverWith(lambertShader(), lit), sheetOf(kFiniteRadius, lit)};
  const auto off = Scene(surfaces, 0);
  const auto four = Scene(surfaces, 4);
  if (!off.hasHit() || !four.hasHit()) {
    return;
  }
  check(!off.gathers(), "a count of 0 casts no gather ray");
  checkColour("a count of 0 passes the sheet's light straight on, rho * Kt * I", off.shadeHit().Ci,
              lampTimes(kRho * kKt));
  auto sum = 0.0;
  for (auto gridX = 0; gridX < kMeanSamples; ++gridX) {
    sum += four.shadeHit(gridX).Ci.getGreen();
  }
  const auto mean = sum / kMeanSamples;
  const auto expected = 0.5 * lampTimes(kRho * kKt).getGreen();
  check(four.gathers() && std::fabs(mean - expected) <= kMeanTolerance * expected,
        std::format("a count of 4 reads the gather's rho * Kt * I / 2 over {} camera samples: {} against {}",
                    kMeanSamples, mean, expected));
}

void checkDefaultGatherNoise() {
  const auto lamps = Lamps();
  const auto lit = std::vector<GMANLight const*>{&lamps.distant};
  const auto scene = Scene({receiverWith(lambertShader(), lit), sheetOf(kFifthCoverageRadius, lit)},
                           gman::lightSamples(GMANOptions()).gather);
  if (!scene.hasHit()) {
    return;
  }
  auto sum = 0.0;
  auto sumOfSquares = 0.0;
  auto black = 0;
  for (auto gridX = 0; gridX < kMeanSamples; ++gridX) {
    const auto Ci = scene.shadeHit(gridX).Ci;
    const auto green = static_cast<double>(Ci.getGreen());
    sum += green;
    sumOfSquares += green * green;
    if (gman::isBlack(Ci)) {
      ++black;
    }
  }
  const auto mean = sum / kMeanSamples;
  const auto deviation = std::sqrt(std::max(sumOfSquares / kMeanSamples - mean * mean, 0.0));
  check(deviation <= kMaxRelativeDeviation * mean,
        std::format("the default count holds the relative standard deviation to {}: deviation {} of mean {}",
                    kMaxRelativeDeviation, deviation, mean));
  check(black <= kMaxBlackShare * kMeanSamples,
        std::format("the default count gathers nothing at no more than {} of the camera samples: {} of {}",
                    kMaxBlackShare, black, kMeanSamples));
}

void checkCountOfZeroPassesAnAreaLight() {
  const auto emitting = Emitting();
  const auto emitter = emitting.surface(pt(0.0, 0.0, kSheetZ - 2.0), 4.0);
  const auto bare = Scene({receiverWith(lambertShader(), {}), emitter}, 0);
  const auto behind = Scene({receiverWith(lambertShader(), {}), sheetOf(kWideRadius, {}), emitter}, 0);
  if (!bare.hasHit() || !behind.hasHit()) {
    return;
  }
  checkColour("a count of 0 passes an area light through a sheet, Kt times the bare receiver", behind.shadeHit().Ci,
              bare.shadeHit().Ci * real(kKt));
}

GMANOptions optionsWith(char const* name, int value) {
  auto options = GMANOptions();
  options.setNamedOption("raytracer", name, std::vector<int>{value});
  return options;
}

void checkOptionCounts() {
  const auto absent = gman::lightSamples(GMANOptions());
  check(absent.gather == 16 && GMANAreaLights().gatherSamples == 16, "the default is 16 directions a gather");
  const auto draws = gman::lightSamples(optionsWith("lightsamples", 32));
  check(draws.area == 32 && draws.gather == 16, "lightsamples does not move the gather's count");
  const auto directions = gman::lightSamples(optionsWith("gathersamples", 32));
  check(directions.gather == 32 && directions.area == 4 && directions.dome == absent.dome,
        "gathersamples moves neither the area draws nor the dome rays");
  check(gman::lightSamples(optionsWith("gathersamples", 0)).gather == 0, "gathersamples 0 is a count of 0");
  check(gman::lightSamples(optionsWith("gathersamples", -1)).gather == 16, "a negative gathersamples gives 16");
}

void checkDiffuseTransmitterProbe() {
  const auto receiver = receiverWith(lambertShader(), {});
  const auto sheet = Scene({receiver, sheetOf(kWideRadius, {})});
  const auto opaque =
      Scene({receiver, Surface{std::make_shared<LobeShader>(0.5, 0.0), pt(0.0, 0.0, kSheetZ), 1.0, {}}});
  auto black = Surface{std::make_shared<TintedSheet>(), pt(0.0, 0.0, kSheetZ), 1.0, {}};
  black.tint = 0.0;
  const auto tinted = Scene({receiver, black});
  if (!sheet.hasHit() || !opaque.hasHit() || !tinted.hasHit()) {
    return;
  }
  check(sheet.holdsDiffuseTransmitter(), "a scene with a sheet holds a diffuse transmitter");
  check(!opaque.holdsDiffuseTransmitter(), "a scene of Lambert lobes holds none");
  check(tinted.holdsDiffuseTransmitter(), "a sheet tinted by a black Cs, which a primitive's Cs can replace, is found");
}

bool sameDraws(std::vector<GMANLight> const& a, std::vector<GMANLight> const& b) {
  return std::ranges::equal(a, b, [](GMANLight const& x, GMANLight const& y) {
    return samePoint(x.getPosition(), y.getPosition()) && sameColor(x.getCl(), y.getCl());
  });
}

void checkGatherMovesNoAreaDraw() {
  const auto what = std::string("the gather of an area light");
  const auto emitting = Emitting();
  const auto scene = Scene({receiverWith(lambertShader(), {}), sheetOf(kWideRadius, {}),
                            emitting.surface(pt(0.0, 0.0, kSheetZ - 2.0), 4.0)});
  if (!scene.hasHit()) {
    return;
  }
  auto shaded = scene.sample();
  const auto Ci = scene.shadeHit(&shaded).Ci;
  check(!gman::isBlack(Ci), what + " lights the receiver behind the sheet: " + describe(Ci));
  auto fresh = scene.sample();
  fresh.claimShadingPoint();
  const auto after = shaded.draw(scene.point().P, scene.receiver());
  check(!after.empty() && sameDraws(after, fresh.draw(scene.point().P, scene.receiver())),
        what + " moves no draw of the next shading point");
}

// The hit's area draws are those of its own place in the order of shading, ahead of the hits its shader traces.
void checkTraceLeavesTheHitItsDraws() {
  const auto what = std::string("a shader that traces");
  const auto emitting = Emitting();
  const auto card = Surface{std::make_shared<LobeShader>(0.0, 0.0), pt(0.0, -10.0, 0.0), 3.0, {}};
  const auto emitter = emitting.surface(pt(4.0, 3.0, 1.0), 2.0);
  const auto toCard = gman::normalized(vec(0.0, -10.0, -kReceiverZ)).value_or(GMANVector());
  const auto tracing = Scene({receiverWith(std::make_shared<TracingShader>(toCard), {}), card, emitter});
  const auto plain = Scene({receiverWith(lambertShader(), {}), card, emitter});
  if (!tracing.hasHit() || !plain.hasHit()) {
    return;
  }
  auto probe = tracing.sample();
  const auto Ci = tracing.shadeHit(&probe).Ci;
  auto once = tracing.sample();
  once.claimShadingPoint();
  once.claimShadingPoint();
  check(sameDraws(probe.draw(tracing.point().P, tracing.receiver()), once.draw(tracing.point().P, tracing.receiver())),
        what + ": the trace shades a second point");
  const auto expected = plain.shadeHit().Ci;
  check(!gman::isBlack(expected), what + ": the emitter lights the receiver");
  check(sameColor(Ci, expected),
        what + " leaves the hit its draws: " + describe(Ci) + " against " + describe(expected));
}

void checkLightBehindASheet() {
  const auto front = colour(7.0, 11.0, 13.0);
  const auto behind = colour(3.0, 2.0, 1.0);
  const auto pass = SidedPass(front, behind);
  constexpr auto opacity = 0.5;
  constexpr auto tint = 0.8;
  auto sheet = Surface{std::make_shared<TintedSheet>(), pt(0.0, 0.0, kReceiverZ), kReceiverRadius, {}, 0.0, opacity};
  sheet.tint = tint;
  const auto scene = Scene({sheet});
  if (scene.hasHit()) {
    checkColour("a sheet under no light, Os * Kt * Cs times the pass's light behind it", scene.shadeUnder(pass).Ci,
                behind * real(opacity * kKt * tint));
  }
}

void checkOpaqueSurfaceAsksForNoFarSide() {
  const auto pass = SidedPass(colour(7.0, 11.0, 13.0), colour(3.0, 2.0, 1.0));
  const auto scene = Scene({receiverWith(lambertShader(), {})});
  if (scene.hasHit()) {
    const auto Ci = scene.shadeUnder(pass).Ci;
    check(gman::isBlack(Ci) && pass.farSideQueries() == 0,
          "an opaque Lambert surface asks the pass for no far side: " + describe(Ci));
  }
}

// The scene's reading under a pass that answers black, and with no pass.
void checkUnderPassAndWithout(std::string const& what, Scene const& scene, GMANColor const& under,
                              GMANColor const& without) {
  if (!scene.hasHit()) {
    return;
  }
  const auto pass = SidedPass(gman::kBlack, gman::kBlack);
  checkColour(what + ", under a pass", scene.shadeUnder(pass).Ci, under);
  checkColour(what + ", with no pass", scene.shadeHit().Ci, without);
}

void checkEveryLightFromTheSheet() {
  const auto lamps = Lamps();
  const auto other = GMANLight(GMAN_LIGHT_DISTANT, colour(0.5, 1.0, 2.0), GMANPoint(), vec(0.0, 0.0, 1.0));
  const auto lit = std::vector<GMANLight const*>{&lamps.distant};
  const auto both = std::vector<GMANLight const*>{&lamps.distant, &other};
  const auto one = lampTimes(kRho * kKt);
  const auto two = one + colour(0.5, 1.0, 2.0) * real(kRho * kKt);
  const auto wide = std::vector<Surface>{receiverWith(lambertShader(), lit), sheetOf(kWideRadius, lit)};
  checkUnderPassAndWithout("a lit receiver behind a wide sheet", Scene(wide), one, one);
  checkUnderPassAndWithout("a receiver with no light behind a wide sheet",
                           Scene({receiverWith(lambertShader(), {}), sheetOf(kWideRadius, lit)}), one, gman::kBlack);
  checkUnderPassAndWithout("two lights on the sheet and one on the receiver",
                           Scene({receiverWith(lambertShader(), lit), sheetOf(kWideRadius, both)}), two, one);
  const auto uncounted = Scene(wide, 0);
  checkUnderPassAndWithout("a count of 0 behind a wide sheet", uncounted, one, one);
  const auto pass = SidedPass(gman::kBlack, gman::kBlack);
  check(!uncounted.hasHit() || !uncounted.gathersUnder(pass), "a count of 0 under a pass casts no gather ray");
}

// Two opaque sheets in series pass no glow. A real pass reports that light.
void checkSheetsInSeriesUnderAPass() {
  const auto lamps = Lamps();
  const auto lit = std::vector<GMANLight const*>{&lamps.distant};
  const auto farther = Surface{sheetShader(), pt(0.0, 0.0, kSheetZ - 1.0), kWideRadius, lit};
  checkUnderPassAndWithout("two opaque sheets in series",
                           Scene({receiverWith(lambertShader(), lit), sheetOf(kWideRadius, lit), farther}),
                           gman::kBlack, gman::kBlack);
}

void checkMirrorGathersNothingUnderAPass() {
  const auto lamps = Lamps();
  const auto lit = std::vector<GMANLight const*>{&lamps.distant};
  const auto shader = std::make_shared<LobeShader>(0.0, 0.0, 0.5);
  const auto scene = Scene({receiverWith(shader, lit), sheetOf(kWideRadius, lit)});
  const auto pass = SidedPass(gman::kBlack, gman::kBlack);
  check(scene.hasHit() && !scene.gathersUnder(pass) && !scene.gathers(), "a mirror receiver claims no gather");
}

// The mean green of the hit over kMeanSamples camera samples under a pass that answers black.
double meanGreenUnderAPass(Scene const& scene) {
  const auto pass = SidedPass(gman::kBlack, gman::kBlack);
  auto sum = 0.0;
  for (auto gridX = 0; gridX < kMeanSamples; ++gridX) {
    sum += scene.shadeUnder(pass, gridX).Ci.getGreen();
  }
  return sum / kMeanSamples;
}

// The form factor of a disk of radius r at height h, its axis a away from the point.
double besideDiskFormFactor(double a, double h, double r) {
  const auto sum = a * a + h * h + r * r;
  return (1.0 - (a * a + h * h - r * r) / std::sqrt(sum * sum - 4.0 * a * a * r * r)) / 2.0;
}

// A lit receiver gathers the sheet that no shadow ray of its lamp meets.
void checkSheetBesideTheShadowRayUnderAPass() {
  const auto what = std::string("a lit receiver beside a sheet its shadow ray misses");
  const auto lamps = Lamps();
  const auto lit = std::vector<GMANLight const*>{&lamps.distant};
  const auto scene = Scene({receiverWith(lambertShader(), lit), sideSheet(lit)});
  if (!scene.hasHit()) {
    return;
  }
  const auto formFactor = besideDiskFormFactor(kBesideAxis, kReceiverZ - kSheetZ, kBesideRadius);
  const auto expected = lampTimes(kRho * (1.0 + kKt * formFactor)).getGreen();
  const auto mean = meanGreenUnderAPass(scene);
  check(std::fabs(mean - expected) <= kBesideTolerance * expected,
        std::format("{}, under a pass: mean {} against rho * I * (1 + Kt * F) = {}", what, mean, expected));
  checkColour(what + ", with no pass", scene.shadeHit().Ci, lampTimes(kRho));
}

// The lamp is behind the receiver and beyond a wide sheet in the plane x = 10, half of the receiver's
// view. Only the gather reaches the sheet's glow.
void checkReceiverFacingAwayUnderAPass() {
  const auto what = std::string("a receiver facing away from the lamp, beside a sheet");
  const auto toward = gman::normalized(vec(2.0, 0.0, 1.0)).value_or(GMANVector());
  const auto lamp = GMANLight(GMAN_LIGHT_DISTANT, colour(2.0, 1.5, 1.0), GMANPoint(), -toward);
  const auto lit = std::vector<GMANLight const*>{&lamp};
  const auto sheet = Surface{sheetShader(), pt(10.0, 0.0, 0.0), kWideRadius, lit, std::numbers::pi / 2.0};
  const auto scene = Scene({receiverWith(lambertShader(), lit), sheet});
  if (!scene.hasHit()) {
    return;
  }
  const auto expected = lampTimes(kRho * kKt * 0.5 * static_cast<double>(toward.getX())).getGreen();
  const auto mean = meanGreenUnderAPass(scene);
  check(std::fabs(mean - expected) <= kFacingAwayTolerance * expected,
        std::format("{}, under a pass: mean {} against {}", what, mean, expected));
  const auto Ci = scene.shadeHit().Ci;
  check(gman::isBlack(Ci), what + ", with no pass, is black: " + describe(Ci));
}

void checkAreaLightThroughASheetUnderAPass() {
  const auto what = std::string("an area light behind a wide sheet, under a pass as without one");
  const auto emitting = Emitting();
  const auto scene = Scene({receiverWith(lambertShader(), {}), sheetOf(kWideRadius, {}),
                            emitting.surface(pt(0.0, 0.0, kSheetZ - 2.0), 4.0)});
  if (!scene.hasHit()) {
    return;
  }
  const auto pass = SidedPass(gman::kBlack, gman::kBlack);
  const auto without = scene.shadeHit().Ci;
  check(!gman::isBlack(without), what + ": the sheet passes the emitter's light");
  checkColour(what, scene.shadeUnder(pass).Ci, without);
}

// Each of two wide sheets of coverage c passes c * Kt of the light that the other leaves it, 1 - c.
void checkTwoSheetsOfHalfCoverageUnderAPass() {
  constexpr auto coverage = 0.5;
  const auto lamps = Lamps();
  const auto lit = std::vector<GMANLight const*>{&lamps.distant};
  const auto farther = Surface{sheetShader(), pt(0.0, 0.0, kSheetZ - 1.0), kWideRadius, lit, 0.0, coverage};
  const auto scene = Scene({receiverWith(lambertShader(), {}), sheetOf(kWideRadius, lit, coverage), farther});
  checkUnderPassAndWithout("two wide sheets of Os 0.5 and no light on the receiver", scene,
                           lampTimes(2.0 * kRho * coverage * kKt * (1.0 - coverage)), gman::kBlack);
}

// One gather under a pass takes the draws that each emitter's gather takes where it is the only emitter.
void checkTwoEmittersThroughASheetUnderAPass() {
  const auto what = std::string("a red and a green area light behind a wide sheet, under a pass");
  const auto red = Emitting{colour(5.0, 0.0, 0.0)};
  const auto green = Emitting{colour(0.0, 5.0, 0.0)};
  const auto redDisk = red.surface(pt(-2.0, 0.0, kSheetZ - 2.0), 1.5);
  const auto greenDisk = green.surface(pt(2.0, 0.0, kSheetZ - 2.0), 1.5);
  const auto receiver = receiverWith(lambertShader(), {});
  const auto sheet = sheetOf(kWideRadius, {});
  const auto both = Scene({receiver, sheet, redDisk, greenDisk});
  const auto redAlone = Scene({receiver, sheet, redDisk});
  const auto greenAlone = Scene({receiver, sheet, greenDisk});
  if (!both.hasHit() || !redAlone.hasHit() || !greenAlone.hasHit()) {
    return;
  }
  const auto redGlow = redAlone.shadeHit().Ci;
  const auto greenGlow = greenAlone.shadeHit().Ci;
  check(redGlow.getRed() > 0.0f && greenGlow.getGreen() > 0.0f, what + ": each emitter alone lights the receiver");
  const auto pass = SidedPass(gman::kBlack, gman::kBlack);
  checkColour(what + " reads the sum of each alone with no pass", both.shadeUnder(pass).Ci, redGlow + greenGlow);
}

void checkTracedHitShowsTheGlow() {
  const auto what = std::string("a receiver behind a wide sheet, reached through trace()");
  const auto lamps = Lamps();
  const auto lit = std::vector<GMANLight const*>{&lamps.distant};
  const auto scene = Scene({receiverWith(lambertShader(), {}), sheetOf(kWideRadius, lit)});
  if (!scene.hasHit()) {
    return;
  }
  const auto pass = SidedPass(gman::kBlack, gman::kBlack);
  const auto direct = scene.shadeUnder(pass).Ci;
  checkColour(what + ": shaded directly, rho * Kt * I", direct, lampTimes(kRho * kKt));
  checkColour(what + " reads as shaded directly", scene.traceUnder(pass), direct);
}

void checkTracedSheetShowsTheLightBehindIt() {
  const auto what = std::string("a sheet with light behind it, reached through trace()");
  const auto behind = colour(3.0, 2.0, 1.0);
  const auto pass = SidedPass(colour(7.0, 11.0, 13.0), behind);
  constexpr auto opacity = 0.5;
  const auto scene =
      Scene({Surface{std::make_shared<TintedSheet>(), pt(0.0, 0.0, kReceiverZ), kReceiverRadius, {}, 0.0, opacity}});
  if (!scene.hasHit()) {
    return;
  }
  const auto direct = scene.shadeUnder(pass).Ci;
  checkColour(what + ": shaded directly, Os * Kt times the light behind", direct, behind * real(opacity * kKt));
  checkColour(what + " reads as shaded directly", scene.traceUnder(pass), direct);
}

} // namespace

int main() {
  checkWideSheet();
  checkSheetOfHalfCoverage();
  checkCardBeforeTheSheet();
  checkTwoSheetsOfHalfCoverage();
  checkOpaqueBehindTheSheet();
  checkTwoOpaqueSheetsInSeries();
  checkEachLampGathersItsOwnLight();
  checkSheetWithoutTheLight();
  checkLitSideAddsNothing();
  checkSheetBesideTheShadowRayAddsNothing();
  checkShaderWithoutBSDF();
  checkUnboundTracerGathersNothing();
  checkMirrorDrawsGatherNothing();
  checkGathersDrawDistinctPatterns();
  checkGatherMovesNoAreaDraw();
  checkEachEmitterGathersItsOwnLight();
  checkCrossedDrawsAddTheWholeGather("an area light half behind a sheet", {});
  checkCrossedDrawsAddTheWholeGather("an area light whose half behind a sheet is hidden", {halfCard()});
  checkBlockedLampGathers();
  checkBlockedEmitterGathers();
  checkGatherSharesTheBlackDraws(180.0, [](double /*x*/, double y) { return y > 0.0; });
  checkGatherSharesTheBlackDraws(90.0, [](double x, double y) { return x > 0.0 && y > 0.0; });
  checkEachEmitterSharesItsOwnBlackDraws();
  checkAttenuatedDrawsAddNothing();
  checkUnblockedEmitterGathersNothing();
  checkCrossingPastAnOpaqueBlocker();
  checkGatherCounts();
  checkDefaultGatherNoise();
  checkCountOfZeroPassesAnAreaLight();
  checkOptionCounts();
  checkDiffuseTransmitterProbe();
  checkTraceLeavesTheHitItsDraws();
  checkLightBehindASheet();
  checkOpaqueSurfaceAsksForNoFarSide();
  checkEveryLightFromTheSheet();
  checkSheetsInSeriesUnderAPass();
  checkMirrorGathersNothingUnderAPass();
  checkSheetBesideTheShadowRayUnderAPass();
  checkReceiverFacingAwayUnderAPass();
  checkAreaLightThroughASheetUnderAPass();
  checkTwoSheetsOfHalfCoverageUnderAPass();
  checkTwoEmittersThroughASheetUnderAPass();
  checkTracedHitShowsTheGlow();
  checkTracedSheetShowsTheLightBehindIt();
  return checkSummary("raytracergather: a diffuse transmitter's glow lights a BSDF-lit receiver");
}
