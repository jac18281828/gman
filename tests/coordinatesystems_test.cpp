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
 * gman::CoordinateSystems and GMANSurfaceEnv's conversions into the names a
 * scene declared. A table binds a name to the matrix it was given and to that
 * matrix's inverse, empty for a singular matrix, replaces a name in a new table
 * and leaves the table it was called on unchanged, and matches a name exactly
 * and case-sensitively. A hand-built GMANSurfaceEnv whose table holds two
 * named spaces of different rotation, translation and non-uniform scale
 * converts points, vectors and normals to and from each against closed forms
 * computed in double, in the one-space and two-space forms. The five built-in
 * spaces win over a table entry of the same name; a name no table holds throws
 * RIE_BADTOKEN, and a space with no inverse throws RIE_MATH. gman::shade and
 * gman::albedo fill the env's table from Appearance::spaces. builtInSpace maps
 * each of the eight built-in names to its space, matching exactly and
 * case-sensitively.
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
#include <utility>

#include "check.h"
#include "gmancolor.h"
#include "gmancoordinatesystems.h"
#include "gmanerror.h"
#include "gmaninvertiblematrix.h"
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
constexpr double kAngleAlpha = 0.7;
constexpr double kAngleBeta = -0.4;
constexpr double kAngleObject = 1.1;
constexpr double kAngleWorld = -0.9;
constexpr std::array<std::string_view, 5> kSpaces = {"current", "alpha", "beta", "object", "world"};
constexpr std::array<std::string_view, 6> kUnknownNames = {"gamma", "Alpha", "ALPHA", "", "alpha ", "screen"};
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

struct Fixture {
  Placement alpha;
  Placement beta;
  Placement object;
  Placement world;
};

Fixture makeFixture() {
  return {compose(compose(scaling(2.0, 1.0, 0.5), rotationY(kAngleAlpha)), translation(0.5, -1.0, 2.0)),
          compose(compose(rotationZ(kAngleBeta), scaling(1.0, 0.5, 1.5)), translation(-2.0, 1.0, 0.25)),
          compose(compose(scaling(0.75, 1.25, 1.0), rotationZ(kAngleObject)), translation(1.0, 2.0, -0.5)),
          compose(rotationY(kAngleWorld), translation(3.0, 0.5, -1.0))};
}

gman::CoordinateSystems tableOf(Fixture const& fixture) {
  return gman::CoordinateSystems()
      .with("alpha", asMatrix(fixture.alpha.forward))
      .with("beta", asMatrix(fixture.beta.forward));
}

GMANSurfaceEnv envOf(Fixture const& fixture, gman::CoordinateSystems const* table) {
  auto env = GMANSurfaceEnv();
  env.objectToCamera = asMatrix(fixture.object.forward);
  env.cameraToObject = asMatrix(fixture.object.backward);
  env.cameraToWorld = asMatrix(fixture.world.forward);
  env.coordinateSystems = table;
  return env;
}

struct SpaceMatrices {
  Rows toCamera;
  Rows fromCamera;
};

SpaceMatrices matricesOf(Fixture const& fixture, std::string_view name) {
  if (name == "alpha") {
    return {fixture.alpha.forward, fixture.alpha.backward};
  }
  if (name == "beta") {
    return {fixture.beta.forward, fixture.beta.backward};
  }
  if (name == "object") {
    return {fixture.object.forward, fixture.object.backward};
  }
  if (name == "world") {
    return {fixture.world.backward, fixture.world.forward};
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

void testWithBindsAName() {
  const auto fixture = makeFixture();
  const auto alpha = asMatrix(fixture.alpha.forward);
  const auto beta = asMatrix(fixture.beta.forward);
  const auto empty = gman::CoordinateSystems();
  const auto one = empty.with("alpha", alpha);

  const auto found = one.find("alpha");
  check(found.has_value(), "with: the new table finds the name");
  if (found) {
    check(sameMatrix(found->toCamera, alpha), "with: toCamera is the matrix it was given, exactly");
    check(sameMatrix(found->fromCamera, gman::InvertibleMatrix::inverseOf(alpha)),
          "with: fromCamera is InvertibleMatrix::inverseOf the matrix, exactly");
    check(found->fromCamera.has_value(), "plumbing: the matrix has an inverse");
  }
  check(!empty.find("alpha").has_value(), "with: the table it was called on still lacks the name");

  const auto rebound = one.with("alpha", beta);
  const auto reboundEntry = rebound.find("alpha");
  check(reboundEntry && sameMatrix(reboundEntry->toCamera, beta),
        "with: rebinding a name replaces it in the new table");
  const auto keptEntry = one.find("alpha");
  check(keptEntry && sameMatrix(keptEntry->toCamera, alpha), "with: rebinding leaves the old table's entry exact");
  check(keptEntry && sameMatrix(keptEntry->fromCamera, gman::InvertibleMatrix::inverseOf(alpha)),
        "with: rebinding leaves the old table's inverse exact");

  const auto two = one.with("beta", beta);
  const auto stillAlpha = two.find("alpha");
  const auto newBeta = two.find("beta");
  check(stillAlpha && sameMatrix(stillAlpha->toCamera, alpha), "with: a second name leaves the first");
  check(newBeta && sameMatrix(newBeta->toCamera, beta), "with: a second name is bound beside the first");
  check(!one.find("beta").has_value(), "with: adding a second name leaves the earlier table without it");
}

void testFindMatchesExactly() {
  const auto fixture = makeFixture();
  const auto table = tableOf(fixture);
  check(!table.find("gamma").has_value(), "find: an absent name is empty");
  check(!table.find("Alpha").has_value(), "find: a name differing only in case is empty");
  check(!table.find("").has_value(), "find: the empty name is empty");
  check(!table.find("alph").has_value(), "find: a prefix of a name is empty");
  check(!gman::CoordinateSystems().find("alpha").has_value(), "find: the empty table holds no name");
}

void testBuiltInSpaceNames() {
  struct Entry {
    std::string_view name;
    gman::BuiltInSpace space;
  };
  constexpr auto entries = std::array<Entry, 8>{{
      {"current", gman::BuiltInSpace::current},
      {"camera", gman::BuiltInSpace::camera},
      {"world", gman::BuiltInSpace::world},
      {"object", gman::BuiltInSpace::object},
      {"shader", gman::BuiltInSpace::shader},
      {"screen", gman::BuiltInSpace::screen},
      {"raster", gman::BuiltInSpace::raster},
      {"NDC", gman::BuiltInSpace::ndc},
  }};
  for (auto const& entry : entries) {
    const auto found = gman::builtInSpace(entry.name);
    check(found.has_value() && *found == entry.space, std::format("builtInSpace: \"{}\" names its space", entry.name));
  }
  constexpr auto unknown = std::array<std::string_view, 5>{"ndc", "Camera", "", "camera ", "gamma"};
  for (auto const name : unknown) {
    check(!gman::builtInSpace(name).has_value(), std::format("builtInSpace: \"{}\" names no space", name));
  }
}

void testSingularMatrixHasNoInverse() {
  const auto flat = asMatrix(scaling(1.0, 1.0, 0.0).forward);
  const auto table = gman::CoordinateSystems().with("flat", flat);
  const auto found = table.find("flat");
  check(found.has_value(), "a singular matrix is still bound");
  if (found) {
    check(sameMatrix(found->toCamera, flat), "a singular matrix keeps its toCamera exactly");
    check(!found->fromCamera.has_value(), "a singular matrix has an empty fromCamera");
  }
}

void testNamedPointsAndVectors() {
  const auto fixture = makeFixture();
  const auto table = tableOf(fixture);
  const auto env = envOf(fixture, &table);
  const auto p = pointOf(kPoint);
  const auto v = vectorOf(kVector);
  for (auto const* name : {"alpha", "beta"}) {
    const auto matrices = matricesOf(fixture, name);
    check(closeTo(tripleOf(env.transform(name, p)), pointThrough(matrices.fromCamera, kPoint)),
          std::format("transform(\"{}\", p) is p times fromCamera", name));
    check(closeTo(tripleOf(env.transform(name, "current", p)), pointThrough(matrices.toCamera, kPoint)),
          std::format("transform(\"{}\", \"current\", p) is p times toCamera", name));
    check(closeTo(tripleOf(env.transform(name, "current", env.transform(name, p))), kPoint),
          std::format("transform(\"{}\", ...) round-trips through \"current\"", name));
    check(closeTo(tripleOf(env.vtransform(name, v)), directionThrough(matrices.fromCamera, kVector)),
          std::format("vtransform(\"{}\", v) is v times the upper 3x3 of fromCamera", name));
    check(closeTo(tripleOf(env.vtransform(name, "current", v)), directionThrough(matrices.toCamera, kVector)),
          std::format("vtransform(\"{}\", \"current\", v) is v times the upper 3x3 of toCamera", name));
  }
  check(!closeTo(tripleOf(env.transform("alpha", p)), tripleOf(env.transform("beta", p))),
        "plumbing: the two named spaces answer differently");
  check(!closeTo(tripleOf(env.transform("alpha", p)), kPoint), "plumbing: a named space differs from camera space");
}

void testVectorIgnoresTranslation() {
  const auto shift = translation(4.0, -3.0, 2.0);
  const auto table = gman::CoordinateSystems().with("shifted", asMatrix(shift.forward));
  auto env = GMANSurfaceEnv();
  env.coordinateSystems = &table;
  const auto p = pointOf(kPoint);
  const auto v = vectorOf(kVector);
  check(exactly(tripleOf(env.vtransform("shifted", v)), kVector), "a pure translation leaves a vector unchanged");
  check(exactly(tripleOf(env.vtransform("shifted", "current", v)), kVector),
        "a pure translation leaves a vector unchanged coming back");
  check(closeTo(tripleOf(env.transform("shifted", p)), pointThrough(shift.backward, kPoint)),
        "the same translation moves a point");
}

void testNamedNormals() {
  const auto fixture = makeFixture();
  const auto table = tableOf(fixture);
  const auto env = envOf(fixture, &table);
  const auto normalTriple = cross(kTangentU, kTangentV);
  const auto n = normalOf(normalTriple);
  check(std::abs(dot(normalTriple, kTangentU)) < kPerpendicularTolerance &&
            std::abs(dot(normalTriple, kTangentV)) < kPerpendicularTolerance,
        "plumbing: the fixture normal is perpendicular to its tangents");
  for (auto const* name : {"alpha", "beta"}) {
    const auto matrices = matricesOf(fixture, name);
    const auto converted = tripleOf(env.ntransform(name, n));
    const auto tangentU = tripleOf(env.vtransform(name, vectorOf(kTangentU)));
    const auto tangentV = tripleOf(env.vtransform(name, vectorOf(kTangentV)));
    check(std::abs(dot(converted, tangentU)) < kPerpendicularTolerance &&
              std::abs(dot(converted, tangentV)) < kPerpendicularTolerance,
          std::format("ntransform into \"{}\" is perpendicular to the converted tangents", name));
    check(closeTo(converted, normalThrough(matrices.toCamera, normalTriple)),
          std::format("ntransform into \"{}\" equals n times the inverse transpose", name));
    check(std::abs(std::sqrt(dot(converted, converted)) - 1.0) > kNotNormalizedMargin,
          std::format("ntransform into \"{}\" does not normalize its result", name));

    const auto outOf = tripleOf(env.ntransform(name, "current", n));
    const auto outOfU = tripleOf(env.vtransform(name, "current", vectorOf(kTangentU)));
    const auto outOfV = tripleOf(env.vtransform(name, "current", vectorOf(kTangentV)));
    check(std::abs(dot(outOf, outOfU)) < kPerpendicularTolerance &&
              std::abs(dot(outOf, outOfV)) < kPerpendicularTolerance,
          std::format("ntransform out of \"{}\" is perpendicular to the converted tangents", name));
    check(closeTo(outOf, normalThrough(matrices.fromCamera, normalTriple)),
          std::format("ntransform out of \"{}\" equals n times the inverse transpose", name));
    check(closeTo(tripleOf(env.ntransform(name, "current", env.ntransform(name, n))), normalTriple),
          std::format("ntransform through \"{}\" round-trips", name));
  }
}

void testTwoSpaceFormsMatchClosedFormsAndComposition() {
  const auto fixture = makeFixture();
  const auto table = tableOf(fixture);
  const auto env = envOf(fixture, &table);
  const auto p = pointOf(kPoint);
  const auto v = vectorOf(kVector);
  const auto normalTriple = cross(kTangentU, kTangentV);
  const auto n = normalOf(normalTriple);
  for (auto from : kSpaces) {
    for (auto to : kSpaces) {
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
      check(closeTo(tripleOf(env.ntransform(from, to, n)), normalOracle(fixture, from, to, normalTriple)),
            "ntransform equals its closed form, " + label);
      check(closeTo(tripleOf(env.ntransform(to, env.ntransform(from, "current", n))),
                    tripleOf(env.ntransform(from, to, n))),
            "ntransform equals the one-space forms composed through current, " + label);
    }
  }
}

void testBuiltInSpacesWinOverTheTable() {
  const auto fixture = makeFixture();
  const auto table =
      tableOf(fixture).with("world", asMatrix(fixture.alpha.forward)).with("object", asMatrix(fixture.beta.forward));
  const auto env = envOf(fixture, &table);
  const auto p = pointOf(kPoint);
  check(closeTo(tripleOf(env.transform("world", p)), pointThrough(fixture.world.forward, kPoint)),
        "a table entry named \"world\" leaves transform(\"world\", p) on cameraToWorld");
  check(closeTo(tripleOf(env.transform("object", p)), pointThrough(fixture.object.backward, kPoint)),
        "a table entry named \"object\" leaves transform(\"object\", p) on objectToCamera");
}

void testUnknownNamesThrow() {
  const auto fixture = makeFixture();
  const auto table = tableOf(fixture);
  const auto withTable = envOf(fixture, &table);
  const auto withoutTable = envOf(fixture, nullptr);
  const auto p = pointOf(kPoint);
  const auto v = vectorOf(kVector);
  const auto n = normalOf(kVector);
  const auto envs = std::array<std::pair<std::string_view, GMANSurfaceEnv const*>, 2>{
      {{"a table", &withTable}, {"no table", &withoutTable}}};
  for (auto const& [setting, env] : envs) {
    for (auto bad : kUnknownNames) {
      const auto label = std::format("\"{}\" with {}", bad, setting);
      check(badToken([&] { env->transform(bad, p); }), "transform throws RIE_BADTOKEN for " + label + " as toSpace");
      check(badToken([&] { env->transform(bad, "current", p); }),
            "transform throws RIE_BADTOKEN for " + label + " as fromSpace");
      check(badToken([&] { env->transform("object", bad, p); }),
            "transform throws RIE_BADTOKEN for " + label + " as the second of two");
      check(badToken([&] { env->vtransform(bad, v); }), "vtransform throws RIE_BADTOKEN for " + label + " as toSpace");
      check(badToken([&] { env->vtransform(bad, "current", v); }),
            "vtransform throws RIE_BADTOKEN for " + label + " as fromSpace");
      check(badToken([&] { env->vtransform("world", bad, v); }),
            "vtransform throws RIE_BADTOKEN for " + label + " as the second of two");
      check(badToken([&] { env->ntransform(bad, n); }), "ntransform throws RIE_BADTOKEN for " + label + " as toSpace");
      check(badToken([&] { env->ntransform(bad, "current", n); }),
            "ntransform throws RIE_BADTOKEN for " + label + " as fromSpace");
      check(badToken([&] { env->ntransform("object", bad, n); }),
            "ntransform throws RIE_BADTOKEN for " + label + " as the second of two");
    }
  }
  check(badToken([&] { withoutTable.transform("alpha", p); }), "a name the env holds no table for throws RIE_BADTOKEN");
  auto message = std::string();
  try {
    withTable.transform("gamma", p);
  } catch (GMANError const& error) {
    message = error.getMessage();
  }
  check(message.find("transform") != std::string::npos && message.find("gamma") != std::string::npos,
        "the error for an undeclared name names the function and the space");
}

void testSingularNamedSpace() {
  const auto fixture = makeFixture();
  const auto flat = scaling(1.0, 1.0, 0.0);
  const auto table = tableOf(fixture).with("flat", asMatrix(flat.forward));
  const auto env = envOf(fixture, &table);
  const auto p = pointOf(kPoint);
  const auto v = vectorOf(kVector);
  const auto n = normalOf(kVector);
  check(badMath([&] { env.transform("flat", p); }), "transform into a singular named space throws RIE_MATH");
  check(badMath([&] { env.vtransform("flat", v); }), "vtransform into a singular named space throws RIE_MATH");
  check(badMath([&] { env.ntransform("flat", n); }), "ntransform into a singular named space throws RIE_MATH");
  check(badMath([&] { env.ntransform("flat", "current", n); }),
        "ntransform out of a singular named space throws RIE_MATH");
  check(closeTo(tripleOf(env.transform("flat", "current", p)), pointThrough(flat.forward, kPoint)),
        "transform out of a singular named space answers through toCamera");
  check(closeTo(tripleOf(env.vtransform("flat", "current", v)), directionThrough(flat.forward, kVector)),
        "vtransform out of a singular named space answers through toCamera");
  check(closeTo(tripleOf(env.transform("alpha", p)), pointThrough(fixture.alpha.backward, kPoint)),
        "a named space with an inverse still answers beside one without");
  auto message = std::string();
  try {
    env.transform("flat", p);
  } catch (GMANError const& error) {
    message = error.getMessage();
  }
  check(message.find("transform") != std::string::npos && message.find("flat") != std::string::npos,
        "the error for a named space with no inverse names the function and the space");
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

void testFillSetsTheTable() {
  const auto fixture = makeFixture();
  auto table = std::make_shared<gman::CoordinateSystems const>(tableOf(fixture));
  auto recorded = GMANSurfaceEnv();
  const auto recorder = EnvRecorder(&recorded);
  auto appearance = gman::Appearance();
  appearance.shader = asAppearanceShader(recorder);

  auto spaces = std::make_shared<gman::ShadingSpaces>();
  spaces->coordinateSystems = table;
  appearance.spaces = spaces;
  gman::albedo(appearance, gman::SurfacePoint(), GMANMatrix4());
  const auto filled = recorded.coordinateSystems == table.get();
  check(filled, "albedo: the env's table is the appearance's table");
  if (filled) {
    const auto converted = tripleOf(recorded.transform("alpha", pointOf(kPoint)));
    check(closeTo(converted, pointThrough(fixture.alpha.backward, kPoint)),
          "albedo: the shader converts into a named space through the filled table");
  }

  recorded = GMANSurfaceEnv();
  gman::shade(appearance, gman::SurfacePoint(), GMANMatrix4());
  check(recorded.coordinateSystems == table.get(), "shade: the env's table is the appearance's table");

  spaces = std::make_shared<gman::ShadingSpaces>();
  appearance.spaces = spaces;
  gman::albedo(appearance, gman::SurfacePoint(), GMANMatrix4());
  check(recorded.coordinateSystems == nullptr, "albedo: spaces with a null table leave the env's table null");

  appearance.spaces = nullptr;
  gman::albedo(appearance, gman::SurfacePoint(), GMANMatrix4());
  check(recorded.coordinateSystems == nullptr, "albedo: null spaces leave the env's table null");
  gman::shade(appearance, gman::SurfacePoint(), GMANMatrix4());
  check(recorded.coordinateSystems == nullptr, "shade: null spaces leave the env's table null");
}

} // namespace

int main() {
  testWithBindsAName();
  testFindMatchesExactly();
  testBuiltInSpaceNames();
  testSingularMatrixHasNoInverse();
  testNamedPointsAndVectors();
  testVectorIgnoresTranslation();
  testNamedNormals();
  testTwoSpaceFormsMatchClosedFormsAndComposition();
  testBuiltInSpacesWinOverTheTable();
  testUnknownNamesThrow();
  testSingularNamedSpace();
  testFillSetsTheTable();
  return checkSummary("coordinate systems convert points, vectors and normals");
}
