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
 * The test evaluates escapeWeight for every eligibility, path state and
 * multiple importance sampling setting. It checks that escapeWeight and the
 * weight of next-event estimation sum to 1, and that a dome light beside a
 * distant light has the expected probability in the light choice under a scope
 * that includes it and under one that excludes it. No frame is rendered. The
 * functions under test are declared in
 * renderers/pathtracer/gmanpathtracerweights.h and defined in
 * gmanpathtracerenderer.cpp.
 */

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmancolor.h"
#include "gmanemitter.h"
#include "gmanlightsourcemgr.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpathtracerweights.h"
#include "gmanpoint.h"
#include "gmanraysphere.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "ri.h"

namespace {

using gman::EmitterHitEligibility;

constexpr RtFloat kWeightTolerance = 1e-6f;
constexpr RtFloat kPBsdf = 2.0f;
constexpr RtFloat kPLight = 3.0f;
constexpr RtFloat kPowerHeuristic = 4.0f / 13.0f;
constexpr RtFloat kRadiance = 0.6f;

struct EscapeCase {
  EmitterHitEligibility eligibility;
  bool hasScattered;
  bool misEnabled;
  RtFloat expected;
  char const* label;
};

void testEscapeWeightTable() {
  const auto cases = std::array<EscapeCase, 12>{{
      {EmitterHitEligibility::eligible, false, true, 0.0f, "eligible, before any scattering, MIS on"},
      {EmitterHitEligibility::eligible, false, false, 0.0f, "eligible, before any scattering, MIS off"},
      {EmitterHitEligibility::weighted, false, true, 0.0f, "weighted, before any scattering, MIS on"},
      {EmitterHitEligibility::weighted, false, false, 0.0f, "weighted, before any scattering, MIS off"},
      {EmitterHitEligibility::suppressed, false, true, 0.0f, "suppressed, before any scattering, MIS on"},
      {EmitterHitEligibility::suppressed, false, false, 0.0f, "suppressed, before any scattering, MIS off"},
      {EmitterHitEligibility::eligible, true, true, 1.0f, "eligible, scattered, MIS on"},
      {EmitterHitEligibility::eligible, true, false, 1.0f, "eligible, scattered, MIS off"},
      {EmitterHitEligibility::weighted, true, true, kPowerHeuristic, "weighted, scattered, MIS on"},
      {EmitterHitEligibility::weighted, true, false, 0.0f, "weighted, scattered, MIS off"},
      {EmitterHitEligibility::suppressed, true, true, 0.0f, "suppressed, scattered, MIS on"},
      {EmitterHitEligibility::suppressed, true, false, 0.0f, "suppressed, scattered, MIS off"},
  }};
  for (auto const& row : cases) {
    const auto weight = gman::escapeWeight(row.eligibility, row.hasScattered, row.misEnabled, kPBsdf, kPLight);
    std::printf("escapeWeight %s: %.8f, expected %.8f\n", row.label, static_cast<double>(weight),
                static_cast<double>(row.expected));
    check(std::fabs(weight - row.expected) <= kWeightTolerance, std::string("escapeWeight: ") + row.label);
  }
}

void testEscapeWeightIgnoresDensitiesWhereFixed() {
  auto eligibleIsOne = true;
  auto deadIsZero = true;
  for (auto const& densities : {std::pair{0.5f, 8.0f}, std::pair{7.0f, 0.25f}, std::pair{0.0f, 3.0f}}) {
    for (auto const misEnabled : {false, true}) {
      eligibleIsOne = eligibleIsOne && gman::escapeWeight(EmitterHitEligibility::eligible, true, misEnabled,
                                                          densities.first, densities.second) == 1.0f;
      deadIsZero = deadIsZero &&
                   gman::escapeWeight(EmitterHitEligibility::suppressed, true, misEnabled, densities.first,
                                      densities.second) == 0.0f &&
                   gman::escapeWeight(EmitterHitEligibility::eligible, false, misEnabled, densities.first,
                                      densities.second) == 0.0f;
    }
  }
  check(eligibleIsOne, "escapeWeight: an eligible escape has weight 1 whatever the densities");
  check(deadIsZero,
        "escapeWeight: a suppressed chain and a path that has not scattered have weight 0 whatever the densities");
}

void testWeightsSumToOne() {
  const auto densities = std::array<std::pair<RtFloat, RtFloat>, 5>{
      {{3.0f, 2.0f}, {0.08f, 0.32f}, {0.08f, 0.0001f}, {1.5f, 0.3f}, {0.02f, 0.29f}}};
  auto worst = 0.0;
  for (auto const& [pLight, pBsdf] : densities) {
    const auto nextEvent = gman::nextEventWeight(false, true, pLight, pBsdf);
    const auto escape = gman::escapeWeight(EmitterHitEligibility::weighted, true, true, pBsdf, pLight);
    worst = std::fmax(worst, std::fabs(static_cast<double>(nextEvent) + static_cast<double>(escape) - 1.0));
  }
  std::printf("next-event weight plus escape weight: worst distance from 1 over %zu density pairs %.3g\n",
              densities.size(), worst);
  check(worst <= static_cast<double>(kWeightTolerance),
        "nextEventWeight + escapeWeight: the weights of a weighted escape and a next-event draw sum to 1");
}

struct DomeAndDistant {
  GMANWorld world;
  GMANLight dome{GMAN_LIGHT_DOME, GMANColor(kRadiance, kRadiance, kRadiance), GMANPoint(), GMANVector()};
  GMANLight distant{GMAN_LIGHT_DISTANT, GMANColor(kRadiance, kRadiance, kRadiance), GMANPoint(),
                    GMANVector(0.0f, -1.0f, 0.0f)};
  GMANRaySphere* host = nullptr;
};

void buildDomeAndDistant(DomeAndDistant& scene) {
  auto hostOwner = gman::make<GMANRaySphere>(1.0f, -1.0f, 1.0f, 360.0f, GMANParameterList());
  scene.host = hostOwner.get();
  auto appearance = gman::Appearance();
  appearance.lights = {&scene.dome, &scene.distant};
  scene.host->setAppearance(appearance);
  auto builder = gman::WorldBuilder();
  builder.add(std::move(hostOwner));
  scene.world = std::move(builder).freeze();
}

void testLightChoiceWithADome() {
  auto scene = DomeAndDistant();
  buildDomeAndDistant(scene);
  const auto emitters = gman::emitters(scene.world);
  if (emitters.size() != 2) {
    check(false, "lightChoiceProbability: gman::emitters returns a dome light and a distant light");
    return;
  }
  auto domeIndex = std::size_t{0};
  auto distantIndex = std::size_t{1};
  if (emitters[0].light != &scene.dome) {
    domeIndex = 1;
    distantIndex = 0;
  }

  const auto p = GMANPoint(0.0f, 0.0f, 5.0f);
  const auto bothOn = gman::emitterScope(emitters, {&scene.dome, &scene.distant});
  const auto domeOff = gman::emitterScope(emitters, {&scene.distant});
  auto lightWeight = std::vector<RtFloat>(emitters.size());

  const auto domeShare = gman::lightChoiceProbability(emitters, bothOn, p, scene.host, domeIndex, lightWeight);
  const auto distantShare = gman::lightChoiceProbability(emitters, bothOn, p, scene.host, distantIndex, lightWeight);
  std::printf(
      "lightChoiceProbability under a scope that includes both: dome light %.8f, distant %.8f, expected 0.5 each\n",
      static_cast<double>(domeShare), static_cast<double>(distantShare));
  check(std::fabs(domeShare - 0.5f) <= kWeightTolerance,
        "lightChoiceProbability: a dome light beside a distant light of equal radiance has probability 0.5");
  check(std::fabs(distantShare - 0.5f) <= kWeightTolerance,
        "lightChoiceProbability: the distant light has probability 0.5");

  const auto domeShareOff = gman::lightChoiceProbability(emitters, domeOff, p, scene.host, domeIndex, lightWeight);
  const auto distantShareOff =
      gman::lightChoiceProbability(emitters, domeOff, p, scene.host, distantIndex, lightWeight);
  std::printf("lightChoiceProbability under a scope that excludes the dome light: dome light %.8f, distant %.8f\n",
              static_cast<double>(domeShareOff), static_cast<double>(distantShareOff));
  check(domeShareOff == 0.0f, "lightChoiceProbability: a dome light that the scope excludes has probability 0");
  check(distantShareOff == 1.0f, "lightChoiceProbability: the distant light alone has probability 1");
}

} // namespace

int main() {
  testEscapeWeightTable();
  testEscapeWeightIgnoresDensitiesWhereFixed();
  testWeightsSumToOne();
  testLightChoiceWithADome();

  return checkSummary(
      "escapeWeight and the weight of next-event estimation sum to 1, and the light choice is restricted "
      "to the emitters that the scope includes");
}
