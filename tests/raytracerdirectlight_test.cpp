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
 * The direct light of GMANRayTracer::shadeHit. A shader that leaves
 * definesBSDF() false is shaded as gman::shade shades it, bit for bit, under
 * delta lights and under the draws of an area light. A shader that defines its
 * BSDF takes every light with a direction through that BSDF and everything
 * else from computeCi, both scaled by Oi once: a point light reads its Lambert
 * lobe, an area light the sum of the view's eval over the draws and a point
 * light at the hit itself, which has no direction there, nothing. A mirror or a
 * dielectric lobe beside the Lambert one leaves an area light's share as it is.
 */

#include <cmath>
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

constexpr double kRelative = 1.0e-5;
constexpr double kRed = 0.75;
constexpr double kRoughness = 0.1;
constexpr double kGlossAlpha = 0.5;
constexpr double kDiskZ = 5.0;
constexpr int kDrawsPerEmitter = 4;
constexpr int kGridX = 3;
constexpr int kGridY = 5;

// The light of the illuminance loop: ambient(), diffuse() and specular(), times
// Os. definesBSDF() is false.
class LoopShader : public GMANSurfaceShader {
public:
  GMANColor computeCi(GMANSurfaceEnv const& se) const override {
    const auto nf = se.faceforward(se.N, se.I, se.Ng);
    auto vf = -se.I;
    vf = gman::normalized(vf).value_or(vf);
    const auto lit = se.ambient() + se.diffuse(nf) + se.specular(nf, vf, real(kRoughness));
    return se.Os * lit;
  }

  GMANColor computeOi(GMANSurfaceEnv const& se) const override { return se.Os; }
};

// The same computeCi, with a red Lambert lobe as its BSDF.
class RedLobeShader : public LoopShader {
public:
  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override {
    auto builder = gman::BSDFBuilder(se.N);
    builder.addLambert(colour(kRed, 0.0, 0.0));
    return builder.build();
  }

  bool definesBSDF() const override { return true; }
};

// RedLobeShader with a clear dielectric lobe before the Lambert one.
class RedLobeAndDielectricShader : public RedLobeShader {
public:
  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override {
    auto builder = gman::BSDFBuilder(se.N);
    builder.addDielectric(gman::kWhite, real(1.5));
    builder.addLambert(colour(kRed, 0.0, 0.0));
    return builder.build();
  }
};

// RedLobeShader with a mirror lobe beside the Lambert one.
class RedLobeAndMirrorShader : public RedLobeShader {
public:
  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override {
    auto builder = gman::BSDFBuilder(se.N);
    builder.addLambert(colour(kRed, 0.0, 0.0));
    builder.addMirror(gman::kWhite);
    return builder.build();
  }
};

// The same computeCi, with a red GGX lobe as its BSDF.
class RedGlossShader : public RedLobeShader {
public:
  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override {
    auto builder = gman::BSDFBuilder(se.N);
    builder.addGGX(colour(kRed, 0.0, 0.0), real(kGlossAlpha));
    return builder.build();
  }
};

// A disk of the given radius about (x, y, z) in a plane of constant z, turned
// half a turn about its x axis by turn.
gman::Owned<GMANRayDisk> diskAt(double x, double y, double z, double radius, double turn) {
  auto place = GMANMatrix4();
  place = place * gman::rot<gman::Real>(real(turn), real(1.0), real(0.0), real(0.0)) *
          gman::trans<gman::Real>(real(x), real(y), real(z));
  return gman::make<GMANRayDisk>(real(0.0), real(radius), real(360.0), GMANParameterList(), makeTransform(place));
}

// A disk facing a ray from the origin along +z, lit by lights, and, when
// asked, an area emitter beside it and off that ray.
class Scene {
public:
  Scene(std::shared_ptr<GMANSurfaceShader const> const& shader, std::vector<GMANLight const*> const& lights,
        GMANColor const& os, bool withEmitter) {
    auto builder = gman::WorldBuilder();
    auto disk = diskAt(0.0, 0.0, kDiskZ, 2.0, 0.0);
    appearance.shader = shader;
    appearance.Cs = gman::kWhite;
    appearance.Os = os;
    appearance.lights = lights;
    disk->setAppearance(appearance);
    builder.add(std::move(disk));
    if (withEmitter) {
      auto emitter = diskAt(2.0, -1.5, 3.0, 0.5, std::numbers::pi);
      auto lit = gman::Appearance();
      lit.shader = shader;
      lit.Os = gman::kWhite;
      lit.areaLight = &area;
      emitter->setAppearance(lit);
      builder.add(std::move(emitter));
    }
    world = std::move(builder).freeze();
    bvh.build(world);
    areaLights.emitters = gman::emitters(world);
    std::erase_if(areaLights.emitters, [](gman::Emitter const& e) { return e.shape == nullptr; });
    areaLights.drawsPerEmitter = kDrawsPerEmitter;
    found = bvh.nearestHit(ray, hit, primitive);
    check(found, "setup: the ray hits the disk");
  }

  // The shading of the hit, with the draws of a camera sample on the emitter.
  gman::Shading shadeHit() const {
    auto sample = GMANAreaLightSample(areaLights, kGridX, kGridY);
    const auto tracer = GMANRayTracer(bvh, occluder, identity, gman::kBlack, 0, nullptr, &sample);
    return tracer.shadeHit(*primitive, ray, hit);
  }

  // The draws of shadeHit's sample.
  std::vector<GMANLight> draws() const {
    return GMANAreaLightSample(areaLights, kGridX, kGridY).draw(hit.point, *primitive);
  }

  // gman::shade's answer at the hit, with extra appended to the lights and no
  // occluder, since nothing stands between the hit and a light.
  gman::Shading shade(std::vector<GMANLight> const& extra) const {
    auto lit = appearance;
    for (auto const& light : extra) {
      lit.lights.push_back(&light);
    }
    return gman::shade(lit, point(), identity);
  }

  gman::SurfacePoint point() const { return gman::hitSurfacePoint(ray, hit); }

  bool hasHit() const { return found; }

  gman::Appearance appearance;

private:
  GMANLight area = GMANLight(GMAN_LIGHT_AREA, colour(5.0, 5.0, 5.0), GMANPoint(), GMANVector());
  GMANRayBVH bvh;
  GMANRayOccluder occluder = GMANRayOccluder(bvh);
  GMANMatrix4 identity;
  GMANWorld world;
  GMANAreaLights areaLights;
  GMANRay ray = GMANRay(GMANPoint(), vec(0.0, 0.0, 1.0), RI_EPSILON, RI_INFINITY);
  GMANHit hit;
  GMANRayPrimitive const* primitive = nullptr;
  bool found = false;
};

bool isNear(GMANColor const& actual, GMANColor const& expected) {
  const auto channelNear = [](double a, double e) { return std::fabs(a - e) <= kRelative * std::fabs(e); };
  return channelNear(actual.getRed(), expected.getRed()) && channelNear(actual.getGreen(), expected.getGreen()) &&
         channelNear(actual.getBlue(), expected.getBlue());
}

std::string describe(GMANColor const& c) { return std::format("({}, {}, {})", c.getRed(), c.getGreen(), c.getBlue()); }

void checkColour(std::string const& what, GMANColor const& actual, GMANColor const& expected) {
  check(isNear(actual, expected), what + ": " + describe(actual) + ", expected " + describe(expected));
}

struct Lamps {
  GMANLight point = GMANLight(GMAN_LIGHT_POINT, colour(8.0, 6.0, 4.0), pt(1.0, 0.5, 3.0), GMANVector());
  GMANLight ambient = GMANLight(GMAN_LIGHT_AMBIENT, colour(0.1, 0.2, 0.3), GMANPoint(), GMANVector());
};

void checkLoopShaderShadesAsShade(bool withEmitter) {
  const auto what = std::string(withEmitter ? "an area light" : "a point light and an ambient light") +
                    " on a shader without definesBSDF()";
  const auto lamps = Lamps();
  const auto scene = Scene(std::make_shared<LoopShader>(), {&lamps.point, &lamps.ambient}, gman::kWhite, withEmitter);
  if (!scene.hasHit()) {
    return;
  }
  const auto draws = scene.draws();
  check(draws.empty() != withEmitter, what + ": the emitter has draws where the scene has one");

  const auto traced = scene.shadeHit();
  const auto expected = scene.shade(draws);
  check(!gman::isBlack(expected.Ci), what + ": the hit is lit");
  check(sameColor(traced.Ci, expected.Ci) && sameColor(traced.Oi, expected.Oi),
        what + ": shadeHit is gman::shade's answer, " + describe(traced.Ci) + " against " + describe(expected.Ci));
}

// Os * (ambient + red * Cl * cos(theta_i)): the ambient light from computeCi,
// the point light from the lobe.
GMANColor lobeAndAmbient(Lamps const& lamps, GMANPoint const& p, GMANColor const& os) {
  auto l = GMANVector();
  auto cl = GMANColor();
  lamps.point.sample(p, l, cl);
  l = gman::normalized(l).value_or(l);
  const auto cosine = std::fabs(static_cast<double>(l.getZ()));
  const auto& ambient = lamps.ambient.getCl();
  return colour(os.getRed() * (ambient.getRed() + kRed * cl.getRed() * cosine), os.getGreen() * ambient.getGreen(),
                os.getBlue() * ambient.getBlue());
}

void checkRedLobeUnderDeltaLights(std::string const& what, GMANColor const& os) {
  const auto lamps = Lamps();
  const auto scene = Scene(std::make_shared<RedLobeShader>(), {&lamps.point, &lamps.ambient}, os, false);
  if (!scene.hasHit()) {
    return;
  }
  const auto shading = scene.shadeHit();
  checkColour(what, shading.Ci, lobeAndAmbient(lamps, scene.point().P, os));
  check(sameColor(shading.Oi, os), what + ": Oi is computeOi's answer");
}

void checkLobeUnderAreaLight(std::string const& what, std::shared_ptr<GMANSurfaceShader const> const& shader) {
  const auto scene = Scene(shader, {}, gman::kWhite, true);
  if (!scene.hasHit()) {
    return;
  }
  const auto draws = scene.draws();
  check(!draws.empty(), what + ": the emitter has draws");

  const auto point = scene.point();
  const auto view = gman::bsdf(scene.appearance, point, GMANMatrix4()).toward(-point.I);
  auto red = 0.0;
  auto green = 0.0;
  auto blue = 0.0;
  for (auto const& draw : draws) {
    auto l = GMANVector();
    auto cl = GMANColor();
    draw.sample(point.P, l, cl);
    l = gman::normalized(l).value_or(l);
    const auto response = view.eval(l);
    red += static_cast<double>(response.getRed()) * std::numbers::pi * cl.getRed();
    green += static_cast<double>(response.getGreen()) * std::numbers::pi * cl.getGreen();
    blue += static_cast<double>(response.getBlue()) * std::numbers::pi * cl.getBlue();
  }

  const auto shading = scene.shadeHit();
  check(red > 0.0, what + ": the draws light the hit");
  checkColour(what + ", the sum of the view's eval over the draws", shading.Ci, colour(red, green, blue));
}

void checkDeltaLobeBesideLambert(std::string const& what, std::shared_ptr<GMANSurfaceShader const> const& shader) {
  const auto with = Scene(shader, {}, gman::kWhite, true);
  const auto alone = Scene(std::make_shared<RedLobeShader>(), {}, gman::kWhite, true);
  if (!with.hasHit() || !alone.hasHit()) {
    return;
  }
  const auto expected = alone.shadeHit().Ci;
  check(!gman::isBlack(expected), what + ": the area light lights the Lambert lobe");
  checkColour(what + " takes the light of the Lambert lobe alone", with.shadeHit().Ci, expected);
}

void checkLightAtTheHitAddsNothing() {
  const auto what = std::string("a point light at the hit");
  const auto lamps = Lamps();
  const auto atHit = GMANLight(GMAN_LIGHT_POINT, colour(8.0, 6.0, 4.0), pt(0.0, 0.0, kDiskZ), GMANVector());
  const auto shader = std::make_shared<RedLobeShader>();
  const auto with = Scene(shader, {&atHit, &lamps.ambient}, gman::kWhite, false);
  const auto without = Scene(shader, {&lamps.ambient}, gman::kWhite, false);
  if (!with.hasHit() || !without.hasHit()) {
    return;
  }
  check(samePoint(with.point().P, atHit.getPosition()), what + ": the light is at the hit");

  const auto expected = without.shadeHit().Ci;
  check(!gman::isBlack(expected), what + ": the ambient light lights the hit");
  const auto actual = with.shadeHit().Ci;
  check(sameColor(actual, expected), what + " adds nothing: " + describe(actual) + " against " + describe(expected));
}

} // namespace

int main() {
  checkLoopShaderShadesAsShade(false);
  checkLoopShaderShadesAsShade(true);
  checkRedLobeUnderDeltaLights("a point light and an ambient light on a red lobe", gman::kWhite);
  checkRedLobeUnderDeltaLights("an Os that differs by channel", colour(0.5, 0.75, 0.25));
  checkLobeUnderAreaLight("a red lobe under an area light", std::make_shared<RedLobeShader>());
  checkLobeUnderAreaLight("a red GGX lobe under an area light", std::make_shared<RedGlossShader>());
  checkDeltaLobeBesideLambert("a Lambert and a dielectric lobe", std::make_shared<RedLobeAndDielectricShader>());
  checkDeltaLobeBesideLambert("a Lambert and a mirror lobe", std::make_shared<RedLobeAndMirrorShader>());
  checkLightAtTheHitAddsNothing();
  return checkSummary("raytracerdirectlight: the BSDF lights what has a direction and computeCi the rest");
}
