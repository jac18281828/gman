/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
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

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "gmancolor.h"
#include "gmanemitter.h"
#include "gmanlightsourcemgr.h"
#include "gmanpoint.h"
#include "gmanrayprimitive.h"
#include "gmanreal.h"

/*
 * The path tracer's multiple-importance-sampling weight computation, its
 * Russian roulette survival probability and its adaptive sizing of a slot's
 * fresh batch from a pilot, defined in gmanpathtracerenderer.cpp. Private to
 * renderers/pathtracer: not installed and not exported, so tests reach
 * them through the gman_pathtracer_objects include directory and call them
 * without rendering a frame.
 */
namespace gman {

// The emitters that the light list of a surface includes, one flag per emitter
// in the order of emitters. An area emitter is included at every surface,
// because every point is illuminated by every area emitter in the ray tracer. A
// delta emitter or a dome light is included exactly when its light is in
// lights, the Appearance::lights of the primitive that the surface belongs to.
// RiIlluminate and attribute scope determine that list.
std::vector<bool> emitterScope(std::vector<gman::Emitter> const& emitters, std::vector<GMANLight const*> const& lights);

// The light-choice weights of one vertex at p. An emitter that scope excludes
// has weight 0, and so does an emitter whose shape is primitive, the point's
// own. That loses no light on a disk or on a sphere that emits outward, since no
// point there faces the lit side. On a sphere that emits inward the light
// arrives by a BSDF draw instead, whose hit has weight 1 under multiple
// importance sampling. A mesh is never excluded, because a point on it lies on
// one of its faces, each a primitive of its own. Every other emitter has the
// value of gman::lightChoiceWeight. scope is the emitterScope of the vertex,
// sized to emitters.size(). lightWeight is the per-path buffer of the caller,
// sized to emitters.size() and overwritten in place.
// Returns the sum of the weights. chooseLight's draw and every probability
// below use this one function, so the probability computed through it for an
// emitter at p equals the probability with which next-event estimation chooses
// that emitter when it draws from p, under the same scope and excluding the
// same primitive.
Real lightChoiceWeights(std::vector<gman::Emitter> const& emitters, std::vector<bool> const& scope, GMANPoint const& p,
                        GMANRayPrimitive const* primitive, std::vector<Real>& lightWeight);

// The probability of choosing emitters[index] at p under scope, excluding
// primitive: its weight divided by the sum of lightChoiceWeights, and 0 when
// that sum is not positive. lightWeight is the caller's buffer, sized to
// emitters.size(); its contents are overwritten.
Real lightChoiceProbability(std::vector<gman::Emitter> const& emitters, std::vector<bool> const& scope,
                            GMANPoint const& p, GMANRayPrimitive const* primitive, std::size_t index,
                            std::vector<Real>& lightWeight);

// The weight of next-event estimation toward a chosen light: 1 for a delta
// light at any vertex, since no BSDF-sampled ray hits a delta light and no
// competing technique exists; 1 also when misEnabled is false, the rule of
// light-only sampling. Otherwise the power heuristic between the solid-angle
// density of the light (pLight, pChoice(j) times EmitterSample::pdf of the
// draw) and the density of the departing BSDF toward the same direction
// (pBsdf).
Real nextEventWeight(bool lightIsDelta, bool misEnabled, Real pLight, Real pBsdf);

// The probability that Russian roulette keeps a path at vertex k, counted from
// 0, whose largest channel of beta * etaScale is throughput: 1 before vertex 3,
// then min(1, throughput) up to vertex 63 and min(0.99, throughput) from vertex
// 64. A path that has lost no light therefore keeps its exact radiance to
// vertex 64, and every path ends with probability 1.
Real rouletteSurvival(Real throughput, std::uint32_t k);

// The weight of an emitter hit: 1 whenever no BSDF draw produced the
// arriving ray, or the most recent one was a delta lobe. That is the one case
// with no competing technique, and the one where the next-event estimation
// term at that vertex is already black, so the hit duplicates no light that
// next-event estimation adds. Otherwise the power heuristic between the
// density of the departing draw (pBsdf) and the light-choice and solid-angle
// density that next-event estimation would have used for this same emitter
// from that same vertex (pLight). It is 0, not 1, when misEnabled is false,
// since light-only sampling gives this case no weight.
Real emitterHitWeight(bool rayEligibleForEmitterHit, bool misEnabled, Real pBsdf, Real pLight);

// The eligibility of an emitter hit, tracked across delta draws since the
// most recent non-delta departure: eligible (no departure yet, or a delta
// reflection since, which the shadow ray of that departure cannot pass
// through), weighted (the immediate next hit after a non-delta departure,
// weighted against it by multiple importance sampling (MIS)) or suppressed
// (every draw since a non-delta departure was a delta transmission, so the
// shadow ray and the straight walk of that departure carry the light through
// those surfaces and the hit adds nothing).
enum class EmitterHitEligibility { eligible, weighted, suppressed };

// current is the eligibility before this draw. isDelta and isTransmission
// describe the draw just taken, and isTransmission has no meaning unless
// isDelta. A non-delta draw is always a new departure (weighted). A delta
// reflection always gives eligible, whatever current was. A delta
// transmission gives suppressed from a suppressed or weighted chain, since a
// departure already exists to carry the light through, and eligible from an
// eligible chain, since no departure exists yet to duplicate.
EmitterHitEligibility nextEmitterHitEligibility(EmitterHitEligibility current, bool isDelta, bool isTransmission);

// The weight of the dome light term that an escaped ray adds.
//
// The weight is 0 before the first scattering vertex of the path
// (hasScattered false), because a camera ray that escapes before any bounce
// returns the background. It is 0 when eligibility is suppressed. Every draw
// since the last non-delta departure was then a delta transmission, and the
// shadow ray and the straight walk of that departure include the dome light
// transmitted through those surfaces.
//
// Otherwise it is the value of emitterHitWeight. For eligible that is 1. For
// weighted it is the power heuristic between the density of the departing draw
// (pBsdf) and the density with which next-event estimation would have drawn the
// same direction (pLight), or 0 when misEnabled is false. With multiple
// importance sampling enabled, this weight and the weight of next-event
// estimation sum to 1.
Real escapeWeight(EmitterHitEligibility eligibility, bool hasScattered, bool misEnabled, Real pBsdf, Real pLight);

// The running mean and sum of squared deviations, in double, of the six
// channels one slot's pilot paths estimate: the radiance's red, green and blue,
// then the coverage estimate's. Empty when default-constructed; addPath
// extends it one path at a time, in path order.
struct SlotStatistics {
  static constexpr std::size_t kChannels = 6;

  std::size_t paths = 0;
  std::array<double, kChannels> mean{};
  std::array<double, kChannels> sumSquaredDeviations{};
};

// Adds one path's radiance L and coverage estimate alphaHat to stats. A
// dropped path enters as black L and black alphaHat, as it is a zero
// sample in the pilot's variance.
void addPath(SlotStatistics& stats, GMANColor const& L, GMANColor const& alphaHat);

// The number of fresh paths a slot needs, sized from its pilot: with v the
// largest of the six channels' unbiased sample variances (denominator
// pilot.paths - 1, in double) and t the tolerance, floor(v / (t * t)) + 1,
// the least count whose variance of the mean, v / n, falls strictly below
// t * t, clamped to [minPaths, maxPaths]. The clamp precedes the conversion
// to an integer, so a tolerance far below the variance saturates at
// maxPaths rather than overflowing. A pilot of fewer than two paths, a
// non-finite variance and a tolerance that is not positive (zero, negative
// or NaN) give maxPaths. minPaths <= maxPaths is the caller's
// precondition.
std::uint32_t requiredPaths(SlotStatistics const& pilot, Real tolerance, std::uint32_t minPaths,
                            std::uint32_t maxPaths);

} // namespace gman
