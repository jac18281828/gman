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
 * An index-matched pane is invisible: with one or two of them between a matte
 * or a sharp glossy floor and a disk, sphere, polygon or dome light, the block
 * of floor pixels keeps the mean and the noise it has without them.
 */

#include <cstdio>
#include <string>
#include <vector>

#include "check.h"
#include "gmanlightsourcemgr.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanshading.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "pathtracerglassscene.h"
#include "pathtracerlobeshader.h"
#include "ri.h"

namespace {

using namespace glasstest;

constexpr int kSamples = 64;
constexpr int kReferenceSamples = 1024;
constexpr double kMeanTolerance = 0.005;
constexpr double kNoiseRatio = 1.2;
constexpr gman::Real kGlossAlpha = 0.04f;
constexpr gman::Real kLampRadiance = 4.0f;
constexpr gman::Real kLampRadius = 5.0f;

// In the mirror direction of the camera's rays off the middle of the floor.
GMANPoint const kLampCentre(0.0f, 3.0f, 24.0f);

const auto kLamp =
    GMANLight(GMAN_LIGHT_AREA, GMANColor(kLampRadiance, kLampRadiance, kLampRadiance), GMANPoint(), GMANVector());
const auto kSky = GMANLight(GMAN_LIGHT_DOME, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(), GMANVector());

struct Light {
  std::string name;
  Build lamp;
  bool isDome;
};

struct Receiver {
  std::string name;
  gman::Appearance appearance;
};

void compare(Receiver const& receiver, Light const& light) {
  auto floor = receiver.appearance;
  if (light.isDome) {
    floor.lights = {&kSky};
  }
  const auto withPanes = [&](int panes, int samples) {
    return renderFloor({floor,
                        [&](gman::WorldBuilder& builder) {
                          light.lamp(builder);
                          if (light.isDome) {
                            addLevelPanes(builder, dielectricAppearance(1.0f), panes);
                          } else {
                            addUprightPanes(builder, dielectricAppearance(1.0f), panes);
                          }
                        },
                        samples});
  };
  const auto reference = withPanes(0, kReferenceSamples);
  const auto open = withPanes(0, kSamples);
  const auto openMean = blockMean(open);
  const auto openError = rmsError(open, reference);
  const auto label = receiver.name + " floor, " + light.name;
  check(openMean > 0.01, label + ": the floor is lit");

  for (auto panes = 1; panes <= 2; ++panes) {
    const auto behind = withPanes(panes, kSamples);
    const auto mean = blockMean(behind);
    const auto error = rmsError(behind, reference);
    std::printf("%s, %d pane(s): mean %.5f against %.5f, rms error %.5f against %.5f\n", label.c_str(), panes, mean,
                openMean, error, openError);
    const auto name = label + ", " + std::to_string(panes) + " pane(s)";
    check(std::fabs(mean - openMean) <= kMeanTolerance * openMean, name + ": the mean is the open floor's");
    check(error <= kNoiseRatio * openError, name + ": the noise is the open floor's");
  }
}

} // namespace

int main() {
  const auto receivers =
      std::vector<Receiver>{{"matte", matteAppearance(0.5f)}, {"glossy", glossyAppearance(0.85f, kGlossAlpha)}};
  const auto lights = std::vector<Light>{
      {"disk lamp", [](gman::WorldBuilder& b) { addDiskLamp(b, emitting(kLamp), kLampCentre, kLampRadius); }, false},
      {"sphere lamp", [](gman::WorldBuilder& b) { addSphereAt(b, emitting(kLamp), kLampCentre, kLampRadius); }, false},
      {"polygon lamp", [](gman::WorldBuilder& b) { addPolygonLamp(b, emitting(kLamp), kLampCentre, kLampRadius); },
       false},
      {"dome light", [](gman::WorldBuilder&) {}, true},
  };
  for (auto const& receiver : receivers) {
    for (auto const& light : lights) {
      compare(receiver, light);
    }
  }

  return checkSummary("an index-matched pane changes neither the mean nor the noise of the floor behind it");
}
