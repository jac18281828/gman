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
 * registries, and GMANSurfaceEnv and gman::shade routing through whichever
 * cache they are given (or gman::textureCache()'s single process cache when
 * given none), with gman::parallelFor workers each decoding into their own
 * cache and no cross-worker hit.
 *
 * Every check turns on one contrast: a registry or cache asked for a name
 * before its file exists holds opaque black for that name until it forgets
 * the name, while a decode taken once the file exists reads the checker -- red
 * at its (0.25, 0.25) texel centre, tests/checkertexture.h's own layout. A
 * missing name's warning is counted through setLogFile the way
 * tests/log_test.cpp reads its sink back, one name per check so each
 * check counts its own warnings.
 */

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <fstream>
#include <memory>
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
  auto textures = gman::TextureRegistry();
  attr.setSurface(RI_PAINTEDPLASTIC, textureNameParam(textureName), textures);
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

// ---- the registry ----

GMANColor texelCentre(std::shared_ptr<gman::Texture const> const& texture) {
  return texture->sample(0.25, 0.25, gman::TEXTURE_CLAMP);
}

void testOneDecodePerName() {
  auto const name = std::string("textureregistry_one_decode.tif");
  std::remove(name.c_str());

  auto registry = gman::TextureRegistry();
  auto const first = registry.resolve(name);
  checkColor(texelCentre(first), kBlack, "a name resolved before its file exists holds opaque black");

  check(writeCheckerTexture(name), name + " writes");

  auto const second = registry.resolve(name);
  check(second == first, "a second request for a name answers the same texture");
  checkColor(texelCentre(second), kBlack, "the second request reads no file, so it still holds opaque black");
}

void testForgetDecodesAgain() {
  auto const name = std::string("textureregistry_forget.tif");
  std::remove(name.c_str());

  auto registry = gman::TextureRegistry();
  auto const before = registry.resolve(name);

  check(writeCheckerTexture(name), name + " writes");

  registry.forget(name);
  auto const after = registry.resolve(name);
  check(after != before, "a request after forget answers a different texture");
  checkColor(texelCentre(after), kRed, "the request after forget decodes the checker");
  checkColor(texelCentre(before), kBlack, "a handle issued before forget keeps its texture");
}

void testClearDecodesEveryNameAgain() {
  auto const nameA = std::string("textureregistry_clear_a.tif");
  auto const nameB = std::string("textureregistry_clear_b.tif");
  std::remove(nameA.c_str());
  std::remove(nameB.c_str());

  auto registry = gman::TextureRegistry();
  auto const beforeA = registry.resolve(nameA);
  auto const beforeB = registry.resolve(nameB);

  check(writeCheckerTexture(nameA), nameA + " writes");
  check(writeCheckerTexture(nameB), nameB + " writes");

  registry.clear();
  checkColor(texelCentre(registry.resolve(nameA)), kRed, "the first name decodes the checker after clear");
  checkColor(texelCentre(registry.resolve(nameB)), kRed, "the second name decodes the checker after clear");
  checkColor(texelCentre(beforeA), kBlack, "a handle issued before clear keeps its texture");
  checkColor(texelCentre(beforeB), kBlack, "another handle issued before clear keeps its texture");
}

void testIndependentRegistries() {
  auto const name = std::string("textureregistry_independent.tif");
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
  auto const logPath = std::string("textureregistry_independent_missing.log");
  std::remove(logPath.c_str());
  setLogFile(logPath.c_str());
  setScreenOutput(false);

  auto const missingName = std::string("textureregistry_missing_1a2b3c.tif");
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

// ---- the env routes ----

void testEnvRoutesTexture() {
  auto const name = std::string("texturecache_envtexture.tif");
  std::remove(name.c_str());

  gman::TextureCache cacheA;
  checkColor(cacheA.sample(name, 0.25, 0.25, gman::TEXTURE_CLAMP), kBlack, "cache A's own miss before the file exists");

  check(writeCheckerTexture(name), name + " writes");

  GMANSurfaceEnv envNamed;
  envNamed.textureCache = &cacheA;
  checkColor(envNamed.texture(name, 0.25, 0.25), kBlack, "texture() through a named cache holds that cache's own miss");

  GMANSurfaceEnv envDefault;
  checkColor(envDefault.texture(name, 0.25, 0.25), kRed,
             "texture() through a null cache reaches the process cache's fresh decode");
}

void testEnvRoutesEnvironment() {
  auto const name = std::string("texturecache_envenvironment.tif");
  std::remove(name.c_str());

  gman::TextureCache cacheA;
  checkColor(cacheA.sample(name, 0.25, 0.25, gman::TEXTURE_CLAMP), kBlack, "cache A's own miss before the file exists");

  check(writeCheckerTexture(name), name + " writes");

  // lat = 45 degrees, lon = 90 degrees: environment()'s own (s, t) =
  // (0.25, 0.25), the checker's top-left texel centre.
  auto const r = GMANVector(0.0f, 1.0f, 1.0f);

  GMANSurfaceEnv envNamed;
  envNamed.textureCache = &cacheA;
  checkColor(envNamed.environment(name, r), kBlack, "environment() through a named cache holds that cache's own miss");

  GMANSurfaceEnv envDefault;
  checkColor(envDefault.environment(name, r), kRed,
             "environment() through a null cache reaches the process cache's fresh decode");
}

// ---- gman::shade forwards its cache ----

void testShadeForwardsCache() {
  auto const name = std::string("texturecache_shade.tif");
  std::remove(name.c_str());

  gman::TextureCache cache;
  checkColor(cache.sample(name, 0.25, 0.25, gman::TEXTURE_CLAMP), kBlack,
             "the shading cache's own miss before the file exists");

  check(writeCheckerTexture(name), name + " writes");

  auto appearance = paintedPlasticAppearance(name);
  appearance.lights = {&kAmbient};
  auto const point = texelCentrePoint();
  GMANMatrix4 const cameraToWorld;

  auto const withCache = gman::shade(appearance, point, cameraToWorld, nullptr, nullptr, &cache);
  checkColor(withCache.Ci, kBlack, "Ci follows the cache passed to gman::shade, still holding its own miss");

  auto const withProcessCache = gman::shade(appearance, point, cameraToWorld);
  checkColor(withProcessCache.Ci, kRed, "Ci follows gman::textureCache() when the call passes none, decoding fresh");
}

// ---- one cache per worker ----

void testOneCachePerWorker() {
  auto const name = std::string("texturecache_worker.tif");
  std::remove(name.c_str());
  auto const logPath = std::string("texturecache_worker.log");
  std::remove(logPath.c_str());

  auto const count = 16;
  auto const requestedWorkers = 4;
  auto const numWorkers = gman::parallelWorkers(count, requestedWorkers);
  check(numWorkers == 4, "gman::parallelWorkers(16, 4) reports 4 workers");

  auto caches = std::vector<gman::TextureCache>(static_cast<std::size_t>(numWorkers));

  auto appearance = paintedPlasticAppearance(name);
  appearance.lights = {&kAmbient};
  auto const point = texelCentrePoint();
  GMANMatrix4 const cameraToWorld;

  setLogFile(logPath.c_str());
  setScreenOutput(false);

  auto workerHits = std::vector<int>(static_cast<std::size_t>(numWorkers), 0);
  auto workerOutOfRange = std::atomic<bool>{false};
  gman::parallelFor(
      count,
      [&](RtInt /*index*/, RtInt worker) {
        if (worker < 0 || worker >= numWorkers) {
          workerOutOfRange = true;
          return;
        }
        workerHits[static_cast<std::size_t>(worker)]++;
        gman::shade(appearance, point, cameraToWorld, nullptr, nullptr, &caches[static_cast<std::size_t>(worker)]);
      },
      requestedWorkers);

  check(!workerOutOfRange.load(), "every worker id the body receives lies in [0, numWorkers)");

  auto workersThatRan = 0;
  for (auto hits : workerHits) {
    if (hits > 0) {
      ++workersThatRan;
    }
  }
  check(workersThatRan >= 1, "at least one worker ran a body");
  check(countOccurrences(readFile(logPath), name) == 1,
        "the log holds one warning naming the missing texture, however many workers ran a body");

  check(writeCheckerTexture(name), name + " writes");

  for (auto w = 0; w < numWorkers; ++w) {
    if (workerHits[static_cast<std::size_t>(w)] == 0) {
      continue;
    }
    checkColor(caches[static_cast<std::size_t>(w)].sample(name, 0.25, 0.25, gman::TEXTURE_CLAMP), kBlack,
               "worker " + std::to_string(w) + "'s cache still answers black once the file exists");
  }

  gman::TextureCache freshCache;
  checkColor(freshCache.sample(name, 0.25, 0.25, gman::TEXTURE_CLAMP), kRed,
             "a fresh cache decodes the checker once the file exists");
}

} // namespace

int main() {
  testOneDecodePerName();
  testForgetDecodesAgain();
  testClearDecodesEveryNameAgain();
  testIndependentRegistries();
  testMissingNameWarnsOnceAcrossRegistries();
  testEnvRoutesTexture();
  testEnvRoutesEnvironment();
  testShadeForwardsCache();
  testOneCachePerWorker();

  return checkSummary("gman::TextureRegistry decodes each name once and forgets on request, and gman::TextureCache "
                      "holds as an argument: GMANSurfaceEnv and gman::shade routing and one cache per parallelFor "
                      "worker");
}
