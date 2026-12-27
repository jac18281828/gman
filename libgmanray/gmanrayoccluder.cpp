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

#include <algorithm>
#include <cmath>

#include "gmanbbox.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmancomposite.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmanpoint.h"
#include "gmanprimitive.h"
#include "gmanray.h"
#include "gmanraybvh.h"
#include "gmanrayoccluder.h"
#include "gmanrayoffset.h"
#include "gmanraypolygon.h"
#include "gmanrayprimitive.h"
#include "gmanreal.h"
#include "gmanshading.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

// The distance a ray continuing past a hit displaces its own origin,
// along the surface's geometric normal, keyed on the larger of the hit
// point's own coordinate magnitude and the hit primitive's own
// camera-space extent (M) -- a primitive's own size, not the camera
// distance alone, since a large surface near the camera needs an offset
// proportional to itself, not to |P|. kSelfShadowOffsetFloor keeps a hit
// point at or near the origin, where the scaled term vanishes, a positive
// offset. kSelfShadowOffsetCeiling caps the result at
// kSelfShadowOffsetCeiling * max|P|, so a large receiver near the camera,
// whose own M would otherwise widen the offset, keeps its contact shadows.
constexpr gman::Real kSelfShadowOffsetCeiling = (gman::Real)3.0e-5;
constexpr gman::Real kSelfShadowOffsetFloor = (gman::Real)1.0e-9;

// The self-shadow offset's own magnitude at hitPoint (see
// gman::offsetDistance/kSelfShadowOffsetFloor); gman::offsetOrigin below
// scales Ng by this and orients the result, and transmission's own loop
// guard compares a ray's remaining interval against it directly.
// surfaceMagnitude is the hit primitive's own M (0 for a free point, no
// surface known), so max|P| alone applies there.
gman::Real selfShadowOffsetMagnitude(GMANPoint const& hitPoint, gman::Real surfaceMagnitude) {
  const auto maxP = std::max({std::fabs(hitPoint.getX()), std::fabs(hitPoint.getY()), std::fabs(hitPoint.getZ())});
  const auto keyMagnitude = std::max(maxP, surfaceMagnitude);
  const auto scaled = std::min(kSelfShadowOffsetCeiling * maxP, gman::offsetDistance(keyMagnitude));
  return std::max(kSelfShadowOffsetFloor, scaled);
}

GMANColor::ColorSampleType blockedIfNotFinite(GMANColor::ColorSampleType v) {
  return std::isfinite(v) ? v : (GMANColor::ColorSampleType)0.0;
}

} // namespace

namespace gman {

GMANPoint offsetOrigin(GMANPoint const& hitPoint, GMANVector const& Ng, GMANVector const& reference,
                       Real surfaceMagnitude) {
  const auto magnitude = selfShadowOffsetMagnitude(hitPoint, surfaceMagnitude);
  const auto offset = (Ng.dot(reference) < (Real)0.0) ? -magnitude : magnitude;
  return GMANPoint(hitPoint.getX() + Ng.getX() * offset, hitPoint.getY() + Ng.getY() * offset,
                   hitPoint.getZ() + Ng.getZ() * offset);
}

BlockerTransmittance blockerTransmittance(GMANRay const& shadowRay, GMANHit const& hit, Appearance const& appearance,
                                          GMANMatrix4 const& cameraToWorld, ShadowTransmissionMode mode) {
  const auto point = hitSurfacePoint(shadowRay, hit);
  auto result = BlockerTransmittance();
  result.coverage = clampCoverage(opacity(appearance, point, cameraToWorld));
  const auto bsdf = gman::bsdf(appearance, point, cameraToWorld);
  const auto diffuse = bsdf.tauD();
  result.isDiffuseTransmitter = !isBlack(result.coverage * diffuse);
  auto passed = bsdf.shadowTransmittance(shadowRay.getDirection());
  if (mode == ShadowTransmissionMode::straightAndDiffuse) {
    passed = passed + diffuse;
  }
  result.transmittance = kWhite - result.coverage;
  result.transmittance = result.transmittance + result.coverage * passed;
  result.transmittance =
      GMANColor(blockedIfNotFinite(result.transmittance.getRed()), blockedIfNotFinite(result.transmittance.getGreen()),
                blockedIfNotFinite(result.transmittance.getBlue()));
  return result;
}

bool passesTerminatorExit(GMANHit const& hit, GMANRayPrimitive const& hitPrimitive, GMANVector const& towardLight,
                          GMANPrimitive const& origin) {
  auto const* const hitPolygon = dynamic_cast<GMANRayPolygon const*>(&hitPrimitive);
  auto const* const originPolygon = dynamic_cast<GMANRayPolygon const*>(&origin);
  if (hitPolygon == nullptr || originPolygon == nullptr || hitPolygon->getMesh() == nullptr ||
      hitPolygon->getMesh() != originPolygon->getMesh()) {
    return false;
  }
  if (!hit.shadingNormal || !(hit.shadingNormal->dot(towardLight) > (Real)0.0)) {
    return false;
  }
  // The diagonal only caps how far past the origin a hit may lie, so a box
  // one float step loose moves the cap by a rounding error.
  auto const& box = origin.getBBox();
  return hit.t <= gman::magnitude(GMANVector(box.getMin(), box.getMax()));
}

ShadowWalkResult shadowWalk(GMANRayBVH const& bvh, GMANPoint origin, GMANVector wi, Real maxDistance, bool isDelta,
                            GMANPoint const& shadowTarget, GMANMatrix4 const& cameraToWorld,
                            GMANPrimitive const* terminatorOrigin, ShadowTransmissionMode mode, bool pastOpaque) {
  auto result = ShadowWalkResult();
  auto remaining = maxDistance;

  for (auto layer = 0; layer < kMaxCompositeLayers; ++layer) {
    const auto shadowRay = GMANRay(origin, wi, RI_EPSILON, remaining);
    auto hit = GMANHit();
    auto const* hitPrimitive = static_cast<GMANRayPrimitive const*>(nullptr);
    if (!bvh.nearestHit(shadowRay, hit, hitPrimitive)) {
      return result;
    }

    const auto passesTerminator =
        layer == 0 && terminatorOrigin != nullptr && passesTerminatorExit(hit, *hitPrimitive, wi, *terminatorOrigin);
    if (!passesTerminator) {
      const auto blocker = blockerTransmittance(shadowRay, hit, hitPrimitive->getAppearance(), cameraToWorld, mode);
      result.crossedDiffuseTransmitter = result.crossedDiffuseTransmitter || blocker.isDiffuseTransmitter;
      if (!isBlack(result.v)) {
        result.v = result.v * blocker.transmittance;
        result.p = result.p * (kWhite - blocker.coverage);
      }
      if (isBlack(result.v) && (!pastOpaque || result.crossedDiffuseTransmitter)) {
        return result;
      }
    }

    const auto magnitude = hitPrimitive->getMagnitude();
    const auto newOrigin = offsetOrigin(hit.point, hit.normal, wi, magnitude);

    if (isDelta) {
      origin = newOrigin;
      remaining -= hit.t;
      continue;
    }

    auto toTarget = GMANVector(newOrigin, shadowTarget);
    if (toTarget.dot(wi) <= 0.0f) {
      return result;
    }
    remaining = gman::magnitude(toTarget);
    toTarget = gman::normalized(toTarget).value_or(toTarget);
    origin = newOrigin;
    wi = toTarget;
  }

  if (isBlack(result.v)) {
    return result;
  }
  // A (kMaxCompositeLayers + 1)th blocker reads as opaque rather than as a
  // leak of light through a wall deeper than the cap.
  const auto capRay = GMANRay(origin, wi, RI_EPSILON, remaining);
  auto capHit = GMANHit();
  auto const* capPrimitive = static_cast<GMANRayPrimitive const*>(nullptr);
  if (bvh.nearestHit(capRay, capHit, capPrimitive)) {
    return {kBlack, kBlack, result.crossedDiffuseTransmitter};
  }
  return result;
}

} // namespace gman

GMANColor GMANRayOccluder::transmission(GMANLight const& /*light*/, GMANPoint const& P, GMANVector const& towardLight,
                                        GMANVector const& Ng, gman::Real distance, gman::Real surfaceMagnitude) const {
  return walk(P, towardLight, Ng, distance, surfaceMagnitude, nullptr, gman::ShadowTransmissionMode::straightAndDiffuse)
      .v;
}

GMANColor GMANRayOccluder::transmissionFromTerminator(GMANLight const& /*light*/, GMANPoint const& P,
                                                      GMANVector const& towardLight, GMANVector const& Ng,
                                                      gman::Real distance, gman::Real surfaceMagnitude,
                                                      GMANPrimitive const& origin) const {
  return walk(P, towardLight, Ng, distance, surfaceMagnitude, &origin, gman::ShadowTransmissionMode::straightAndDiffuse)
      .v;
}

gman::BlockerTransmittance GMANRayOccluder::blockerFactor(GMANRay const& shadowRay, GMANHit const& hit,
                                                          GMANRayPrimitive const& blocker,
                                                          gman::ShadowTransmissionMode mode) const {
  if (!shadesBlockers) {
    auto const& Os = blocker.getAppearance().Os;
    return {Os, gman::kWhite - Os};
  }
  return gman::blockerTransmittance(shadowRay, hit, blocker.getAppearance(), cameraToWorld, mode);
}

gman::ShadowWalkResult GMANRayOccluder::walk(GMANPoint const& P, GMANVector const& towardLight, GMANVector const& Ng,
                                             gman::Real distance, gman::Real surfaceMagnitude,
                                             GMANPrimitive const* terminatorOrigin, gman::ShadowTransmissionMode mode,
                                             bool pastOpaque) const {
  auto result = gman::ShadowWalkResult();
  auto origin = gman::offsetOrigin(P, Ng, towardLight, surfaceMagnitude);
  auto remaining = distance;
  // The surface origin currently sits on: the caller's own P until the
  // walk crosses a blocker, then that blocker's own M.
  auto currentMagnitude = surfaceMagnitude;

  // A closed solid contributes one factor per surface the shadow
  // ray crosses, not per blocker: bvh.nearestHit keeps one hit per call,
  // so this walks the interval itself, moving origin/remaining past each
  // surface found. This matches a render loop's own composite, which
  // likewise crosses both shells of a sphere the ray enters. The walk
  // always ends: offsetOrigin advances toward reference whichever surface's
  // own normal produced it. The cap bounds its cost, because a zero-opacity
  // stack leaves v undecayed and would otherwise be walked in full.
  for (auto layer = 0; layer < gman::kMaxCompositeLayers; ++layer) {
    // A light nearer than the offset itself ends the walk, though at this
    // offset's scale that is vanishingly rare.
    if (selfShadowOffsetMagnitude(origin, currentMagnitude) >= remaining) {
      break;
    }
    const auto shadowRay = GMANRay(origin, towardLight, RI_EPSILON, remaining);
    auto hit = GMANHit();
    auto const* hitPrimitive = static_cast<GMANRayPrimitive const*>(nullptr);
    if (!bvh.nearestHit(shadowRay, hit, hitPrimitive)) {
      break;
    }
    const auto passesTerminator = layer == 0 && terminatorOrigin != nullptr &&
                                  gman::passesTerminatorExit(hit, *hitPrimitive, towardLight, *terminatorOrigin);
    if (!passesTerminator) {
      const auto blocker = blockerFactor(shadowRay, hit, *hitPrimitive, mode);
      result.crossedDiffuseTransmitter = result.crossedDiffuseTransmitter || blocker.isDiffuseTransmitter;
      if (!gman::isBlack(result.v)) {
        result.v = result.v * blocker.transmittance;
        result.p = result.p * (gman::kWhite - blocker.coverage);
        if (gman::transmissionNegligible(result.v)) {
          result.v = gman::kBlack;
          result.p = gman::kBlack;
        }
      }
      if (gman::isBlack(result.v) && (!pastOpaque || result.crossedDiffuseTransmitter)) {
        return result;
      }
    }
    // The surface this iteration is leaving, not the Ng the caller
    // passed: that one belongs to the first hit only, a different
    // surface once the walk has crossed it.
    currentMagnitude = hitPrimitive->getMagnitude();
    origin = gman::offsetOrigin(hit.point, hit.normal, towardLight, currentMagnitude);
    remaining -= hit.t;
  }
  return result;
}
