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
 * GMANSurfaceEnv's occlusion hook. diffuse() and
 * specular() scale each non-ambient light's colour by
 * occluder->transmission(), per channel -- not one channel applied to all
 * three; ambient() ignores it, having no direction to occlude. A
 * point light reports its own distance and a unit towardLight; a distant
 * light reports RI_INFINITY, its sample()'s l having no useful length.
 *
 * occludedContribution passes the occluder env.Ng, the
 * surface's own geometric normal -- not env.N, which diffuse()/specular()
 * already faceforward and which a displacement or bump can perturb away
 * from the real surface a self-hit offset must clear.
 */

#include <cmath>
#include <string>

#include "check.h"
#include "gmancolor.h"
#include "gmanlightsourcemgr.h"
#include "gmanocclude.h"
#include "gmanowned.h"
#include "gmanpoint.h"
#include "gmanprimitive.h"
#include "gmanshaderenvironment.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

class PlainPrimitive : public GMANPrimitive {
public:
  gman::Owned<GMANPrimitive> clone() const override { return gman::make<PlainPrimitive>(*this); }
};

constexpr RtFloat kTol = 1e-5f;

bool colorNear(GMANColor const& a, GMANColor const& b, RtFloat tol) {
  return std::fabs(a.getRed() - b.getRed()) <= tol && std::fabs(a.getGreen() - b.getGreen()) <= tol &&
         std::fabs(a.getBlue() - b.getBlue()) <= tol;
}

GMANColor scaledPerChannel(GMANColor const& c, GMANColor const& by) {
  return GMANColor(c.getRed() * by.getRed(), c.getGreen() * by.getGreen(), c.getBlue() * by.getBlue());
}

// Returns a fixed transmission for every light. diffuse() and specular()
// each call transmission() once per non-ambient light per env method
// call; setPhase before each call routes what it reports into that
// phase's own Record rather than the other's, so a caller can inspect
// diffuse()'s own point/distant-light arguments after specular() has since
// run too.
class RecordingOccluder : public gman::Occluder {
public:
  enum class Phase { kDiffuse, kSpecular };

  explicit RecordingOccluder(GMANColor transmission) : transmission_(transmission) {}

  void setPhase(Phase phase) { phase_ = phase; }

  struct Record {
    GMANVector pointTowardLight;
    GMANVector ng;
    RtFloat pointDistance = -1.0f;
    RtFloat distantDistance = -1.0f;
  };
  Record const& diffuseRecord() const { return diffuseRecord_; }
  Record const& specularRecord() const { return specularRecord_; }

  GMANColor transmission(GMANLight const& light, GMANPoint const& /*P*/, GMANVector const& towardLight,
                         GMANVector const& Ng, RtFloat distance, RtFloat /*surfaceMagnitude*/) const override {
    auto& record = (phase_ == Phase::kDiffuse) ? diffuseRecord_ : specularRecord_;
    record.ng = Ng;
    if (light.getType() == GMAN_LIGHT_POINT) {
      record.pointTowardLight = towardLight;
      record.pointDistance = distance;
    } else if (light.getType() == GMAN_LIGHT_DISTANT) {
      record.distantDistance = distance;
    }
    return transmission_;
  }

private:
  GMANColor transmission_;
  Phase phase_ = Phase::kDiffuse;
  mutable Record diffuseRecord_;
  mutable Record specularRecord_;
};

// diffuse() and specular() at transmission, checked against expected --
// baseline scaled per channel by transmission -- and ambient() checked
// unchanged. Returns the occluder so the caller can inspect its recorded
// per-light arguments afterward.
RecordingOccluder checkScaledByTransmission(GMANSurfaceEnv& env, GMANVector const& n, GMANVector const& v,
                                            RtFloat roughness, GMANColor const& ambientBaseline,
                                            GMANColor const& diffuseBaseline, GMANColor const& specularBaseline,
                                            GMANColor const& transmission, std::string const& label) {
  auto occluder = RecordingOccluder(transmission);
  env.occluder = &occluder;

  check(colorNear(env.ambient(), ambientBaseline, kTol), label + ": ambient() is unchanged");

  occluder.setPhase(RecordingOccluder::Phase::kDiffuse);
  const auto diffuseResult = env.diffuse(n);
  check(colorNear(diffuseResult, scaledPerChannel(diffuseBaseline, transmission), kTol),
        label + ": diffuse() scales the baseline per channel");

  occluder.setPhase(RecordingOccluder::Phase::kSpecular);
  const auto specularResult = env.specular(n, v, roughness);
  check(colorNear(specularResult, scaledPerChannel(specularBaseline, transmission), kTol),
        label + ": specular() scales the baseline per channel");

  return occluder;
}

// check 4: occludedContribution passes Ng, not N. env.N and env.Ng are set
// to two different unit vectors here; diffuse() is called with the same
// vector env.N holds, not env.Ng, so a call recording env.Ng cannot be
// mistaken for a caller that simply passed diffuse() its own Ng.
void checkOccluderReceivesNg() {
  auto point = GMANLight(GMAN_LIGHT_POINT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(0.0f, 0.0f, 5.0f), GMANVector());

  auto env = GMANSurfaceEnv();
  env.P = GMANPoint(0.0f, 0.0f, 0.0f);
  env.lights = {&point};
  env.N = GMANNormal(0.0f, 0.0f, 1.0f);
  env.Ng = GMANNormal(1.0f, 0.0f, 0.0f);

  auto occluder = RecordingOccluder(GMANColor(1.0f, 1.0f, 1.0f));
  env.occluder = &occluder;

  const auto n = GMANVector(env.N.getX(), env.N.getY(), env.N.getZ());
  env.diffuse(n);

  RecordingOccluder::Record const& record = occluder.diffuseRecord();
  check(std::fabs(record.ng.getX() - env.Ng.getX()) <= kTol && std::fabs(record.ng.getY() - env.Ng.getY()) <= kTol &&
            std::fabs(record.ng.getZ() - env.Ng.getZ()) <= kTol,
        "check 4: occludedContribution's transmission() call receives env.Ng");
  check(std::fabs(record.ng.getX() - env.N.getX()) > kTol || std::fabs(record.ng.getY() - env.N.getY()) > kTol ||
            std::fabs(record.ng.getZ() - env.N.getZ()) > kTol,
        "check 4: the received normal differs from env.N -- N and Ng were set apart for this reason");
}

void checkTerminatorCallDefaultsToTransmission() {
  auto point = GMANLight(GMAN_LIGHT_POINT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(0.0f, 0.0f, 5.0f), GMANVector());
  const auto fixed = GMANColor(0.25f, 0.5f, 0.75f);
  auto occluder = RecordingOccluder(fixed);
  gman::Occluder const& base = occluder;
  const auto origin = PlainPrimitive();
  const auto ng = GMANVector(0.0f, 1.0f, 0.0f);

  const auto result = base.transmissionFromTerminator(point, GMANPoint(0.0f, 0.0f, 0.0f), GMANVector(0.0f, 0.0f, 1.0f),
                                                      ng, 7.0f, 3.0f, origin);

  RecordingOccluder::Record const& record = occluder.diffuseRecord();
  check(colorNear(result, fixed, kTol), "transmissionFromTerminator's default returns the occluder's transmission");
  check(std::fabs(record.ng.getY() - ng.getY()) <= kTol && std::fabs(record.ng.getX() - ng.getX()) <= kTol &&
            std::fabs(record.ng.getZ() - ng.getZ()) <= kTol && std::fabs(record.pointDistance - 7.0f) <= kTol,
        "transmissionFromTerminator's default passes transmission the Ng and distance it received");
}

// A point at the eye has no view direction, so no highlight: specular() of a
// zero view vector is black where the light, seen along the normal, lights it.
void checkSpecularWithoutAViewDirectionIsBlack() {
  auto point = GMANLight(GMAN_LIGHT_POINT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(0.0f, 0.0f, 5.0f), GMANVector());
  auto env = GMANSurfaceEnv();
  env.P = GMANPoint(0.0f, 0.0f, 0.0f);
  env.lights = {&point};
  const auto n = GMANVector(0.0f, 0.0f, 1.0f);
  constexpr RtFloat roughness = 0.5f;

  check(env.specular(n, GMANVector(0.0f, 0.0f, 1.0f), roughness).getRed() > 0.0f,
        "specular: the light highlights a point seen along the normal");
  check(colorNear(env.specular(n, GMANVector(0.0f, 0.0f, 0.0f), roughness), GMANColor(0.0f, 0.0f, 0.0f), kTol),
        "specular: a zero view vector contributes black");
}

} // namespace

int main() {
  auto ambient = GMANLight(GMAN_LIGHT_AMBIENT, GMANColor(0.2f, 0.2f, 0.2f), GMANPoint(), GMANVector());
  // direction is light -> scene; (0,0,-1) makes toward-light (0,0,1), the
  // same side as the point light below, so both pass diffuse's N.L and
  // specular's N.H gate against n = (0,0,1).
  auto distant = GMANLight(GMAN_LIGHT_DISTANT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(), GMANVector(0.0f, 0.0f, -1.0f));
  const auto pointLightPos = GMANPoint(0.0f, 0.0f, 5.0f);
  auto point = GMANLight(GMAN_LIGHT_POINT, GMANColor(1.0f, 1.0f, 1.0f), pointLightPos, GMANVector());

  auto env = GMANSurfaceEnv();
  env.P = GMANPoint(0.0f, 0.0f, 0.0f);
  env.lights = {&ambient, &distant, &point};

  const auto n = GMANVector(0.0f, 0.0f, 1.0f);
  const auto v = GMANVector(0.0f, 0.0f, 1.0f);
  constexpr RtFloat roughness = 0.5f;

  const auto ambientBaseline = env.ambient();
  const auto diffuseBaseline = env.diffuse(n);
  const auto specularBaseline = env.specular(n, v, roughness);

  check(diffuseBaseline.getRed() > 0.0f, "setup: the null-occluder diffuse baseline is lit");
  check(specularBaseline.getRed() > 0.0f, "setup: the null-occluder specular baseline is lit");

  checkScaledByTransmission(env, n, v, roughness, ambientBaseline, diffuseBaseline, specularBaseline,
                            GMANColor(1.0f, 1.0f, 1.0f), "white transmission");
  checkScaledByTransmission(env, n, v, roughness, ambientBaseline, diffuseBaseline, specularBaseline,
                            GMANColor(0.0f, 0.0f, 0.0f), "black transmission");
  checkScaledByTransmission(env, n, v, roughness, ambientBaseline, diffuseBaseline, specularBaseline,
                            GMANColor(0.5f, 0.5f, 0.5f), "half-grey transmission");
  // Non-grey: a per-channel bug that applies one channel's own value to
  // every channel (e.g. red's alone) fails this where a grey transmission
  // could not tell the difference.
  const auto nonGrey =
      checkScaledByTransmission(env, n, v, roughness, ambientBaseline, diffuseBaseline, specularBaseline,
                                GMANColor(1.0f, 0.5f, 0.0f), "non-grey transmission");

  // ---- per-light distance and direction, from diffuse()'s and
  // specular()'s own records ----
  const auto expectedTowardLight = GMANVector(0.0f, 0.0f, 1.0f);

  RecordingOccluder::Record const& diffuseRecord = nonGrey.diffuseRecord();
  check(diffuseRecord.distantDistance == RI_INFINITY,
        "distant light: diffuse()'s transmission() call receives RI_INFINITY");
  check(std::fabs(diffuseRecord.pointDistance - 5.0f) <= kTol,
        "point light: diffuse()'s transmission() call receives its own distance (5.0)");
  check(std::fabs(diffuseRecord.pointTowardLight.getX() - expectedTowardLight.getX()) <= kTol &&
            std::fabs(diffuseRecord.pointTowardLight.getY() - expectedTowardLight.getY()) <= kTol &&
            std::fabs(diffuseRecord.pointTowardLight.getZ() - expectedTowardLight.getZ()) <= kTol,
        "point light: diffuse()'s transmission() call receives a unit towardLight");

  RecordingOccluder::Record const& specularRecord = nonGrey.specularRecord();
  check(specularRecord.distantDistance == RI_INFINITY,
        "distant light: specular()'s transmission() call receives RI_INFINITY");
  check(std::fabs(specularRecord.pointDistance - 5.0f) <= kTol,
        "point light: specular()'s transmission() call receives its own distance (5.0)");
  check(std::fabs(specularRecord.pointTowardLight.getX() - expectedTowardLight.getX()) <= kTol &&
            std::fabs(specularRecord.pointTowardLight.getY() - expectedTowardLight.getY()) <= kTol &&
            std::fabs(specularRecord.pointTowardLight.getZ() - expectedTowardLight.getZ()) <= kTol,
        "point light: specular()'s transmission() call receives a unit towardLight");

  checkOccluderReceivesNg();
  checkTerminatorCallDefaultsToTransmission();
  checkSpecularWithoutAViewDirectionIsBlack();

  return checkSummary(
      "GMANSurfaceEnv's occlusion hook: diffuse()/specular() consult it per channel, ambient() does not");
}
