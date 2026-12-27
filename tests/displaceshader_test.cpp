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
 * A displacement shader reads a texture, noise and every space through its env
 * and answers a point and an optional normal. RiDisplacement records the
 * transformation current at the request, at shutter time 0, as the
 * displacement's shader space, apart from the surface's. An attribute block
 * inherits the displacement and restores it at its end. Driven through a
 * GMANRenderManImpl, calling displace on the loaded shader with an env filled
 * by hand.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <optional>
#include <span>
#include <string>

#include "check.h"
#include "checkertexture.h"
#include "gmanattributes.h"
#include "gmancoordinatesystems.h"
#include "gmandisplacementshader.h"
#include "gmanerror.h"
#include "gmaninvertiblematrix.h"
#include "gmanmatrix4.h"
#include "gmannoise.h"
#include "gmannormal.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanrendermanimpl.h"
#include "gmanshaderenvironment.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

using Triple = std::array<double, 3>;

constexpr double kTolerance = 1e-5;
constexpr double kDistinct = 1e-3;
constexpr auto kTextureFile = "displaceshader_checker.tif";

// A space: the point p of the space is p * scale + shift in camera space.
struct Placement {
  Triple scale;
  Triple shift;
};

constexpr auto kWorld = Placement{{2.0, 4.0, 0.5}, {1.0, -1.0, 0.5}};
constexpr auto kObject = Placement{{4.0, 0.5, 2.0}, {-0.5, 1.0, 1.0}};
constexpr auto kShader = Placement{{0.5, 2.0, 4.0}, {1.0, 0.5, -1.0}};
constexpr auto kMarker = Placement{{2.0, 0.5, 4.0}, {-1.0, -0.5, 0.5}};

constexpr Triple kPoint = {0.75, -0.5, 1.25};
constexpr Triple kVector = {0.5, 1.0, -0.75};
constexpr Triple kNormal = {0.25, -1.0, 0.5};

template <typename Value> Value tripleAs(Triple const& t) {
  return Value(static_cast<gman::Real>(t[0]), static_cast<gman::Real>(t[1]), static_cast<gman::Real>(t[2]));
}

GMANMatrix4 toCameraOf(Placement const& space) {
  const auto scale = tripleAs<GMANVector>(space.scale);
  const auto shift = tripleAs<GMANVector>(space.shift);
  return gman::scale<gman::Real>(scale.getX(), scale.getY(), scale.getZ()) *
         gman::trans<gman::Real>(shift.getX(), shift.getY(), shift.getZ());
}

GMANMatrix4 fromCameraOf(Placement const& space) {
  const auto scale = tripleAs<GMANVector>(space.scale);
  const auto shift = tripleAs<GMANVector>(space.shift);
  return gman::trans<gman::Real>(-shift.getX(), -shift.getY(), -shift.getZ()) *
         gman::scale<gman::Real>(1 / scale.getX(), 1 / scale.getY(), 1 / scale.getZ());
}

Triple pointInto(Placement const& space, Triple const& p) {
  auto result = Triple{};
  for (auto i = std::size_t{0}; i < 3; ++i) {
    result[i] = (p[i] - space.shift[i]) / space.scale[i];
  }
  return result;
}

Triple pointOutOf(Placement const& space, Triple const& p) {
  auto result = Triple{};
  for (auto i = std::size_t{0}; i < 3; ++i) {
    result[i] = p[i] * space.scale[i] + space.shift[i];
  }
  return result;
}

Triple times(Triple const& v, Triple const& factor) { return {v[0] * factor[0], v[1] * factor[1], v[2] * factor[2]}; }

Triple over(Triple const& v, Triple const& divisor) {
  return {v[0] / divisor[0], v[1] / divisor[1], v[2] / divisor[2]};
}

template <typename Value> bool closeTo(Value const& actual, Triple const& expected) {
  const auto values = Triple{actual.getX(), actual.getY(), actual.getZ()};
  return std::ranges::equal(values, expected, [](double a, double b) { return std::abs(a - b) <= kTolerance; });
}

template <typename Value> bool exactly(Value const& actual, Triple const& expected) {
  return actual.getX() == expected[0] && actual.getY() == expected[1] && actual.getZ() == expected[2];
}

bool same(GMANMatrix4 const& a, GMANMatrix4 const& b) {
  for (auto i = std::size_t{0}; i < 4; ++i) {
    if (!std::ranges::equal(std::span(a[i], 4), std::span(b[i], 4))) {
      return false;
    }
  }
  return true;
}

struct SpacePair {
  GMANMatrix4 toCamera;
  std::optional<GMANMatrix4> fromCamera;
};

bool same(SpacePair const& a, SpacePair const& b) {
  if (!same(a.toCamera, b.toCamera) || a.fromCamera.has_value() != b.fromCamera.has_value()) {
    return false;
  }
  return !a.fromCamera || same(*a.fromCamera, *b.fromCamera);
}

SpacePair pairOf(GMANMatrix4 const& toCamera) { return {toCamera, gman::InvertibleMatrix::inverseOf(toCamera)}; }

SpacePair identityPair() { return {GMANMatrix4(), GMANMatrix4()}; }

SpacePair surfacePair(GMANAttributes const& attributes) {
  return {attributes.getShaderToCamera(), attributes.getCameraToShader()};
}

SpacePair displacementPair(GMANAttributes const& attributes) {
  return {attributes.getDisplacementToCamera(), attributes.getCameraToDisplacement()};
}

class ReadingRenderMan : public GMANRenderManImpl {
public:
  GMANAttributes& attributes() { return getAttributes(); }
  GMANMatrix4 current(gman::Real time = 0) { return getTransform().interpolate(time); }
};

struct Probe {
  std::string function = {};
  std::string from = "current";
  std::string to = "current";
  std::string texturename = {};
};

void displacement(ReadingRenderMan& renderMan, Probe probe) {
  RtString function = probe.function.data();
  RtString from = probe.from.data();
  RtString to = probe.to.data();
  RtString texturename = probe.texturename.data();
  RtToken tokens[] = {"string function", "string from", "string to", "string texturename"};
  RtPointer values[] = {&function, &from, &to, &texturename};
  renderMan.RiDisplacementV("displaceprobe", 4, tokens, values);
}

// Empty when no shader is loaded or displace throws.
std::optional<GMANDisplaced> answerOf(ReadingRenderMan& renderMan, GMANDisplacementEnv const& env) {
  const auto* shader = renderMan.attributes().getDisplacement(0.0);
  if (shader == nullptr) {
    return std::nullopt;
  }
  try {
    return shader->displace(env);
  } catch (GMANError const&) {
    return std::nullopt;
  }
}

std::optional<GMANDisplaced> probed(ReadingRenderMan& renderMan, Probe const& probe, GMANDisplacementEnv const& env) {
  displacement(renderMan, probe);
  return answerOf(renderMan, env);
}

int thrownCode(ReadingRenderMan& renderMan, Probe const& probe, GMANDisplacementEnv const& env) {
  displacement(renderMan, probe);
  const auto* shader = renderMan.attributes().getDisplacement(0.0);
  if (shader == nullptr) {
    return RIE_NOERROR;
  }
  try {
    shader->displace(env);
  } catch (GMANError const& error) {
    return error.getCode();
  }
  return RIE_NOERROR;
}

GMANDisplacementEnv spacesEnv(gman::CoordinateSystems const& named) {
  auto env = GMANDisplacementEnv();
  env.P = tripleAs<GMANPoint>(kPoint);
  env.dPdu = tripleAs<GMANVector>(kVector);
  env.N = tripleAs<GMANNormal>(kNormal);
  env.cameraToWorld = fromCameraOf(kWorld);
  env.objectToCamera = toCameraOf(kObject);
  env.cameraToObject = fromCameraOf(kObject);
  env.shaderToCamera = toCameraOf(kShader);
  env.cameraToShader = fromCameraOf(kShader);
  env.coordinateSystems = &named;
  return env;
}

void testTexture() {
  check(writeCheckerTexture(kTextureFile, "periodic", "periodic"), "plumbing: the checker texture is written");
  auto renderMan = ReadingRenderMan();
  const auto probe = Probe{.function = "texture", .texturename = kTextureFile};
  auto env = GMANDisplacementEnv();

  env.s = 0.25f;
  env.t = 0.75f;
  auto answer = probed(renderMan, probe, env);
  check(answer && closeTo(answer->P, {0.0, 0.0, 1.0}), "texture: a texel centre reads blue");

  env.s = 1.25f;
  env.t = 0.25f;
  answer = probed(renderMan, probe, env);
  check(answer && closeTo(answer->P, {1.0, 0.0, 0.0}), "texture: (1.25, 0.25) wraps to red as the file records");
}

void testNoise() {
  auto env = GMANDisplacementEnv();
  env.u = 5.3f;
  env.v = 1.7f;
  env.du = 2.0f;
  env.time = 2.6f;
  env.P = GMANPoint(3.3f, 4.6f, 5.7f);
  env.E = GMANPoint(2.0f, 3.0f, 4.0f);

  auto generator = gman::Noise();
  auto surface = GMANSurfaceEnv();
  struct Overload {
    std::string name;
    gman::Real expected;
    gman::Real throughSurface;
  };
  const auto overloads = std::array<Overload, 8>{{
      {"noise(v)", generator.noise(env.u), surface.noise(env.u)},
      {"noise(u,v)", generator.noise(env.u, env.v), surface.noise(env.u, env.v)},
      {"noise(p)", generator.noise(env.P), surface.noise(env.P)},
      {"noise(p,t)", generator.noise(env.P, env.time), surface.noise(env.P, env.time)},
      {"pnoise(v,pv)", generator.periodic(env.u, env.du), surface.pnoise(env.u, env.du)},
      {"pnoise(p,pp)", generator.periodic(env.P, env.E), surface.pnoise(env.P, env.E)},
      {"cellnoise(v)", generator.cellnoise(env.u), surface.cellnoise(env.u)},
      {"cellnoise(p)", generator.cellnoise(env.P), surface.cellnoise(env.P)},
  }};

  auto renderMan = ReadingRenderMan();
  for (auto i = std::size_t{0}; i < overloads.size(); ++i) {
    auto const& overload = overloads[i];
    for (auto j = i + 1; j < overloads.size(); ++j) {
      check(std::abs(overload.expected - overloads[j].expected) > kDistinct,
            std::format("plumbing: {} and {} differ", overload.name, overloads[j].name));
    }
    const auto answer = probed(renderMan, {.function = overload.name}, env);
    check(answer && std::abs(answer->P.getX() - overload.expected) <= kTolerance,
          std::format("noise: the displacement env answers {}", overload.name));
    check(std::abs(overload.throughSurface - overload.expected) <= kTolerance,
          std::format("noise: the surface env answers {}", overload.name));
  }
}

void testSpaces() {
  const auto named = gman::CoordinateSystems().with("marker", toCameraOf(kMarker));
  const auto env = spacesEnv(named);
  struct Space {
    std::string name;
    Placement placement;
  };
  const auto spaces =
      std::array<Space, 4>{{{"world", kWorld}, {"object", kObject}, {"shader", kShader}, {"marker", kMarker}}};

  auto renderMan = ReadingRenderMan();
  for (auto const& [name, placement] : spaces) {
    auto answer = probed(renderMan, {.function = "transform", .to = name}, env);
    check(answer && closeTo(answer->P, pointInto(placement, kPoint)), "spaces: a point into " + name);
    answer = probed(renderMan, {.function = "transform", .from = name}, env);
    check(answer && closeTo(answer->P, pointOutOf(placement, kPoint)), "spaces: a point out of " + name);
    answer = probed(renderMan, {.function = "vtransform", .to = name}, env);
    check(answer && closeTo(answer->P, over(kVector, placement.scale)), "spaces: a vector into " + name);
    answer = probed(renderMan, {.function = "vtransform", .from = name}, env);
    check(answer && closeTo(answer->P, times(kVector, placement.scale)), "spaces: a vector out of " + name);
    answer = probed(renderMan, {.function = "ntransform", .to = name}, env);
    check(answer && answer->N && closeTo(*answer->N, times(kNormal, placement.scale)), "spaces: a normal into " + name);
    answer = probed(renderMan, {.function = "ntransform", .from = name}, env);
    check(answer && answer->N && closeTo(*answer->N, over(kNormal, placement.scale)),
          "spaces: a normal out of " + name);
  }

  auto answer = probed(renderMan, {.function = "transform"}, env);
  check(answer && exactly(answer->P, kPoint), "spaces: a point stays in current");
  answer = probed(renderMan, {.function = "vtransform"}, env);
  check(answer && exactly(answer->P, kVector), "spaces: a vector stays in current");
  answer = probed(renderMan, {.function = "ntransform"}, env);
  check(answer && answer->N && exactly(*answer->N, kNormal), "spaces: a normal stays in current");
}

void testErrors() {
  const auto named = gman::CoordinateSystems();
  auto env = spacesEnv(named);
  auto renderMan = ReadingRenderMan();
  for (auto function : {"transform", "vtransform", "ntransform"}) {
    check(thrownCode(renderMan, {.function = function, .to = "nowhere"}, env) == RIE_BADTOKEN,
          std::format("errors: {} into an unknown space throws RIE_BADTOKEN", function));
  }
  env.cameraToObject = std::nullopt;
  for (auto function : {"transform", "vtransform", "ntransform"}) {
    check(thrownCode(renderMan, {.function = function, .to = "object"}, env) == RIE_MATH,
          std::format("errors: {} into a space with no inverse throws RIE_MATH", function));
  }
}

void testAnswer() {
  auto env = GMANDisplacementEnv();
  env.P = tripleAs<GMANPoint>(kPoint);
  env.N = tripleAs<GMANNormal>(kNormal);
  auto renderMan = ReadingRenderMan();

  auto answer = probed(renderMan, {.function = "point"}, env);
  check(answer && exactly(answer->P, kPoint) && !answer->N, "answer: a point alone leaves N empty");
  answer = probed(renderMan, {.function = "normal"}, env);
  check(answer && exactly(answer->P, kPoint) && answer->N && exactly(*answer->N, kNormal),
        "answer: a returned normal is the answer's N");
}

void testShaderSpace() {
  auto renderMan = ReadingRenderMan();
  auto& attributes = renderMan.attributes();
  const auto shift = tripleAs<GMANVector>(kShader.shift);
  const auto scale = tripleAs<GMANVector>(kShader.scale);
  renderMan.RiTranslate(shift.getX(), shift.getY(), shift.getZ());
  renderMan.RiScale(scale.getX(), scale.getY(), scale.getZ());
  const auto atRequest = renderMan.current();
  displacement(renderMan, {.function = "transform", .to = "shader"});
  renderMan.RiTranslate(1.0f, 2.0f, 3.0f);

  check(!same(renderMan.current(), atRequest), "plumbing: the transformation moves on after the request");
  check(same(attributes.getDisplacementToCamera(), atRequest),
        "shader space: the recorded matrix is the transformation current at the request");

  auto env = GMANDisplacementEnv();
  env.P = tripleAs<GMANPoint>(kPoint);
  env.shaderToCamera = attributes.getDisplacementToCamera();
  env.cameraToShader = attributes.getCameraToDisplacement();
  const auto answer = answerOf(renderMan, env);
  check(answer && closeTo(answer->P, pointInto(kShader, kPoint)),
        "shader space: an env filled from the attributes reads \"shader\" by it");
}

void testApartFromTheSurface() {
  auto renderMan = ReadingRenderMan();
  auto const& attributes = renderMan.attributes();

  renderMan.RiTranslate(1.0f, 0.0f, 0.0f);
  const auto first = pairOf(renderMan.current());
  displacement(renderMan, {.function = "point"});
  check(same(displacementPair(attributes), first), "apart: a Displacement records its own space");
  check(same(surfacePair(attributes), identityPair()), "apart: a Displacement leaves the surface's space");

  renderMan.RiTranslate(0.0f, 2.0f, 0.0f);
  const auto second = pairOf(renderMan.current());
  renderMan.RiSurfaceV("matte", 0, nullptr, nullptr);
  check(same(surfacePair(attributes), second), "apart: a Surface records its own space");
  check(same(displacementPair(attributes), first), "apart: a Surface leaves the displacement's space");

  renderMan.RiTranslate(0.0f, 0.0f, 3.0f);
  const auto third = pairOf(renderMan.current());
  displacement(renderMan, {.function = "point"});
  check(same(displacementPair(attributes), third), "apart: a later Displacement changes its own space");
  check(same(surfacePair(attributes), second), "apart: a later Displacement leaves the surface's space");
}

void testBlocks() {
  auto renderMan = ReadingRenderMan();
  renderMan.RiTranslate(1.0f, 0.0f, 0.0f);
  const auto outerSpace = pairOf(renderMan.current());
  displacement(renderMan, {.function = "point"});
  const auto* outer = renderMan.attributes().getDisplacement(0.0);
  check(outer != nullptr, "plumbing: the outer shader loads");

  renderMan.RiAttributeBegin();
  check(renderMan.attributes().getDisplacement(0.0) == outer, "blocks: a block inherits the shader");
  check(same(displacementPair(renderMan.attributes()), outerSpace), "blocks: a block inherits the space");
  renderMan.RiTranslate(0.0f, 2.0f, 0.0f);
  const auto innerSpace = pairOf(renderMan.current());
  displacement(renderMan, {.function = "normal"});
  check(renderMan.attributes().getDisplacement(0.0) != outer, "blocks: a Displacement in a block replaces the shader");
  check(same(displacementPair(renderMan.attributes()), innerSpace),
        "blocks: a Displacement in a block records its space");
  renderMan.RiAttributeEnd();

  check(renderMan.attributes().getDisplacement(0.0) == outer, "blocks: the outer shader returns");
  check(same(displacementPair(renderMan.attributes()), outerSpace), "blocks: the outer space returns");
}

void testFlatTransform() {
  auto renderMan = ReadingRenderMan();
  auto const& attributes = renderMan.attributes();

  renderMan.RiTranslate(1.0f, 0.0f, 0.0f);
  displacement(renderMan, {.function = "point"});
  check(attributes.getCameraToDisplacement().has_value(), "flat: a translation has an inverse");

  renderMan.RiScale(1.0f, 1.0f, 0.0f);
  const auto flat = renderMan.current();
  displacement(renderMan, {.function = "point"});
  check(same(attributes.getDisplacementToCamera(), flat), "flat: a flat transformation keeps its matrix");
  check(!attributes.getCameraToDisplacement().has_value(), "flat: a flat transformation has an empty inverse");
}

void testMovingTransform() {
  auto renderMan = ReadingRenderMan();
  RtFloat times[] = {0.0f, 1.0f};
  renderMan.RiMotionBeginV(2, times);
  renderMan.RiTranslate(1.0f, 0.0f, 0.0f);
  renderMan.RiTranslate(5.0f, 0.0f, 0.0f);
  renderMan.RiMotionEnd();
  displacement(renderMan, {.function = "point"});

  check(!same(renderMan.current(1), renderMan.current()), "plumbing: the transformation moves over the shutter");
  check(same(displacementPair(renderMan.attributes()), pairOf(gman::trans<gman::Real>(1, 0, 0))),
        "motion: the recorded space is the one at shutter time 0");
}

void testDefaults() {
  auto renderMan = ReadingRenderMan();
  auto const& attributes = renderMan.attributes();
  check(renderMan.attributes().getDisplacement(0.0) == nullptr, "defaults: no shader before a Displacement");
  check(same(displacementPair(attributes), identityPair()),
        "defaults: the displacement's space is the identity before a Displacement");

  const auto env = GMANDisplacementEnv();
  const auto identity = identityPair();
  check(env.ncomps == 3, "defaults: a new env holds 3 color components");
  check(same(env.cameraToWorld, GMANMatrix4()) && same(SpacePair{env.objectToCamera, env.cameraToObject}, identity) &&
            same(SpacePair{env.shaderToCamera, env.cameraToShader}, identity) && env.coordinateSystems == nullptr,
        "defaults: a new env holds the identity in each space");
}

} // namespace

int main() {
  testTexture();
  testNoise();
  testSpaces();
  testErrors();
  testAnswer();
  testShaderSpace();
  testApartFromTheSurface();
  testBlocks();
  testFlatTransform();
  testMovingTransform();
  testDefaults();
  return checkSummary("a displacement shader reads its env and answers a point and an optional normal");
}
