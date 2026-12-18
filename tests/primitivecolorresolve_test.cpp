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
 * gman::polygonColors is the one definition of which "Cs" and "Os" a polygon
 * request reads. A constant value is one colour for every face and point, a
 * uniform value is one colour per face, indexed by the mesh's own face index,
 * and a vertex or varying value is one colour per point, indexed by the point.
 * A request with no such parameter spreads nothing. A facevarying value, and a
 * value whose length is not its class's count, spread nothing and log one
 * warning per call. "Cs" and "Os" resolve apart. The warnings are read from
 * the log file setLogFile names, which makes this an integration test.
 */

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <fstream>
#include <functional>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "check.h"
#include "gmancolor.h"
#include "gmandictionary.h"
#include "gmanlog.h"
#include "gmanparameterlist.h"
#include "gmanpolygon.h"
#include "ri.h"

namespace {

using Triple = std::array<double, 3>;

constexpr double kTolerance = 1e-6;
constexpr std::size_t kPointCount = 4;
constexpr std::size_t kFaceCount = 2;
constexpr std::size_t kCornerCount = 6;

constexpr std::array<Triple, kPointCount> kPointColors = {
    {{0.125, 0.25, 0.375}, {0.5, 0.625, 0.75}, {0.875, 0.0625, 0.1875}, {0.3125, 0.4375, 0.5625}}};
constexpr std::array<Triple, kFaceCount> kFaceColors = {{{0.75, 0.125, 0.5}, {0.25, 0.625, 0.375}}};
constexpr Triple kConstantColor = {0.5, 0.25, 0.875};
constexpr std::array<Triple, kPointCount> kPointOpacities = {
    {{0.9375, 0.8125, 0.6875}, {0.5625, 0.4375, 0.3125}, {0.1875, 0.0625, 0.9}, {0.2, 0.4, 0.6}}};
constexpr std::array<Triple, kFaceCount> kFaceOpacities = {{{0.4, 0.5, 0.6}, {0.7, 0.8, 0.9}}};
constexpr std::array<Triple, kCornerCount> kCornerColors = {
    {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 1, 0}, {0, 1, 1}, {1, 0, 1}}};

constexpr char const* kWarningPrefix = "GMAN WARNING: ";
constexpr char const* kFacevaryingCs =
    "GMAN WARNING: Polygon \"Cs\" is facevarying, not constant, uniform, vertex or varying: shading with the "
    "attribute colour.";
constexpr char const* kFacevaryingOs =
    "GMAN WARNING: Polygon \"Os\" is facevarying, not constant, uniform, vertex or varying: shading with the "
    "attribute colour.";
constexpr char const* kAttributeColour = "shading with the attribute colour.";

struct ListShape {
  RtInt points = (RtInt)kPointCount;
  RtInt faces = (RtInt)kFaceCount;
  RtInt corners = (RtInt)kCornerCount;
};

struct Parameter {
  std::string token;
  std::vector<RtFloat> values;
};

template <std::size_t N> std::vector<RtFloat> flattened(std::array<Triple, N> const& colors) {
  auto floats = std::vector<RtFloat>();
  for (auto const& color : colors) {
    floats.insert(floats.end(), {(RtFloat)color[0], (RtFloat)color[1], (RtFloat)color[2]});
  }
  return floats;
}

std::vector<RtFloat> flattened(Triple const& color) {
  return {(RtFloat)color[0], (RtFloat)color[1], (RtFloat)color[2]};
}

GMANParameterList listOf(std::vector<Parameter> parameters, ListShape const& shape = ListShape()) {
  auto tokens = std::vector<RtToken>();
  auto pointers = std::vector<RtPointer>();
  for (auto& parameter : parameters) {
    tokens.push_back(parameter.token.data());
    pointers.push_back(parameter.values.data());
  }
  return GMANParameterList(gman::standardDictionary(), (RtInt)parameters.size(), tokens.data(), pointers.data(),
                           shape.points, shape.points, shape.faces, shape.corners);
}

std::string readFile(std::string const& path) {
  auto in = std::ifstream(path, std::ios::binary);
  auto contents = std::ostringstream();
  contents << in.rdbuf();
  return contents.str();
}

std::vector<std::string> warningLines(std::string const& log) {
  auto lines = std::istringstream(log);
  auto warnings = std::vector<std::string>();
  for (auto line = std::string(); std::getline(lines, line);) {
    if (line.find(kWarningPrefix) != std::string::npos) {
      warnings.push_back(line);
    }
  }
  return warnings;
}

std::vector<std::string> capturedWarnings(std::string const& path, std::function<void()> const& action) {
  std::remove(path.c_str());
  setLogFile(path.c_str());
  setScreenOutput(false);
  action();
  setLogFile("/dev/null");
  setScreenOutput(true);
  return warningLines(readFile(path));
}

struct Resolved {
  gman::PolygonColors colors;
  std::vector<std::string> warnings;
};

Resolved resolved(std::string const& log, GMANParameterList const& list, RtToken token) {
  auto result = Resolved();
  result.warnings =
      capturedWarnings(log, [&] { result.colors = gman::polygonColors(list, token, kPointCount, kFaceCount); });
  return result;
}

bool matches(std::optional<GMANColor> const& actual, Triple const& expected) {
  return actual && std::fabs((double)actual->getRed() - expected[0]) <= kTolerance &&
         std::fabs((double)actual->getGreen() - expected[1]) <= kTolerance &&
         std::fabs((double)actual->getBlue() - expected[2]) <= kTolerance;
}

bool spreadsNothing(gman::PolygonColors const& colors) {
  for (auto face = std::size_t{0}; face < kFaceCount; ++face) {
    for (auto point = std::size_t{0}; point < kPointCount; ++point) {
      if (colors.at(face, point)) {
        return false;
      }
    }
  }
  return true;
}

bool everyFaceAndPointReads(gman::PolygonColors const& colors, Triple const& expected) {
  for (auto face = std::size_t{0}; face < kFaceCount; ++face) {
    for (auto point = std::size_t{0}; point < kPointCount; ++point) {
      if (!matches(colors.at(face, point), expected)) {
        return false;
      }
    }
  }
  return true;
}

template <std::size_t N>
bool everyFaceReadsPoint(gman::PolygonColors const& colors, std::array<Triple, N> const& byPoint) {
  for (auto face = std::size_t{0}; face < kFaceCount; ++face) {
    for (auto point = std::size_t{0}; point < kPointCount; ++point) {
      if (!matches(colors.at(face, point), byPoint[point])) {
        return false;
      }
    }
  }
  return true;
}

template <std::size_t N>
bool everyPointReadsFace(gman::PolygonColors const& colors, std::array<Triple, N> const& byFace) {
  for (auto face = std::size_t{0}; face < kFaceCount; ++face) {
    for (auto point = std::size_t{0}; point < kPointCount; ++point) {
      if (!matches(colors.at(face, point), byFace[face])) {
        return false;
      }
    }
  }
  return true;
}

bool endsWith(std::string const& text, std::string const& suffix) {
  return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool contains(std::string const& text, std::string const& part) { return text.find(part) != std::string::npos; }

void testConstant() {
  const auto list = listOf({{"constant color Cs", flattened(kConstantColor)}});
  const auto result = resolved("primitivecolorresolve_constant.log", list, RI_CS);
  check(everyFaceAndPointReads(result.colors, kConstantColor), "constant: one colour answers every face and point");
  check(result.warnings.empty(), "constant: no warning");
}

void testUniform() {
  const auto list = listOf({{"uniform color Cs", flattened(kFaceColors)}});
  const auto result = resolved("primitivecolorresolve_uniform.log", list, RI_CS);
  check(everyPointReadsFace(result.colors, kFaceColors),
        "uniform: face 0 takes value 0 and face 1 value 1, at every point");
  check(result.warnings.empty(), "uniform: no warning");
}

void testVarying() {
  const auto list = listOf({{"Cs", flattened(kPointColors)}});
  const auto result = resolved("primitivecolorresolve_varying.log", list, RI_CS);
  check(everyFaceReadsPoint(result.colors, kPointColors), "varying: point p takes value p on every face");
  check(result.warnings.empty(), "varying: no warning");
}

void testVertex() {
  const auto list = listOf({{"vertex color Cs", flattened(kPointColors)}});
  const auto result = resolved("primitivecolorresolve_vertex.log", list, RI_CS);
  check(everyFaceReadsPoint(result.colors, kPointColors), "vertex: point p takes value p on every face");
  check(result.warnings.empty(), "vertex: no warning");
}

void testAbsent() {
  const auto withoutColors = listOf({{"vertex color Os", flattened(kPointOpacities)}});
  const auto absent = resolved("primitivecolorresolve_absent.log", withoutColors, RI_CS);
  check(spreadsNothing(absent.colors), "absent: a list with no \"Cs\" spreads nothing");
  check(absent.warnings.empty(), "absent: no warning");

  const auto empty = resolved("primitivecolorresolve_empty.log", GMANParameterList(), RI_CS);
  check(spreadsNothing(empty.colors), "absent: an empty list spreads nothing");
  check(empty.warnings.empty(), "absent: an empty list logs no warning");
}

void testFacevarying() {
  const auto list = listOf({{"facevarying color Cs", flattened(kCornerColors)}});
  const auto first = resolved("primitivecolorresolve_facevarying.log", list, RI_CS);
  check(spreadsNothing(first.colors), "facevarying: \"Cs\" spreads nothing");
  check(first.warnings.size() == 1, "facevarying: \"Cs\" logs exactly one warning");
  check(!first.warnings.empty() && first.warnings.front() == kFacevaryingCs,
        "facevarying: the warning reads as the contract words it");

  const auto second = resolved("primitivecolorresolve_facevarying_again.log", list, RI_CS);
  check(second.warnings.size() == 1 && second.warnings.front() == kFacevaryingCs,
        "facevarying: a second call on the same list logs one more warning, one per request");

  const auto opacity = listOf({{"facevarying color Os", flattened(kCornerColors)}});
  const auto os = resolved("primitivecolorresolve_facevarying_os.log", opacity, RI_OS);
  check(spreadsNothing(os.colors), "facevarying: \"Os\" spreads nothing");
  check(os.warnings.size() == 1 && os.warnings.front() == kFacevaryingOs,
        "facevarying: \"Os\" logs exactly one warning, naming \"Os\"");
}

void checkLengthWarning(std::vector<std::string> const& warnings, std::string const& token, std::size_t held,
                        std::size_t expected, std::string const& name) {
  check(warnings.size() == 1, name + ": exactly one warning");
  if (warnings.size() != 1) {
    return;
  }
  auto const& line = warnings.front();
  check(contains(line, "\"" + token + "\""), name + ": the warning names the token");
  check(contains(line, "holds " + std::to_string(held) + " floats"), name + ": the warning names the floats held");
  check(contains(line, std::to_string(expected) + " expected"), name + ": the warning names the floats expected");
  check(endsWith(line, kAttributeColour), name + ": the warning ends by naming the attribute colour");
}

void testLengthMismatch() {
  constexpr auto kShortPoints = ListShape{3, (RtInt)kFaceCount, (RtInt)kCornerCount};
  const auto shortVertex = listOf({{"vertex color Cs", flattened(kPointColors)}}, kShortPoints);
  const auto vertexCs = resolved("primitivecolorresolve_length_vertex_cs.log", shortVertex, RI_CS);
  check(spreadsNothing(vertexCs.colors), "length: a \"Cs\" short of its points spreads nothing");
  checkLengthWarning(vertexCs.warnings, "Cs", 9, 12, "length: vertex \"Cs\"");

  constexpr auto kOneFace = ListShape{(RtInt)kPointCount, 1, (RtInt)kCornerCount};
  const auto shortUniform = listOf({{"uniform color Cs", flattened(kFaceColors)}}, kOneFace);
  const auto uniformCs = resolved("primitivecolorresolve_length_uniform_cs.log", shortUniform, RI_CS);
  check(spreadsNothing(uniformCs.colors), "length: a uniform \"Cs\" short of its faces spreads nothing");
  checkLengthWarning(uniformCs.warnings, "Cs", 3, 6, "length: uniform \"Cs\"");

  const auto shortOpacity = listOf({{"vertex color Os", flattened(kPointOpacities)}}, kShortPoints);
  const auto vertexOs = resolved("primitivecolorresolve_length_vertex_os.log", shortOpacity, RI_OS);
  check(spreadsNothing(vertexOs.colors), "length: an \"Os\" short of its points spreads nothing");
  checkLengthWarning(vertexOs.warnings, "Os", 9, 12, "length: vertex \"Os\"");
}

void testOpacityResolvesApart() {
  const auto list = listOf({{"Cs", flattened(kPointColors)}, {"uniform color Os", flattened(kFaceOpacities)}});
  const auto cs = resolved("primitivecolorresolve_apart_cs.log", list, RI_CS);
  const auto os = resolved("primitivecolorresolve_apart_os.log", list, RI_OS);
  check(everyFaceReadsPoint(cs.colors, kPointColors), "apart: \"Cs\" reads per point");
  check(everyPointReadsFace(os.colors, kFaceOpacities), "apart: \"Os\" reads per face from the same list");
  check(cs.warnings.empty() && os.warnings.empty(), "apart: no warning");

  const auto onlyOpacity = listOf({{"vertex color Os", flattened(kPointOpacities)}});
  const auto opacityOnly = resolved("primitivecolorresolve_apart_only_os.log", onlyOpacity, RI_OS);
  check(everyFaceReadsPoint(opacityOnly.colors, kPointOpacities), "apart: \"Os\" resolves with no \"Cs\" present");
}

} // namespace

int main() {
  testConstant();
  testUniform();
  testVarying();
  testVertex();
  testAbsent();
  testFacevarying();
  testLengthMismatch();
  testOpacityResolvesApart();

  return checkSummary("gman::polygonColors spreads a constant, uniform, varying or vertex \"Cs\" and \"Os\" by its "
                      "own class, spreads nothing for an absent or facevarying or ill-sized one and warns once per "
                      "call");
}
