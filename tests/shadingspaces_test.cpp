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
 * GMANSurfaceEnv::transform, vtransform and ntransform against closed forms
 * computed in double from matrices built here with their inverses: the
 * spaces "current", "camera", "world", "object" and "shader", the one-space
 * and two-space forms, the perpendicularity of a converted normal to its
 * converted tangents, the error for an unknown name and for a space with no
 * inverse. The test builds each GMANSurfaceEnv by hand. The fill that
 * gman::shade and gman::albedo make copies the four matrices of
 * Appearance::spaces into the env exactly, and sets all four to the identity
 * for an Appearance with none.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "check.h"
#include "gmancolor.h"
#include "gmanerror.h"
#include "gmanmatrix4.h"
#include "gmannormal.h"
#include "gmanpoint.h"
#include "gmanshaderenvironment.h"
#include "gmanshading.h"
#include "gmansurfaceshader.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

using Rows = std::array<std::array<double, 4>, 4>;
using Triple = std::array<double, 3>;

constexpr double kTolerance = 1e-5;
constexpr double kPerpendicularTolerance = 1e-6;
constexpr double kNotNormalizedMargin = 0.05;
constexpr double kAngleObject = 0.7;
constexpr double kAngleShader = -0.4;
constexpr double kAngleWorld = 1.1;
constexpr std::array<std::string_view, 5> kNames = {"current", "camera", "world", "object", "shader"};
constexpr std::array<std::string_view, 7> kUnknownNames = {"screen", "raster", "NDC", "Object", "", "world ", "SHADER"};
constexpr Triple kPoint = {0.75, -0.5, 1.25};
constexpr Triple kVector = {0.5, 1.0, -0.75};
constexpr Triple kTangentU = {1.0, 0.5, 0.0};
constexpr Triple kTangentV = {0.0, 1.0, 0.5};

Rows identityRows() {
  auto rows = Rows{};
  for (auto i = std::size_t{0}; i < 4; ++i) {
    rows[i][i] = 1.0;
  }
  return rows;
}

Rows multiply(Rows const& a, Rows const& b) {
  auto product = Rows{};
  for (auto i = std::size_t{0}; i < 4; ++i) {
    for (auto j = std::size_t{0}; j < 4; ++j) {
      for (auto k = std::size_t{0}; k < 4; ++k) {
        product[i][j] += a[i][k] * b[k][j];
      }
    }
  }
  return product;
}

struct Placement {
  Rows forward;
  Rows backward;
};

Placement compose(Placement const& first, Placement const& then) {
  return {multiply(first.forward, then.forward), multiply(then.backward, first.backward)};
}

Rows transposed(Rows const& rows) {
  auto result = Rows{};
  for (auto i = std::size_t{0}; i < 4; ++i) {
    for (auto j = std::size_t{0}; j < 4; ++j) {
      result[i][j] = rows[j][i];
    }
  }
  return result;
}

Placement rotationY(double angle) {
  auto forward = identityRows();
  forward[0][0] = std::cos(angle);
  forward[0][2] = -std::sin(angle);
  forward[2][0] = std::sin(angle);
  forward[2][2] = std::cos(angle);
  return {forward, transposed(forward)};
}

Placement rotationZ(double angle) {
  auto forward = identityRows();
  forward[0][0] = std::cos(angle);
  forward[0][1] = std::sin(angle);
  forward[1][0] = -std::sin(angle);
  forward[1][1] = std::cos(angle);
  return {forward, transposed(forward)};
}

Placement translation(double x, double y, double z) {
  auto forward = identityRows();
  forward[3] = {x, y, z, 1.0};
  auto backward = identityRows();
  backward[3] = {-x, -y, -z, 1.0};
  return {forward, backward};
}

Placement scaling(double x, double y, double z) {
  auto forward = identityRows();
  forward[0][0] = x;
  forward[1][1] = y;
  forward[2][2] = z;
  auto backward = identityRows();
  backward[0][0] = 1.0 / x;
  backward[1][1] = 1.0 / y;
  backward[2][2] = 1.0 / z;
  return {forward, backward};
}

GMANMatrix4 asMatrix(Rows const& rows) {
  RtFloat entries[4][4];
  for (auto i = std::size_t{0}; i < 4; ++i) {
    for (auto j = std::size_t{0}; j < 4; ++j) {
      entries[i][j] = static_cast<RtFloat>(rows[i][j]);
    }
  }
  return GMANMatrix4(entries);
}

Triple pointThrough(Rows const& m, Triple const& p) {
  auto result = Triple{};
  for (auto j = std::size_t{0}; j < 3; ++j) {
    result[j] = p[0] * m[0][j] + p[1] * m[1][j] + p[2] * m[2][j] + m[3][j];
  }
  return result;
}

Triple directionThrough(Rows const& m, Triple const& v) {
  auto result = Triple{};
  for (auto j = std::size_t{0}; j < 3; ++j) {
    result[j] = v[0] * m[0][j] + v[1] * m[1][j] + v[2] * m[2][j];
  }
  return result;
}

Triple normalThrough(Rows const& inverse, Triple const& n) {
  auto result = Triple{};
  for (auto i = std::size_t{0}; i < 3; ++i) {
    result[i] = inverse[i][0] * n[0] + inverse[i][1] * n[1] + inverse[i][2] * n[2];
  }
  return result;
}

double dot(Triple const& a, Triple const& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

Triple cross(Triple const& a, Triple const& b) {
  return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

Triple tripleOf(GMANPoint const& p) { return {p.getX(), p.getY(), p.getZ()}; }

Triple tripleOf(GMANVector const& v) { return {v.getX(), v.getY(), v.getZ()}; }

bool closeTo(Triple const& actual, Triple const& expected) {
  for (auto i = std::size_t{0}; i < 3; ++i) {
    if (!(std::abs(actual[i] - expected[i]) <= kTolerance * std::max(1.0, std::abs(expected[i])))) {
      return false;
    }
  }
  return true;
}

bool exactly(Triple const& actual, Triple const& expected) { return actual == expected; }

struct Fixture {
  Placement object;
  Placement shader;
  Placement world;
};

Fixture makeFixture() {
  return {compose(compose(scaling(2.0, 1.0, 1.0), rotationY(kAngleObject)), translation(0.5, -1.0, 2.0)),
          compose(compose(rotationZ(kAngleShader), scaling(1.0, 0.5, 1.5)), translation(-2.0, 1.0, 0.25)),
          compose(rotationY(kAngleWorld), translation(3.0, 0.5, -1.0))};
}

GMANSurfaceEnv envOf(Fixture const& fixture) {
  auto env = GMANSurfaceEnv();
  env.objectToCamera = asMatrix(fixture.object.forward);
  env.cameraToObject = asMatrix(fixture.object.backward);
  env.shaderToCamera = asMatrix(fixture.shader.forward);
  env.cameraToShader = asMatrix(fixture.shader.backward);
  env.cameraToWorld = asMatrix(fixture.world.forward);
  return env;
}

struct SpaceMatrices {
  Rows toCamera;
  Rows fromCamera;
};

SpaceMatrices matricesOf(Fixture const& fixture, std::string_view name) {
  if (name == "world") {
    return {fixture.world.backward, fixture.world.forward};
  }
  if (name == "object") {
    return {fixture.object.forward, fixture.object.backward};
  }
  if (name == "shader") {
    return {fixture.shader.forward, fixture.shader.backward};
  }
  return {identityRows(), identityRows()};
}

Triple pointOracle(Fixture const& fixture, std::string_view from, std::string_view to, Triple const& p) {
  return pointThrough(matricesOf(fixture, to).fromCamera, pointThrough(matricesOf(fixture, from).toCamera, p));
}

Triple directionOracle(Fixture const& fixture, std::string_view from, std::string_view to, Triple const& v) {
  return directionThrough(matricesOf(fixture, to).fromCamera, directionThrough(matricesOf(fixture, from).toCamera, v));
}

Triple normalOracle(Fixture const& fixture, std::string_view from, std::string_view to, Triple const& n) {
  return normalThrough(matricesOf(fixture, to).toCamera, normalThrough(matricesOf(fixture, from).fromCamera, n));
}

GMANPoint pointOf(Triple const& t) { return GMANPoint(t[0], t[1], t[2]); }

GMANVector vectorOf(Triple const& t) { return GMANVector(t[0], t[1], t[2]); }

GMANNormal normalOf(Triple const& t) { return GMANNormal(t[0], t[1], t[2]); }

template <typename Call> bool throwsWithCode(Call const& call, RtInt code) {
  try {
    call();
  } catch (GMANError const& error) {
    return error.getCode() == code;
  }
  return false;
}

bool badToken(auto const& call) { return throwsWithCode(call, RIE_BADTOKEN); }

bool badMath(auto const& call) { return throwsWithCode(call, RIE_MATH); }

void testCameraSpaceIsExact() {
  const auto env = envOf(makeFixture());
  const auto p = pointOf(kPoint);
  const auto v = vectorOf(kVector);
  const auto n = normalOf(kVector);
  for (auto from : {"current", "camera"}) {
    for (auto to : {"current", "camera"}) {
      const auto label = std::format("\"{}\" to \"{}\"", from, to);
      check(exactly(tripleOf(env.transform(from, to, p)), kPoint), "transform returns its point bit for bit, " + label);
      check(exactly(tripleOf(env.vtransform(from, to, v)), kVector),
            "vtransform returns its vector bit for bit, " + label);
      check(exactly(tripleOf(env.ntransform(from, to, n)), kVector),
            "ntransform returns its normal bit for bit, " + label);
    }
    check(exactly(tripleOf(env.transform(from, p)), kPoint), std::format("transform(\"{}\", p) is p exactly", from));
    check(exactly(tripleOf(env.vtransform(from, v)), kVector), std::format("vtransform(\"{}\", v) is v exactly", from));
    check(exactly(tripleOf(env.ntransform(from, n)), kVector), std::format("ntransform(\"{}\", n) is n exactly", from));
  }
}

void testObjectAndShaderMatrices() {
  const auto fixture = makeFixture();
  const auto env = envOf(fixture);
  const auto p = pointOf(kPoint);
  for (auto name : {"object", "shader"}) {
    auto const& placement = std::string_view(name) == "object" ? fixture.object : fixture.shader;
    check(closeTo(tripleOf(env.transform(name, p)), pointThrough(placement.backward, kPoint)),
          std::format("transform(\"{}\", p) is p times the camera-to-space matrix", name));
    check(closeTo(tripleOf(env.transform(name, "current", p)), pointThrough(placement.forward, kPoint)),
          std::format("transform(\"{}\", \"current\", p) is p times the space-to-camera matrix", name));
    check(closeTo(tripleOf(env.transform(name, "current", env.transform(name, p))), kPoint),
          std::format("transform(\"{}\", ...) round-trips through \"current\"", name));
    check(closeTo(tripleOf(env.vtransform(name, vectorOf(kVector))), directionThrough(placement.backward, kVector)),
          std::format("vtransform(\"{}\", v) is v times the camera-to-space matrix", name));
  }
  const auto objectPoint = tripleOf(env.transform("object", p));
  const auto shaderPoint = tripleOf(env.transform("shader", p));
  check(!closeTo(objectPoint, shaderPoint), "object space and shader space answer differently");
  check(!closeTo(objectPoint, kPoint), "object space differs from camera space");
}

void testWorldSpace() {
  const auto fixture = makeFixture();
  const auto env = envOf(fixture);
  const auto p = pointOf(kPoint);
  const auto v = vectorOf(kVector);
  check(closeTo(tripleOf(env.transform("world", p)), pointThrough(fixture.world.forward, kPoint)),
        "transform(\"world\", p) is p times cameraToWorld");
  check(closeTo(tripleOf(env.transform("world", "current", p)), pointThrough(fixture.world.backward, kPoint)),
        "transform(\"world\", \"current\", p) is p times the inverse of cameraToWorld");
  check(closeTo(tripleOf(env.transform("world", "current", env.transform("world", p))), kPoint),
        "transform(\"world\", ...) round-trips through \"current\"");
  for (auto from : {"current", "camera"}) {
    check(exactly(tripleOf(env.vtransform(from, "world", v)), tripleOf(env.toWorld(v))),
          std::format("vtransform(\"{}\", \"world\", v) is toWorld(v) bit for bit", from));
  }
  check(exactly(tripleOf(env.vtransform("world", v)), tripleOf(env.toWorld(v))),
        "vtransform(\"world\", v) is toWorld(v) bit for bit");
  check(closeTo(tripleOf(env.vtransform("world", "current", env.vtransform("world", v))), kVector),
        "vtransform(\"world\", ...) round-trips through \"current\"");
}

void testVectorIgnoresTranslation() {
  auto env = GMANSurfaceEnv();
  const auto shift = translation(4.0, -3.0, 2.0);
  env.objectToCamera = asMatrix(shift.forward);
  env.cameraToObject = asMatrix(shift.backward);
  const auto p = pointOf(kPoint);
  const auto v = vectorOf(kVector);
  check(exactly(tripleOf(env.vtransform("object", v)), kVector), "a pure translation leaves a vector unchanged");
  check(exactly(tripleOf(env.vtransform("object", "current", v)), kVector),
        "a pure translation leaves a vector unchanged coming back");
  check(closeTo(tripleOf(env.transform("object", p)), pointThrough(shift.backward, kPoint)),
        "the same translation moves a point");
  check(!closeTo(tripleOf(env.transform("object", p)), kPoint), "the translation is not the identity");
}

void testNormalIsPerpendicularToConvertedTangents() {
  const auto into = compose(scaling(2.0, 1.0, 1.0), rotationY(kAngleObject));
  auto env = GMANSurfaceEnv();
  env.cameraToObject = asMatrix(into.forward);
  env.objectToCamera = asMatrix(into.backward);
  const auto normalTriple = cross(kTangentU, kTangentV);
  const auto n = normalOf(normalTriple);
  check(std::abs(dot(normalTriple, kTangentU)) < kPerpendicularTolerance &&
            std::abs(dot(normalTriple, kTangentV)) < kPerpendicularTolerance,
        "plumbing: the fixture normal is perpendicular to its tangents");

  const auto converted = tripleOf(env.ntransform("object", n));
  const auto tangentU = tripleOf(env.vtransform("object", vectorOf(kTangentU)));
  const auto tangentV = tripleOf(env.vtransform("object", vectorOf(kTangentV)));
  check(std::abs(dot(converted, tangentU)) < kPerpendicularTolerance,
        "ntransform into a scaled, rotated space is perpendicular to the first converted tangent");
  check(std::abs(dot(converted, tangentV)) < kPerpendicularTolerance,
        "ntransform into a scaled, rotated space is perpendicular to the second converted tangent");
  check(closeTo(converted, normalThrough(into.backward, normalTriple)),
        "ntransform into a scaled, rotated space equals n times the inverse transpose");
  check(std::abs(std::sqrt(dot(converted, converted)) - 1.0) > kNotNormalizedMargin,
        "ntransform does not normalize its result");

  const auto back = tripleOf(env.ntransform("object", "current", env.ntransform("object", n)));
  check(closeTo(back, normalTriple), "ntransform round-trips through \"current\"");

  const auto outOf = tripleOf(env.ntransform("object", "current", n));
  const auto outOfU = tripleOf(env.vtransform("object", "current", vectorOf(kTangentU)));
  const auto outOfV = tripleOf(env.vtransform("object", "current", vectorOf(kTangentV)));
  check(std::abs(dot(outOf, outOfU)) < kPerpendicularTolerance &&
            std::abs(dot(outOf, outOfV)) < kPerpendicularTolerance,
        "ntransform out of a scaled, rotated space is perpendicular to the converted tangents");
  check(closeTo(outOf, normalThrough(into.forward, normalTriple)),
        "ntransform out of a scaled, rotated space equals n times the inverse transpose");
}

void testTwoSpaceFormsMatchClosedFormsAndComposition() {
  const auto fixture = makeFixture();
  const auto env = envOf(fixture);
  const auto p = pointOf(kPoint);
  const auto v = vectorOf(kVector);
  const auto n = normalOf(cross(kTangentU, kTangentV));
  for (auto from : kNames) {
    for (auto to : kNames) {
      const auto label = std::format("\"{}\" to \"{}\"", from, to);
      check(closeTo(tripleOf(env.transform(from, to, p)), pointOracle(fixture, from, to, kPoint)),
            "transform equals its closed form, " + label);
      check(
          closeTo(tripleOf(env.transform(to, env.transform(from, "current", p))), tripleOf(env.transform(from, to, p))),
          "transform equals the one-space forms composed through current, " + label);
      check(closeTo(tripleOf(env.vtransform(from, to, v)), directionOracle(fixture, from, to, kVector)),
            "vtransform equals its closed form, " + label);
      check(closeTo(tripleOf(env.vtransform(to, env.vtransform(from, "current", v))),
                    tripleOf(env.vtransform(from, to, v))),
            "vtransform equals the one-space forms composed through current, " + label);
      const auto normalTriple = cross(kTangentU, kTangentV);
      check(closeTo(tripleOf(env.ntransform(from, to, n)), normalOracle(fixture, from, to, normalTriple)),
            "ntransform equals its closed form, " + label);
      check(closeTo(tripleOf(env.ntransform(to, env.ntransform(from, "current", n))),
                    tripleOf(env.ntransform(from, to, n))),
            "ntransform equals the one-space forms composed through current, " + label);
    }
  }
}

void testUnknownNamesThrow() {
  const auto env = envOf(makeFixture());
  const auto p = pointOf(kPoint);
  const auto v = vectorOf(kVector);
  const auto n = normalOf(kVector);
  for (auto bad : kUnknownNames) {
    const auto label = std::format("\"{}\"", bad);
    check(badToken([&] { env.transform(bad, p); }), "transform throws RIE_BADTOKEN for " + label + " as toSpace");
    check(badToken([&] { env.transform(bad, "current", p); }),
          "transform throws RIE_BADTOKEN for " + label + " as fromSpace");
    check(badToken([&] { env.transform("object", bad, p); }),
          "transform throws RIE_BADTOKEN for " + label + " as the second of two");
    check(badToken([&] { env.transform(bad, "object", p); }),
          "transform throws RIE_BADTOKEN for " + label + " as the first of two");
    check(badToken([&] { env.vtransform(bad, v); }), "vtransform throws RIE_BADTOKEN for " + label + " as toSpace");
    check(badToken([&] { env.vtransform(bad, "current", v); }),
          "vtransform throws RIE_BADTOKEN for " + label + " as fromSpace");
    check(badToken([&] { env.vtransform("shader", bad, v); }),
          "vtransform throws RIE_BADTOKEN for " + label + " as the second of two");
    check(badToken([&] { env.ntransform(bad, n); }), "ntransform throws RIE_BADTOKEN for " + label + " as toSpace");
    check(badToken([&] { env.ntransform(bad, "current", n); }),
          "ntransform throws RIE_BADTOKEN for " + label + " as fromSpace");
    check(badToken([&] { env.ntransform("world", bad, n); }),
          "ntransform throws RIE_BADTOKEN for " + label + " as the second of two");
  }
  auto message = std::string();
  try {
    env.transform("screen", p);
  } catch (GMANError const& error) {
    message = error.getMessage();
  }
  check(message.find("transform") != std::string::npos && message.find("screen") != std::string::npos,
        "the error for an unknown name names the function and the space");
}

void testSpaceWithoutInverse() {
  const auto fixture = makeFixture();
  auto env = envOf(fixture);
  env.cameraToObject = std::nullopt;
  const auto p = pointOf(kPoint);
  const auto v = vectorOf(kVector);
  const auto n = normalOf(kVector);
  check(badMath([&] { env.transform("object", p); }), "transform into a space with no inverse throws RIE_MATH");
  check(badMath([&] { env.vtransform("object", v); }), "vtransform into a space with no inverse throws RIE_MATH");
  check(badMath([&] { env.ntransform("object", n); }), "ntransform into a space with no inverse throws RIE_MATH");
  check(badMath([&] { env.ntransform("object", "current", n); }),
        "ntransform out of a space with no inverse throws RIE_MATH");
  check(closeTo(tripleOf(env.transform("object", "current", p)), pointThrough(fixture.object.forward, kPoint)),
        "transform out of a space with no inverse answers through its forward matrix");
  check(closeTo(tripleOf(env.vtransform("object", "current", v)), directionThrough(fixture.object.forward, kVector)),
        "vtransform out of a space with no inverse answers through its forward matrix");
  check(closeTo(tripleOf(env.transform("shader", p)), pointThrough(fixture.shader.backward, kPoint)),
        "a space with an inverse still answers beside one without");
  auto message = std::string();
  try {
    env.transform("object", p);
  } catch (GMANError const& error) {
    message = error.getMessage();
  }
  check(message.find("transform") != std::string::npos && message.find("object") != std::string::npos,
        "the error for a space with no inverse names the function and the space");

  auto singularWorld = envOf(fixture);
  singularWorld.cameraToWorld = asMatrix(Rows{});
  check(badMath([&] { singularWorld.transform("world", "current", p); }),
        "transform out of world throws RIE_MATH when cameraToWorld has no inverse");
  check(badMath([&] { singularWorld.vtransform("world", "current", v); }),
        "vtransform out of world throws RIE_MATH when cameraToWorld has no inverse");
  check(badMath([&] { singularWorld.ntransform("world", n); }),
        "ntransform into world throws RIE_MATH when cameraToWorld has no inverse");
  check(exactly(tripleOf(singularWorld.transform("world", p)), {0.0, 0.0, 0.0}),
        "transform into world answers through cameraToWorld alone");
  check(exactly(tripleOf(singularWorld.vtransform("world", v)), tripleOf(singularWorld.toWorld(v))),
        "vtransform into world answers through cameraToWorld alone");
}

class EnvRecorder : public GMANSurfaceShader {
public:
  explicit EnvRecorder(GMANSurfaceEnv* destination) : destination(destination) {}

  GMANColor computeCi(GMANSurfaceEnv const& se) const override {
    *destination = se;
    return GMANColor();
  }
  GMANColor computeOi(GMANSurfaceEnv const& se) const override { return se.Os; }
  GMANColor albedo(GMANSurfaceEnv const& se) const override {
    *destination = se;
    return GMANColor();
  }

private:
  GMANSurfaceEnv* destination;
};

std::shared_ptr<GMANSurfaceShader const> asAppearanceShader(GMANSurfaceShader const& shader) {
  return std::shared_ptr<GMANSurfaceShader const>(&shader, [](GMANSurfaceShader const*) {});
}

bool sameMatrix(GMANMatrix4 const& a, GMANMatrix4 const& b) {
  for (auto i = std::size_t{0}; i < 4; ++i) {
    for (auto j = std::size_t{0}; j < 4; ++j) {
      if (a[i][j] != b[i][j]) {
        return false;
      }
    }
  }
  return true;
}

bool sameMatrix(std::optional<GMANMatrix4> const& a, std::optional<GMANMatrix4> const& b) {
  if (a.has_value() != b.has_value()) {
    return false;
  }
  return !a || sameMatrix(*a, *b);
}

std::shared_ptr<gman::ShadingSpaces const> spacesOf(Fixture const& fixture) {
  auto spaces = std::make_shared<gman::ShadingSpaces>();
  spaces->objectToCamera = asMatrix(fixture.object.forward);
  spaces->cameraToObject = asMatrix(fixture.object.backward);
  spaces->shaderToCamera = asMatrix(fixture.shader.forward);
  spaces->cameraToShader = asMatrix(fixture.shader.backward);
  return spaces;
}

void checkFilledSpaces(std::string const& label, GMANSurfaceEnv const& env, gman::ShadingSpaces const& expected) {
  check(sameMatrix(env.objectToCamera, expected.objectToCamera), label + ": objectToCamera is copied exactly");
  check(sameMatrix(env.cameraToObject, expected.cameraToObject), label + ": cameraToObject is copied exactly");
  check(sameMatrix(env.shaderToCamera, expected.shaderToCamera), label + ": shaderToCamera is copied exactly");
  check(sameMatrix(env.cameraToShader, expected.cameraToShader), label + ": cameraToShader is copied exactly");
}

void testFillCopiesTheSpaces() {
  const auto fixture = makeFixture();
  auto recorded = GMANSurfaceEnv();
  const auto recorder = EnvRecorder(&recorded);
  auto appearance = gman::Appearance();
  appearance.shader = asAppearanceShader(recorder);
  appearance.spaces = spacesOf(fixture);

  gman::albedo(appearance, gman::SurfacePoint(), GMANMatrix4());
  checkFilledSpaces("albedo", recorded, *appearance.spaces);
  recorded = GMANSurfaceEnv();
  gman::shade(appearance, gman::SurfacePoint(), GMANMatrix4());
  checkFilledSpaces("shade", recorded, *appearance.spaces);
  check(!sameMatrix(recorded.objectToCamera, recorded.shaderToCamera), "plumbing: the two spaces differ");

  auto spaces = std::make_shared<gman::ShadingSpaces>(*appearance.spaces);
  spaces->cameraToObject = std::nullopt;
  appearance.spaces = spaces;
  gman::albedo(appearance, gman::SurfacePoint(), GMANMatrix4());
  check(!recorded.cameraToObject.has_value(), "an empty cameraToObject reaches the env empty");
}

void testFillWithoutSpacesIsTheIdentity() {
  const auto fixture = makeFixture();
  auto recorded = envOf(fixture);
  const auto recorder = EnvRecorder(&recorded);
  auto appearance = gman::Appearance();
  appearance.shader = asAppearanceShader(recorder);
  check(appearance.spaces == nullptr, "plumbing: a hand-built Appearance has no spaces");

  gman::albedo(appearance, gman::SurfacePoint(), GMANMatrix4());
  const auto identity = gman::ShadingSpaces();
  checkFilledSpaces("albedo without spaces", recorded, identity);
  check(sameMatrix(recorded.objectToCamera, GMANMatrix4()), "albedo without spaces: objectToCamera is the identity");
  check(sameMatrix(recorded.cameraToShader, GMANMatrix4()), "albedo without spaces: cameraToShader is the identity");

  recorded = envOf(fixture);
  gman::shade(appearance, gman::SurfacePoint(), GMANMatrix4());
  checkFilledSpaces("shade without spaces", recorded, identity);
}

} // namespace

int main() {
  testCameraSpaceIsExact();
  testObjectAndShaderMatrices();
  testWorldSpace();
  testVectorIgnoresTranslation();
  testNormalIsPerpendicularToConvertedTangents();
  testTwoSpaceFormsMatchClosedFormsAndComposition();
  testUnknownNamesThrow();
  testSpaceWithoutInverse();
  testFillCopiesTheSpaces();
  testFillWithoutSpacesIsTheIdentity();
  return checkSummary("shading spaces convert points, vectors and normals");
}
