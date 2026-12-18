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

#include <cmath>
#include <limits>

#include "gmanbbox.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmancomposite.h"
#include "gmanlightsourcemgr.h"
#include "gmanmath.h"
#include "gmanmatrix4.h"
#include "gmanpoint.h"
#include "gmanray.h"
#include "gmanraybvh.h"
#include "gmanrayoccluder.h"
#include "gmanraypolygon.h"
#include "gmanrayprimitive.h"
#include "gmanselfshadow.h"
#include "gmanshading.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

// u: half an RtFloat ulp at 1.0. kSelfShadowOffsetScale below scales the
// self-shadow offset in units of u.
constexpr RtFloat kUnitRoundoff = std::numeric_limits<RtFloat>::epsilon() / (RtFloat)2.0;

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
//
// c (16) is 4x the self-shadow sweep's own measured minimum self-hit-free
// c on the power-of-two grid {1, 2, 4, 8, ...}: the nofma build still
// self-hits at c = 2 but clears every quadric and the torus, at x1 and
// x1000, at c = 4. 16 clears that floor with a 4x margin.
constexpr RtFloat kSelfShadowOffsetScale = (RtFloat)16.0 * kUnitRoundoff;
constexpr RtFloat kSelfShadowOffsetCeiling = (RtFloat)3.0e-5;
constexpr RtFloat kSelfShadowOffsetFloor = (RtFloat)1.0e-9;

// The self-shadow offset's own magnitude at hitPoint (see
// kSelfShadowOffsetScale/kSelfShadowOffsetFloor); gman::offsetOrigin below
// scales Ng by this and orients the result, and transmission's own loop
// guard compares a ray's remaining interval against it directly.
// surfaceMagnitude is the hit primitive's own M (0 for a free point, no
// surface known), so max|P| alone applies there.
RtFloat selfShadowOffsetMagnitude(GMANPoint const& hitPoint, RtFloat surfaceMagnitude) {
  const auto maxP = GMANMax(std::fabs(hitPoint.getX()), std::fabs(hitPoint.getY()), std::fabs(hitPoint.getZ()));
  const auto keyMagnitude = GMANMax(maxP, surfaceMagnitude);
  const auto scaled = GMANMin(kSelfShadowOffsetCeiling * maxP, kSelfShadowOffsetScale * keyMagnitude);
  return GMANMax(kSelfShadowOffsetFloor, scaled);
}

GMANColor::ColorSampleType blockedIfNotFinite(GMANColor::ColorSampleType v) {
  return std::isfinite(v) ? v : (GMANColor::ColorSampleType)0.0;
}

bool colorBlack(GMANColor const& c) { return c.getRed() == 0.0f && c.getGreen() == 0.0f && c.getBlue() == 0.0f; }

} // namespace

namespace gman {

GMANPoint offsetOrigin(GMANPoint const& hitPoint, GMANVector const& Ng, GMANVector const& reference,
                       RtFloat surfaceMagnitude) {
  const auto magnitude = selfShadowOffsetMagnitude(hitPoint, surfaceMagnitude);
  const auto offset = (Ng.dot(reference) < (RtFloat)0.0) ? -magnitude : magnitude;
  return GMANPoint(hitPoint.getX() + Ng.getX() * offset, hitPoint.getY() + Ng.getY() * offset,
                   hitPoint.getZ() + Ng.getZ() * offset);
}

RtFloat selfShadowClearance(RtFloat magnitude) { return kSelfShadowOffsetScale * magnitude; }

BlockerTransmittance blockerTransmittance(GMANRay const& shadowRay, GMANHit const& hit, Appearance const& appearance,
                                          GMANMatrix4 const& cameraToWorld, TextureCache* textureCache,
                                          ShadowTransmissionMode mode) {
  const auto point = hitSurfacePoint(shadowRay, hit);
  auto result = BlockerTransmittance();
  result.coverage = clampCoverage(opacity(appearance, point, cameraToWorld, textureCache));
  const auto closure = bsdf(appearance, point, cameraToWorld, textureCache);
  auto passed = closure.shadowTransmittance(shadowRay.getDirection());
  if (mode == ShadowTransmissionMode::straightAndDiffuse) {
    passed = passed + closure.tauD();
  }
  result.transmittance = GMANColor(1) - result.coverage;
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
  if (!hit.shadingNormal || !(hit.shadingNormal->dot(towardLight) > (RtFloat)0.0)) {
    return false;
  }
  // The diagonal only caps how far past the origin a hit may lie, so a box
  // one float step loose moves the cap by a rounding error.
  auto const& box = origin.getBBox();
  return hit.t <= gman::magnitude(GMANVector(box.getMin(), box.getMax()));
}

ShadowWalkResult shadowWalk(GMANRayBVH const& bvh, GMANPoint origin, GMANVector wi, RtFloat maxDistance, bool isDelta,
                            GMANPoint const& shadowTarget, GMANMatrix4 const& cameraToWorld, TextureCache* textureCache,
                            GMANPrimitive const* terminatorOrigin, ShadowTransmissionMode mode) {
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
      const auto blocker =
          blockerTransmittance(shadowRay, hit, hitPrimitive->getAppearance(), cameraToWorld, textureCache, mode);
      result.v = result.v * blocker.transmittance;
      result.p = result.p * (GMANColor(1) - blocker.coverage);
      if (colorBlack(result.v)) {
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

  // A (kMaxCompositeLayers + 1)th blocker reads as opaque rather than as a
  // leak of light through a wall deeper than the cap.
  const auto capRay = GMANRay(origin, wi, RI_EPSILON, remaining);
  auto capHit = GMANHit();
  auto const* capPrimitive = static_cast<GMANRayPrimitive const*>(nullptr);
  if (bvh.nearestHit(capRay, capHit, capPrimitive)) {
    const auto black = GMANColor(0.0f, 0.0f, 0.0f);
    return {black, black};
  }
  return result;
}

} // namespace gman

GMANColor GMANRayOccluder::transmission(GMANLight const& /*light*/, GMANPoint const& P, GMANVector const& towardLight,
                                        GMANVector const& Ng, RtFloat distance, RtFloat surfaceMagnitude) const {
  return walk(P, towardLight, Ng, distance, surfaceMagnitude, nullptr);
}

GMANColor GMANRayOccluder::transmissionFromTerminator(GMANLight const& /*light*/, GMANPoint const& P,
                                                      GMANVector const& towardLight, GMANVector const& Ng,
                                                      RtFloat distance, RtFloat surfaceMagnitude,
                                                      GMANPrimitive const& origin) const {
  return walk(P, towardLight, Ng, distance, surfaceMagnitude, &origin);
}

GMANColor GMANRayOccluder::blockerFactor(GMANRay const& shadowRay, GMANHit const& hit,
                                         GMANRayPrimitive const& blocker) const {
  if (textureCache == nullptr) {
    return GMANColor(1) - blocker.getAppearance().Os;
  }
  return gman::blockerTransmittance(shadowRay, hit, blocker.getAppearance(), cameraToWorld, textureCache,
                                    gman::ShadowTransmissionMode::straightAndDiffuse)
      .transmittance;
}

GMANColor GMANRayOccluder::walk(GMANPoint const& P, GMANVector const& towardLight, GMANVector const& Ng,
                                RtFloat distance, RtFloat surfaceMagnitude,
                                GMANPrimitive const* terminatorOrigin) const {
  auto transmission = GMANColor(1.0f, 1.0f, 1.0f);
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
  // stack leaves transmission undecayed and would otherwise be walked in
  // full.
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
      transmission = transmission * blockerFactor(shadowRay, hit, *hitPrimitive);
      if (gman::transmissionNegligible(transmission)) {
        return GMANColor(0.0f, 0.0f, 0.0f);
      }
    }
    // The surface this iteration is leaving, not the Ng the caller
    // passed: that one belongs to the first hit only, a different
    // surface once the walk has crossed it.
    currentMagnitude = hitPrimitive->getMagnitude();
    origin = gman::offsetOrigin(hit.point, hit.normal, towardLight, currentMagnitude);
    remaining -= hit.t;
  }
  return transmission;
}
