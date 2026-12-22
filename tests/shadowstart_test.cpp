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
 * gman::shadowStart, the rule for where a shadow ray leaves a surface point.
 * Its answer is exact for each case of the rule: no shadow origin, a light
 * behind or beside the shading normal, a light at or above the facet's plane
 * and a light below it, with and without a primitive. gman::shade hands its
 * occluder exactly that start, through transmissionFromTerminator where the
 * start names a primitive and through transmission where it does not, with
 * the geometric normal, the distance and the magnitude it was given; and it
 * answers for the P the occluder receives, not the point's own.
 */

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

#include "check.h"
#include "gmancolor.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmannormal.h"
#include "gmanocclude.h"
#include "gmanowned.h"
#include "gmanpoint.h"
#include "gmanprimitive.h"
#include "gmanreal.h"
#include "gmanshaderenvironment.h"
#include "gmanshading.h"
#include "gmansurfaceshader.h"
#include "gmanvector.h"
#include "seededgenerator.h"

namespace {

constexpr double kTolerance = 1.0e-5;
constexpr double kFadeCosine = 0.05;
constexpr double kFullCircle = 2.0 * std::numbers::pi;
constexpr std::uint64_t kSeed = 20261221;
constexpr int kDirections = 4000;
constexpr double kDistance = 7.0;
constexpr double kMagnitude = 0.75;

class PlainPrimitive : public GMANPrimitive {
public:
  gman::Owned<GMANPrimitive> clone() const override { return gman::make<PlainPrimitive>(*this); }
};

gman::Real real(double value) { return static_cast<gman::Real>(value); }

GMANVector vec(double x, double y, double z) { return GMANVector(real(x), real(y), real(z)); }

GMANPoint pt(double x, double y, double z) { return GMANPoint(real(x), real(y), real(z)); }

GMANNormal nrm(double x, double y, double z) { return GMANNormal(real(x), real(y), real(z)); }

bool samePoint(GMANPoint const& a, GMANPoint const& b) {
  return a.getX() == b.getX() && a.getY() == b.getY() && a.getZ() == b.getZ();
}

bool sameVector(GMANVector const& a, GMANVector const& b) {
  return a.getX() == b.getX() && a.getY() == b.getY() && a.getZ() == b.getZ();
}

bool nearPoint(GMANPoint const& a, GMANPoint const& b) {
  return std::fabs(a.getX() - b.getX()) <= kTolerance && std::fabs(a.getY() - b.getY()) <= kTolerance &&
         std::fabs(a.getZ() - b.getZ()) <= kTolerance;
}

PlainPrimitive const kPrimitive;

gman::SurfacePoint facet(GMANNormal const& N, GMANNormal const& Ng, bool withOrigin, bool withPrimitive) {
  auto point = gman::SurfacePoint();
  point.P = pt(1.0, 2.0, 3.0);
  point.N = N;
  point.Ng = Ng;
  point.surfaceMagnitude = real(kMagnitude);
  if (withOrigin) {
    point.shadowOrigin = pt(2.0, 0.0, 5.0);
  }
  if (withPrimitive) {
    point.primitive = &kPrimitive;
  }
  return point;
}

void checkExact(std::string const& what, gman::SurfacePoint const& point, GMANVector const& w, GMANPoint const& origin,
                GMANPrimitive const* terminator) {
  const auto start = gman::shadowStart(point, w);
  check(samePoint(start.origin, origin), what + ": the origin");
  check(start.terminatorOrigin == terminator, what + ": the terminator");
}

void checkRuleCases() {
  const auto up = nrm(0.0, 0.0, 1.0);
  const auto tilted = nrm(1.0, 0.0, 1.0);

  const auto bare = facet(up, up, false, true);
  checkExact("no shadow origin", bare, vec(0.0, 0.0, 1.0), bare.P, nullptr);
  checkExact("no shadow origin, below the plane", bare, vec(1.0, 0.0, -1.0), bare.P, nullptr);

  const auto lifted = facet(up, up, true, true);
  checkExact("behind N", lifted, vec(0.0, 0.0, -1.0), lifted.P, nullptr);
  checkExact("perpendicular to N", lifted, vec(1.0, 0.0, 0.0), lifted.P, nullptr);
  checkExact("0.5 above the plane", lifted, vec(0.8, 0.0, 0.5), lifted.P, nullptr);
  checkExact("0.2 above the plane", lifted, vec(0.0, 0.9, 0.2), lifted.P, nullptr);

  const auto bent = facet(tilted, up, true, true);
  checkExact("in the plane", bent, vec(1.0, 0.0, 0.0), *bent.shadowOrigin, nullptr);
  checkExact("below the plane", bent, vec(1.0, 0.0, -0.5), *bent.shadowOrigin, &kPrimitive);
  const auto noPrimitive = facet(tilted, up, true, false);
  checkExact("below the plane, no primitive", noPrimitive, vec(1.0, 0.0, -0.5), *noPrimitive.shadowOrigin, nullptr);

  const auto fade = gman::shadowStart(lifted, vec(std::sqrt(1.0 - kFadeCosine * kFadeCosine), 0.0, kFadeCosine));
  check(nearPoint(fade.origin, pt(1.5, 1.0, 4.0)), "cosine 0.05: the origin is halfway from P to the smooth one");
  check(fade.terminatorOrigin == nullptr, "cosine 0.05: the terminator");
}

struct Call {
  bool fromTerminator;
  GMANLight const* light;
  GMANPoint P;
  GMANVector towardLight;
  GMANVector Ng;
  gman::Real distance;
  gman::Real surfaceMagnitude;
  GMANPrimitive const* origin;
};

class RecordingOccluder : public gman::Occluder {
public:
  GMANColor transmission(GMANLight const& light, GMANPoint const& P, GMANVector const& towardLight,
                         GMANVector const& Ng, gman::Real distance, gman::Real surfaceMagnitude) const override {
    calls.push_back({false, &light, P, towardLight, Ng, distance, surfaceMagnitude, nullptr});
    return GMANColor(1.0f, 1.0f, 1.0f);
  }

  GMANColor transmissionFromTerminator(GMANLight const& light, GMANPoint const& P, GMANVector const& towardLight,
                                       GMANVector const& Ng, gman::Real distance, gman::Real surfaceMagnitude,
                                       GMANPrimitive const& origin) const override {
    calls.push_back({true, &light, P, towardLight, Ng, distance, surfaceMagnitude, &origin});
    return GMANColor(1.0f, 1.0f, 1.0f);
  }

  mutable std::vector<Call> calls;
};

class DirectionHandingShader : public GMANSurfaceShader {
public:
  DirectionHandingShader(GMANLight const& light, GMANVector const& towardLight, GMANPoint const& at)
      : light(light), towardLight(towardLight), at(at) {}

  GMANColor computeCi(GMANSurfaceEnv const& se) const override {
    if (se.occluder != nullptr) {
      se.occluder->transmission(light, at, towardLight, se.Ng, real(kDistance), se.surfaceMagnitude);
    }
    return GMANColor();
  }

  GMANColor computeOi(GMANSurfaceEnv const& se) const override { return se.Os; }

private:
  GMANLight const& light;
  GMANVector towardLight;
  GMANPoint at;
};

struct Tally {
  int mismatches = 0;
  int onTerminator = 0;
  int atP = 0;
  int atSmoothOrigin = 0;
  int inFade = 0;
  int movedDiffers = 0;
};

bool callMatches(Call const& call, gman::ShadowStart const& start, GMANLight const& light, GMANVector const& w,
                 gman::SurfacePoint const& point) {
  const auto terminator = start.terminatorOrigin != nullptr;
  return call.fromTerminator == terminator && call.origin == start.terminatorOrigin && call.light == &light &&
         samePoint(call.P, start.origin) && sameVector(call.towardLight, w) && sameVector(call.Ng, point.Ng) &&
         call.distance == real(kDistance) && call.surfaceMagnitude == point.surfaceMagnitude;
}

void classify(gman::ShadowStart const& start, gman::SurfacePoint const& point, Tally& tally) {
  if (start.terminatorOrigin != nullptr) {
    ++tally.onTerminator;
  }
  if (samePoint(start.origin, point.P)) {
    ++tally.atP;
  } else if (samePoint(start.origin, *point.shadowOrigin)) {
    ++tally.atSmoothOrigin;
  } else {
    ++tally.inFade;
  }
}

Tally walkSphere(GMANPoint const& handedP) {
  const auto light = GMANLight(GMAN_LIGHT_DISTANT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(), vec(0.0, 0.0, -1.0));
  const auto point = facet(nrm(1.0, 0.2, 1.0), nrm(0.0, 0.0, 2.0), true, true);
  const auto moved = !samePoint(handedP, point.P);
  auto expectedPoint = point;
  expectedPoint.P = handedP;

  auto generator = seededgenerator::Generator(kSeed);
  auto tally = Tally();
  for (auto i = 0; i < kDirections; ++i) {
    const auto z = generator.real(-1.0, 1.0);
    const auto around = generator.real(0.0, kFullCircle);
    const auto ring = std::sqrt(1.0 - z * z);
    const auto w = vec(ring * std::cos(around), ring * std::sin(around), z);

    auto appearance = gman::Appearance();
    appearance.shader = std::make_shared<DirectionHandingShader>(light, w, handedP);
    const auto recorder = RecordingOccluder();
    gman::shade(appearance, point, GMANMatrix4(), &recorder);

    const auto start = gman::shadowStart(expectedPoint, w);
    if (recorder.calls.size() != 1 || !callMatches(recorder.calls.front(), start, light, w, point)) {
      ++tally.mismatches;
    }
    classify(start, expectedPoint, tally);
    if (moved && !samePoint(start.origin, gman::shadowStart(point, w).origin)) {
      ++tally.movedDiffers;
    }
  }
  return tally;
}

void checkCoverage(Tally const& tally, std::string const& label) {
  check(tally.onTerminator > 0, label + ": directions reach the terminator");
  check(tally.atP > 0, label + ": directions start at P");
  check(tally.atSmoothOrigin > 0, label + ": directions start at the smooth origin alone");
  check(tally.inFade > 0, label + ": directions start in the fade");
}

void checkShadeAgrees() {
  const auto tally = walkSphere(pt(1.0, 2.0, 3.0));
  check(tally.mismatches == 0, "shade hands its occluder shadowStart's origin, virtual, Ng, distance and magnitude, " +
                                   std::to_string(tally.mismatches) + " of " + std::to_string(kDirections) +
                                   " directions differ");
  checkCoverage(tally, "shade");
}

void checkShadeAnswersForTheHandedP() {
  const auto tally = walkSphere(pt(-4.0, 0.5, 2.5));
  check(tally.mismatches == 0, "shade answers for the P its occluder is handed, " + std::to_string(tally.mismatches) +
                                   " of " + std::to_string(kDirections) + " directions differ");
  check(tally.movedDiffers > 0, "a moved P changes the start of some direction");
  checkCoverage(tally, "a moved P");
}

} // namespace

int main() {
  checkRuleCases();
  checkShadeAgrees();
  checkShadeAnswersForTheHandedP();
  return checkSummary("shadowstart: the rule is exact in each case and shade's occluder receives it");
}
