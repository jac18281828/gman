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
 * The mean of light through glass: a closed form inside glass shells, the
 * agreement of multiple importance sampling with light sampling alone through
 * real glass and on a ball with vertex normals inside a glass shell, a lamp
 * behind a half-transparent lamp and the scope of a dome light that only the
 * glass lists.
 */

#include <cstddef>
#include <cstdio>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanlightsourcemgr.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanshading.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "pathtracerarealightscene.h"
#include "pathtracerglassscene.h"
#include "pathtracerlobeshader.h"
#include "ri.h"
#include "samplingstats.h"
#include "taggedmesh.h"

namespace {

using namespace glasstest;

constexpr int kSamples = 256;
constexpr double kTolerance = 0.005;
constexpr gman::Real kReflectance = 0.5f;
constexpr gman::Real kShellTransmit = 0.5f;
constexpr gman::Real kSkyRadiance = 1.0f;
constexpr gman::Real kShellRadius = 20.0f;
constexpr gman::Real kOuterShellRadius = 22.0f;
constexpr gman::Real kShellLampRadius = 4.0f;
constexpr gman::Real kShellLampY = 30.0f;
constexpr gman::Real kShellLampZ = 9.0f;
constexpr gman::Real kGlassIndex = 1.5f;
constexpr gman::Real kBallRadius = 4.0f;
constexpr gman::Real kBallShellRadius = 5.0f;
constexpr double kPairedSigmas = 4.0;

GMANPoint const kShellCentre(0.0f, -4.0f, 9.0f);
GMANPoint const kLampCentre(0.0f, 3.0f, 24.0f);
GMANPoint const kBallCentre(0.0f, 0.0f, 7.0f);

const auto kLamp = GMANLight(GMAN_LIGHT_AREA, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(), GMANVector());
const auto kShellLamp = GMANLight(GMAN_LIGHT_AREA, GMANColor(kAreaLe, kAreaLe, kAreaLe), GMANPoint(), GMANVector());
const auto kSky =
    GMANLight(GMAN_LIGHT_DOME, GMANColor(kSkyRadiance, kSkyRadiance, kSkyRadiance), GMANPoint(), GMANVector());

gman::Appearance underSky(gman::Appearance appearance) {
  appearance.lights = {&kSky};
  return appearance;
}

void addShells(gman::WorldBuilder& builder, int count) {
  for (auto i = 0; i < count; ++i) {
    addSphereAt(builder, dielectricAppearance(1.0f, kShellTransmit), kShellCentre,
                i == 0 ? kShellRadius : kOuterShellRadius);
  }
}

void checkMean(std::vector<double> const& block, double expected, std::string const& what) {
  const auto mean = blockMean(block);
  std::printf("%s: mean %.6f, expected %.6f (%.3f%%)\n", what.c_str(), mean, expected,
              100.0 * (mean - expected) / expected);
  check(std::fabs(mean - expected) <= kTolerance * expected, what);
}

// A matte floor inside closed glass shells of index 1 reads rho t L under one
// and rho t^2 L under two.
void testShellsUnderSky() {
  auto expected = static_cast<double>(kReflectance * kSkyRadiance);
  for (auto shells = 1; shells <= 2; ++shells) {
    expected *= static_cast<double>(kShellTransmit);
    const auto block = renderFloor(
        {underSky(matteAppearance(kReflectance)), [&](gman::WorldBuilder& b) { addShells(b, shells); }, kSamples});
    checkMean(block, expected, std::to_string(shells) + " glass shell(s) under a dome light");
  }
}

void testShellUnderLamp() {
  const auto block =
      renderFloor({matteAppearance(kReflectance),
                   [](gman::WorldBuilder& b) {
                     addSphereAt(b, emitting(kShellLamp), GMANPoint(0.0f, kShellLampY, kShellLampZ), kShellLampRadius);
                     addShells(b, 1);
                   },
                   kSamples});
  auto viewingSys = glassCamera();
  auto expected = std::vector<double>();
  for (auto py = 0; py < kGlassRes; ++py) {
    for (auto px = 0; px < kGlassRes; ++px) {
      if (pixelMeasured(viewingSys, px, py)) {
        const auto open =
            analyticSphereLightExpected(viewingSys, px, py, kAreaLe, kShellLampRadius, 0.0f, kShellLampY, kShellLampZ);
        expected.push_back(channel(open, 0) * static_cast<double>(kShellTransmit));
      }
    }
  }
  checkMean(block, blockMean(expected), "a glass shell under a sphere lamp");
}

// Through glass of index 1.5, multiple importance sampling and light sampling
// alone have one mean: their paired difference is 0 within its error.
void testRealGlass() {
  struct Case {
    std::string name;
    gman::Appearance floor;
    Build light;
  };
  const Build lamp = [](gman::WorldBuilder& b) {
    addDiskLamp(b, emitting(kLamp), kLampCentre, 5.0f);
    addUprightPanes(b, dielectricAppearance(kGlassIndex), 1);
  };
  const Build sky = [](gman::WorldBuilder& b) { addLevelPanes(b, dielectricAppearance(kGlassIndex), 1); };
  const auto cases = std::vector<Case>{
      {"glossy floor, lamp", glossyAppearance(0.85f, 0.15f), lamp},
      {"glossy floor, dome light", underSky(glossyAppearance(0.85f, 0.15f)), sky},
  };
  for (auto const& c : cases) {
    const auto weighed = renderFloor({c.floor, c.light, kSamples, true});
    const auto lightOnly = renderFloor({c.floor, c.light, kSamples, false});
    auto difference = std::vector<double>();
    for (auto i = std::size_t{0}; i < weighed.size(); ++i) {
      difference.push_back(weighed[i] - lightOnly[i]);
    }
    const auto stat = meanStderr(difference);
    const auto mean = blockMean(lightOnly);
    std::printf("%s through real glass: mean %.6f, paired difference %.3e, standard error %.3e\n", c.name.c_str(), mean,
                stat.mean, stat.stderrOfMean);
    check(mean > 0.01 && kPairedSigmas * stat.stderrOfMean < 0.05 * mean,
          c.name + ": the error resolves a twentieth of the mean");
    check(std::fabs(stat.mean) <= kPairedSigmas * stat.stderrOfMean,
          c.name + ": multiple importance sampling keeps the mean through real glass");
  }
}

// An octahedron about centre whose vertex normals are those of the ball
// through its vertices: the coarsest mesh that stands for a ball.
void addBall(gman::WorldBuilder& builder, gman::Appearance const& appearance, GMANPoint const& centre,
             gman::Real radius) {
  auto faces = std::vector<taggedmesh::FaceSpec>();
  for (auto const x : {-1.0f, 1.0f}) {
    for (auto const y : {-1.0f, 1.0f}) {
      for (auto const z : {-1.0f, 1.0f}) {
        auto normals =
            std::vector<GMANVector>{GMANVector(x, 0.0f, 0.0f), GMANVector(0.0f, y, 0.0f), GMANVector(0.0f, 0.0f, z)};
        if (x * y * z < 0.0f) {
          std::swap(normals[1], normals[2]);
        }
        auto corners = std::vector<GMANPoint>();
        for (auto const& n : normals) {
          corners.emplace_back(centre.getX() + radius * n.getX(), centre.getY() + radius * n.getY(),
                               centre.getZ() + radius * n.getZ());
        }
        faces.push_back({std::move(corners), {}, std::move(normals)});
      }
    }
  }
  builder.add(taggedmesh::buildTaggedMesh(faces, appearance));
}

// Whether all four corner rays of pixel (px, py) pass within the inscribed
// sphere of the ball's mesh.
bool onBall(gman::VSPerspective& viewingSys, int px, int py) {
  const auto inscribed = kBallRadius / std::numbers::sqrt3_v<gman::Real>;
  for (auto dy = 0; dy <= 1; ++dy) {
    for (auto dx = 0; dx <= 1; ++dx) {
      const auto ray = viewingSys.cameraRay(static_cast<gman::Real>(px + dx), static_cast<gman::Real>(py + dy));
      const auto toCentre = GMANVector(ray.getOrigin(), kBallCentre);
      const auto direction = gman::normalized(ray.getDirection()).value_or(GMANVector());
      const auto nearest = toCentre - direction * toCentre.dot(direction);
      if (!(gman::magnitude(nearest) < inscribed)) {
        return false;
      }
    }
  }
  return true;
}

// On a mesh with vertex normals a draw that leaves along or below its facet
// starts its shadow ray off the surface, and the walk traces that ray itself.
// Inside an index-matched shell under a dome light, multiple importance
// sampling and light sampling alone have one mean.
void testSmoothBallInShell() {
  const auto populate = [](gman::WorldBuilder& b) {
    addBall(b, underSky(matteAppearance(kReflectance)), kBallCentre, kBallRadius);
    addSphereAt(b, dielectricAppearance(1.0f), kBallCentre, kBallShellRadius);
  };
  const auto weighed = renderPixels(populate, 4 * kSamples, true, onBall);
  const auto lightOnly = renderPixels(populate, 4 * kSamples, false, onBall);
  check(blockMean(lightOnly) > 0.1, "the ball in a glass shell is lit");
  checkMean(weighed, blockMean(lightOnly), "a ball with vertex normals in a glass shell under a dome light");
}

// A lamp behind a half-transparent lamp, with and without an index-matched
// pane before both.
void testLampBehindHalfTransparentLamp() {
  const auto render = [](int panes) {
    return renderFloor({glossyAppearance(0.85f, 0.15f),
                        [&](gman::WorldBuilder& b) {
                          addDiskLamp(b, emitting(kLamp, 0.5f), GMANPoint(0.0f, 3.0f, 22.0f), 6.0f);
                          addDiskLamp(b, emitting(kLamp), kLampCentre, 5.0f);
                          addUprightPanes(b, dielectricAppearance(1.0f), panes);
                        },
                        4 * kSamples});
  };
  checkMean(render(1), blockMean(render(0)), "a pane before a half-transparent lamp and a lamp behind it");
}

// A dome light that only the pane's light list includes reaches the floor by
// no path: the floor stays black.
void testDomeOutOfScope() {
  const auto render = [](bool floorListsSky) {
    auto floor = matteAppearance(kReflectance);
    if (floorListsSky) {
      floor = underSky(floor);
    }
    return renderFloor(
        {floor, [](gman::WorldBuilder& b) { addLevelPanes(b, underSky(dielectricAppearance(1.0f)), 1); }, 16});
  };
  const auto listed = blockMean(render(true));
  const auto unlisted = blockMean(render(false));
  std::printf("dome light in scope %.6f, out of scope %.6f\n", listed, unlisted);
  check(listed > 0.1, "the floor that lists the dome light is lit");
  check(unlisted == 0.0, "the floor stays black under a dome light that only the pane lists");
}

} // namespace

int main() {
  testShellsUnderSky();
  testShellUnderLamp();
  testRealGlass();
  testSmoothBallInShell();
  testLampBehindHalfTransparentLamp();
  testDomeOutOfScope();

  return checkSummary("light through glass keeps its mean");
}
