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
 * The path tracer's own multiple-importance-sampling weight computation,
 * called directly against hand-computed values, without rendering a
 * frame: next-event estimation's weight, an emitter hit's weight, the
 * light-choice probability the two share, the scope that decides which
 * emitters a surface's own light list leaves on and the off switch. The
 * functions under test are declared in
 * renderers/pathtracer/gmanpathtracerweights.h and defined in
 * gmanpathtracerenderer.cpp.
 */

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <numbers>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanemitter.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpathtracerweights.h"
#include "gmanpoint.h"
#include "gmanrayprimitive.h"
#include "gmanraysphere.h"
#include "gmantransform.h"
#include "gmanworld.h"
#include "maketransform.h"
#include "ri.h"

namespace {

// No exemption at vertex 0: neither function takes a vertex index at all,
// so there is nowhere for a hidden "return 1 at vertex 0" to hide.
void testNoExemptionAtFirstVertex() {
  const auto nextEvent = gman::nextEventWeight(false, true, 3.0f, 2.0f);
  check(std::fabs(nextEvent - 9.0f / 13.0f) <= 1e-6f,
        "nextEventWeight: an area light's weight at pLight=3, pBsdf=2 is 9/13, not fixed at 1");

  const auto emitterHit = gman::emitterHitWeight(false, true, 2.0f, 3.0f);
  check(std::fabs(emitterHit - 4.0f / 13.0f) <= 1e-6f,
        "emitterHitWeight: a non-delta departure's weight at pBsdf=2, pLight=3 is 4/13, not fixed at 1");
}

// The two true exemptions, independent of every pdf argument.
void testTrueExemptions() {
  check(gman::nextEventWeight(true, true, 3.0f, 2.0f) == 1.0f,
        "nextEventWeight: a delta light keeps weight 1 whatever pLight and pBsdf are");

  // rayEligibleForEmitterHit true is the renderer's own one boolean for
  // both true exemptions: no BSDF draw produced the ray at all (the
  // camera's own ray) and the most recent one was a delta lobe. Neither
  // case has a live next-event term to double, so both keep weight 1.
  check(gman::emitterHitWeight(true, true, 2.0f, 3.0f) == 1.0f,
        "emitterHitWeight: rayEligible true keeps weight 1 -- covers both the camera ray's own direct hit and a "
        "delta-lobe departure, whatever pBsdf and pLight are");
}

// Builds the two-light world both light-choice checks below share: a
// point light at distance 1 from p and a rigidly placed area emitter at
// distance pi from p, enumerated through gman::emitters as the renderer
// itself would. pointLight and areaLight must outlive the returned
// emitters; host and areaSphere receive the two hosting primitives.
std::vector<gman::Emitter> buildTwoLightEmitters(GMANWorld& world, GMANLight const& pointLight,
                                                 GMANLight const& areaLight, GMANRaySphere*& host,
                                                 GMANRaySphere*& areaSphere) {
  auto hostOwner = gman::make<GMANRaySphere>(1.0f, -1.0f, 1.0f, 360.0f, GMANParameterList());
  host = hostOwner.get();
  auto builder = gman::WorldBuilder();
  auto hostAppearance = gman::Appearance();
  hostAppearance.lights = {&pointLight};
  host->setAppearance(hostAppearance);
  builder.add(std::move(hostOwner));

  auto place = GMANMatrix4();
  place = place * gman::trans<RtFloat>(0.0f, 0.0f, -std::numbers::pi_v<RtFloat>);
  const auto transform = makeTransform(place);
  auto areaSphereOwner = gman::make<GMANRaySphere>(1.0f, -1.0f, 1.0f, 360.0f, GMANParameterList(), transform);
  areaSphere = areaSphereOwner.get();
  auto areaAppearance = gman::Appearance();
  areaAppearance.areaLight = &areaLight;
  areaSphere->setAppearance(areaAppearance);
  builder.add(std::move(areaSphereOwner));

  world = std::move(builder).freeze();
  return gman::emitters(world);
}

void findDeltaAndAreaIndex(std::vector<gman::Emitter> const& emitters, std::size_t& deltaIndex,
                           std::size_t& areaIndex) {
  for (std::size_t j = 0; j < emitters.size(); ++j) {
    if (emitters[j].shape == nullptr) {
      deltaIndex = j;
    } else {
      areaIndex = j;
    }
  }
}

// The light-choice probability, a hand-built world of one delta light and
// one area emitter. host, an unrelated primitive, stands for the shading
// point's own primitive: neither emitter sits on it, so nothing here is
// excluded.
void testLightChoiceProbabilityTwoLights() {
  const auto p = GMANPoint(0.0f, 0.0f, 0.0f);
  auto world = GMANWorld();
  const auto pointLight =
      GMANLight(GMAN_LIGHT_POINT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(0.0f, 0.0f, -1.0f), GMANVector());
  const auto areaLight = GMANLight(GMAN_LIGHT_AREA, GMANColor(2.0f, 2.0f, 2.0f), GMANPoint(), GMANVector());
  GMANRaySphere* host = nullptr;
  GMANRaySphere* areaSphere = nullptr;
  const auto emitters = buildTwoLightEmitters(world, pointLight, areaLight, host, areaSphere);
  check(emitters.size() == 2, "lightChoiceProbability: the hand-built world enumerates exactly two emitters");

  auto deltaIndex = std::size_t{0};
  auto areaIndex = std::size_t{0};
  findDeltaAndAreaIndex(emitters, deltaIndex, areaIndex);

  auto lightWeight = std::vector<RtFloat>(emitters.size());
  const auto scope = gman::emitterScope(emitters, host->getAppearance().lights);
  const auto areaProbability = gman::lightChoiceProbability(emitters, scope, p, host, areaIndex, lightWeight);
  const auto deltaProbability = gman::lightChoiceProbability(emitters, scope, p, host, deltaIndex, lightWeight);
  std::printf("lightChoiceProbability: area %.10f, delta %.10f\n", (double)areaProbability, (double)deltaProbability);
  check(std::fabs(areaProbability - 0.3889845296) <= 1e-6f,
        "lightChoiceProbability: the area emitter's own probability matches the hand computation within 1e-6");
  check(std::fabs(deltaProbability - 0.6110154704) <= 1e-6f,
        "lightChoiceProbability: the delta light's own probability matches the hand computation within 1e-6");
  check(std::fabs((double)(areaProbability + deltaProbability) - 1.0) <= 1e-6,
        "lightChoiceProbability: the two probabilities sum to 1");

  // Calling it again for the area emitter, once as if from next-event
  // estimation's own draw and once as if from an emitter-hit's arrival,
  // returns the identical value: one function, one probability.
  const auto areaProbabilityAgain = gman::lightChoiceProbability(emitters, scope, p, host, areaIndex, lightWeight);
  check(areaProbability == areaProbabilityAgain,
        "lightChoiceProbability: calling it twice for the area emitter at the same p returns the identical value");
}

// The scope a light list leaves: a delta emitter is on exactly when its
// light is in the list, an area emitter whatever the list holds.
void testEmitterScopeFollowsTheLightList() {
  auto world = GMANWorld();
  const auto pointLight =
      GMANLight(GMAN_LIGHT_POINT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(0.0f, 0.0f, -1.0f), GMANVector());
  const auto otherLight =
      GMANLight(GMAN_LIGHT_POINT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(0.0f, 4.0f, 0.0f), GMANVector());
  const auto areaLight = GMANLight(GMAN_LIGHT_AREA, GMANColor(2.0f, 2.0f, 2.0f), GMANPoint(), GMANVector());
  GMANRaySphere* host = nullptr;
  GMANRaySphere* areaSphere = nullptr;
  const auto emitters = buildTwoLightEmitters(world, pointLight, areaLight, host, areaSphere);

  auto deltaIndex = std::size_t{0};
  auto areaIndex = std::size_t{0};
  findDeltaAndAreaIndex(emitters, deltaIndex, areaIndex);

  const auto withLight = gman::emitterScope(emitters, {&pointLight});
  check(withLight.size() == emitters.size(), "emitterScope: one flag per emitter");
  check(withLight[deltaIndex], "emitterScope: a delta emitter whose light is in the list is on");
  check(withLight[areaIndex], "emitterScope: an area emitter is on under a list that holds the delta light");

  const auto withOtherLight = gman::emitterScope(emitters, {&otherLight});
  check(!withOtherLight[deltaIndex], "emitterScope: a delta emitter whose light is not in the list is off");
  check(withOtherLight[areaIndex], "emitterScope: an area emitter is on under a list that holds another light");

  const auto withNoLight = gman::emitterScope(emitters, {});
  check(!withNoLight[deltaIndex], "emitterScope: a delta emitter is off under an empty list");
  check(withNoLight[areaIndex], "emitterScope: an area emitter is on under an empty list");
}

// Under a scope that leaves the delta light off, the light choice never
// leaves the area emitter: at p it holds the whole of the probability, the
// delta light none, though the delta light is the nearer and would take
// most of it under a scope that left both on.
void testScopeThatLeavesTheDeltaLightOff() {
  const auto p = GMANPoint(0.0f, 0.0f, 0.0f);
  auto world = GMANWorld();
  const auto pointLight =
      GMANLight(GMAN_LIGHT_POINT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(0.0f, 0.0f, -1.0f), GMANVector());
  const auto areaLight = GMANLight(GMAN_LIGHT_AREA, GMANColor(2.0f, 2.0f, 2.0f), GMANPoint(), GMANVector());
  GMANRaySphere* host = nullptr;
  GMANRaySphere* areaSphere = nullptr;
  const auto emitters = buildTwoLightEmitters(world, pointLight, areaLight, host, areaSphere);

  auto deltaIndex = std::size_t{0};
  auto areaIndex = std::size_t{0};
  findDeltaAndAreaIndex(emitters, deltaIndex, areaIndex);

  auto lightWeight = std::vector<RtFloat>(emitters.size());
  const auto allOn = gman::emitterScope(emitters, {&pointLight});
  const auto deltaOff = gman::emitterScope(emitters, {});
  const auto deltaShareAllOn = gman::lightChoiceProbability(emitters, allOn, p, host, deltaIndex, lightWeight);
  check(deltaShareAllOn > 0.5f, "lightChoiceProbability: with both on the nearer delta light takes most of the choice");

  const auto areaProbability = gman::lightChoiceProbability(emitters, deltaOff, p, host, areaIndex, lightWeight);
  const auto deltaProbability = gman::lightChoiceProbability(emitters, deltaOff, p, host, deltaIndex, lightWeight);
  std::printf("lightChoiceProbability under a scope that leaves the delta light off: area %.10f, delta %.10f\n",
              (double)areaProbability, (double)deltaProbability);
  check(areaProbability == 1.0f, "lightChoiceProbability: the area emitter alone holds probability exactly 1");
  check(deltaProbability == 0.0f, "lightChoiceProbability: a delta light the scope leaves off holds probability 0");
}

// Self-exclusion: at a point on the area emitter's own surface (its pole
// nearest the world origin), excluding that emitter's own primitive gives
// it probability exactly 0, and the sole remaining light renormalizes to
// probability 1.
void testSelfExclusionZeroesOwnSurface() {
  auto world = GMANWorld();
  const auto pointLight =
      GMANLight(GMAN_LIGHT_POINT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(0.0f, 0.0f, -1.0f), GMANVector());
  const auto areaLight = GMANLight(GMAN_LIGHT_AREA, GMANColor(2.0f, 2.0f, 2.0f), GMANPoint(), GMANVector());
  GMANRaySphere* host = nullptr;
  GMANRaySphere* areaSphere = nullptr;
  const auto emitters = buildTwoLightEmitters(world, pointLight, areaLight, host, areaSphere);

  auto deltaIndex = std::size_t{0};
  auto areaIndex = std::size_t{0};
  findDeltaAndAreaIndex(emitters, deltaIndex, areaIndex);

  auto lightWeight = std::vector<RtFloat>(emitters.size());
  const auto scope = gman::emitterScope(emitters, host->getAppearance().lights);

  // The area sphere is centred at (0, 0, -pi), radius 1; its pole nearest
  // the origin sits at (0, 0, -pi + 1).
  const auto pSelf = GMANPoint(0.0f, 0.0f, -std::numbers::pi_v<RtFloat> + 1.0f);
  const auto selfProbability = gman::lightChoiceProbability(emitters, scope, pSelf, areaSphere, areaIndex, lightWeight);
  check(selfProbability == 0.0f,
        "lightChoiceProbability: a point on the area emitter's own surface gives it probability exactly 0");
  const auto otherProbability =
      gman::lightChoiceProbability(emitters, scope, pSelf, areaSphere, deltaIndex, lightWeight);
  check(std::fabs(otherProbability - 1.0f) <= 1e-6f,
        "lightChoiceProbability: excluding the area emitter renormalizes the rest to sum to 1");
}

// Whether an emitter hit counts at all (anything but suppressed) and,
// when it does, whether it is MIS weighted (weighted) or fixed at 1
// (eligible) -- the two facts the chain rule's own table below pins.
bool eligibilityCounts(gman::EmitterHitEligibility e) { return e != gman::EmitterHitEligibility::suppressed; }
bool eligibilityIsWeighted(gman::EmitterHitEligibility e) { return e == gman::EmitterHitEligibility::weighted; }

// The emitter-hit chain rule, one case per row: T is a delta transmission,
// R a delta reflection; the sequence is the draws taken after the most
// recent non-delta departure (state starts weighted), or, for the last
// row, before any departure at all (state starts eligible, PathState's own
// initial value).
void testEmitterHitChainRule() {
  using gman::EmitterHitEligibility;

  auto state = gman::nextEmitterHitEligibility(EmitterHitEligibility::weighted, true, true);
  check(!eligibilityCounts(state), "chain rule: T alone -- the hit adds nothing");

  state = gman::nextEmitterHitEligibility(EmitterHitEligibility::weighted, true, false);
  check(eligibilityCounts(state) && !eligibilityIsWeighted(state), "chain rule: R alone -- the hit counts, fixed at 1");

  state = gman::nextEmitterHitEligibility(EmitterHitEligibility::weighted, true, true);
  state = gman::nextEmitterHitEligibility(state, true, false);
  check(eligibilityCounts(state) && !eligibilityIsWeighted(state), "chain rule: T, R -- the hit counts, fixed at 1");

  state = gman::nextEmitterHitEligibility(EmitterHitEligibility::weighted, true, false);
  state = gman::nextEmitterHitEligibility(state, true, true);
  check(eligibilityCounts(state) && !eligibilityIsWeighted(state), "chain rule: R, T -- the hit counts, fixed at 1");

  auto weightedFromEveryState = true;
  for (EmitterHitEligibility start :
       {EmitterHitEligibility::eligible, EmitterHitEligibility::weighted, EmitterHitEligibility::suppressed}) {
    state = gman::nextEmitterHitEligibility(start, false, false);
    weightedFromEveryState = weightedFromEveryState && eligibilityCounts(state) && eligibilityIsWeighted(state);
  }
  check(weightedFromEveryState,
        "chain rule: no draw between -- a non-delta draw from any state, the hit counts, MIS weighted");

  state = gman::nextEmitterHitEligibility(EmitterHitEligibility::eligible, true, true);
  check(eligibilityCounts(state) && !eligibilityIsWeighted(state),
        "chain rule: camera ray, T (no non-delta departure yet) -- the hit counts, fixed at 1");
}

// The off switch. GMANPathtraceRenderer's own setMultipleImportanceSampling
// sets exactly the misEnabled flag both functions below take directly;
// multipleImportanceSamplingEnabled(false) fixes next-event estimation's
// weight at 1 and the emitter-hit's weighted branch at 0, adding nothing
// at all for a non-delta departure.
void testOffSwitch() {
  const auto nextEvent = gman::nextEventWeight(/*lightIsDelta=*/false, /*misEnabled=*/false, 3.0f, 2.0f);
  check(nextEvent == 1.0f, "nextEventWeight: MIS off fixes an area light's weight at 1 regardless of pLight/pBsdf");

  const auto emitterHit = gman::emitterHitWeight(/*rayEligibleForEmitterHit=*/false, /*misEnabled=*/false, 2.0f, 3.0f);
  check(emitterHit == 0.0f,
        "emitterHitWeight: MIS off adds nothing for a non-delta departure -- not weight 1, not the power-heuristic "
        "value");
}

} // namespace

int main() {
  testNoExemptionAtFirstVertex();
  testTrueExemptions();
  testLightChoiceProbabilityTwoLights();
  testEmitterScopeFollowsTheLightList();
  testScopeThatLeavesTheDeltaLightOff();
  testSelfExclusionZeroesOwnSurface();
  testEmitterHitChainRule();
  testOffSwitch();

  return checkSummary("the path tracer's own MIS weight computation matches its hand-derived values, at every "
                      "vertex and with the switch off");
}
