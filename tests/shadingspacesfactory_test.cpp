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
 * Every primitive factory fills a primitive's object and shader spaces. For a
 * transform that rotates, translates and scales non-uniformly and a surface
 * set under a different CTM, each ray primitive's Appearance::spaces, and
 * each face's, is the transform and the surface's CTM at time 0 with their
 * inverses, and every face of one request shares one object. The z-buffer
 * factory's polygon mesh and sphere shade each vertex with the spacecolor
 * plugin, whose colour is 0.5 + 0.5 * the vertex's location in object space.
 * A transform with no inverse leaves cameraToObject empty, and a conversion
 * into object space throws. The one-argument appearanceOf leaves spaces null.
 * Every factory also carries the options' table of named coordinate systems:
 * each ray primitive's Appearance::spaces, and each face's, holds the options'
 * table pointer itself, null for options with none, and the z-buffer factory's
 * polygon mesh and sphere shade each vertex in a named space of that table, or
 * throw RIE_BADTOKEN for options without one.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanattributes.h"
#include "gmancolor.h"
#include "gmancoordinatesystems.h"
#include "gmandictionary.h"
#include "gmanerror.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmanobject.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanpolygonmesh.h"
#include "gmanprimitive.h"
#include "gmanrasterprimitivefactory.h"
#include "gmanraypolygonmesh.h"
#include "gmanrayprimitive.h"
#include "gmanrayprimitivefactory.h"
#include "gmanshaderenvironment.h"
#include "gmanshading.h"
#include "gmansurfaceshader.h"
#include "gmantexture.h"
#include "gmantransform.h"
#include "maketransform.h"
#include "ri.h"

namespace {

constexpr double kTolerance = 1e-5;
constexpr double kColourTolerance = 1e-4;
constexpr double kObjectAngle = 0.6;
constexpr double kShaderAngle = -0.9;
constexpr double kMarkerAngle = 0.5;
constexpr RtFloat kFov = 60.0f;
constexpr RtInt kXres = 200;
constexpr RtInt kYres = 200;

struct Placement {
  GMANMatrix4 forward;
  GMANMatrix4 backward;
};

Placement objectPlacement() {
  const auto forward = GMANMatrix4(gman::scale<RtFloat>(2.0f, 1.0f, 0.5f) *
                                   gman::rot<RtFloat>(static_cast<RtFloat>(kObjectAngle), 0.0f, 1.0f, 0.0f) *
                                   gman::trans<RtFloat>(0.5f, -1.0f, 5.0f));
  const auto backward = GMANMatrix4(gman::trans<RtFloat>(-0.5f, 1.0f, -5.0f) *
                                    gman::rot<RtFloat>(static_cast<RtFloat>(-kObjectAngle), 0.0f, 1.0f, 0.0f) *
                                    gman::scale<RtFloat>(0.5f, 1.0f, 2.0f));
  return {forward, backward};
}

Placement shaderPlacement() {
  const auto forward = GMANMatrix4(gman::scale<RtFloat>(1.0f, 3.0f, 1.0f) *
                                   gman::rot<RtFloat>(static_cast<RtFloat>(kShaderAngle), 1.0f, 0.0f, 0.0f) *
                                   gman::trans<RtFloat>(-2.0f, 0.25f, 1.0f));
  const auto backward = GMANMatrix4(gman::trans<RtFloat>(2.0f, -0.25f, -1.0f) *
                                    gman::rot<RtFloat>(static_cast<RtFloat>(-kShaderAngle), 1.0f, 0.0f, 0.0f) *
                                    gman::scale<RtFloat>(1.0f, 1.0f / 3.0f, 1.0f));
  return {forward, backward};
}

bool matrixNear(GMANMatrix4 const& actual, GMANMatrix4 const& expected) {
  for (auto i = std::size_t{0}; i < 4; ++i) {
    for (auto j = std::size_t{0}; j < 4; ++j) {
      const auto want = static_cast<double>(expected[i][j]);
      if (!(std::abs(static_cast<double>(actual[i][j]) - want) <= kTolerance * std::max(1.0, std::abs(want)))) {
        return false;
      }
    }
  }
  return true;
}

bool matrixNear(std::optional<GMANMatrix4> const& actual, GMANMatrix4 const& expected) {
  return actual.has_value() && matrixNear(*actual, expected);
}

bool isIdentity(GMANMatrix4 const& matrix) { return matrixNear(matrix, GMANMatrix4()); }

GMANAttributes makeAttributes(GMANTransform const& surfaceTransform, GMANParameterList const& surfaceParameters) {
  auto attr = GMANAttributes();
  auto textures = gman::TextureRegistry();
  attr.setSurface("spacecolor", surfaceParameters, textures, surfaceTransform);
  auto light = gman::make<GMANLight>(GMAN_LIGHT_AMBIENT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(), GMANVector());
  attr.setIlluminate(gmanLightSourceMgr().add(std::move(light)), RI_TRUE);
  return attr;
}

GMANAttributes makeAttributes(GMANTransform const& surfaceTransform) {
  return makeAttributes(surfaceTransform, GMANParameterList());
}

GMANAttributes makeMarkerAttributes(GMANTransform const& surfaceTransform) {
  auto dictionary = GMANDictionary();
  RtToken tokens[1] = {const_cast<RtToken>("string space")};
  auto space = const_cast<RtString>("marker");
  RtPointer parms[1] = {&space};
  return makeAttributes(surfaceTransform, GMANParameterList(dictionary, 1, tokens, parms));
}

Placement markerPlacement() {
  const auto object = objectPlacement();
  const auto forward =
      GMANMatrix4(gman::scale<RtFloat>(2.0f, 2.0f, 2.0f) *
                  gman::rot<RtFloat>(static_cast<RtFloat>(kMarkerAngle), 0.0f, 0.0f, 1.0f) * object.forward);
  const auto backward =
      GMANMatrix4(object.backward * gman::rot<RtFloat>(static_cast<RtFloat>(-kMarkerAngle), 0.0f, 0.0f, 1.0f) *
                  gman::scale<RtFloat>(0.5f, 0.5f, 0.5f));
  return {forward, backward};
}

std::shared_ptr<gman::CoordinateSystems const> markerSystems() {
  return std::make_shared<gman::CoordinateSystems const>(
      gman::CoordinateSystems().with("marker", markerPlacement().forward));
}

GMANOptions makeOptions(std::shared_ptr<gman::CoordinateSystems const> systems = nullptr) {
  auto options = GMANOptions();
  options.setFormat(kXres, kYres, 1);
  options.setCoordinateSystems(std::move(systems));

  auto dictionary = GMANDictionary();
  RtToken tokens[1] = {RI_FOV};
  auto fovValue = kFov;
  RtPointer parms[1] = {&fovValue};
  auto pl = GMANParameterList(dictionary, 1, tokens, parms);
  options.setProjection("perspective", pl);
  return options;
}

struct Param {
  RtToken token;
  std::vector<RtFloat> values;
};

struct Counts {
  RtInt vertex;
  RtInt varying;
  RtInt uniform;
};

GMANParameterList makeList(std::vector<Param>& params, Counts counts) {
  auto dictionary = GMANDictionary();
  auto tokens = std::vector<RtToken>();
  auto data = std::vector<RtPointer>();
  for (auto& param : params) {
    tokens.push_back(param.token);
    data.push_back(static_cast<RtPointer>(param.values.data()));
  }
  return GMANParameterList(dictionary, static_cast<RtInt>(params.size()), tokens.data(), data.data(), counts.vertex,
                           counts.varying, counts.uniform);
}

struct Request {
  std::string name;
  gman::Owned<GMANPrimitive> primitive;
};

std::vector<Request> rayRequests(GMANOptions const& options, GMANAttributes const& attr, GMANTransform const& t) {
  auto factory = GMANRayPrimitiveFactory();
  auto requests = std::vector<Request>();
  const auto none = GMANParameterList();
  requests.push_back({"sphere", factory.getRSSphere(1.0f, -1.0f, 1.0f, 360.0f, none, options, attr, t)});
  requests.push_back({"cone", factory.getRSCone(1.0f, 1.0f, 360.0f, none, options, attr, t)});
  requests.push_back({"cylinder", factory.getRSCylinder(1.0f, -1.0f, 1.0f, 360.0f, none, options, attr, t)});
  RtPoint first = {1.0f, 0.0f, -0.5f};
  RtPoint second = {0.5f, 0.5f, 0.5f};
  requests.push_back({"hyperboloid", factory.getRSHyperboloid(first, second, 360.0f, none, options, attr, t)});
  requests.push_back({"paraboloid", factory.getRSParaboloid(1.0f, 0.0f, 1.0f, 360.0f, none, options, attr, t)});
  requests.push_back({"disk", factory.getRSDisk(0.5f, 1.0f, 360.0f, none, options, attr, t)});
  requests.push_back({"torus", factory.getRSTorus(1.0f, 0.25f, 0.0f, 360.0f, 360.0f, none, options, attr, t)});

  auto pointsPolygonsP = std::vector<RtFloat>{-1, -1, 0, 1, -1, 0, 1, 1, 0, -1, 1, 0, 0, 2, 0};
  auto dictionary = GMANDictionary();
  RtToken meshTokens[1] = {RI_P};
  RtPointer meshParms[1] = {pointsPolygonsP.data()};
  const RtInt nverts[2] = {4, 3};
  const RtInt verts[7] = {0, 1, 2, 3, 3, 2, 4};
  const auto mesh = gman::pointsPolygonsMesh(2, nverts, verts, dictionary, 1, meshTokens, meshParms, nullptr);
  check(mesh.has_value(), "plumbing: the polygon mesh builds");
  if (mesh) {
    requests.push_back({"polygon mesh", factory.getRSPolygonMesh(*mesh, options, attr, t)});
  }

  auto patchParams = std::vector<Param>{{RI_P, {-1, -1, 0, 1, -1, 0, -1, 1, 0, 1, 1, 0}}};
  requests.push_back(
      {"bilinear patch", factory.getRSPatch(RI_BILINEAR, makeList(patchParams, {4, 4, 1}), options, attr, t)});

  auto meshParams = std::vector<Param>{
      {RI_P, {-1, -1, 0, 0, -1, 0.5f, 1, -1, 0, -1, 0, 0.5f, 0, 0, 0, 1, 0, 0.5f, -1, 1, 0, 0, 1, 0.5f, 1, 1, 0}}};
  requests.push_back({"patch mesh", factory.getRSPatchMesh(RI_BILINEAR, 3, RI_NONPERIODIC, 3, RI_NONPERIODIC,
                                                           makeList(meshParams, {9, 9, 4}), options, attr, t)});
  return requests;
}

void checkSpaces(std::string const& label, gman::Appearance const& appearance, Placement const& object,
                 Placement const& shader) {
  check(appearance.spaces != nullptr, label + ": the appearance carries its spaces");
  if (!appearance.spaces) {
    return;
  }
  auto const& spaces = *appearance.spaces;
  check(matrixNear(spaces.objectToCamera, object.forward), label + ": objectToCamera is the transform at time 0");
  check(matrixNear(spaces.cameraToObject, object.backward), label + ": cameraToObject is the transform's inverse");
  check(matrixNear(spaces.shaderToCamera, shader.forward), label + ": shaderToCamera is the surface's CTM");
  check(matrixNear(spaces.cameraToShader, shader.backward), label + ": cameraToShader is the surface CTM's inverse");
}

void testRayFactoriesFillSpaces() {
  const auto object = objectPlacement();
  const auto shader = shaderPlacement();
  const auto t = makeTransform(object.forward);
  const auto attr = makeAttributes(makeTransform(shader.forward));
  const auto requests = rayRequests(makeOptions(), attr, t);
  check(requests.size() == 10, "plumbing: ten ray requests build");
  for (auto const& request : requests) {
    auto const* primitive = dynamic_cast<GMANRayPrimitive const*>(request.primitive.get());
    check(primitive != nullptr, request.name + ": the ray factory returns a ray primitive");
    if (primitive == nullptr) {
      continue;
    }
    checkSpaces(request.name, primitive->getAppearance(), object, shader);
    auto const* mesh = dynamic_cast<GMANRayPolygonMesh const*>(primitive);
    if (mesh == nullptr) {
      continue;
    }
    auto shared = mesh->getFaceCount() > 0;
    for (auto face = std::size_t{0}; face < mesh->getFaceCount(); ++face) {
      auto const& faceAppearance = mesh->getFace(face).getAppearance();
      checkSpaces(std::format("{}, face {}", request.name, face), faceAppearance, object, shader);
      shared = shared && faceAppearance.spaces == primitive->getAppearance().spaces;
    }
    check(shared, request.name + ": every face shares the request's one ShadingSpaces");
    check(mesh->getFaceCount() >= 2, request.name + ": the mesh has several faces");
  }
}

std::array<double, 3> inObjectSpace(GMANPoint const& location, GMANMatrix4 const& cameraToObject) {
  const auto x = static_cast<double>(location.getX());
  const auto y = static_cast<double>(location.getY());
  const auto z = static_cast<double>(location.getZ());
  auto result = std::array<double, 3>{};
  for (auto j = std::size_t{0}; j < 3; ++j) {
    result[j] = x * cameraToObject[0][j] + y * cameraToObject[1][j] + z * cameraToObject[2][j] + cameraToObject[3][j];
  }
  return result;
}

void checkVertexColours(std::string const& label, GMANPrimitive* primitive, Placement const& object) {
  auto* shaded = dynamic_cast<GMANObject*>(primitive);
  check(shaded != nullptr, label + ": the z-buffer factory returns an object");
  if (shaded == nullptr) {
    return;
  }
  auto worst = 0.0;
  auto count = std::size_t{0};
  for (auto const& vertex : shaded->vertices()) {
    const auto expected = inObjectSpace(vertex.getLocation(), object.backward);
    const auto colour = vertex.getColor();
    const auto actual = std::array<double, 3>{colour.getRed(), colour.getGreen(), colour.getBlue()};
    for (auto channel = std::size_t{0}; channel < 3; ++channel) {
      worst = std::max(worst, std::abs(actual[channel] - (0.5 + 0.5 * expected[channel])));
    }
    ++count;
  }
  check(count > 0, label + ": the object has vertices");
  check(worst <= kColourTolerance, std::format("{}: every vertex colour is 0.5 + 0.5 * its object-space location, "
                                               "worst difference {} over {} vertices",
                                               label, worst, count));
}

template <typename Call> bool badToken(Call const& call) {
  try {
    call();
  } catch (GMANError const& error) {
    return error.getCode() == RIE_BADTOKEN;
  }
  return false;
}

template <typename Call> auto nullOnThrow(std::string const& label, Call const& call) -> decltype(call()) {
  try {
    return call();
  } catch (GMANError const& error) {
    check(false, std::format("{}: throws error {}", label, error.getCode()));
  }
  return {};
}

void testRayFactoriesShareTheTable() {
  const auto object = objectPlacement();
  const auto shader = shaderPlacement();
  const auto t = makeTransform(object.forward);
  const auto attr = makeAttributes(makeTransform(shader.forward));
  const auto systems = markerSystems();
  for (auto const& table : {systems, std::shared_ptr<gman::CoordinateSystems const>()}) {
    const auto setting = table ? std::string("a table") : std::string("no table");
    const auto requests = rayRequests(makeOptions(table), attr, t);
    check(requests.size() == 10, "plumbing: ten ray requests build with " + setting);
    for (auto const& request : requests) {
      auto const* primitive = dynamic_cast<GMANRayPrimitive const*>(request.primitive.get());
      check(primitive != nullptr, request.name + ": the ray factory returns a ray primitive");
      if (primitive == nullptr) {
        continue;
      }
      const auto label = std::format("{} with {}", request.name, setting);
      auto const& spaces = primitive->getAppearance().spaces;
      check(spaces != nullptr && spaces->coordinateSystems == table,
            label + ": the appearance holds the options' table pointer");
      auto const* mesh = dynamic_cast<GMANRayPolygonMesh const*>(primitive);
      if (mesh == nullptr || spaces == nullptr) {
        continue;
      }
      auto shared = mesh->getFaceCount() > 0;
      for (auto face = std::size_t{0}; face < mesh->getFaceCount(); ++face) {
        auto const& faceSpaces = mesh->getFace(face).getAppearance().spaces;
        shared = shared && faceSpaces != nullptr && faceSpaces->coordinateSystems == table;
      }
      check(shared, label + ": every face holds the options' table pointer");
    }
  }
}

void testRasterFactoryShadesObjectSpace() {
  const auto object = objectPlacement();
  const auto shader = shaderPlacement();
  const auto t = makeTransform(object.forward);
  const auto attr = makeAttributes(makeTransform(shader.forward));
  const auto options = makeOptions();
  auto factory = GMANRasterPrimitiveFactory();

  auto pointsPolygonsP = std::vector<RtFloat>{-1, -1, 0, 1, -1, 0, 1, 1, 0, -1, 1, 0};
  auto dictionary = GMANDictionary();
  RtToken tokens[1] = {RI_P};
  RtPointer parms[1] = {pointsPolygonsP.data()};
  const auto mesh = gman::polygonMesh(4, dictionary, 1, tokens, parms, nullptr);
  check(mesh.has_value(), "plumbing: the polygon builds");
  if (mesh) {
    auto polygon = factory.getRSPolygonMesh(*mesh, options, attr, t);
    checkVertexColours("raster polygon mesh", polygon.get(), object);
  }

  auto sphere = factory.getRSSphere(1.0f, -1.0f, 1.0f, 360.0f, GMANParameterList(), options, attr, t);
  checkVertexColours("raster sphere", sphere.get(), object);
}

void testRasterFactoryShadesNamedSpace() {
  const auto object = objectPlacement();
  const auto marker = markerPlacement();
  const auto t = makeTransform(object.forward);
  const auto attr = makeMarkerAttributes(makeTransform(shaderPlacement().forward));
  auto factory = GMANRasterPrimitiveFactory();

  auto pointsPolygonsP = std::vector<RtFloat>{-1, -1, 0, 1, -1, 0, 1, 1, 0, -1, 1, 0};
  auto dictionary = GMANDictionary();
  RtToken tokens[1] = {RI_P};
  RtPointer parms[1] = {pointsPolygonsP.data()};
  const auto mesh = gman::polygonMesh(4, dictionary, 1, tokens, parms, nullptr);
  check(mesh.has_value(), "plumbing: the polygon builds");
  const auto systems = markerSystems();
  const auto options = makeOptions(systems);
  if (mesh) {
    const auto polygon =
        nullOnThrow("raster polygon mesh in marker", [&] { return factory.getRSPolygonMesh(*mesh, options, attr, t); });
    checkVertexColours("raster polygon mesh in marker", polygon.get(), marker);
    check(badToken([&] { factory.getRSPolygonMesh(*mesh, makeOptions(), attr, t); }),
          "a raster polygon mesh in a name the options lack throws RIE_BADTOKEN");
  }

  const auto sphere = nullOnThrow("raster sphere in marker", [&] {
    return factory.getRSSphere(1.0f, -1.0f, 1.0f, 360.0f, GMANParameterList(), options, attr, t);
  });
  checkVertexColours("raster sphere in marker", sphere.get(), marker);
  check(badToken([&] { factory.getRSSphere(1.0f, -1.0f, 1.0f, 360.0f, GMANParameterList(), makeOptions(), attr, t); }),
        "a raster sphere in a name the options lack throws RIE_BADTOKEN");
}

class EnvRecorder : public GMANSurfaceShader {
public:
  explicit EnvRecorder(GMANSurfaceEnv* destination) : destination(destination) {}

  GMANColor computeCi(GMANSurfaceEnv const& se) const override {
    *destination = se;
    return GMANColor();
  }
  GMANColor computeOi(GMANSurfaceEnv const& se) const override { return se.Os; }

private:
  GMANSurfaceEnv* destination;
};

std::shared_ptr<GMANSurfaceShader const> asAppearanceShader(GMANSurfaceShader const& shader) {
  return std::shared_ptr<GMANSurfaceShader const>(&shader, [](GMANSurfaceShader const*) {});
}

template <typename Call> bool throwsMath(Call const& call) {
  try {
    call();
  } catch (GMANError const& error) {
    return error.getCode() == RIE_MATH;
  }
  return false;
}

void testTransformWithNoInverse() {
  const auto flatten = GMANMatrix4(gman::scale<RtFloat>(1.0f, 1.0f, 0.0f));
  const auto shader = shaderPlacement();
  const auto attr = makeAttributes(makeTransform(shader.forward));
  auto factory = GMANRayPrimitiveFactory();
  auto dictionary = GMANDictionary();
  auto pointsP = std::vector<RtFloat>{-1, -1, 0, 1, -1, 0, 1, 1, 0, -1, 1, 0};
  RtToken tokens[1] = {RI_P};
  RtPointer parms[1] = {pointsP.data()};
  const auto mesh = gman::polygonMesh(4, dictionary, 1, tokens, parms, nullptr);
  check(mesh.has_value(), "plumbing: the flattened polygon builds");
  if (!mesh) {
    return;
  }
  const auto primitive = factory.getRSPolygonMesh(*mesh, makeOptions(), attr, makeTransform(flatten));
  auto const* ray = dynamic_cast<GMANRayPrimitive const*>(primitive.get());
  check(ray != nullptr, "a polygon under Scale 1 1 0 is still declared");
  if (ray == nullptr) {
    return;
  }
  auto appearance = ray->getAppearance();
  check(appearance.spaces != nullptr, "a polygon under Scale 1 1 0 carries its spaces");
  if (!appearance.spaces) {
    return;
  }
  check(matrixNear(appearance.spaces->objectToCamera, flatten), "objectToCamera is the CTM that has no inverse");
  check(!appearance.spaces->cameraToObject.has_value(), "cameraToObject is empty for a CTM with no inverse");
  check(matrixNear(appearance.spaces->cameraToShader, shader.backward),
        "the shader space has its inverse beside an object space without one");

  auto recorded = GMANSurfaceEnv();
  const auto recorder = EnvRecorder(&recorded);
  appearance.shader = asAppearanceShader(recorder);
  gman::shade(appearance, gman::SurfacePoint(), GMANMatrix4());
  const auto p = GMANPoint(0.5f, 0.25f, 2.0f);
  check(!recorded.cameraToObject.has_value(), "the filled env's cameraToObject is empty");
  check(throwsMath([&] { recorded.transform("object", p); }), "transform(\"object\", p) throws RIE_MATH");
  const auto out = recorded.transform("object", "current", p);
  check(out.getX() == 0.5f && out.getY() == 0.25f && out.getZ() == 0.0f,
        "transform(\"object\", \"current\", p) returns p through objectToCamera");
}

void testAttributesRecordShaderSpace() {
  const auto shader = shaderPlacement();
  auto attr = makeAttributes(makeTransform(shader.forward));
  check(matrixNear(attr.getShaderToCamera(), shader.forward), "the attributes record the CTM at the surface call");
  check(matrixNear(attr.getCameraToShader(), shader.backward), "the attributes record its inverse");

  const auto copy = attr;
  check(matrixNear(copy.getShaderToCamera(), shader.forward), "a copy of the attributes has the shader space");

  auto textures = gman::TextureRegistry();
  attr.setSurface("spacecolor", GMANParameterList(), textures);
  check(isIdentity(attr.getShaderToCamera()), "the three-argument setSurface records the identity");
  check(matrixNear(attr.getCameraToShader(), GMANMatrix4()), "the three-argument setSurface records its inverse");

  const auto singular = GMANMatrix4(gman::scale<RtFloat>(0.0f, 1.0f, 1.0f));
  attr.setSurface("spacecolor", GMANParameterList(), textures, makeTransform(singular));
  check(matrixNear(attr.getShaderToCamera(), singular),
        "a surface CTM with no inverse is recorded as its forward matrix");
  check(!attr.getCameraToShader().has_value(), "a surface CTM with no inverse leaves its inverse empty");
}

void testOneArgumentAppearanceHasNoSpaces() {
  const auto attr = makeAttributes(makeTransform(shaderPlacement().forward));
  check(gman::appearanceOf(attr).spaces == nullptr, "the one-argument appearanceOf leaves spaces null");
  check(gman::appearanceOf(attr, GMANTransform(), nullptr).spaces != nullptr,
        "the three-argument appearanceOf sets spaces");
}

} // namespace

int main() {
  testRayFactoriesFillSpaces();
  testRayFactoriesShareTheTable();
  testRasterFactoryShadesObjectSpace();
  testRasterFactoryShadesNamedSpace();
  testTransformWithNoInverse();
  testAttributesRecordShaderSpace();
  testOneArgumentAppearanceHasNoSpaces();
  return checkSummary("every factory fills the shading spaces");
}
