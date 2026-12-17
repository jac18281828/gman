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
 * gman::TextureCache as an argument: independent caches proved directly,
 * GMANSurfaceEnv and gman::shade routing through whichever cache they are
 * given (or gman::textureCache()'s single process cache when given none),
 * and the workers of one gman::parallelFor call sharing one cache: a name
 * decodes once however many workers look it up, forget() and clear() take
 * effect for every worker, and sampling while another worker forgets the
 * name returns the decoded checker.
 *
 * Every check turns on one contrast: a cache asked for a name before its
 * file exists holds opaque black for that name forever after, while a
 * cache asked only once the file exists decodes the checker -- red at its
 * (0.25, 0.25) texel centre, tests/checkertexture.h's own layout. A
 * missing name's warning is counted through setLogFile the way
 * tests/log_test.cpp reads its sink back, one name per check so each
 * check counts its own warnings.
 */

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

#include "check.h"
#include "checkertexture.h"
#include "gmanattributes.h"
#include "gmancolor.h"
#include "gmandictionary.h"
#include "gmanlog.h"
#include "gmanparallel.h"
#include "gmanparameterlist.h"
#include "gmanshaderenvironment.h"
#include "gmanshading.h"
#include "gmantexture.h"
#include "ri.h"

namespace {

const RtFloat kSampleTol = (RtFloat)1.0e-4;

constexpr RtInt kSharedWorkers = 8;
constexpr RtInt kSharedIndices = 64;

const GMANColor kRed((RtFloat)1.0, (RtFloat)0.0, (RtFloat)0.0);
const GMANColor kBlack((RtFloat)0.0, (RtFloat)0.0, (RtFloat)0.0);

bool colorNear(GMANColor const& got, GMANColor const& want, RtFloat tol) {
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
  std::ostringstream contents;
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

// A one-entry parameter list carrying "texturename", the way RiSurfaceV
// builds one for a single string parameter -- GMANParameterList's STRING
// case reads dt[i] as a char**, one element long here.
GMANParameterList textureNameParam(std::string const& name) {
  static GMANDictionary dictionary;
  RtToken tokens[1] = {RI_TEXTURENAME};
  char* strs[1] = {const_cast<char*>(name.c_str())};
  RtPointer parms[1] = {strs};
  return GMANParameterList(dictionary, 1, tokens, parms);
}

// A paintedplastic instance naming textureName, lit by one white ambient
// light: Ci = Cs * texture(s, t) * Ka * ambientColor, with Cs, Ka and
// ambientColor all white by default, so Ci equals the texture sample
// exactly -- black exactly when the sample is.
gman::Appearance paintedPlasticAppearance(std::string const& textureName) {
  GMANAttributes attr;
  attr.setSurface(RI_PAINTEDPLASTIC, textureNameParam(textureName));
  return gman::appearanceOf(attr);
}

gman::SurfacePoint texelCentrePoint() {
  gman::SurfacePoint point;
  point.P = GMANPoint(0.0f, 0.0f, 0.0f);
  point.N = GMANNormal(0.0f, 0.0f, 1.0f);
  point.Ng = GMANNormal(0.0f, 0.0f, 1.0f);
  point.I = GMANVector(0.0f, 0.0f, -1.0f);
  point.E = GMANPoint(0.0f, 0.0f, 5.0f);
  point.s = 0.25f;
  point.t = 0.25f;
  return point;
}

const GMANLight kAmbient(GMAN_LIGHT_AMBIENT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(), GMANVector());

// ---- independent caches ----

void testIndependentCaches() {
  const auto name = std::string("texturecache_independent.tif");
  std::remove(name.c_str());

  gman::TextureCache cacheA;
  gman::TextureCache cacheB;

  checkColor(cacheA.sample(name, 0.25, 0.25, gman::TEXTURE_CLAMP), kBlack,
             "cache A's lookup before the file exists holds opaque black");

  check(writeCheckerTexture(name), name + " writes");

  checkColor(cacheB.sample(name, 0.25, 0.25, gman::TEXTURE_CLAMP), kRed,
             "cache B's first lookup after the file exists decodes the checker");
  checkColor(cacheA.sample(name, 0.25, 0.25, gman::TEXTURE_CLAMP), kBlack,
             "cache A still holds its own miss, taken before the file existed");
}

void testMissingNameWarnsOnceAcrossCaches() {
  const auto logPath = std::string("texturecache_independent_missing.log");
  std::remove(logPath.c_str());
  setLogFile(logPath.c_str());
  setScreenOutput(false);

  const auto missingName = std::string("texturecache_missing_1a2b3c.tif");
  std::remove(missingName.c_str());
  gman::TextureCache cacheA;
  gman::TextureCache cacheB;
  gman::TextureCache cacheC;
  cacheA.sample(missingName, 0.5, 0.5, gman::TEXTURE_CLAMP);
  cacheA.sample(missingName, 0.1, 0.1, gman::TEXTURE_CLAMP);
  cacheC.sample(missingName, 0.5, 0.5, gman::TEXTURE_CLAMP);

  check(writeCheckerTexture(missingName), missingName + " writes");

  checkColor(cacheB.sample(missingName, 0.25, 0.25, gman::TEXTURE_CLAMP), kRed,
             "cache B reads the file cache A found missing, so it decodes on its own");
  checkColor(cacheA.sample(missingName, 0.25, 0.25, gman::TEXTURE_CLAMP), kBlack, "cache A still holds its own miss");

  check(countOccurrences(readFile(logPath), missingName) == 1,
        "a name no file carried when two caches looked, one of them several times, logs exactly one warning");
}

// ---- the env routes ----

void testEnvRoutesTexture() {
  const auto name = std::string("texturecache_envtexture.tif");
  std::remove(name.c_str());

  gman::TextureCache cacheA;
  checkColor(cacheA.sample(name, 0.25, 0.25, gman::TEXTURE_CLAMP), kBlack, "cache A's own miss before the file exists");

  check(writeCheckerTexture(name), name + " writes");

  auto envNamed = GMANSurfaceEnv{.textureCache = cacheA};
  checkColor(envNamed.texture(name, 0.25, 0.25), kBlack,
             "texture() through an env built on cache A is that cache's miss");

  auto envDefault = GMANSurfaceEnv();
  checkColor(envDefault.texture(name, 0.25, 0.25), kRed,
             "texture() through an env built without a cache is the process cache's fresh decode");
}

void testEnvRoutesEnvironment() {
  const auto name = std::string("texturecache_envenvironment.tif");
  std::remove(name.c_str());

  gman::TextureCache cacheA;
  checkColor(cacheA.sample(name, 0.25, 0.25, gman::TEXTURE_CLAMP), kBlack, "cache A's own miss before the file exists");

  check(writeCheckerTexture(name), name + " writes");

  // lat = 45 degrees, lon = 90 degrees: environment()'s own (s, t) =
  // (0.25, 0.25), the checker's top-left texel centre.
  const auto r = GMANVector(0.0f, 1.0f, 1.0f);

  auto envNamed = GMANSurfaceEnv{.textureCache = cacheA};
  checkColor(envNamed.environment(name, r), kBlack,
             "environment() through an env built on cache A is that cache's miss");

  auto envDefault = GMANSurfaceEnv();
  checkColor(envDefault.environment(name, r), kRed,
             "environment() through an env built without a cache is the process cache's fresh decode");
}

// ---- gman::shade forwards its cache ----

void testShadeForwardsCache() {
  const auto name = std::string("texturecache_shade.tif");
  std::remove(name.c_str());

  gman::TextureCache cache;
  checkColor(cache.sample(name, 0.25, 0.25, gman::TEXTURE_CLAMP), kBlack,
             "the shading cache's own miss before the file exists");

  check(writeCheckerTexture(name), name + " writes");

  auto appearance = paintedPlasticAppearance(name);
  appearance.lights = {&kAmbient};
  auto const point = texelCentrePoint();
  GMANMatrix4 const cameraToWorld;

  auto const withCache = gman::shade(appearance, point, cameraToWorld, nullptr, nullptr, cache);
  checkColor(withCache.Ci, kBlack, "Ci from gman::shade given the shading cache is that cache's miss");

  auto const withProcessCache = gman::shade(appearance, point, cameraToWorld);
  checkColor(withProcessCache.Ci, kRed, "Ci from gman::shade given no cache is the process cache's fresh decode");
}

// ---- one cache shared by every worker ----

// body(index) for every index in [0, kSharedIndices), run by kSharedWorkers
// workers of one gman::parallelFor call. Every index writes one slot.
std::vector<GMANColor> everyIndex(std::function<GMANColor(RtInt index)> const& body) {
  auto results = std::vector<GMANColor>(static_cast<std::size_t>(kSharedIndices), kBlack);
  gman::parallelFor(
      kSharedIndices, [&](RtInt index, RtInt /*worker*/) { results[static_cast<std::size_t>(index)] = body(index); },
      kSharedWorkers);
  return results;
}

void checkEvery(std::vector<GMANColor> const& got, GMANColor const& want, std::string const& what) {
  auto differing = std::size_t{0};
  for (auto const& sample : got) {
    if (!colorNear(sample, want, kSampleTol)) {
      ++differing;
    }
  }
  check(differing == 0, what + ": " + std::to_string(differing) + " of " + std::to_string(got.size()) +
                            " samples differ from " + describe(want));
}

void testSharedCacheDecodesOnce() {
  const auto name = std::string("texturecache_shared.tif");
  std::remove(name.c_str());
  const auto logPath = std::string("texturecache_shared.log");
  std::remove(logPath.c_str());
  setLogFile(logPath.c_str());
  setScreenOutput(false);

  check(gman::parallelWorkers(kSharedIndices, kSharedWorkers) == kSharedWorkers,
        "gman::parallelWorkers reports the worker count the shared-cache checks name");

  gman::TextureCache cache;
  auto appearance = paintedPlasticAppearance(name);
  appearance.lights = {&kAmbient};
  auto const point = texelCentrePoint();
  GMANMatrix4 const cameraToWorld;

  const auto sampleDirect = [&](RtInt /*index*/) { return cache.sample(name, 0.25, 0.25, gman::TEXTURE_CLAMP); };
  const auto sampleShaded = [&](RtInt /*index*/) {
    return gman::shade(appearance, point, cameraToWorld, nullptr, nullptr, cache).Ci;
  };

  checkEvery(everyIndex(sampleDirect), kBlack, "S1: every sample of a missing name through the cache is black");
  checkEvery(everyIndex(sampleShaded), kBlack, "S1: every sample of a missing name through gman::shade is black");
  check(countOccurrences(readFile(logPath), name) == 1,
        "S1: the log holds one warning naming the missing texture, however many workers sampled it");

  check(writeCheckerTexture(name), name + " writes");

  checkEvery(everyIndex(sampleDirect), kBlack,
             "S1: once the file exists, every sample through the cache is still black");
  checkEvery(everyIndex(sampleShaded), kBlack,
             "S1: once the file exists, every sample through gman::shade is still black");

  cache.forget(name);
  checkEvery(everyIndex(sampleDirect), kRed, "S2: after forget(), every sample through the cache is the checker's red");
  checkEvery(everyIndex(sampleShaded), kRed,
             "S2: after forget(), every sample through gman::shade is the checker's red");

  std::remove(name.c_str());
  cache.clear();
  checkEvery(everyIndex(sampleDirect), kBlack,
             "S3: after clear() with the file removed, every sample through the cache is black");
  checkEvery(everyIndex(sampleShaded), kBlack,
             "S3: after clear() with the file removed, every sample through gman::shade is black");
}

void testForgetWhileSampling() {
  const auto name = std::string("texturecache_forgetwhilesampling.tif");
  std::remove(name.c_str());
  check(writeCheckerTexture(name), name + " writes");

  gman::TextureCache cache;
  const auto results = everyIndex([&](RtInt index) {
    if (index % 2 == 0) {
      cache.forget(name);
      return kRed;
    }
    return cache.sample(name, 0.25, 0.25, gman::TEXTURE_CLAMP);
  });
  checkEvery(results, kRed, "S4: every sample taken while other workers forget() the name is the checker's red");
}

} // namespace

int main() {
  testIndependentCaches();
  testMissingNameWarnsOnceAcrossCaches();
  testEnvRoutesTexture();
  testEnvRoutesEnvironment();
  testShadeForwardsCache();
  testSharedCacheDecodesOnce();
  testForgetWhileSampling();

  return checkSummary("gman::TextureCache holds as an argument: independent caches, GMANSurfaceEnv and gman::shade "
                      "routing, and one cache shared by every parallelFor worker");
}
