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
 * gman::shadeWithClosure fills one GMANSurfaceEnv and calls computeCi,
 * computeOi and bsdf once each. Its env holds the lights without a direction,
 * in order, and the point's spaces, Cs and Os; occluder, tracer and indirect
 * are bound for computeCi and computeOi and null for bsdf. Ci reads a
 * non-finite channel as 0, Oi is computeOi's answer unclamped, and the closure
 * carries the point's N as its base normal. A null shader and a shader whose
 * definesBSDF is false give an empty answer with no virtual run and no ray
 * cast. The shaders here are written in the test.
 */

#include <cmath>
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
#include "gmannormal.h"
#include "gmanocclude.h"
#include "gmanowned.h"
#include "gmanpoint.h"
#include "gmanprimitive.h"
#include "gmanreal.h"
#include "gmanshaderenvironment.h"
#include "gmanshading.h"
#include "gmansurfaceshader.h"
#include "gmantrace.h"
#include "gmanvector.h"

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInfinity = std::numeric_limits<double>::infinity();

gman::Real real(double value) { return static_cast<gman::Real>(value); }

GMANColor colour(double r, double g, double b) { return GMANColor(real(r), real(g), real(b)); }

GMANVector vec(double x, double y, double z) { return GMANVector(real(x), real(y), real(z)); }

GMANPoint pt(double x, double y, double z) { return GMANPoint(real(x), real(y), real(z)); }

GMANNormal nrm(double x, double y, double z) { return GMANNormal(real(x), real(y), real(z)); }

bool sameColor(GMANColor const& a, GMANColor const& b) {
  return a.getRed() == b.getRed() && a.getGreen() == b.getGreen() && a.getBlue() == b.getBlue();
}

bool sameVector(GMANVector const& a, GMANVector const& b) {
  return a.getX() == b.getX() && a.getY() == b.getY() && a.getZ() == b.getZ();
}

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

class PlainPrimitive : public GMANPrimitive {
public:
  gman::Owned<GMANPrimitive> clone() const override { return gman::make<PlainPrimitive>(*this); }
};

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
    return colour(1.0, 1.0, 1.0);
  }

  GMANColor transmissionFromTerminator(GMANLight const&, GMANPoint const& P, GMANVector const& towardLight,
                                       GMANVector const&, gman::Real, gman::Real, GMANPrimitive const&) const override {
    calls.push_back({true, P, towardLight});
    return colour(1.0, 1.0, 1.0);
  }

  mutable std::vector<OccluderCall> calls;
};

class RecordingTracer : public gman::Tracer {
public:
  GMANColor trace(GMANPoint const&, GMANVector const&, GMANVector const&, gman::Real) const override {
    ++calls;
    return colour(0.25, 0.5, 0.75);
  }

  mutable int calls = 0;
};

struct Snapshot {
  std::vector<GMANLight const*> lights;
  std::size_t lightCapacity = 0;
  gman::Occluder const* occluder = nullptr;
  gman::Tracer const* tracer = nullptr;
  GMANColor const* indirect = nullptr;
  GMANPoint P;
  GMANNormal N;
  GMANNormal Ng;
  GMANVector I;
  GMANPoint E;
  GMANColor Cs;
  GMANColor Os;
  gman::Real u = 0.0f;
  gman::Real v = 0.0f;
  gman::Real s = 0.0f;
  gman::Real t = 0.0f;
  GMANVector dPdu;
  GMANVector dPdv;
  gman::Real surfaceMagnitude = 0.0f;
  GMANMatrix4 cameraToWorld;
  GMANMatrix4 objectToCamera;
  GMANMatrix4 shaderToCamera;
  std::optional<GMANMatrix4> cameraToObject;
  std::optional<GMANMatrix4> cameraToShader;
  gman::CoordinateSystems const* coordinateSystems = nullptr;
};

Snapshot snapshotOf(GMANSurfaceEnv const& se) {
  auto snapshot = Snapshot();
  snapshot.lights = se.lights;
  snapshot.lightCapacity = se.lights.capacity();
  snapshot.occluder = se.occluder;
  snapshot.tracer = se.tracer;
  snapshot.indirect = se.indirect;
  snapshot.P = se.P;
  snapshot.N = se.N;
  snapshot.Ng = se.Ng;
  snapshot.I = se.I;
  snapshot.E = se.E;
  snapshot.Cs = se.Cs;
  snapshot.Os = se.Os;
  snapshot.u = se.u;
  snapshot.v = se.v;
  snapshot.s = se.s;
  snapshot.t = se.t;
  snapshot.dPdu = se.dPdu;
  snapshot.dPdv = se.dPdv;
  snapshot.surfaceMagnitude = se.surfaceMagnitude;
  snapshot.cameraToWorld = se.cameraToWorld;
  snapshot.objectToCamera = se.objectToCamera;
  snapshot.shaderToCamera = se.shaderToCamera;
  snapshot.cameraToObject = se.cameraToObject;
  snapshot.cameraToShader = se.cameraToShader;
  snapshot.coordinateSystems = se.coordinateSystems;
  return snapshot;
}

struct Probe {
  int ciCalls = 0;
  int oiCalls = 0;
  int bsdfCalls = 0;
  Snapshot ci;
  Snapshot oi;
  Snapshot bsdf;
};

class ProbeShader : public GMANSurfaceShader {
public:
  ProbeShader(Probe* probe, bool defines, GMANColor const& ciAnswer, GMANColor const& oiAnswer,
              GMANLight const* rayLight)
      : probe(probe), defines(defines), ciAnswer(ciAnswer), oiAnswer(oiAnswer), rayLight(rayLight) {}

  GMANColor computeCi(GMANSurfaceEnv const& se) const override {
    ++probe->ciCalls;
    probe->ci = snapshotOf(se);
    if (se.occluder != nullptr) {
      se.occluder->transmission(*rayLight, se.P, vec(0.0, 0.0, 1.0), se.Ng, real(1.0), se.surfaceMagnitude);
    }
    se.trace(vec(0.0, 0.0, 1.0));
    return ciAnswer;
  }

  GMANColor computeOi(GMANSurfaceEnv const& se) const override {
    ++probe->oiCalls;
    probe->oi = snapshotOf(se);
    return oiAnswer;
  }

  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override {
    ++probe->bsdfCalls;
    probe->bsdf = snapshotOf(se);
    auto builder = gman::BSDFBuilder(se.N);
    builder.addLambert(se.Cs);
    return builder.build();
  }

  bool definesBSDF() const override { return defines; }

private:
  Probe* probe;
  bool defines;
  GMANColor ciAnswer;
  GMANColor oiAnswer;
  GMANLight const* rayLight;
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
    appearance.shader = std::make_shared<ProbeShader>(&probe, defines, ciAnswer, oiAnswer, &lights.distant);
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

  std::optional<gman::ClosureShading> fill() {
    return gman::shadeWithClosure(appearance, point, cameraToWorld, &occluder, &tracer, &indirect);
  }
};

bool carriesPoint(Snapshot const& env, Scene const& scene) {
  auto const& point = scene.point;
  return env.P.getX() == point.P.getX() && env.P.getY() == point.P.getY() && env.P.getZ() == point.P.getZ() &&
         sameVector(env.N, point.N) && sameVector(env.Ng, point.Ng) && sameVector(env.I, point.I) &&
         env.E.getX() == point.E.getX() && env.E.getY() == point.E.getY() && env.E.getZ() == point.E.getZ() &&
         env.u == point.u && env.v == point.v && env.s == point.s && env.t == point.t &&
         sameVector(env.dPdu, point.dPdu) && sameVector(env.dPdv, point.dPdv) &&
         env.surfaceMagnitude == point.surfaceMagnitude && sameColor(env.Cs, *point.Cs) && sameColor(env.Os, *point.Os);
}

bool carriesSpaces(Snapshot const& env, Scene const& scene) {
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
  check(scene.probe.ci.lights == kept, "computeCi sees the ambient and dome lights, in the order given");
  check(scene.probe.oi.lights == kept, "computeOi sees the ambient and dome lights, in the order given");
  check(scene.probe.bsdf.lights == kept, "bsdf sees the ambient and dome lights, in the order given");

  auto flipped = Scene(true, colour(0.5, 0.25, 0.125), colour(1.0, 1.0, 1.0));
  flipped.appearance.lights = {&flipped.lights.ambient, &flipped.lights.point, &flipped.lights.dome};
  flipped.fill();
  check(flipped.probe.ci.lights == std::vector<GMANLight const*>{&flipped.lights.ambient, &flipped.lights.dome},
        "the lights keep their order");

  auto directed = Scene(true, colour(0.5, 0.25, 0.125), colour(1.0, 1.0, 1.0));
  directed.appearance.lights = directed.lights.withDirection();
  directed.fill();
  check(directed.probe.ci.lights.empty() && directed.probe.ci.lightCapacity == 0,
        "a scene with lights that have a direction alone allocates no list");
}

void checkBindings() {
  auto scene = Scene(true, colour(0.5, 0.25, 0.125), colour(1.0, 1.0, 1.0));
  scene.point.shadowOrigin = std::nullopt;
  scene.fill();
  check(scene.probe.ci.occluder == &scene.occluder, "computeCi has the caller's occluder");
  check(scene.probe.ci.tracer == &scene.tracer, "computeCi has the caller's tracer");
  check(scene.probe.ci.indirect == &scene.indirect, "computeCi has the caller's indirect light");
  check(scene.probe.oi.occluder == &scene.occluder && scene.probe.oi.tracer == &scene.tracer &&
            scene.probe.oi.indirect == &scene.indirect,
        "computeOi has the caller's occluder, tracer and indirect light");
  check(scene.probe.bsdf.occluder == nullptr, "bsdf has no occluder");
  check(scene.probe.bsdf.tracer == nullptr, "bsdf has no tracer");
  check(scene.probe.bsdf.indirect == nullptr, "bsdf has no indirect light");
  check(scene.occluder.calls.size() == 1, "computeCi's ray reaches the caller's occluder once");
  check(scene.tracer.calls == 1, "computeCi's trace reaches the caller's tracer once");
}

void checkShadowOriginOccluder() {
  auto scene = Scene(true, colour(0.5, 0.25, 0.125), colour(1.0, 1.0, 1.0));
  scene.point.shadowOrigin = pt(1.0, 2.0, 1.0);
  scene.point.primitive = &scene.primitive;
  scene.point.N = nrm(0.0, 0.0, 1.0);
  scene.fill();
  const auto expected = gman::shadowStart(scene.point, vec(0.0, 0.0, 1.0));
  check(scene.probe.ci.occluder != nullptr && scene.probe.ci.occluder != &scene.occluder,
        "computeCi has an occluder that lifts the shadow origin");
  check(scene.occluder.calls.size() == 1 && !scene.occluder.calls.front().fromTerminator &&
            scene.occluder.calls.front().P.getX() == expected.origin.getX() &&
            scene.occluder.calls.front().P.getY() == expected.origin.getY() &&
            scene.occluder.calls.front().P.getZ() == expected.origin.getZ(),
        "the caller's occluder receives shadowStart's origin");
  check(scene.probe.bsdf.occluder == nullptr, "bsdf has no occluder with a shadow origin either");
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
  check(sameColor(unset.probe.ci.Cs, unset.appearance.Cs) && sameColor(unset.probe.ci.Os, unset.appearance.Os),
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

  auto const& closure = result->closure;
  check(closure.lobeCount() == 1 && closure.lobe(0).kind == gman::LobeKind::lambert &&
            sameColor(closure.lobe(0).weight, scene.probe.bsdf.Cs),
        "the closure is the shader's one Lambert lobe of the point's Cs");
  check(sameVector(closure.baseNormal(), scene.point.N), "the closure's base normal is the point's N, as given");
  check(!sameVector(closure.shadingNormal(), scene.point.N), "the shader's own shading normal is kept");

  const auto direct = gman::bsdf(scene.appearance, scene.point, scene.cameraToWorld);
  check(direct.lobeCount() == closure.lobeCount() && sameColor(direct.lobe(0).weight, closure.lobe(0).weight) &&
            sameVector(direct.shadingNormal(), closure.shadingNormal()) &&
            sameVector(direct.baseNormal(), closure.baseNormal()),
        "the closure equals gman::bsdf's");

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

} // namespace

int main() {
  checkOneCallPerVirtual();
  checkKeptLights();
  checkBindings();
  checkShadowOriginOccluder();
  checkEnvFields();
  checkAnswers();
  checkEmptyAnswers();
  return checkSummary("shadewithclosure: one fill, the lights without a direction, the bindings and the empty answers");
}
