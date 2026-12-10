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
 * A dome light (LightSource "domelight") is a uniform radiance over the sphere
 * at infinity, applied through GMANSurfaceEnv::diffuse() alone. With no
 * argument the test runs in process. The sample() of the light returns its
 * radiance and a zero direction. diffuse() adds that radiance once, whichever
 * way the normal faces, with an occluder that blocks every ray and with one
 * that blocks none. ambient() and specular() return black. Two dome lights sum.
 * gman::emitters returns both the dome light and the pointlight of a world lit
 * by them. A matte sphere (Ka 0, Kd 1, Cs 0.5) under a dome light of radiance
 * 0.8 has pixel value Kd * Cs * L = 0.4 on every pixel that the ray tracer
 * covers entirely. Given the gman binary and the tests/rib directory, the test
 * renders tests/rib/domelight.rib with the z-buffer and checks that every fully
 * covered pixel is 0.4, within a tolerance of 3 in the 8-bit scale.
 */

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <format>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "exposurescene.h"
#include "gmancolor.h"
#include "gmanemitter.h"
#include "gmanlightsourcemgr.h"
#include "gmanocclude.h"
#include "gmanpoint.h"
#include "gmanraysphere.h"
#include "gmanshaderenvironment.h"
#include "gmanshading.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "goldenimage.h"
#include "ri.h"
#include "rungman.h"

namespace {

constexpr RtFloat kDomeRadiance = 0.8f;
constexpr RtFloat kDomeReflectance = 0.5f;
constexpr double kDomeExpected = 0.4;
constexpr int kTolerance = 3;
constexpr double kFullScale = 255.0;
constexpr RtFloat kRoughness = 0.1f;

class BlockingOccluder : public gman::Occluder {
public:
  GMANColor transmission(GMANLight const& /*light*/, GMANPoint const& /*P*/, GMANVector const& /*towardLight*/,
                         GMANVector const& /*Ng*/, RtFloat /*distance*/, RtFloat /*surfaceMagnitude*/) const override {
    return GMANColor(0.0f, 0.0f, 0.0f);
  }
};

GMANLight domeLight(GMANColor const& radiance) {
  return GMANLight(GMAN_LIGHT_DOME, radiance, GMANPoint(), GMANVector());
}

bool colorNear(GMANColor const& a, GMANColor const& b) {
  return std::fabs(a.getRed() - b.getRed()) <= kFloatTolerance &&
         std::fabs(a.getGreen() - b.getGreen()) <= kFloatTolerance &&
         std::fabs(a.getBlue() - b.getBlue()) <= kFloatTolerance;
}

bool isBlack(GMANColor const& c) { return colorNear(c, GMANColor(0.0f, 0.0f, 0.0f)); }

GMANSurfaceEnv envLitBy(std::vector<GMANLight const*> const& lights, GMANVector const& n) {
  auto env = GMANSurfaceEnv();
  env.P = GMANPoint(0.0f, 0.0f, 0.0f);
  env.N = GMANNormal(n.getX(), n.getY(), n.getZ());
  env.Ng = env.N;
  env.lights = lights;
  return env;
}

void checkSample() {
  const auto radiance = GMANColor(0.8f, 0.5f, 0.2f);
  const auto dome = domeLight(radiance);
  auto l = GMANVector(1.0f, 1.0f, 1.0f);
  auto cl = GMANColor();
  dome.sample(GMANPoint(1.0f, 2.0f, 3.0f), l, cl);
  check(colorNear(cl, radiance), "sample(): lightCl of a dome light is its radiance");
  check(l.getX() == 0.0f && l.getY() == 0.0f && l.getZ() == 0.0f, "sample(): the direction of a dome light is zero");
}

void checkDiffuse() {
  const auto radiance = GMANColor(0.8f, 0.5f, 0.2f);
  const auto dome = domeLight(radiance);
  const auto blocker = BlockingOccluder();
  const auto directions = std::vector<std::pair<std::string, GMANVector>>{
      {"+z", GMANVector(0.0f, 0.0f, 1.0f)},
      {"-z", GMANVector(0.0f, 0.0f, -1.0f)},
      {"oblique", GMANVector(1.0f, 2.0f, -3.0f)},
  };
  for (auto const& [name, n] : directions) {
    auto env = envLitBy({&dome}, n);
    check(colorNear(env.diffuse(n), radiance),
          std::format("diffuse(): facing {}, the result is the radiance of a dome light", name));
    env.occluder = &blocker;
    check(
        colorNear(env.diffuse(n), radiance),
        std::format(
            "diffuse(): facing {} under an occluder that blocks every ray, the result is the radiance of a dome light",
            name));
  }
}

void checkAmbientAndSpecular() {
  const auto radiance = GMANColor(0.8f, 0.5f, 0.2f);
  const auto dome = domeLight(radiance);
  const auto n = GMANVector(0.0f, 0.0f, -1.0f);
  const auto view = GMANVector(0.0f, 0.6f, -0.8f);
  auto env = envLitBy({&dome}, n);
  check(isBlack(env.ambient()), "ambient(): the result under a dome light is black");
  check(isBlack(env.specular(n, view, kRoughness)), "specular(): the result under a dome light is black");
}

void checkTwoDomesSum() {
  const auto first = domeLight(GMANColor(0.8f, 0.5f, 0.2f));
  const auto second = domeLight(GMANColor(0.1f, 0.2f, 0.3f));
  const auto n = GMANVector(0.0f, 0.0f, -1.0f);
  const auto env = envLitBy({&first, &second}, n);
  check(colorNear(env.diffuse(n), GMANColor(0.9f, 0.7f, 0.5f)),
        "diffuse(): the result under two dome lights is the sum of their radiances");
}

void checkEmitters() {
  const auto dome = domeLight(GMANColor(0.8f, 0.8f, 0.8f));
  const auto point =
      GMANLight(GMAN_LIGHT_POINT, GMANColor(5.0f, 5.0f, 5.0f), GMANPoint(0.0f, 0.0f, -5.0f), GMANVector());
  auto sphere = gman::make<GMANRaySphere>(1.0f, -1.0f, 1.0f, 360.0f, GMANParameterList());
  auto appearance = gman::Appearance();
  appearance.lights = {&dome, &point};
  sphere->setAppearance(appearance);
  auto builder = gman::WorldBuilder();
  builder.add(std::move(sphere));
  const auto world = std::move(builder).freeze();

  auto ambientLights = std::vector<GMANLight const*>();
  auto const list = gman::emitters(world, &ambientLights);
  check(ambientLights.empty(), "emitters: a dome light is not an ambient light");
  check(list.size() == 2,
        "emitters: gman::emitters returns two emitters for a world lit by a dome light and a pointlight");
  if (list.size() != 2) {
    return;
  }
  check(list[0].light == &dome && list[0].shape == nullptr && list[0].power == 0.0f,
        "emitters: the dome light is the shapeless emitter {light, nullptr, 0}");
  check(list[1].light == &point && list[1].shape == nullptr, "emitters: the pointlight is a shapeless emitter");
}

void checkRayTracerSphere() {
  const auto dome = domeLight(GMANColor(kDomeRadiance, kDomeRadiance, kDomeRadiance));
  auto sphere = sphereOnAxis(kAmbientSphereRadius, kAmbientSphereDepth);
  sphere->setAppearance(matteAppearance(0.0f, 1.0f, kDomeReflectance, {&dome}));
  auto builder = gman::WorldBuilder();
  builder.add(std::move(sphere));
  const auto world = std::move(builder).freeze();

  const auto options = exposureOptions(kAmbientResolution, 1, 1);
  auto frameBuffer = GMANFrameBuffer(kAmbientResolution, kAmbientResolution, options.getBackground());
  renderRayTracer(world, options, frameBuffer);

  auto values = std::vector<double>();
  for (auto y = 0; y < kAmbientResolution; ++y) {
    for (auto x = 0; x < kAmbientResolution; ++x) {
      if (!fullyCovered(frameBuffer, x, y)) {
        continue;
      }
      for (auto c = 0; c < 3; ++c) {
        values.push_back(channel(frameBuffer.getPixel(x, y), c));
      }
    }
  }
  check(values.size() >= 3 * kMinCoveredPixels,
        std::format("ray tracer: at least {} pixels are fully covered", kMinCoveredPixels));
  if (values.empty()) {
    return;
  }
  const auto error = largestRelativeError(values, kDomeExpected);
  std::printf("ray tracer: expected %.6f; worst pixel error %.3g over %zu channel readings\n", kDomeExpected, error,
              values.size());
  check(error <= kFloatTolerance, "ray tracer: every fully covered pixel is Kd * Cs * L");
}

int runInProcess() {
  checkSample();
  checkDiffuse();
  checkAmbientAndSpecular();
  checkTwoDomesSum();
  checkEmitters();
  checkRayTracerSphere();
  return checkSummary("under a dome light a surface is lit through diffuse() alone, unshadowed, in both renderers");
}

int runZBuffer(std::string const& gman, std::string const& ribDir) {
  const auto output = std::string("domelight.tif");
  std::remove(output.c_str());
  const auto run = runGman(gman, {"-r", "gmanzbuffer", ribDir + "/domelight.rib"});
  check(run.exitStatus == 0, "z-buffer: domelight.rib renders");
  check(run.output.find("Unknown light shader") == std::string::npos, "z-buffer: domelight is a known light shader");

  const auto image = readGmanTIFF(output);
  check(image.ok, "z-buffer: the TIFF can be read back");
  if (!image.ok) {
    return checkSummary("every fully covered z-buffer pixel is Kd * Cs * L under a dome light");
  }

  auto covered = std::size_t{0};
  auto misses = std::size_t{0};
  for (auto y = std::uint32_t{0}; y < image.height; ++y) {
    for (auto x = std::uint32_t{0}; x < image.width; ++x) {
      const auto pixel = image.at(x, y);
      if (TIFFGetA(pixel) != 255) {
        continue;
      }
      ++covered;
      const auto expected = kFullScale * kDomeExpected;
      const auto off = std::fabs(TIFFGetR(pixel) - expected) > kTolerance ||
                       std::fabs(TIFFGetG(pixel) - expected) > kTolerance ||
                       std::fabs(TIFFGetB(pixel) - expected) > kTolerance;
      if (off) {
        ++misses;
      }
    }
  }
  check(covered >= kMinCoveredPixels,
        std::format("z-buffer: {} pixels are fully covered, at least {}", covered, kMinCoveredPixels));
  check(misses == 0,
        std::format("z-buffer: every fully covered pixel is Kd * Cs * L, but {} of {} differ", misses, covered));
  return checkSummary("every fully covered z-buffer pixel is Kd * Cs * L under a dome light");
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc == 1) {
    return runInProcess();
  }
  if (argc != 3) {
    std::fprintf(stderr, "usage: %s [<gman-binary> <tests/rib-dir>]\n", argv[0]);
    return 2;
  }
  return runZBuffer(argv[1], argv[2]);
}
