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
 * gman::dielectricFresnel against closed forms: the normal-incidence,
 * grazing and total-internal-reflection values, Snell's law and the
 * sine/tangent form of Fresnel's equations across a sweep, reciprocity, the
 * index-matched interface, the sign and NaN of the cosine, and GMANFresnel's
 * agreement with it.
 */

#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <string>

#include "check.h"
#include "gmanbsdf.h"
#include "gmanslapi.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

constexpr double kNormalTol = 1.0e-6;
constexpr double kSweepTol = 2.0e-5;
constexpr double kReciprocityTol = 1.0e-4;
constexpr double kConventionTol = 1.0e-5;
constexpr double kDegToRad = std::numbers::pi / 180.0;

struct IndexPair {
  double etaO;
  double etaI;
};

constexpr std::array<IndexPair, 6> kPairs = {
    {{1.0, 1.5}, {1.5, 1.0}, {1.0, 1.33}, {1.33, 1.0}, {1.0, 4.0}, {4.0, 1.0}}};

// The value a double takes as an RtFloat, so a closed form sees the operands
// the function sees.
double asRtFloat(double value) { return static_cast<double>(static_cast<RtFloat>(value)); }

std::string pairName(IndexPair const& pair) {
  return "(" + std::to_string(pair.etaO) + ", " + std::to_string(pair.etaI) + ")";
}

gman::FresnelResult fresnelOf(IndexPair const& pair, double cosine) {
  return gman::dielectricFresnel(static_cast<RtFloat>(pair.etaO), static_cast<RtFloat>(pair.etaI),
                                 static_cast<RtFloat>(cosine));
}

bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

struct Reference {
  double reflectance;
  double cosThetaT;
};

// Fresnel's equations in their sine and tangent form,
// (sin^2(a - b) / sin^2(a + b) + tan^2(a - b) / tan^2(a + b)) / 2, with b from
// Snell's law, for an incidence cosine strictly between 0 and 1. Past the
// critical angle the reflectance is 1 and the transmitted cosine 0.
Reference sineTangentForm(double etaO, double etaI, double cosine) {
  const auto a = std::acos(cosine);
  const auto sinB = etaO / etaI * std::sin(a);
  if (sinB >= 1.0) {
    return {1.0, 0.0};
  }
  const auto b = std::asin(sinB);
  const auto sinRatio = std::sin(a - b) / std::sin(a + b);
  const auto tanRatio = std::tan(a - b) / std::tan(a + b);
  return {0.5 * (sinRatio * sinRatio + tanRatio * tanRatio), std::cos(b)};
}

// Check 1: at normal incidence the reflectance is ((etaO - etaI) / (etaO +
// etaI))^2 and the transmitted ray is undeviated.
void checkNormalIncidence() {
  for (auto const& pair : kPairs) {
    const auto etaO = asRtFloat(pair.etaO);
    const auto etaI = asRtFloat(pair.etaI);
    const auto root = (etaO - etaI) / (etaO + etaI);
    const auto got = fresnelOf(pair, 1.0);
    check(near(got.reflectance, root * root, kNormalTol),
          pairName(pair) + ": normal incidence reflects ((etaO - etaI) / (etaO + etaI))^2 (got " +
              std::to_string(got.reflectance) + ")");
    check(got.cosThetaT == 1.0f, pairName(pair) + ": normal incidence transmits along the normal, cosThetaT 1");
  }
}

// Check 2: at grazing incidence the reflectance is exactly 1.
void checkGrazingIncidence() {
  const auto enter = fresnelOf({1.0, 1.5}, 0.0);
  check(enter.reflectance == 1.0f, "(1, 1.5): grazing incidence reflects exactly 1");
  const auto exit = fresnelOf({1.5, 1.0}, 0.0);
  check(exit.reflectance == 1.0f, "(1.5, 1): grazing incidence reflects exactly 1");
}

// Check 3: past the critical angle, asin(1 / 1.5) = 41.81 degrees, the
// reflectance is exactly 1 and nothing transmits.
void checkTotalInternalReflection() {
  constexpr std::array<double, 4> kCosines = {0.7, 0.5, 0.1, 0.0};
  for (const auto cosine : kCosines) {
    const auto got = fresnelOf({1.5, 1.0}, cosine);
    const auto at = " at cosine " + std::to_string(cosine);
    check(got.reflectance == 1.0f, "(1.5, 1): total internal reflection reflects exactly 1" + at);
    check(got.cosThetaT == 0.0f, "(1.5, 1): total internal reflection transmits cosThetaT exactly 0" + at);
  }
}

// Check 4: from 1 to 89 degrees, entering and exiting, cosThetaT and the
// reflectance match Fresnel's sine and tangent form in double.
void checkSnellAndClosedForm() {
  for (auto const& pair : kPairs) {
    auto badReflectance = 0;
    auto badCosThetaT = 0;
    auto count = 0;
    for (auto degrees = 1; degrees <= 89; ++degrees) {
      const auto cosine = asRtFloat(std::cos(degrees * kDegToRad));
      const auto want = sineTangentForm(asRtFloat(pair.etaO), asRtFloat(pair.etaI), cosine);
      const auto got = fresnelOf(pair, cosine);
      ++count;
      if (!near(got.reflectance, want.reflectance, kSweepTol)) {
        ++badReflectance;
      }
      if (!near(got.cosThetaT, want.cosThetaT, kSweepTol)) {
        ++badCosThetaT;
      }
    }
    check(count == 89, pairName(pair) + ": the sweep covers 1 to 89 degrees");
    check(badReflectance == 0, pairName(pair) + ": the reflectance matches the sine and tangent form within " +
                                   std::to_string(kSweepTol) + " (" + std::to_string(badReflectance) + " of " +
                                   std::to_string(count) + " differ)");
    check(badCosThetaT == 0, pairName(pair) + ": cosThetaT matches Snell's law within " + std::to_string(kSweepTol) +
                                 " (" + std::to_string(badCosThetaT) + " of " + std::to_string(count) + " differ)");
  }
}

// Check 5: F(n1, n2, cos t1) is F(n2, n1, cos t2), t2 the first call's
// transmitted angle.
void checkReciprocity() {
  for (auto const& pair : kPairs) {
    auto bad = 0;
    auto count = 0;
    for (auto step = 1; step <= 20; ++step) {
      const auto cosine = step / 20.0;
      const auto forward = fresnelOf(pair, cosine);
      if (forward.cosThetaT == 0.0f) {
        continue;
      }
      const auto backward = fresnelOf({pair.etaI, pair.etaO}, forward.cosThetaT);
      ++count;
      if (!near(forward.reflectance, backward.reflectance, kReciprocityTol)) {
        ++bad;
      }
    }
    check(count > 0, pairName(pair) + ": reciprocity has transmitting angles to compare");
    check(bad == 0, pairName(pair) +
                        ": the reflectance equals that of the reversed interface at the transmitted "
                        "angle within " +
                        std::to_string(kReciprocityTol) + " (" + std::to_string(bad) + " of " + std::to_string(count) +
                        " differ)");
  }
}

// Check 6: an index-matched interface reflects nothing and transmits
// undeviated at every angle, the cosines near 1.7e-4 and below included.
void checkIndexMatched() {
  constexpr std::array<IndexPair, 2> kMatched = {{{1.0, 1.0}, {1.5, 1.5}}};
  constexpr std::array<double, 7> kCosines = {0.0, 1.0e-5, 1.0e-4, 1.5e-4, 2.0e-4, 0.5, 1.0};
  for (auto const& pair : kMatched) {
    for (const auto cosine : kCosines) {
      const auto got = fresnelOf(pair, cosine);
      const auto at = pairName(pair) + " at cosine " + std::to_string(cosine) + ": ";
      check(got.reflectance == 0.0f,
            at + "an index-matched interface reflects exactly 0 (got " + std::to_string(got.reflectance) + ")");
      check(got.cosThetaT == static_cast<RtFloat>(cosine),
            at + "an index-matched interface transmits at the incident cosine (got " + std::to_string(got.cosThetaT) +
                ")");
    }
  }
}

// Check 7: a negated cosine returns the positive cosine's result exactly.
void checkSign() {
  constexpr std::array<double, 4> kCosines = {0.0, 0.3, 0.8, 1.0};
  for (auto const& pair : kPairs) {
    auto bad = 0;
    for (const auto cosine : kCosines) {
      const auto positive = fresnelOf(pair, cosine);
      const auto negative = fresnelOf(pair, -cosine);
      if (positive.reflectance != negative.reflectance || positive.cosThetaT != negative.cosThetaT) {
        ++bad;
      }
    }
    check(bad == 0, pairName(pair) + ": a negated cosine returns the positive cosine's result exactly");
  }
}

// Check 8: a NaN cosine yields a NaN reflectance at unequal indices and
// reflectance 0 at matched ones.
void checkNaN() {
  const auto nan = std::numeric_limits<double>::quiet_NaN();
  check(std::isnan(fresnelOf({1.0, 1.5}, nan).reflectance), "(1, 1.5): a NaN cosine yields a NaN reflectance");
  check(fresnelOf({1.5, 1.5}, nan).reflectance == 0.0f, "(1.5, 1.5): a NaN cosine at matched indices reflects 0");
}

// Check 9: GMANFresnel's eta is RSL's n1/n2, so its kr is
// dielectricFresnel(eta, 1, |i . n|) exactly and, with the indices spelled
// (1, 1 / eta), within a rounding.
void checkConventionsAgree() {
  struct Case {
    std::string label;
    double eta;
    double degrees;
  };
  const auto cases = std::array<Case, 6>{{{"entering at normal incidence", 1.0 / 1.5, 0.0},
                                          {"entering at 30 degrees", 1.0 / 1.5, 30.0},
                                          {"entering at 60 degrees", 1.0 / 1.5, 60.0},
                                          {"exiting at normal incidence", 1.5, 0.0},
                                          {"exiting at 20 degrees", 1.5, 20.0},
                                          {"exiting at 35 degrees", 1.5, 35.0}}};
  const auto n = GMANVector(0.0f, 0.0f, 1.0f);
  for (auto const& c : cases) {
    const auto radians = c.degrees * kDegToRad;
    const auto i = GMANVector(static_cast<RtFloat>(std::sin(radians)), 0.0f, static_cast<RtFloat>(-std::cos(radians)));
    const auto eta = static_cast<RtFloat>(c.eta);
    const auto cosine = std::fabs(i.dot(n));
    auto kr = RtFloat{0};
    auto kt = RtFloat{0};
    GMANFresnel(i, n, eta, kr, kt);
    const auto shared = gman::dielectricFresnel(eta, RtFloat{1}, cosine);
    check(kr == shared.reflectance, c.label + ": kr is dielectricFresnel(eta, 1, |i . n|).reflectance exactly");
    const auto spelled = gman::dielectricFresnel(RtFloat{1}, RtFloat{1} / eta, cosine);
    check(near(kr, spelled.reflectance, kConventionTol),
          c.label + ": kr is dielectricFresnel(1, 1 / eta, |i . n|).reflectance within " +
              std::to_string(kConventionTol) + " (got " + std::to_string(kr) + ", want " +
              std::to_string(spelled.reflectance) + ")");
  }
}

// Check 10: at an index-matched interface under grazing incidence, the
// six-argument GMANFresnel reports no total internal reflection, so t is
// GMANRefract's direction, not the zero vector.
void checkMatchedGrazingTransmission() {
  const auto i = GMANVector(1.0f, 0.0f, 0.0f);
  const auto n = GMANVector(0.0f, 0.0f, 1.0f);
  auto kr = RtFloat{0};
  auto kt = RtFloat{0};
  auto r = GMANVector();
  auto t = GMANVector();
  GMANFresnel(i, n, 1.0f, kr, kt, r, t);
  const auto want = GMANRefract(i, n, 1.0f);
  check(kr == 0.0f && kt == 1.0f, "eta 1 at grazing incidence: kr is 0 and kt is 1");
  check(t.getX() == want.getX() && t.getY() == want.getY() && t.getZ() == want.getZ(),
        "eta 1 at grazing incidence: the six-argument t is GMANRefract(i, n, 1) (got " + std::to_string(t.getX()) +
            ", " + std::to_string(t.getY()) + ", " + std::to_string(t.getZ()) + ")");
}

} // namespace

int main() {
  checkNormalIncidence();
  checkGrazingIncidence();
  checkTotalInternalReflection();
  checkSnellAndClosedForm();
  checkReciprocity();
  checkIndexMatched();
  checkSign();
  checkNaN();
  checkConventionsAgree();
  checkMatchedGrazingTransmission();

  return checkSummary("dielectricFresnel reads the normal-incidence, grazing and total-internal-reflection values, "
                      "Snell's law and Fresnel's equations across a sweep, reciprocity, the index-matched "
                      "interface, the sign and NaN of the cosine, and agrees with GMANFresnel's convention and "
                      "transmitted direction");
}
