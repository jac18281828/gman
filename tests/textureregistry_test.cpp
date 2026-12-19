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
 * gman::TextureRegistry: one decode per name, forget and clear, independent
 * registries, one warning per missing name, and shaders that resolve each
 * texture they name through the registry once, when they are built.
 *
 * Every check turns on one contrast: a registry asked for a name before its
 * file exists holds opaque black for that name until it forgets the name,
 * while a decode taken once the file exists reads the checker -- red at its
 * (0.25, 0.25) texel centre, tests/checkertexture.h's own layout. A shader
 * built on a registry that already holds the name answers as a shader naming
 * a file that never exists; one built after forget() answers differently. A
 * missing name's warning is counted through setLogFile the way
 * tests/log_test.cpp reads its sink back, one name per check so each check
 * counts its own warnings.
 */

#include <cmath>
#include <cstdio>
#include <fstream>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <tiffio.h>

#include "check.h"
#include "checkertexture.h"
#include "gmanattributes.h"
#include "gmancolor.h"
#include "gmandictionary.h"
#include "gmanlog.h"
#include "gmanmatrix4.h"
#include "gmanparameterlist.h"
#include "gmanshading.h"
#include "gmantexture.h"
#include "ri.h"

namespace {

constexpr double kSampleTol = 1.0e-4;
constexpr int kShaderCount = 100;
constexpr double kFirstKd = 0.2;
constexpr double kKdStep = 0.005;
constexpr double kFirstOpacity = 0.5;
constexpr double kOpacityStep = 0.005;
constexpr double kTexelCentre = 0.25;
constexpr unsigned char kTiltRed = 191;
constexpr unsigned char kTiltGreen = 128;
constexpr unsigned char kTiltBlue = 238;
constexpr unsigned char kEnvironmentRed = 200;
constexpr unsigned char kEnvironmentGreen = 100;
constexpr unsigned char kEnvironmentBlue = 50;

GMANColor color(double r, double g, double b) {
  return GMANColor(static_cast<RtFloat>(r), static_cast<RtFloat>(g), static_cast<RtFloat>(b));
}

const auto kRed = color(1.0, 0.0, 0.0);
const auto kBlack = color(0.0, 0.0, 0.0);

bool colorNear(GMANColor const& got, GMANColor const& want, double tol) {
  return std::fabs(got.getRed() - want.getRed()) <= tol && std::fabs(got.getGreen() - want.getGreen()) <= tol &&
         std::fabs(got.getBlue() - want.getBlue()) <= tol;
}

std::string describe(GMANColor const& c) {
  return "(" + std::to_string(c.getRed()) + ", " + std::to_string(c.getGreen()) + ", " + std::to_string(c.getBlue()) +
         ")";
}

void checkColor(GMANColor const& got, GMANColor const& want, std::string const& what) {
  check(colorNear(got, want, kSampleTol), what + ": got " + describe(got) + ", want " + describe(want));
}

std::string readFile(std::string const& path) {
  auto in = std::ifstream(path, std::ios::binary);
  auto contents = std::ostringstream();
  contents << in.rdbuf();
  return contents.str();
}

int countOccurrences(std::string const& haystack, std::string const& needle) {
  auto count = 0;
  auto pos = std::string::size_type{0};
  while ((pos = haystack.find(needle, pos)) != std::string::npos) {
    ++count;
    pos += needle.size();
  }
  return count;
}

GMANColor texelCentre(std::shared_ptr<gman::Texture const> const& texture) {
  return texture->sample(kTexelCentre, kTexelCentre, gman::TEXTURE_CLAMP);
}

// A 2 x 2 RGB TIFF every texel of which is (r, g, b).
bool writeUniformTexture(std::string const& path, unsigned char r, unsigned char g, unsigned char b) {
  auto* tif = TIFFOpen(path.c_str(), "w");
  if (tif == nullptr) {
    return false;
  }
  TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, uint32_t{2});
  TIFFSetField(tif, TIFFTAG_IMAGELENGTH, uint32_t{2});
  TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 8);
  TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, 3);
  TIFFSetField(tif, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
  TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB);
  TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, 1);
  auto row = std::vector<unsigned char>{r, g, b, r, g, b};
  auto ok = true;
  for (auto y = uint32_t{0}; y < 2; ++y) {
    ok = TIFFWriteScanline(tif, row.data(), y, 0) >= 0 && ok;
  }
  TIFFClose(tif);
  return ok;
}

// The parameter list RiSurfaceV builds from float and string parameters.
GMANParameterList parameterList(std::vector<std::pair<RtToken, RtFloat>> const& floats,
                                std::vector<std::pair<RtToken, std::string>> const& strings) {
  static GMANDictionary dictionary;
  auto tokens = std::vector<RtToken>();
  auto values = std::vector<RtPointer>();
  auto floatValues = std::vector<RtFloat>();
  auto stringValues = std::vector<char*>();
  floatValues.reserve(floats.size());
  stringValues.reserve(strings.size());
  for (auto const& [token, value] : floats) {
    floatValues.push_back(value);
    tokens.push_back(token);
    values.push_back(&floatValues.back());
  }
  for (auto const& [token, value] : strings) {
    stringValues.push_back(const_cast<char*>(value.c_str()));
    tokens.push_back(token);
    values.push_back(&stringValues.back());
  }
  return GMANParameterList(dictionary, static_cast<RtInt>(tokens.size()), tokens.data(), values.data());
}

gman::Appearance builtOn(std::string const& shader, GMANParameterList const& parameters,
                         gman::TextureRegistry& textures) {
  auto attributes = GMANAttributes();
  attributes.setSurface(shader, parameters, textures);
  return gman::appearanceOf(attributes);
}

gman::SurfacePoint texelCentrePoint() {
  auto point = gman::SurfacePoint();
  point.P = GMANPoint(0.0, 0.0, 0.0);
  point.N = GMANNormal(0.0, 0.0, 1.0);
  point.Ng = GMANNormal(0.0, 0.0, 1.0);
  point.I = GMANVector(0.0, 0.0, -1.0);
  point.E = GMANPoint(0.0, 0.0, 5.0);
  point.dPdu = GMANVector(1.0, 0.0, 0.0);
  point.dPdv = GMANVector(0.0, 1.0, 0.0);
  point.s = kTexelCentre;
  point.t = kTexelCentre;
  return point;
}

// ---- the registry ----

void testOneDecodePerName() {
  const auto name = std::string("textureregistry_one_decode.tif");
  std::remove(name.c_str());

  auto registry = gman::TextureRegistry();
  const auto first = registry.resolve(name);
  checkColor(texelCentre(first), kBlack, "a name resolved before its file exists holds opaque black");

  check(writeCheckerTexture(name), name + " writes");

  const auto second = registry.resolve(name);
  check(second == first, "a second request for a name answers the same texture");
  checkColor(texelCentre(second), kBlack, "the second request reads no file, so it still holds opaque black");
}

void testForgetDecodesAgain() {
  const auto name = std::string("textureregistry_forget.tif");
  std::remove(name.c_str());

  auto registry = gman::TextureRegistry();
  const auto before = registry.resolve(name);

  check(writeCheckerTexture(name), name + " writes");

  registry.forget(name);
  const auto after = registry.resolve(name);
  check(after != before, "a request after forget answers a different texture");
  checkColor(texelCentre(after), kRed, "the request after forget decodes the checker");
  checkColor(texelCentre(before), kBlack, "a handle issued before forget keeps its texture");
}

void testClearDecodesEveryNameAgain() {
  const auto nameA = std::string("textureregistry_clear_a.tif");
  const auto nameB = std::string("textureregistry_clear_b.tif");
  std::remove(nameA.c_str());
  std::remove(nameB.c_str());

  auto registry = gman::TextureRegistry();
  const auto beforeA = registry.resolve(nameA);
  const auto beforeB = registry.resolve(nameB);

  check(writeCheckerTexture(nameA), nameA + " writes");
  check(writeCheckerTexture(nameB), nameB + " writes");

  registry.clear();
  checkColor(texelCentre(registry.resolve(nameA)), kRed, "the first name decodes the checker after clear");
  checkColor(texelCentre(registry.resolve(nameB)), kRed, "the second name decodes the checker after clear");
  checkColor(texelCentre(beforeA), kBlack, "a handle issued before clear keeps its texture");
  checkColor(texelCentre(beforeB), kBlack, "another handle issued before clear keeps its texture");
}

void testIndependentRegistries() {
  const auto name = std::string("textureregistry_independent.tif");
  std::remove(name.c_str());

  auto registryA = gman::TextureRegistry();
  auto registryB = gman::TextureRegistry();

  checkColor(texelCentre(registryA.resolve(name)), kBlack,
             "registry A's request before the file exists holds opaque black");

  check(writeCheckerTexture(name), name + " writes");

  checkColor(texelCentre(registryB.resolve(name)), kRed,
             "registry B's first request after the file exists decodes the checker");
  checkColor(texelCentre(registryA.resolve(name)), kBlack,
             "registry A still holds its own miss, taken before the file existed");
}

void testMissingNameWarnsOnceAcrossRegistries() {
  const auto logPath = std::string("textureregistry_independent_missing.log");
  std::remove(logPath.c_str());
  setLogFile(logPath.c_str());
  setScreenOutput(false);

  const auto missingName = std::string("textureregistry_missing_1a2b3c.tif");
  std::remove(missingName.c_str());
  auto registryA = gman::TextureRegistry();
  auto registryB = gman::TextureRegistry();
  auto registryC = gman::TextureRegistry();
  registryA.resolve(missingName);
  registryA.resolve(missingName);
  registryC.resolve(missingName);

  check(writeCheckerTexture(missingName), missingName + " writes");

  checkColor(texelCentre(registryB.resolve(missingName)), kRed,
             "registry B reads the file registry A found missing, so it decodes on its own");
  checkColor(texelCentre(registryA.resolve(missingName)), kBlack, "registry A still holds its own miss");

  check(countOccurrences(readFile(logPath), missingName) == 1,
        "a name no file carried when two registries asked, one of them twice, logs exactly one warning");
}

// ---- the resolver ----

void testResolverAnswersItsRegistry() {
  const auto name = std::string("textureregistry_resolver_same.tif");
  std::remove(name.c_str());

  auto registry = gman::TextureRegistry();
  const auto resolver = gman::TextureResolver(registry);
  const auto direct = registry.resolve(name);

  check(resolver.resolve(name) == direct, "a resolver answers the texture its registry answers for a name");
  check(registry.resolve(name) == resolver.resolve(name), "a registry answers the texture its resolver answers");
}

void testResolverFollowsForget() {
  const auto name = std::string("textureregistry_resolver_forget.tif");
  std::remove(name.c_str());

  auto registry = gman::TextureRegistry();
  const auto resolver = gman::TextureResolver(registry);
  const auto before = resolver.resolve(name);
  checkColor(texelCentre(before), kBlack, "a name resolved before its file exists holds opaque black");

  check(writeCheckerTexture(name), name + " writes");

  registry.forget(name);
  const auto after = resolver.resolve(name);
  check(after != before, "a resolver request after the registry forgets answers a different texture");
  checkColor(texelCentre(after), kRed, "the resolver request after forget decodes the checker");
  checkColor(texelCentre(before), kBlack, "a handle issued before forget keeps its texture");
}

// ---- shaders resolve through the registry ----

GMANColor albedoAt(gman::Appearance const& appearance) {
  return gman::albedo(appearance, texelCentrePoint(), GMANMatrix4());
}

GMANColor opacityAt(gman::Appearance const& appearance) {
  return gman::opacity(appearance, texelCentrePoint(), GMANMatrix4());
}

GMANColor shadedAt(gman::Appearance appearance) {
  const auto light = GMANLight(GMAN_LIGHT_DISTANT, color(1.0, 1.0, 1.0), GMANPoint(), GMANVector(0.0, 0.0, -1.0));
  appearance.lights = {&light};
  return gman::shade(appearance, texelCentrePoint(), GMANMatrix4()).Ci;
}

gman::Appearance paintedBuiltOn(int index, std::string const& name, gman::TextureRegistry& textures) {
  auto attributes = GMANAttributes();
  const auto opacity = kFirstOpacity + kOpacityStep * index;
  const auto coverage = static_cast<RtFloat>(opacity);
  RtColor os = {coverage, coverage, coverage};
  attributes.setOpacity(os);
  const auto kd = kFirstKd + kKdStep * index;
  attributes.setSurface(RI_PAINTEDPLASTIC, parameterList({{RI_KD, kd}}, {{RI_TEXTURENAME, name}}), textures);
  return gman::appearanceOf(attributes);
}

void testHundredShadersOneDecode() {
  const auto name = std::string("textureregistry_hundred.tif");
  std::remove(name.c_str());

  auto textures = gman::TextureRegistry();
  auto appearances = std::vector<gman::Appearance>();
  appearances.push_back(paintedBuiltOn(1, name, textures));
  check(writeCheckerTexture(name), name + " writes");
  for (auto i = 2; i <= kShaderCount; ++i) {
    appearances.push_back(paintedBuiltOn(i, name, textures));
  }

  textures.forget(name);
  const auto fresh = paintedBuiltOn(kShaderCount + 1, name, textures);

  for (auto i = 0; i < kShaderCount; ++i) {
    checkColor(albedoAt(appearances[static_cast<std::size_t>(i)]), kBlack,
               "instance " + std::to_string(i + 1) + " shares the decode taken before the file existed");
  }
  const auto kd = kFirstKd + kKdStep * (kShaderCount + 1);
  checkColor(albedoAt(fresh), color(kd, 0.0, 0.0), "the instance built after forget decodes the checker");
}

struct ParameterCase {
  std::string label;
  std::string shader;
  std::function<GMANParameterList(std::string const&)> parameters;
  std::function<bool(std::string const&)> writeFile;
  std::function<GMANColor(gman::Appearance const&)> answer;
};

void checkParameterResolvesThroughRegistry(ParameterCase const& parameterCase) {
  const auto name = "textureregistry_" + parameterCase.label + ".tif";
  const auto never = "textureregistry_never_" + parameterCase.label + ".tif";
  std::remove(name.c_str());
  std::remove(never.c_str());

  auto textures = gman::TextureRegistry();
  const auto missing = parameterCase.answer(builtOn(parameterCase.shader, parameterCase.parameters(never), textures));

  textures.resolve(name);
  check(parameterCase.writeFile(name), name + " writes");

  const auto stale = parameterCase.answer(builtOn(parameterCase.shader, parameterCase.parameters(name), textures));
  checkColor(stale, missing,
             parameterCase.label +
                 ": a shader built on a registry holding the name answers as one naming a missing file");

  textures.forget(name);
  const auto fresh = parameterCase.answer(builtOn(parameterCase.shader, parameterCase.parameters(name), textures));
  check(!colorNear(fresh, missing, kSampleTol), parameterCase.label +
                                                    ": a shader built after forget decodes the file and answers " +
                                                    describe(fresh) + ", unlike " + describe(missing));
}

bool writeEnvironment(std::string const& name) {
  const auto picture = name + ".picture.tif";
  auto writer = gman::TextureRegistry();
  return writeUniformTexture(picture, kEnvironmentRed, kEnvironmentGreen, kEnvironmentBlue) &&
         gman::makeLatLongEnvironment(picture.c_str(), name.c_str(), writer);
}

void testEveryParameterResolvesThroughRegistry() {
  checkParameterResolvesThroughRegistry(
      {"texturename", RI_PAINTEDPLASTIC,
       [](std::string const& name) { return parameterList({{RI_KD, 1.0}}, {{RI_TEXTURENAME, name}}); },
       [](std::string const& name) { return writeCheckerTexture(name); }, albedoAt});
  checkParameterResolvesThroughRegistry(
      {"opacityname", RI_PAINTEDPLASTIC,
       [](std::string const& name) { return parameterList({}, {{"string opacityname", name}}); },
       [](std::string const& name) { return writeCheckerTexture(name); }, opacityAt});
  checkParameterResolvesThroughRegistry(
      {"normalname", RI_PAINTEDPLASTIC,
       [](std::string const& name) {
         return parameterList({{RI_KA, 0.0}, {RI_KD, 1.0}, {RI_KS, 0.0}}, {{"string normalname", name}});
       },
       [](std::string const& name) { return writeUniformTexture(name, kTiltRed, kTiltGreen, kTiltBlue); }, shadedAt});
  checkParameterResolvesThroughRegistry({"environment", RI_SHINYMETAL,
                                         [](std::string const& name) {
                                           return parameterList({{RI_KA, 0.0}, {RI_KS, 0.0}, {RI_KR, 1.0}},
                                                                {{RI_TEXTURENAME, name}});
                                         },
                                         writeEnvironment, shadedAt});
}

} // namespace

int main() {
  testOneDecodePerName();
  testForgetDecodesAgain();
  testClearDecodesEveryNameAgain();
  testIndependentRegistries();
  testMissingNameWarnsOnceAcrossRegistries();
  testResolverAnswersItsRegistry();
  testResolverFollowsForget();
  testHundredShadersOneDecode();
  testEveryParameterResolvesThroughRegistry();

  return checkSummary("gman::TextureRegistry decodes each name once and forgets on request, and every texture a "
                      "shader names resolves through it");
}
