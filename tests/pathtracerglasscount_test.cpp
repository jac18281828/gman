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
 * An area light seen through a glass pane must count once: next-event
 * estimation's shadow ray and the straight walk of the BSDF draw carry it
 * through the dielectric's shadowTransmittance with weights that sum to 1, so
 * a BSDF-sampled bounce that refracts through the same pane and lands on the
 * light must not add it again.
 */

#include <cmath>
#include <cstdio>
#include <memory>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanattributes.h"
#include "gmanemitter.h"
#include "gmanframebuffer.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpathtracerenderer.h"
#include "gmanpoint.h"
#include "gmanraybbox.h"
#include "gmanraypolygon.h"
#include "gmanraysphere.h"
#include "gmansampling.h"
#include "gmanshading.h"
#include "gmantransform.h"
#include "gmanvector.h"
#include "gmanvsperspective.h"
#include "gmanworld.h"
#include "pathtracerarealightscene.h"
#include "pathtracerscene.h"
#include "ri.h"
#include "samplingstats.h"

namespace {

// The pane's own geometry, matching pathtracerarealightpane_test.cpp's:
// strictly between the floor's own x extent and the emitter's nearest
// surface point, wide enough that no ray around it reaches the emitter.
constexpr RtFloat kPaneX = 8.9f;
constexpr RtFloat kPaneHalfExtent = 50.0f;

// The pairing scene's horizontal pane: above the camera, so no camera ray to
// the floor crosses it, and below the big sphere, wide enough that every ray
// from the floor toward that sphere crosses it.
constexpr RtFloat kHorizontalPaneY = 1.0f;

gman::Owned<GMANRayPolygon> buildGlassPane(RtFloat os) {
  const auto verts = std::vector<GMANPoint>{
      GMANPoint(kPaneX, -kPaneHalfExtent, -kPaneHalfExtent), GMANPoint(kPaneX, -kPaneHalfExtent, kPaneHalfExtent),
      GMANPoint(kPaneX, kPaneHalfExtent, kPaneHalfExtent), GMANPoint(kPaneX, kPaneHalfExtent, -kPaneHalfExtent)};
  auto pane = gman::make<GMANRayPolygon>(verts, GMANParameterList());
  auto appearance = gman::Appearance();
  appearance.shader = loadShader("glass", GMANParameterList());
  appearance.Os = GMANColor(os, os, os);
  pane->setAppearance(appearance);
  return pane;
}

// A glass pane of Os os in the plane y = kHorizontalPaneY, kPaneHalfExtent
// either side of the floor's centre in x and z.
gman::Owned<GMANRayPolygon> buildHorizontalGlassPane(RtFloat os) {
  const auto zMid = (kFloorZMin + kFloorZMax) / 2.0f;
  const auto verts = std::vector<GMANPoint>{GMANPoint(-kPaneHalfExtent, kHorizontalPaneY, zMid - kPaneHalfExtent),
                                            GMANPoint(-kPaneHalfExtent, kHorizontalPaneY, zMid + kPaneHalfExtent),
                                            GMANPoint(kPaneHalfExtent, kHorizontalPaneY, zMid + kPaneHalfExtent),
                                            GMANPoint(kPaneHalfExtent, kHorizontalPaneY, zMid - kPaneHalfExtent)};
  auto pane = gman::make<GMANRayPolygon>(verts, GMANParameterList());
  auto appearance = gman::Appearance();
  appearance.shader = loadShader("glass", GMANParameterList());
  appearance.Os = GMANColor(os, os, os);
  pane->setAppearance(appearance);
  return pane;
}

// The render's own options: a square frame of res pixels a side, one
// sample per pixel slot, a box filter and a black background, at samples
// paths per slot.
GMANOptions renderOptions(int res, int samples) {
  auto options = GMANOptions();
  options.setFormat(res, res, 1.0f);
  options.setPixelSamples(1.0f, 1.0f);
  options.setPixelFilter(RiBoxFilter, 1.0f, 1.0f);
  options.setPathtracerSamples(samples);
  options.setBackground(GMANColor(0.0f, 0.0f, 0.0f));
  return options;
}

// The floor's own opaque matte surface, reflectance 0.5.
gman::Appearance floorAppearance() {
  auto appearance = gman::Appearance();
  appearance.shader = loadShader("matte", matteParams(1.0f));
  appearance.Cs = GMANColor(0.5f, 0.5f, 0.5f);
  appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  return appearance;
}

// The pane's own shadowTransmittance along the direction from a known
// point toward another, found by an actual intersection against pane:
// the same quantity the shadow walk itself evaluates, read here as ground
// truth for the render check below.
GMANColor paneTransmittanceToward(GMANRayPolygon* pane, GMANMatrix4 const& cameraToWorld, GMANPoint const& from,
                                  GMANPoint const& toward) {
  auto dir = GMANVector(from, toward);
  const auto dist = gman::magnitude(dir);
  dir = gman::normalized(dir).value_or(dir);
  const auto ray = GMANRay(from, dir, RI_EPSILON, dist);
  auto hit = GMANHit();
  if (!pane->intersect(ray, hit)) {
    return GMANColor(1.0f, 1.0f, 1.0f);
  }
  const auto point = gman::hitSurfacePoint(ray, hit);
  const auto closure = gman::bsdf(pane->getAppearance(), point, cameraToWorld);
  return closure.shadowTransmittance(dir);
}

// Like pathtracerarealightscene.h's analyticSphereLightExpected, but
// multiplies each of the same 16x16 midpoints' own term by the pane's own
// shadowTransmittance along that same midpoint's direction to the
// sphere's centre, since a genuine dielectric's transmittance is not a
// single scene-wide scalar.
GMANColor analyticPaneTransmittedExpected(gman::VSPerspective& viewingSys, int px, int py, RtFloat le, RtFloat radius,
                                          RtFloat centreX, RtFloat centreY, RtFloat centreZ, GMANRayPolygon* pane,
                                          GMANMatrix4 const& cameraToWorld) {
  constexpr int kMidGrid = 16;
  constexpr RtFloat kReflectance = 0.5f;
  const auto centre = GMANPoint(centreX, centreY, centreZ);
  auto sum = 0.0;
  for (auto sy = 0; sy < kMidGrid; ++sy) {
    for (auto sx = 0; sx < kMidGrid; ++sx) {
      const auto rx = (RtFloat)px + ((RtFloat)sx + 0.5f) / (RtFloat)kMidGrid;
      const auto ry = (RtFloat)py + ((RtFloat)sy + 0.5f) / (RtFloat)kMidGrid;
      const auto ray = viewingSys.cameraRay(rx, ry);
      double x, z;
      if (!intersectFloorPlane(ray, x, z)) {
        continue;
      }
      const auto floorPoint = GMANPoint((RtFloat)x, kFloorY, (RtFloat)z);
      const auto transmittance = paneTransmittanceToward(pane, cameraToWorld, floorPoint, centre);

      const auto dx = x - (double)centreX;
      const auto dy = (double)kFloorY - (double)centreY;
      const auto dz = z - (double)centreZ;
      const auto dist2 = dx * dx + dy * dy + dz * dz;
      const auto dist = std::sqrt(dist2);
      const auto term =
          (double)kReflectance * (double)le * (double)radius * (double)radius * std::fabs(dy) / (dist2 * dist);
      sum += term * (double)transmittance.getRed();
    }
  }
  const auto value = (RtFloat)(sum / (double)(kMidGrid * kMidGrid));
  return GMANColor(value, value, value);
}

// pathtracerarealightpane_test.cpp's own scene, the pane's surface glass
// and Os 1: fully opaque coverage-wise, so the pane's own contribution to
// the shadow walk's transmittance runs entirely through its dielectric
// lobe, none through coverage pass-through.
void testGlassPaneCountsOnce() {
  constexpr RtFloat kSphereRadius = 1.0f;
  constexpr RtFloat kSphereCentreX = 10.0f;
  constexpr RtFloat kSphereCentreY = -2.0f;
  constexpr RtFloat kSphereCentreZ = 9.0f;
  constexpr int kFloorRes = 81;
  constexpr int kFloorSamples = 8;
  constexpr std::size_t kMinMeasuredPixels = 400;
  constexpr double kResidualFloor = 1e-4;

  const auto options = renderOptions(kFloorRes, kFloorSamples);

  const auto identity = GMANMatrix4();
  auto viewingSys = gman::VSPerspective(kFloorRes, kFloorRes, squareScreenWindow(), identity, 90.0f, 0.5f, 50.0f);

  auto renderer = GMANPathtraceRenderer();
  auto builder = gman::WorldBuilder();
  auto floor = buildFloor();
  floor->setAppearance(floorAppearance());
  builder.add(std::move(floor));

  const auto areaLight = GMANLight(GMAN_LIGHT_AREA, GMANColor(kAreaLe, kAreaLe, kAreaLe), GMANPoint(), GMANVector());
  addEmittingSphere(builder, areaLight, kSphereRadius, kSphereCentreX, kSphereCentreY, kSphereCentreZ);

  auto paneOwner = buildGlassPane(1.0f);
  auto* const pane = paneOwner.get();
  builder.add(std::move(paneOwner));

  auto frameBuffer = GMANFrameBuffer(kFloorRes, kFloorRes, options.getBackground());
  const auto attr = GMANAttributes();
  const auto world = std::move(builder).freeze();
  renderer.render(world, &frameBuffer, &viewingSys, options, attr);
  check(renderer.droppedPathCount() == 0, "glass pane: droppedPathCount() is 0");

  std::vector<double> residuals[3];
  std::vector<double> expectedByChannel[3];
  auto measuredCount = std::size_t{0};
  for (auto py = 0; py < kFloorRes; ++py) {
    for (auto px = 0; px < kFloorRes; ++px) {
      if (!pixelMeasured(viewingSys, px, py)) {
        continue;
      }
      ++measuredCount;
      const auto expected = analyticPaneTransmittedExpected(viewingSys, px, py, kAreaLe, kSphereRadius, kSphereCentreX,
                                                            kSphereCentreY, kSphereCentreZ, pane, identity);
      const auto actual = frameBuffer.getPixel(px, py);
      for (auto c = 0; c < 3; ++c) {
        residuals[c].push_back(channel(actual, c) - channel(expected, c));
        expectedByChannel[c].push_back(channel(expected, c));
      }
    }
  }
  check(measuredCount >= kMinMeasuredPixels, "glass pane: at least 400 measured pixels");
  checkResiduals(residuals, expectedByChannel, kResidualFloor, "glass pane, Os 1");
}

// A sphere so large and so close overhead that it fills 69 degrees about the
// floor's normal, behind a horizontal glass pane of Os 0.5, so the shadow
// walk's transmittance carries both a pass-through share and a dielectric
// share and the power heuristic's next-event weight sits well below 1: the
// sphere draws uniformly in the solid angle it subtends, and a Lambertian
// floor's own density over that solid angle rivals it. MIS-on and MIS-off are
// each, independently, unbiased, so their paired per-pixel residual (same
// seed, same N, differing only in which weight formula applied) must agree
// with 0.
constexpr RtFloat kBigSphereRadius = 100.0f;
constexpr RtFloat kBigSphereCentreX = 0.0f;
constexpr RtFloat kBigSphereCentreY = 103.0f;
constexpr RtFloat kBigSphereCentreZ = 9.0f;
constexpr RtFloat kBigAreaLe = 10.0f;
constexpr RtFloat kPairPaneOs = 0.5f;
constexpr int kPairRes = 41;
constexpr std::uint32_t kPairSamples = 32u;

std::unique_ptr<GMANFrameBuffer> renderGlassPanePair(bool misEnabled) {
  const auto options = renderOptions(kPairRes, (int)kPairSamples);

  const auto identity = GMANMatrix4();
  auto viewingSys = gman::VSPerspective(kPairRes, kPairRes, squareScreenWindow(), identity, 90.0f, 0.5f, 50.0f);

  auto renderer = std::make_unique<GMANPathtraceRenderer>();
  auto builder = gman::WorldBuilder();
  renderer->setMultipleImportanceSampling(misEnabled);

  auto floor = buildFloor();
  floor->setAppearance(floorAppearance());
  builder.add(std::move(floor));

  const auto areaLight =
      GMANLight(GMAN_LIGHT_AREA, GMANColor(kBigAreaLe, kBigAreaLe, kBigAreaLe), GMANPoint(), GMANVector());
  addEmittingSphere(builder, areaLight, kBigSphereRadius, kBigSphereCentreX, kBigSphereCentreY, kBigSphereCentreZ);

  builder.add(buildHorizontalGlassPane(kPairPaneOs));

  auto frameBuffer = std::make_unique<GMANFrameBuffer>(kPairRes, kPairRes, options.getBackground());
  const auto attr = GMANAttributes();
  const auto world = std::move(builder).freeze();
  renderer->render(world, frameBuffer.get(), &viewingSys, options, attr);
  check(renderer->droppedPathCount() == 0, "glass pane pair: droppedPathCount() is 0");
  return frameBuffer;
}

// Scene-validity guard: at the floor's own centre, next-event
// estimation's own mean weight toward the big sphere, over the draws that
// contribute (positive pdf and non-black Cl) among many random draws (the
// real estimator's own (u1, u2)), sits well below 1 -- this scene actually
// exercises the split-weight arithmetic between a pass-through share and a
// dielectric share, not a case that trivially reduces to weight 1. A failure
// means the geometry is wrong.
void checkNextEventWeightWellBelowOne() {
  constexpr std::uint32_t kDraws = 1024u;

  auto builder = gman::WorldBuilder();
  const auto areaLight =
      GMANLight(GMAN_LIGHT_AREA, GMANColor(kBigAreaLe, kBigAreaLe, kBigAreaLe), GMANPoint(), GMANVector());
  addEmittingSphere(builder, areaLight, kBigSphereRadius, kBigSphereCentreX, kBigSphereCentreY, kBigSphereCentreZ);
  const auto world = std::move(builder).freeze();
  const auto emitters = gman::emitters(world);
  check(emitters.size() == 1, "glass pane pair: the validity check's own world has exactly one emitter");

  const auto floorCentre = GMANPoint(0.0f, kFloorY, 9.0f);
  auto weightSum = 0.0;
  auto contributing = std::uint32_t{0};
  for (auto s = std::uint32_t{0}; s < kDraws; ++s) {
    const auto uv = gman::sample2D(1u, 0, 0, s, kDraws, 0u);
    const auto es = gman::sample(emitters[0], floorCentre, uv.u1, uv.u2);
    if (!(es.pdf > 0.0f) || (es.Cl.getRed() == 0.0f && es.Cl.getGreen() == 0.0f && es.Cl.getBlue() == 0.0f)) {
      continue;
    }
    const auto pLight = es.pdf;                    // pChoice is 1: the validity check's only light.
    const auto cosTheta = std::fabs(es.wi.getY()); // the floor's own normal is (0, 1, 0).
    const auto pBsdf = cosTheta / std::numbers::pi_v<RtFloat>;
    weightSum += (double)gman::powerHeuristic(pLight, pBsdf);
    ++contributing;
  }
  check(contributing > 0, "glass pane pair: some next-event draw toward the big sphere contributes");
  const auto meanWeight = weightSum / (double)contributing;
  std::printf("glass pane pair: mean next-event weight over the %u of %u draws that contribute is %.6f\n", contributing,
              kDraws, meanWeight);
  check(meanWeight < 0.7, "glass pane pair: next-event's own mean weight toward the big sphere sits well below 1");
}

void testGlassPaneMisOnOffPairing() {
  checkNextEventWeightWellBelowOne();

  const auto identity = GMANMatrix4();
  auto viewingSys = gman::VSPerspective(kPairRes, kPairRes, squareScreenWindow(), identity, 90.0f, 0.5f, 50.0f);

  const auto misOn = renderGlassPanePair(true);
  const auto misOff = renderGlassPanePair(false);

  std::vector<double> paired[3];
  auto measuredCount = std::size_t{0};
  for (auto py = 0; py < kPairRes; ++py) {
    for (auto px = 0; px < kPairRes; ++px) {
      if (!pixelMeasured(viewingSys, px, py)) {
        continue;
      }
      ++measuredCount;
      const auto onPixel = misOn->getPixel(px, py);
      const auto offPixel = misOff->getPixel(px, py);
      for (auto c = 0; c < 3; ++c) {
        paired[c].push_back(channel(onPixel, c) - channel(offPixel, c));
      }
    }
  }
  check(measuredCount >= 400, "glass pane pair: at least 400 measured pixels");

  for (auto c = 0; c < 3; ++c) {
    const auto stat = meanStderr(paired[c]);
    std::printf("glass pane pair channel %d: paired residual mean %.6f (%.3f sigma)\n", c, stat.mean,
                stat.stderrOfMean > 0.0 ? stat.mean / stat.stderrOfMean : 0.0);
    checkNear(stat.mean, 0.0, stat.stderrOfMean, 1e-4,
              "glass pane pair: MIS-on and MIS-off agree within 5 sigma, channel " + std::to_string(c));
  }
}

} // namespace

int main() {
  testGlassPaneCountsOnce();
  testGlassPaneMisOnOffPairing();

  return checkSummary("an area light seen through a glass pane counts once, MIS included");
}
