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
 * gman::shadeWithBSDF fills one GMANSurfaceEnv and calls computeCi,
 * computeOi and bsdf once each. Its env holds the lights without a direction,
 * in order, and the point's spaces, Cs and Os; occluder, tracer and indirect
 * are bound for computeCi and computeOi and null for bsdf. Ci reads a
 * non-finite channel as 0, Oi is computeOi's answer unclamped, and the BSDF
 * carries the point's N as its base normal. A null shader and a shader whose
 * definesBSDF is false give an empty answer with no virtual run and no ray
 * cast. gman::bsdf and gman::opacity give a shader whose definesBSDF is true
 * no lights, and any other all of them, as gman::shade and gman::albedo give
 * every shader. The shaders here are written in the test.
 */

#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "check.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmancoordinatesystems.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmanocclude.h"
#include "gmanpoint.h"
#include "gmanprimitive.h"
#include "gmanreal.h"
#include "gmanshaderenvironment.h"
#include "gmanshading.h"
#include "gmansurfaceshader.h"
#include "gmantrace.h"
#include "gmanvector.h"
#include "shadingtesthelpers.h"

namespace {

using namespace shadingtest;

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInfinity = std::numeric_limits<double>::infinity();

bool sameMatrix(GMANMatrix4 const& a, GMANMatrix4 const& b) {
  for (auto row = std::size_t{0}; row < 4; ++row) {
    for (auto column = std::size_t{0}; column < 4; ++column) {
      if (a[row][column] != b[row][column]) {
        return false;
      }
    }
  }
  return true;
}

bool sameOptionalMatrix(std::optional<GMANMatrix4> const& a, std::optional<GMANMatrix4> const& b) {
  if (a.has_value() != b.has_value()) {
    return false;
  }
  return !a.has_value() || sameMatrix(*a, *b);
}

struct OccluderCall {
  bool fromTerminator;
  GMANPoint P;
  GMANVector towardLight;
};

class RecordingOccluder : public gman::Occluder {
public:
  GMANColor transmission(GMANLight const&, GMANPoint const& P, GMANVector const& towardLight, GMANVector const&,
                         gman::Real, gman::Real) const override {
    calls.push_back({false, P, towardLight});
    return answer;
  }

  GMANColor transmissionFromTerminator(GMANLight const&, GMANPoint const& P, GMANVector const& towardLight,
                                       GMANVector const&, gman::Real, gman::Real, GMANPrimitive const&) const override {
    calls.push_back({true, P, towardLight});
    return answer;
  }

  GMANColor answer = colour(0.5, 0.25, 0.75);
  mutable std::vector<OccluderCall> calls;
};

class RecordingTracer : public gman::Tracer {
public:
  GMANColor trace(GMANPoint const& P, GMANVector const&, GMANVector const&, gman::Real,
                  GMANColor const&) const override {
    ++calls;
    from = P;
    return colour(0.25, 0.5, 0.75);
  }

  mutable int calls = 0;
  mutable GMANPoint from;
};

struct Seen {
  GMANSurfaceEnv env;
  std::size_t lightCapacity = 0;
};

Seen seenOf(GMANSurfaceEnv const& se) { return Seen{se, se.lights.capacity()}; }

struct Probe {
  int ciCalls = 0;
  int oiCalls = 0;
  int bsdfCalls = 0;
  GMANColor transmitted;
  Seen ci;
  Seen oi;
  Seen bsdf;
};

class ProbeShader : public GMANSurfaceShader {
public:
  ProbeShader(Probe* probe, GMANColor const& ciAnswer, GMANColor const& oiAnswer, GMANLight const* rayLight)
      : probe(probe), ciAnswer(ciAnswer), oiAnswer(oiAnswer), rayLight(rayLight) {}

  GMANColor computeCi(GMANSurfaceEnv const& se) const override {
    ++probe->ciCalls;
    probe->ci = seenOf(se);
    if (se.occluder != nullptr) {
      probe->transmitted =
          se.occluder->transmission(*rayLight, se.P, vec(0.0, 0.0, 1.0), se.Ng, real(1.0), se.surfaceMagnitude);
    }
    se.trace(vec(0.0, 0.0, 1.0), gman::kWhite);
    return ciAnswer;
  }

  GMANColor computeOi(GMANSurfaceEnv const& se) const override {
    ++probe->oiCalls;
    probe->oi = seenOf(se);
    return oiAnswer;
  }

  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override {
    ++probe->bsdfCalls;
    probe->bsdf = seenOf(se);
    auto builder = gman::BSDFBuilder(se.N);
    builder.addLambert(se.Cs);
    return builder.build();
  }

private:
  Probe* probe;
  GMANColor ciAnswer;
  GMANColor oiAnswer;
  GMANLight const* rayLight;
};

class DefiningShader : public ProbeShader {
public:
  using ProbeShader::ProbeShader;

  bool definesBSDF() const override { return true; }
};

struct Lights {
  GMANLight spot = GMANLight(GMAN_LIGHT_SPOT, colour(1.0, 1.0, 1.0), pt(0.0, 5.0, 0.0), vec(0.0, -1.0, 0.0), real(0.5),
                             real(0.1), real(1.0));
  GMANLight dome = GMANLight(GMAN_LIGHT_DOME, colour(0.1, 0.2, 0.3), GMANPoint(), GMANVector());
  GMANLight point = GMANLight(GMAN_LIGHT_POINT, colour(2.0, 2.0, 2.0), pt(1.0, 4.0, 0.0), GMANVector());
  GMANLight ambient = GMANLight(GMAN_LIGHT_AMBIENT, colour(0.3, 0.2, 0.1), GMANPoint(), GMANVector());
  GMANLight area = GMANLight(GMAN_LIGHT_AREA, colour(1.0, 1.0, 1.0), GMANPoint(), GMANVector());
  GMANLight distant = GMANLight(GMAN_LIGHT_DISTANT, colour(1.0, 1.0, 1.0), GMANPoint(), vec(0.0, -1.0, 0.0));

  std::vector<GMANLight const*> all() const { return {&spot, &dome, &point, &ambient, &area, &distant}; }
  std::vector<GMANLight const*> withDirection() const { return {&spot, &point, &area, &distant}; }
  std::vector<GMANLight const*> withoutDirection() const { return {&dome, &ambient}; }
};

struct Scene {
  Lights lights;
  PlainPrimitive primitive;
  RecordingOccluder occluder;
  RecordingTracer tracer;
  GMANColor indirect = colour(0.05, 0.1, 0.15);
  Probe probe;
  gman::Appearance appearance;
  gman::SurfacePoint point;
  GMANMatrix4 cameraToWorld = gman::trans(real(5.0), real(6.0), real(7.0));

  Scene(bool defines, GMANColor const& ciAnswer, GMANColor const& oiAnswer) {
    if (defines) {
      appearance.shader = std::make_shared<DefiningShader>(&probe, ciAnswer, oiAnswer, &lights.distant);
    } else {
      appearance.shader = std::make_shared<ProbeShader>(&probe, ciAnswer, oiAnswer, &lights.distant);
    }
    appearance.lights = lights.all();
    appearance.Cs = colour(0.1, 0.2, 0.3);
    appearance.Os = colour(0.9, 0.8, 0.7);

    auto spaces = std::make_shared<gman::ShadingSpaces>();
    spaces->objectToCamera = gman::trans(real(1.0), real(2.0), real(3.0));
    spaces->cameraToObject = gman::trans(real(-1.0), real(-2.0), real(-3.0));
    spaces->shaderToCamera = gman::scale(real(2.0), real(3.0), real(4.0));
    spaces->cameraToShader = std::nullopt;
    spaces->coordinateSystems = std::make_shared<gman::CoordinateSystems>(
        gman::CoordinateSystems().with("tag", gman::trans(real(9.0), real(8.0), real(7.0))));
    appearance.spaces = spaces;

    point.P = pt(1.0, 2.0, 3.0);
    point.N = nrm(0.0, 1.2, 1.6);
    point.Ng = nrm(0.0, 0.0, 1.0);
    point.I = vec(0.0, 0.0, -1.0);
    point.E = pt(0.0, 0.0, -5.0);
    point.u = real(0.25);
    point.v = real(0.5);
    point.s = real(0.75);
    point.t = real(0.125);
    point.dPdu = vec(1.0, 0.0, 0.0);
    point.dPdv = vec(0.0, 1.0, 0.0);
    point.surfaceMagnitude = real(3.5);
    point.Cs = colour(0.7, 0.6, 0.5);
    point.Os = colour(0.4, 0.3, 0.2);
  }

  std::optional<gman::BSDFShading> fill() {
    return gman::shadeWithBSDF(appearance, point, cameraToWorld, &occluder, &tracer, &indirect);
  }
};

bool carriesPoint(Seen const& seen, Scene const& scene) {
  auto const& env = seen.env;
  auto const& point = scene.point;
  return samePoint(env.P, point.P) && sameVector(env.N, point.N) && sameVector(env.Ng, point.Ng) &&
         sameVector(env.I, point.I) && samePoint(env.E, point.E) && env.u == point.u && env.v == point.v &&
         env.s == point.s && env.t == point.t && sameVector(env.dPdu, point.dPdu) && sameVector(env.dPdv, point.dPdv) &&
         env.surfaceMagnitude == point.surfaceMagnitude && sameColor(env.Cs, *point.Cs) && sameColor(env.Os, *point.Os);
}

bool carriesSpaces(Seen const& seen, Scene const& scene) {
  auto const& env = seen.env;
  auto const& spaces = *scene.appearance.spaces;
  return sameMatrix(env.cameraToWorld, scene.cameraToWorld) && sameMatrix(env.objectToCamera, spaces.objectToCamera) &&
         sameMatrix(env.shaderToCamera, spaces.shaderToCamera) &&
         sameOptionalMatrix(env.cameraToObject, spaces.cameraToObject) &&
         sameOptionalMatrix(env.cameraToShader, spaces.cameraToShader) &&
         env.coordinateSystems == spaces.coordinateSystems.get();
}

void checkOneCallPerVirtual() {
  auto scene = Scene(true, colour(0.5, 0.25, 0.125), colour(1.0, 1.0, 1.0));
  const auto result = scene.fill();
  check(result.has_value(), "a shader that defines its BSDF answers");
  check(scene.probe.ciCalls == 1, "computeCi runs once");
  check(scene.probe.oiCalls == 1, "computeOi runs once");
  check(scene.probe.bsdfCalls == 1, "bsdf runs once");
}

void checkKeptLights() {
  auto scene = Scene(true, colour(0.5, 0.25, 0.125), colour(1.0, 1.0, 1.0));
  scene.fill();
  const auto kept = scene.lights.withoutDirection();
  check(scene.probe.ci.env.lights == kept, "computeCi's env holds the ambient and dome lights, in the order given");
  check(scene.probe.oi.env.lights == kept, "computeOi's env holds the ambient and dome lights, in the order given");
  check(scene.probe.bsdf.env.lights == kept, "bsdf's env holds the ambient and dome lights, in the order given");

  auto flipped = Scene(true, colour(0.5, 0.25, 0.125), colour(1.0, 1.0, 1.0));
  flipped.appearance.lights = {&flipped.lights.ambient, &flipped.lights.point, &flipped.lights.dome};
  flipped.fill();
  check(flipped.probe.ci.env.lights == std::vector<GMANLight const*>{&flipped.lights.ambient, &flipped.lights.dome},
        "the lights keep their order");

  auto directed = Scene(true, colour(0.5, 0.25, 0.125), colour(1.0, 1.0, 1.0));
  directed.appearance.lights = directed.lights.withDirection();
  directed.fill();
  check(directed.probe.ci.env.lights.empty() && directed.probe.ci.lightCapacity == 0,
        "a scene with lights that have a direction alone allocates no list");
}

void checkBindings() {
  auto scene = Scene(true, colour(0.5, 0.25, 0.125), colour(1.0, 1.0, 1.0));
  scene.point.shadowOrigin = std::nullopt;
  scene.fill();
  check(sameColor(scene.probe.transmitted, scene.occluder.answer),
        "computeCi's light is occluded as the caller's occluder says");
  check(scene.probe.ci.env.tracer == &scene.tracer, "computeCi has the caller's tracer");
  check(scene.probe.ci.env.indirect == &scene.indirect, "computeCi has the caller's indirect light");
  check(scene.probe.oi.env.occluder != nullptr && scene.probe.oi.env.tracer == &scene.tracer &&
            scene.probe.oi.env.indirect == &scene.indirect,
        "computeOi has an occluder and the caller's tracer and indirect light");
  check(scene.probe.bsdf.env.occluder == nullptr, "bsdf has no occluder");
  check(scene.probe.bsdf.env.tracer == nullptr, "bsdf has no tracer");
  check(scene.probe.bsdf.env.indirect == nullptr, "bsdf has no indirect light");
  check(scene.occluder.calls.size() == 1, "computeCi's ray reaches the caller's occluder once");
  check(scene.tracer.calls == 1, "computeCi's trace reaches the caller's tracer once");
}

// A point seen at 45 degrees, so that a ray toward the viewer's side starts
// away from P.
void checkRayStarts() {
  auto scene = Scene(true, colour(0.5, 0.25, 0.125), colour(1.0, 1.0, 1.0));
  scene.point.shadowOrigin = std::nullopt;
  scene.point.E = pt(1.0, 7.0, 8.0);
  scene.point.I = gman::normalized(vec(0.0, -1.0, -1.0)).value_or(GMANVector());
  scene.fill();
  const auto expected = gman::shadowStart(scene.point, vec(0.0, 0.0, 1.0));
  check(!samePoint(expected.origin, scene.point.P), "a shadow ray on the viewer's side starts away from P");
  check(scene.occluder.calls.size() == 1 && samePoint(scene.occluder.calls.front().P, expected.origin),
        "the caller's occluder receives shadowStart's origin without a shadow origin");
  check(samePoint(scene.tracer.from, expected.origin), "a trace starts where a shadow ray of its direction does");
}

void checkShadowOriginOccluder() {
  auto scene = Scene(true, colour(0.5, 0.25, 0.125), colour(1.0, 1.0, 1.0));
  scene.point.shadowOrigin = pt(1.0, 2.0, 1.0);
  scene.point.primitive = &scene.primitive;
  scene.point.N = nrm(0.0, 0.0, 1.0);
  scene.fill();
  const auto expected = gman::shadowStart(scene.point, vec(0.0, 0.0, 1.0));
  check(scene.probe.ci.env.occluder != nullptr && scene.probe.ci.env.occluder != &scene.occluder,
        "computeCi has an occluder that lifts the shadow origin");
  check(scene.occluder.calls.size() == 1 && !scene.occluder.calls.front().fromTerminator &&
            scene.occluder.calls.front().P.getX() == expected.origin.getX() &&
            scene.occluder.calls.front().P.getY() == expected.origin.getY() &&
            scene.occluder.calls.front().P.getZ() == expected.origin.getZ(),
        "the caller's occluder receives shadowStart's origin");
  check(scene.probe.bsdf.env.occluder == nullptr, "bsdf has no occluder with a shadow origin either");
}

void checkEnvFields() {
  auto scene = Scene(true, colour(0.5, 0.25, 0.125), colour(1.0, 1.0, 1.0));
  scene.fill();
  check(carriesPoint(scene.probe.ci, scene), "computeCi's env carries the point, with its own Cs and Os");
  check(carriesPoint(scene.probe.oi, scene), "computeOi's env carries the point, with its own Cs and Os");
  check(carriesPoint(scene.probe.bsdf, scene), "bsdf's env carries the point, with its own Cs and Os");
  check(carriesSpaces(scene.probe.ci, scene), "computeCi's env carries the spaces, coordinate systems and camera");
  check(carriesSpaces(scene.probe.oi, scene), "computeOi's env carries the spaces, coordinate systems and camera");
  check(carriesSpaces(scene.probe.bsdf, scene), "bsdf's env carries the spaces, coordinate systems and camera");

  auto unset = Scene(true, colour(0.5, 0.25, 0.125), colour(1.0, 1.0, 1.0));
  unset.point.Cs = std::nullopt;
  unset.point.Os = std::nullopt;
  unset.fill();
  check(sameColor(unset.probe.ci.env.Cs, unset.appearance.Cs) && sameColor(unset.probe.ci.env.Os, unset.appearance.Os),
        "a point with no Cs and Os takes the appearance's");
}

void checkAnswers() {
  auto scene = Scene(true, colour(kNaN, 0.25, kInfinity), colour(2.5, 1.0, 0.5));
  const auto result = scene.fill();
  if (!result) {
    check(false, "an answer is given");
    return;
  }
  check(sameColor(result->Ci, colour(0.0, 0.25, 0.0)), "a NaN or infinite channel of Ci reads as 0");
  check(sameColor(result->Oi, colour(2.5, 1.0, 0.5)), "Oi above 1 stays unclamped");

  auto const& bsdf = result->bsdf;
  check(bsdf.lobeCount() == 1 && bsdf.lobe(0).kind == gman::LobeKind::lambert &&
            sameColor(bsdf.lobe(0).weight, scene.probe.bsdf.env.Cs),
        "the BSDF is the shader's one Lambert lobe of the point's Cs");
  check(sameVector(bsdf.baseNormal(), scene.point.N), "the BSDF's base normal is the point's N, as given");
  check(!sameVector(bsdf.shadingNormal(), scene.point.N), "the shader's own shading normal is kept");

  const auto direct = gman::bsdf(scene.appearance, scene.point, scene.cameraToWorld);
  check(direct.lobeCount() == bsdf.lobeCount() && sameColor(direct.lobe(0).weight, bsdf.lobe(0).weight) &&
            sameVector(direct.shadingNormal(), bsdf.shadingNormal()) &&
            sameVector(direct.baseNormal(), bsdf.baseNormal()),
        "the BSDF equals gman::bsdf's");

  auto reduced = scene.appearance;
  reduced.lights = scene.lights.withoutDirection();
  const auto shaded =
      gman::shade(reduced, scene.point, scene.cameraToWorld, &scene.occluder, &scene.tracer, &scene.indirect);
  check(sameColor(shaded.Ci, result->Ci) && sameColor(shaded.Oi, result->Oi),
        "Ci and Oi equal gman::shade's under the lights without a direction");
}

void checkEmptyAnswers() {
  auto declines = Scene(false, colour(0.5, 0.25, 0.125), colour(1.0, 1.0, 1.0));
  check(!declines.fill().has_value(), "a shader that leaves definesBSDF alone gets no answer");
  check(declines.probe.ciCalls == 0 && declines.probe.oiCalls == 0 && declines.probe.bsdfCalls == 0,
        "a shader that leaves definesBSDF alone runs no virtual");
  check(declines.occluder.calls.empty() && declines.tracer.calls == 0, "and casts no ray");

  auto shaderless = Scene(true, colour(0.5, 0.25, 0.125), colour(1.0, 1.0, 1.0));
  shaderless.appearance.shader = nullptr;
  check(!shaderless.fill().has_value(), "a null shader gets no answer");
  check(shaderless.probe.ciCalls == 0 && shaderless.probe.bsdfCalls == 0 && shaderless.occluder.calls.empty() &&
            shaderless.tracer.calls == 0,
        "a null shader runs nothing");
}

void checkQueryLights() {
  for (const auto defines : {true, false}) {
    auto scene = Scene(defines, colour(0.5, 0.25, 0.125), colour(1.0, 1.0, 1.0));
    scene.appearance.lights = {&scene.lights.spot, &scene.lights.ambient};
    const auto queried = defines ? std::size_t{0} : std::size_t{2};
    const auto kind = std::string(defines ? "a defining shader" : "a shader that leaves definesBSDF alone");

    gman::bsdf(scene.appearance, scene.point, scene.cameraToWorld);
    check(scene.probe.bsdf.env.lights.size() == queried && (!defines || scene.probe.bsdf.lightCapacity == 0),
          "gman::bsdf's lights for " + kind);
    gman::opacity(scene.appearance, scene.point, scene.cameraToWorld);
    check(scene.probe.oi.env.lights.size() == queried && (!defines || scene.probe.oi.lightCapacity == 0),
          "gman::opacity's lights for " + kind);
    gman::shade(scene.appearance, scene.point, scene.cameraToWorld);
    check(scene.probe.ci.env.lights.size() == 2 && scene.probe.oi.env.lights.size() == 2,
          "gman::shade's lights for " + kind);
    gman::albedo(scene.appearance, scene.point, scene.cameraToWorld);
    check(scene.probe.bsdf.env.lights.size() == 2, "gman::albedo's lights for " + kind);
  }
}

} // namespace

int main() {
  checkOneCallPerVirtual();
  checkKeptLights();
  checkBindings();
  checkRayStarts();
  checkShadowOriginOccluder();
  checkEnvFields();
  checkAnswers();
  checkEmptyAnswers();
  checkQueryLights();
  return checkSummary(
      "shadewithbsdf: one fill, the lights without a direction, the bindings, the empty answers and the query lights");
}
