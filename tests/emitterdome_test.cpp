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
 * A dome light is an infinite emitter. gman::emitters lists each distinct dome
 * light once, however many primitives hold it. gman::sample returns a
 * direction uniform over the sphere with the radiance unscaled.
 * gman::samplePoint returns no point (pdf 0). gman::lightChoiceWeight is pi
 * times the mean radiance, the irradiance of an open surface.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <limits>
#include <numbers>
#include <utility>
#include <vector>

#include "check.h"
#include "gmancolor.h"
#include "gmanemitter.h"
#include "gmanlightsourcemgr.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanraysphere.h"
#include "gmansampling.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "ri.h"

namespace {

constexpr double kFloatTolerance = 1e-5;
constexpr RtFloat kRed = 0.6f;
constexpr RtFloat kGreen = 0.3f;
constexpr RtFloat kBlue = 0.9f;

GMANLight domeLight(GMANColor const& radiance) {
  return GMANLight(GMAN_LIGHT_DOME, radiance, GMANPoint(), GMANVector());
}

bool nearRelative(double value, double expected) {
  return std::fabs(value - expected) <= kFloatTolerance * std::fabs(expected);
}

struct Draw {
  RtFloat u1;
  RtFloat u2;
};

constexpr std::array<Draw, 5> kDraws = {Draw{0.0f, 0.0f}, Draw{0.1f, 0.2f}, Draw{0.5f, 0.5f}, Draw{0.93f, 0.07f},
                                        Draw{0.999f, 0.75f}};

std::array<GMANPoint, 3> const kPoints = {GMANPoint(0.0f, 0.0f, 0.0f), GMANPoint(3.0f, -2.0f, 7.0f),
                                          GMANPoint(-400.0f, 120.0f, 2500.0f)};

void addSphere(gman::WorldBuilder& builder, std::vector<GMANLight const*> const& lights) {
  auto sphere = gman::make<GMANRaySphere>(1.0f, -1.0f, 1.0f, 360.0f, GMANParameterList());
  auto appearance = gman::Appearance();
  appearance.lights = lights;
  sphere->setAppearance(appearance);
  builder.add(std::move(sphere));
}

void testOneEmitterPerDome() {
  const auto dome = domeLight(GMANColor(kRed, kGreen, kBlue));
  const auto otherDome = domeLight(GMANColor(kRed, kRed, kRed));
  const auto point =
      GMANLight(GMAN_LIGHT_POINT, GMANColor(5.0f, 5.0f, 5.0f), GMANPoint(0.0f, 0.0f, -5.0f), GMANVector());
  auto builder = gman::WorldBuilder();
  addSphere(builder, {&dome});
  addSphere(builder, {&dome, &point});
  addSphere(builder, {&dome, &otherDome});
  addSphere(builder, {&dome});
  const auto world = std::move(builder).freeze();

  const auto list = gman::emitters(world);
  check(list.size() == 3,
        "emitters: a dome light on four primitives, a pointlight and a second dome light make three emitters");
  if (list.size() != 3) {
    return;
  }
  const auto domeCount = std::ranges::count_if(list, [&dome](gman::Emitter const& e) { return e.light == &dome; });
  check(domeCount == 1, "emitters: a dome light in the light lists of several primitives is one emitter");
  check(list[0].light == &dome && list[0].shape == nullptr && list[0].power == 0.0f,
        "emitters: the dome light is the shapeless emitter {light, nullptr, 0}, in first-seen order");
  check(list[1].light == &point && list[2].light == &otherDome,
        "emitters: the other lights are listed in first-seen order");
}

void testSample() {
  const auto radiance = GMANColor(kRed, kGreen, kBlue);
  const auto dome = domeLight(radiance);
  auto builder = gman::WorldBuilder();
  addSphere(builder, {&dome});
  const auto world = std::move(builder).freeze();
  const auto list = gman::emitters(world);
  if (list.size() != 1) {
    check(false, "sample: gman::emitters returns one emitter");
    return;
  }

  constexpr RtFloat kUnitLengthTolerance = 1e-5f;
  auto directionMatches = true;
  auto unitLength = true;
  auto distanceInfinite = true;
  auto radianceUnscaled = true;
  auto pdfUniformSphere = true;
  auto notDelta = true;
  for (auto const& p : kPoints) {
    for (auto const& draw : kDraws) {
      const auto es = gman::sample(list[0], p, draw.u1, draw.u2);
      const auto expected = gman::uniformSphere(draw.u1, draw.u2);
      directionMatches = directionMatches && es.wi.getX() == expected.getX() && es.wi.getY() == expected.getY() &&
                         es.wi.getZ() == expected.getZ();
      unitLength = unitLength && std::fabs(gman::magnitude(es.wi) - 1.0f) <= kUnitLengthTolerance;
      distanceInfinite = distanceInfinite && es.distance == RI_INFINITY;
      radianceUnscaled =
          radianceUnscaled && es.Cl.getRed() == kRed && es.Cl.getGreen() == kGreen && es.Cl.getBlue() == kBlue;
      pdfUniformSphere = pdfUniformSphere && es.pdf == gman::uniformSpherePdf();
      notDelta = notDelta && !es.isDelta;
    }
  }
  check(directionMatches, "sample: wi is uniformSphere(u1, u2) at every draw and point");
  check(unitLength, "sample: wi is a unit vector");
  check(distanceInfinite, "sample: the distance is RI_INFINITY");
  check(radianceUnscaled, "sample: Cl is the radiance of the light, unscaled by pi");
  check(pdfUniformSphere, "sample: the pdf is uniformSpherePdf()");
  check(notDelta, "sample: isDelta is false");

  const auto es = gman::sample(list[0], kPoints[1], kDraws[2].u1, kDraws[2].u2);
  const auto fourPi = 4.0 * std::numbers::pi;
  check(nearRelative(es.pdf, 1.0 / fourPi), "sample: the pdf is 1 / (4 pi)");

  auto distinctDirections = false;
  const auto first = gman::sample(list[0], kPoints[0], kDraws[1].u1, kDraws[1].u2);
  for (auto const& draw : kDraws) {
    const auto other = gman::sample(list[0], kPoints[0], draw.u1, draw.u2);
    distinctDirections = distinctDirections || other.wi.getX() != first.wi.getX() ||
                         other.wi.getY() != first.wi.getY() || other.wi.getZ() != first.wi.getZ();
  }
  check(distinctDirections, "sample: different draws return different directions");
}

void testLightChoiceWeight() {
  const auto dome = domeLight(GMANColor(kRed, kGreen, kBlue));
  const auto black = domeLight(GMANColor(0.0f, 0.0f, 0.0f));
  const auto infinite = std::numeric_limits<RtFloat>::infinity();
  const auto unbounded = domeLight(GMANColor(infinite, kGreen, kBlue));
  auto builder = gman::WorldBuilder();
  addSphere(builder, {&dome, &black, &unbounded});
  const auto world = std::move(builder).freeze();
  const auto list = gman::emitters(world);
  if (list.size() != 3) {
    check(false, "lightChoiceWeight: gman::emitters returns three emitters");
    return;
  }

  const auto meanRadiance =
      (static_cast<double>(kRed) + static_cast<double>(kGreen) + static_cast<double>(kBlue)) / 3.0;
  const auto expected = std::numbers::pi * meanRadiance;
  auto everyPointMatches = true;
  for (auto const& p : kPoints) {
    const auto weight = gman::lightChoiceWeight(list[0], p);
    std::printf("lightChoiceWeight: %.8f at (%.1f, %.1f, %.1f), expected pi * mean(L) = %.8f\n",
                static_cast<double>(weight), static_cast<double>(p.getX()), static_cast<double>(p.getY()),
                static_cast<double>(p.getZ()), expected);
    everyPointMatches = everyPointMatches && nearRelative(weight, expected);
  }
  check(everyPointMatches,
        "lightChoiceWeight: the weight of a dome light is pi times its mean radiance at every point");
  check(gman::lightChoiceWeight(list[1], kPoints[0]) == 0.0f,
        "lightChoiceWeight: the weight of a black dome light is 0");
  check(gman::lightChoiceWeight(list[2], kPoints[0]) == 0.0f,
        "lightChoiceWeight: the weight of a dome light of infinite radiance is 0");
}

void testSamplePoint() {
  const auto dome = domeLight(GMANColor(kRed, kGreen, kBlue));
  auto builder = gman::WorldBuilder();
  addSphere(builder, {&dome});
  const auto world = std::move(builder).freeze();
  const auto list = gman::emitters(world);
  if (list.size() != 1) {
    check(false, "samplePoint: gman::emitters returns one emitter");
    return;
  }

  auto placesNothing = true;
  for (auto const& draw : kDraws) {
    const auto ep = gman::samplePoint(list[0], draw.u1, draw.u2);
    const auto zeroPoint = ep.point.getX() == 0.0f && ep.point.getY() == 0.0f && ep.point.getZ() == 0.0f;
    const auto zeroNormal = ep.normal.getX() == 0.0f && ep.normal.getY() == 0.0f && ep.normal.getZ() == 0.0f;
    const auto zeroRadiance = ep.Le.getRed() == 0.0f && ep.Le.getGreen() == 0.0f && ep.Le.getBlue() == 0.0f;
    placesNothing = placesNothing && ep.pdf == 0.0f && zeroPoint && zeroNormal && zeroRadiance && !ep.isDelta;
  }
  check(placesNothing, "samplePoint: a dome light returns pdf 0 with point, normal and Le zero and isDelta false");
}

} // namespace

int main() {
  testOneEmitterPerDome();
  testSample();
  testLightChoiceWeight();
  testSamplePoint();

  return checkSummary(
      "a dome light is one infinite emitter, sampled uniformly over the sphere and weighted by irradiance");
}
