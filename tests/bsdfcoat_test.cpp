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
 * gman::BSDF's coat lobe. A coat evaluates tint * F * g, F the unpolarized
 * Fresnel reflectance of an interface from index 1 into eta at |wo . n|, and
 * g the f of a unit GGX lobe. It scales every lobe added before it by
 * 1 - tint * F per channel and no lobe added after it, so a closure that
 * reflects and transmits at most 1 beneath a coat returns at most 1. A coat
 * does not enter the summaries, and withFlatCoats restores the flat GGX lobe.
 * sample() picks a coat with probability proportional to mean(tint) * F at wo,
 * and pdf mixes the lobes with that same probability.
 *
 * Each oracle is a closed form computed here: F by Snell's law and the exact
 * Fresnel equations, ((eta - 1) / (eta + 1))^2 head-on. Every statistical
 * check draws i.i.d. samples, unitFloat(sampleHash(kSeed, 0, 0, i, dimension))
 * with a distinct dimension per random number, and bounds its error by 5
 * standard errors.
 */

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <numbers>
#include <string>
#include <vector>

#include "check.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanerror.h"
#include "gmansampling.h"
#include "gmanshaderparams.h"
#include "gmanvector.h"
#include "ri.h"
#include "samplingstats.h"

namespace {

constexpr std::uint32_t kSeed = 20261217u;
constexpr std::uint32_t kAlbedoDraws = 1u << 14;
constexpr std::uint32_t kReportDraws = 512u;
constexpr std::uint32_t kPairedDraws = 64u;
constexpr std::uint32_t kSelectionDraws = 1u << 15;
constexpr std::size_t kLambertLobe = 0;

constexpr double kEvalTolerance = 1e-5;
constexpr double kDrawTolerance = 1e-6;
constexpr double kEtaOneTolerance = 1e-6;
constexpr double kSigmaBound = 5.0;
constexpr double kAlbedoFloor = 1e-4;
constexpr double kDegreesPerHalfTurn = 180.0;

constexpr double kAnglesDegrees[] = {0.0, 45.0, 75.0, 89.0};
constexpr RtFloat kEtas[] = {1.5f, 1.33f};
constexpr RtFloat kCoatEta = 1.5f;
constexpr RtFloat kCoatAlpha = 0.3f;
constexpr RtFloat kAlbedoAlphas[] = {gman::BSDF::kMinGGXAlpha, 0.25f, 1.0f};
constexpr RtFloat kNotANumber = std::numeric_limits<RtFloat>::quiet_NaN();

constexpr std::uint32_t kDimCoatedAlbedo = 0u;
constexpr std::uint32_t kDimUnitGgxAlbedo = 100u;
constexpr std::uint32_t kDimLayeredAlbedo = 200u;
constexpr std::uint32_t kDimReports = 300u;
constexpr std::uint32_t kDimDeltaReports = 400u;
constexpr std::uint32_t kDimPaired = 500u;
constexpr std::uint32_t kDimSelection = 600u;

GMANColor const kBlack(0.0f, 0.0f, 0.0f);
GMANColor const kWhite(1.0f, 1.0f, 1.0f);
GMANColor const kTint(0.9f, 0.5f, 0.2f);
GMANColor const kRho(0.6f, 0.3f, 0.8f);
GMANColor const kTransmittance(0.2f, 0.5f, 0.1f);
GMANColor const kMirrorWeight(0.8f, 0.6f, 0.4f);
GMANColor const kHalf(0.5f, 0.5f, 0.5f);

struct SelectionCase {
  GMANColor rho;
  GMANColor tint;
};

const SelectionCase kSelectionCases[] = {{kHalf, kHalf}, {kRho, kTint}};

GMANVector unit(GMANVector const& v) { return gman::normalized(v).value_or(v); }

GMANVector const kNormal = unit(GMANVector(0.3f, -0.5f, 0.8f));

RtFloat uniform(std::uint32_t index, std::uint32_t dimension) {
  return gman::unitFloat(gman::sampleHash(kSeed, 0, 0, index, dimension));
}

struct Polar {
  double theta;
  double phi;
};

GMANVector direction(Polar const& polar) {
  const auto theta = polar.theta * std::numbers::pi / kDegreesPerHalfTurn;
  const auto phi = polar.phi * std::numbers::pi / kDegreesPerHalfTurn;
  const auto local =
      GMANVector(static_cast<RtFloat>(std::sin(theta) * std::cos(phi)),
                 static_cast<RtFloat>(std::sin(theta) * std::sin(phi)), static_cast<RtFloat>(std::cos(theta)));
  return gman::tangentFrame(kNormal).toWorld(local);
}

GMANVector direction(double thetaDegrees, double phiDegrees) { return direction(Polar{thetaDegrees, phiDegrees}); }

Polar belowNormal(Polar const& polar) { return {kDegreesPerHalfTurn - polar.theta, polar.phi}; }

double cosAgainstNormal(GMANVector const& w) {
  return std::fabs(static_cast<double>(kNormal.getX()) * w.getX() + static_cast<double>(kNormal.getY()) * w.getY() +
                   static_cast<double>(kNormal.getZ()) * w.getZ());
}

bool nearRel(double value, double expected, double rel) {
  return std::fabs(value - expected) <= rel * std::max(std::fabs(value), std::fabs(expected));
}

bool colorNearRel(GMANColor const& a, GMANColor const& b, double rel) {
  return nearRel(a.getRed(), b.getRed(), rel) && nearRel(a.getGreen(), b.getGreen(), rel) &&
         nearRel(a.getBlue(), b.getBlue(), rel);
}

bool colorExactly(GMANColor const& a, GMANColor const& b) {
  return a.getRed() == b.getRed() && a.getGreen() == b.getGreen() && a.getBlue() == b.getBlue();
}

bool vectorExactly(GMANVector const& a, GMANVector const& b) {
  return a.getX() == b.getX() && a.getY() == b.getY() && a.getZ() == b.getZ();
}

std::string where(double angleDegrees) { return std::format("at {} degrees", static_cast<int>(angleDegrees)); }

// The unpolarized Fresnel reflectance of an interface from index 1 into eta, from Snell's law and the exact
// equations for the two polarizations.
double fresnelBySnell(double eta, double cosThetaO) {
  const auto sinThetaT = std::sqrt(1.0 - cosThetaO * cosThetaO) / eta;
  const auto cosThetaT = std::sqrt(1.0 - sinThetaT * sinThetaT);
  const auto rs = (cosThetaO - eta * cosThetaT) / (cosThetaO + eta * cosThetaT);
  const auto rp = (eta * cosThetaO - cosThetaT) / (eta * cosThetaO + cosThetaT);
  return 0.5 * (rs * rs + rp * rp);
}

double fresnelFacing(double eta) {
  const auto root = (eta - 1.0) / (eta + 1.0);
  return root * root;
}

gman::BSDF unitGgx(RtFloat alpha) {
  auto closure = gman::BSDF(kNormal);
  closure.addGGX(kWhite, alpha);
  return closure;
}

gman::BSDF coatOnly(GMANColor const& tint, RtFloat alpha, RtFloat eta) {
  auto closure = gman::BSDF(kNormal);
  closure.addCoat(tint, alpha, eta);
  return closure;
}

// The test directions for a wo at woDegrees: its mirror direction and three away from it.
std::vector<Polar> samplePolars(double woDegrees) {
  return {{woDegrees, kDegreesPerHalfTurn}, {20.0, 0.0}, {60.0, 90.0}, {80.0, 200.0}};
}

void checkEvalIsFresnelTimesGgx() {
  for (const auto eta : kEtas) {
    for (const auto angle : kAnglesDegrees) {
      const auto wo = direction(angle, 0.0);
      const auto coat = coatOnly(kWhite, kCoatAlpha, eta);
      const auto ggx = unitGgx(kCoatAlpha);
      const auto fresnel = fresnelBySnell(eta, cosAgainstNormal(wo));
      auto matches = true;
      for (auto const& polar : samplePolars(angle)) {
        const auto wi = direction(polar);
        const auto expected = ggx.eval(wo, wi) * static_cast<RtFloat>(fresnel);
        matches = matches && colorNearRel(coat.eval(wo, wi), expected, kEvalTolerance);
      }
      check(matches, std::format("C1: a coat of tint 1 at eta {} evaluates F {:.6f} times a unit GGX lobe {}", eta,
                                 fresnel, where(angle)));
    }
    const auto wo = direction(0.0, 0.0);
    const auto wi = direction(20.0, 0.0);
    const auto ratio = static_cast<double>(coatOnly(kWhite, kCoatAlpha, eta).eval(wo, wi).getRed()) /
                       static_cast<double>(unitGgx(kCoatAlpha).eval(wo, wi).getRed());
    check(nearRel(ratio, fresnelFacing(eta), kEvalTolerance),
          std::format("C1: the ratio of a coat to a unit GGX lobe facing the surface is ((eta - 1) / (eta + 1))^2 at "
                      "eta {}",
                      eta));
  }
}

void checkTwoSided() {
  const auto closure = coatOnly(kTint, kCoatAlpha, kCoatEta);
  for (const auto angle : kAnglesDegrees) {
    const auto woPolar = Polar{angle, 0.0};
    auto matches = true;
    for (auto const& polar : samplePolars(angle)) {
      const auto above = closure.eval(direction(woPolar), direction(polar));
      const auto below = closure.eval(direction(belowNormal(woPolar)), direction(belowNormal(polar)));
      matches = matches && above.getRed() > 0.0f && colorNearRel(above, below, kEvalTolerance);
    }
    check(matches, "C1: a coat evaluates a wo and wi below the normal as their mirror images above it " + where(angle));
  }
}

void checkLayering() {
  for (const auto angle : kAnglesDegrees) {
    const auto wo = direction(angle, 0.0);
    const auto wiSame = direction(40.0, 0.0);
    const auto wiOpposite = direction(140.0, 0.0);
    const auto fresnel = fresnelBySnell(kCoatEta, cosAgainstNormal(wo));
    const auto beneath = GMANColor(static_cast<RtFloat>(1.0 - kTint.getRed() * fresnel),
                                   static_cast<RtFloat>(1.0 - kTint.getGreen() * fresnel),
                                   static_cast<RtFloat>(1.0 - kTint.getBlue() * fresnel));
    const auto reference = coatOnly(kTint, kCoatAlpha, kCoatEta);

    auto layered = gman::BSDF(kNormal);
    layered.addLambert(kRho);
    layered.addDiffuseTransmission(kTransmittance);
    layered.addCoat(kTint, kCoatAlpha, kCoatEta);
    const auto lambertPart = layered.eval(wo, wiSame) - reference.eval(wo, wiSame);
    const auto expectedLambert = beneath * kRho * std::numbers::inv_pi_v<RtFloat>;
    check(colorNearRel(lambertPart, expectedLambert, kEvalTolerance),
          "C2: a Lambert lobe beneath a coat evaluates (1 - tint * F) * rho / pi per channel " + where(angle));

    const auto transmissionPart = layered.eval(wo, wiOpposite);
    const auto expectedTransmission = beneath * kTransmittance * std::numbers::inv_pi_v<RtFloat>;
    check(colorNearRel(transmissionPart, expectedTransmission, kEvalTolerance),
          "C2: a diffuse transmission lobe beneath a coat evaluates (1 - tint * F) * t / pi on the far side " +
              where(angle));

    auto above = gman::BSDF(kNormal);
    above.addCoat(kTint, kCoatAlpha, kCoatEta);
    above.addLambert(kRho);
    const auto afterPart = above.eval(wo, wiSame) - reference.eval(wo, wiSame);
    check(colorNearRel(afterPart, kRho * std::numbers::inv_pi_v<RtFloat>, kEvalTolerance),
          "C2: a Lambert lobe added after a coat evaluates rho / pi " + where(angle));
  }
}

struct Albedo {
  double mean;
  double error;
};

// The directional albedo of closure at wo by sample(): the mean of f * |cos(theta_i)| / pdf over i.i.d. draws, a
// failed draw counting 0.
Albedo albedoBySampling(gman::BSDF const& closure, GMANVector const& wo, std::uint32_t dimension) {
  auto values = std::vector<double>(kAlbedoDraws);
  for (auto i = std::uint32_t{0}; i < kAlbedoDraws; ++i) {
    const auto draw = closure.sample(wo, uniform(i, dimension), uniform(i, dimension + 1u));
    if (!(draw.pdf > 0.0f)) {
      continue;
    }
    values[i] = static_cast<double>(draw.f.getRed()) *
                std::fabs(static_cast<double>(closure.shadingNormal().dot(draw.wi))) / static_cast<double>(draw.pdf);
  }
  const auto stats = meanStderr(values);
  return {stats.mean, stats.stderrOfMean};
}

bool atMostOne(Albedo const& albedo) { return albedo.mean <= 1.0 + std::max(kSigmaBound * albedo.error, kAlbedoFloor); }

void checkAlbedo() {
  auto alphaIndex = std::uint32_t{0};
  for (const auto alpha : kAlbedoAlphas) {
    auto angleIndex = std::uint32_t{0};
    for (const auto angle : kAnglesDegrees) {
      const auto slot = 2u * (alphaIndex * 4u + angleIndex);
      const auto wo = direction(angle, 0.0);
      const auto fresnel = fresnelBySnell(kCoatEta, cosAgainstNormal(wo));
      const auto label = std::format("alpha {} {}", alpha, where(angle));

      auto coated = gman::BSDF(kNormal);
      coated.addLambert(kWhite);
      coated.addCoat(kWhite, alpha, kCoatEta);
      const auto coatedAlbedo = albedoBySampling(coated, wo, kDimCoatedAlbedo + slot);
      const auto ggxAlbedo = albedoBySampling(unitGgx(alpha), wo, kDimUnitGgxAlbedo + slot);
      check(atMostOne(coatedAlbedo),
            std::format("C3: Lambert(1) under coat(1) returns {:.4f}, at most 1 within 5 sigma, {}", coatedAlbedo.mean,
                        label));
      const auto expected = fresnel * ggxAlbedo.mean + (1.0 - fresnel);
      const auto sigma = std::hypot(coatedAlbedo.error, fresnel * ggxAlbedo.error);
      checkNear(coatedAlbedo.mean, expected, sigma, kAlbedoFloor,
                std::format("C3: Lambert(1) under coat(1) returns F * E + (1 - F) = {:.4f}, {}", expected, label));

      auto layered = gman::BSDF(kNormal);
      layered.addLambert(kHalf);
      layered.addDiffuseTransmission(kHalf);
      layered.addCoat(kWhite, alpha, kCoatEta);
      const auto layeredAlbedo = albedoBySampling(layered, wo, kDimLayeredAlbedo + slot);
      check(atMostOne(layeredAlbedo),
            std::format("C3: Lambert(0.5) and diffuse transmission(0.5) under coat(1) return {:.4f}, at most 1 within "
                        "5 sigma, {}",
                        layeredAlbedo.mean, label));
      ++angleIndex;
    }
    ++alphaIndex;
  }
}

void checkDrawsReportEval() {
  auto closure = gman::BSDF(kNormal);
  closure.addLambert(kRho);
  closure.addDiffuseTransmission(kTransmittance);
  closure.addCoat(kTint, kCoatAlpha, kCoatEta);
  for (const auto angle : kAnglesDegrees) {
    const auto wo = direction(angle, 0.0);
    auto reported = true;
    auto drawn = std::uint32_t{0};
    for (auto i = std::uint32_t{0}; i < kReportDraws; ++i) {
      const auto draw = closure.sample(wo, uniform(i, kDimReports), uniform(i, kDimReports + 1u));
      if (!(draw.pdf > 0.0f)) {
        continue;
      }
      ++drawn;
      reported = reported && colorNearRel(draw.f, closure.eval(wo, draw.wi), kDrawTolerance) &&
                 nearRel(draw.pdf, closure.pdf(wo, draw.wi), kDrawTolerance);
    }
    check(reported && drawn > 0,
          std::format("C4: each of {} successful draws reports f and pdf equal to eval and pdf at its wi {}", drawn,
                      where(angle)));
  }
}

void checkDeltaDrawsAreScaled() {
  auto closure = gman::BSDF(kNormal);
  closure.addMirror(kMirrorWeight);
  closure.addCoat(kTint, kCoatAlpha, kCoatEta);
  for (const auto angle : kAnglesDegrees) {
    const auto wo = direction(angle, 0.0);
    const auto fresnel = fresnelBySnell(kCoatEta, cosAgainstNormal(wo));
    auto scaled = true;
    auto delta = std::uint32_t{0};
    for (auto i = std::uint32_t{0}; i < kReportDraws; ++i) {
      const auto draw = closure.sample(wo, uniform(i, kDimDeltaReports), uniform(i, kDimDeltaReports + 1u));
      if (!draw.isDelta || !(draw.pdf > 0.0f)) {
        continue;
      }
      ++delta;
      const auto coefficient = draw.f * static_cast<RtFloat>(cosAgainstNormal(draw.wi));
      const auto expected =
          GMANColor(static_cast<RtFloat>((1.0 - kTint.getRed() * fresnel) * kMirrorWeight.getRed()),
                    static_cast<RtFloat>((1.0 - kTint.getGreen() * fresnel) * kMirrorWeight.getGreen()),
                    static_cast<RtFloat>((1.0 - kTint.getBlue() * fresnel) * kMirrorWeight.getBlue()));
      scaled = scaled && colorNearRel(coefficient, expected, kEvalTolerance);
    }
    check(scaled && delta > 0,
          std::format("C4: each of {} mirror draws beneath a coat reports its coefficient scaled by 1 - tint * F {}",
                      delta, where(angle)));
  }
}

void checkClamps() {
  auto wide = gman::BSDF(kNormal);
  wide.addCoat(GMANColor(1.5f, -0.2f, kNotANumber), 5.0f, 1000.0f);
  auto const& clamped = wide.lobe(0);
  check(clamped.kind == gman::LobeKind::coat && colorExactly(clamped.weight, GMANColor(1.0f, 0.0f, 0.0f)) &&
            clamped.alpha == 1.0f && clamped.eta == 100.0f && colorExactly(clamped.transmitWeight, kBlack),
        "C5: addCoat clamps tint (1.5, -0.2, NaN) to (1, 0, 0), alpha 5 to 1 and eta 1000 to 100, with transmitWeight "
        "black");

  auto narrow = gman::BSDF(kNormal);
  narrow.addCoat(kTint, kNotANumber, kNotANumber);
  narrow.addCoat(kTint, 0.0f, 0.0f);
  narrow.addCoat(kTint, -1.0f, -2.0f);
  narrow.addCoat(kTint, 0.001f, 0.001f);
  auto narrowOk = colorExactly(narrow.lobe(0).weight, kTint);
  narrowOk = narrowOk && narrow.lobe(0).alpha == gman::BSDF::kMinGGXAlpha && narrow.lobe(0).eta == 1.0f;
  narrowOk = narrowOk && narrow.lobe(1).alpha == gman::BSDF::kMinGGXAlpha && narrow.lobe(1).eta == 1.0f;
  narrowOk = narrowOk && narrow.lobe(2).alpha == gman::BSDF::kMinGGXAlpha && narrow.lobe(2).eta == 1.0f;
  narrowOk = narrowOk && narrow.lobe(3).alpha == gman::BSDF::kMinGGXAlpha && narrow.lobe(3).eta == 0.01f;
  check(narrowOk,
        "C5: addCoat maps a NaN, zero or negative alpha to kMinGGXAlpha, a NaN, zero or negative eta to 1 and "
        "eta 0.001 to 0.01");

  auto full = gman::BSDF(kNormal);
  for (auto i = std::size_t{0}; i < gman::BSDF::kMaxLobes; ++i) {
    full.addCoat(kHalf, kCoatAlpha, kCoatEta);
  }
  const auto wo = direction(45.0, 0.0);
  const auto wi = direction(45.0, kDegreesPerHalfTurn);
  const auto before = full.eval(wo, wi);
  auto threwLimit = false;
  try {
    full.addCoat(kHalf, kCoatAlpha, kCoatEta);
  } catch (GMANError const& error) {
    threwLimit = error.getCode() == RIE_LIMIT;
  }
  check(threwLimit, "C5: addCoat past kMaxLobes throws GMANError with code RIE_LIMIT");
  check(full.lobeCount() == gman::BSDF::kMaxLobes && colorExactly(full.eval(wo, wi), before),
        "C5: the closure is unchanged after addCoat is refused");
}

void checkEtaOne() {
  for (const auto angle : kAnglesDegrees) {
    const auto wo = direction(angle, 0.0);
    const auto peak = direction(angle, kDegreesPerHalfTurn);
    const auto offPeak = direction(40.0, 0.0);
    const auto flat = coatOnly(kWhite, kCoatAlpha, 1.0f).eval(wo, peak).getRed();
    const auto ggx = unitGgx(kCoatAlpha).eval(wo, peak).getRed();
    check(ggx > 0.0f && flat <= kEtaOneTolerance * ggx,
          "C5: a coat at eta 1 evaluates below 1e-6 of a unit GGX lobe's f " + where(angle));

    auto beneath = gman::BSDF(kNormal);
    beneath.addLambert(kRho);
    auto coated = beneath;
    coated.addCoat(kWhite, kCoatAlpha, 1.0f);
    check(colorNearRel(coated.eval(wo, offPeak), beneath.eval(wo, offPeak), kEtaOneTolerance),
          "C5: the lobes beneath a coat at eta 1 evaluate as without it within 1e-6 relative " + where(angle));
  }
}

void checkSummariesIgnoreCoat() {
  auto bare = gman::BSDF(kNormal);
  bare.addLambert(kRho);
  bare.addDiffuseTransmission(kTransmittance);
  bare.addDielectric(kHalf, kTransmittance, kCoatEta);
  auto coated = bare;
  coated.addCoat(kTint, kCoatAlpha, kCoatEta);
  const auto w = direction(45.0, 0.0);
  check(colorExactly(coated.rhoD(), bare.rhoD()), "C6: rhoD of a coated closure equals the uncoated closure's");
  check(colorExactly(coated.tauD(), bare.tauD()), "C6: tauD of a coated closure equals the uncoated closure's");
  check(colorExactly(coated.shadowTransmittance(w), bare.shadowTransmittance(w)),
        "C6: shadowTransmittance of a coated closure equals the uncoated closure's");

  auto coatFirst = gman::BSDF(kNormal);
  coatFirst.addCoat(kTint, kCoatAlpha, kCoatEta);
  coatFirst.addLambert(kRho);
  auto lambertOnly = gman::BSDF(kNormal);
  lambertOnly.addLambert(kRho);
  check(colorExactly(coatFirst.rhoD(), lambertOnly.rhoD()),
        "C6: rhoD of a coat followed by a Lambert lobe equals the Lambert lobe's alone");
}

bool sameLobe(gman::Lobe const& a, gman::Lobe const& b) {
  return a.kind == b.kind && colorExactly(a.weight, b.weight) && a.alpha == b.alpha && a.eta == b.eta &&
         colorExactly(a.transmitWeight, b.transmitWeight);
}

bool sameClosure(gman::BSDF const& a, gman::BSDF const& b) {
  if (a.lobeCount() != b.lobeCount() || !vectorExactly(a.shadingNormal(), b.shadingNormal())) {
    return false;
  }
  for (auto i = std::size_t{0}; i < a.lobeCount(); ++i) {
    if (!sameLobe(a.lobe(i), b.lobe(i))) {
      return false;
    }
  }
  return true;
}

struct FlatCase {
  GMANColor beneath;
  GMANColor tint;
};

void checkFlatCoats() {
  FlatCase const cases[] = {
      {GMANColor(0.25f, 0.2f, 0.15f), kHalf},
      {GMANColor(0.8f, 0.0f, 0.0f), kHalf},
      {GMANColor(0.9f, 0.4f, 0.1f), GMANColor(0.5f, 0.9f, 1.0f)},
      {kWhite, kHalf},
      {kHalf, kBlack},
      {GMANColor(0.5f, 0.5f, 0.5f), GMANColor(1.0f, 0.5f, 0.0f)},
  };
  auto plasticOk = true;
  auto translucentOk = true;
  for (auto const& each : cases) {
    auto coatedPlastic = gman::BSDF(kNormal);
    coatedPlastic.addLambert(each.beneath);
    coatedPlastic.addCoat(each.tint, kCoatAlpha, kCoatEta);
    const auto k = gmanshader::ggxHeadroom(each.beneath, each.tint);
    auto flatPlastic = gman::BSDF(kNormal);
    flatPlastic.addLambert(each.beneath);
    flatPlastic.addGGX(GMANColor(k * each.tint.getRed(), k * each.tint.getGreen(), k * each.tint.getBlue()),
                       kCoatAlpha);
    plasticOk = plasticOk && sameClosure(coatedPlastic.withFlatCoats(), flatPlastic);

    auto coatedTranslucent = gman::BSDF(kNormal);
    coatedTranslucent.addLambert(each.beneath);
    coatedTranslucent.addDiffuseTransmission(kTransmittance);
    coatedTranslucent.addCoat(each.tint, kCoatAlpha, kCoatEta);
    const auto sum = gmanshader::clampAlbedo(each.beneath + kTransmittance);
    const auto translucentK = gmanshader::ggxHeadroom(sum, each.tint);
    auto flatTranslucent = gman::BSDF(kNormal);
    flatTranslucent.addLambert(each.beneath);
    flatTranslucent.addDiffuseTransmission(kTransmittance);
    flatTranslucent.addGGX(each.tint * translucentK, kCoatAlpha);
    translucentOk = translucentOk && sameClosure(coatedTranslucent.withFlatCoats(), flatTranslucent);
  }
  check(plasticOk,
        "C7: Lambert(d) under coat(s) flattens to Lambert(d) then GGX(ggxHeadroom(d, s) * s), lobe for lobe");
  check(translucentOk,
        "C7: Lambert(d) and diffuse transmission(t) under coat(s) flatten to translucent's closure, lobe for lobe");

  auto uncoated = gman::BSDF(kNormal);
  uncoated.addLambert(kRho);
  uncoated.addDiffuseTransmission(kTransmittance);
  uncoated.addMirror(kHalf);
  uncoated.addGGX(kHalf, kCoatAlpha);
  uncoated.addDielectric(kHalf, kTransmittance, kCoatEta);
  check(sameClosure(uncoated.withFlatCoats(), uncoated), "C7: a closure without a coat comes back unchanged");

  auto tilted = gman::BSDF(GMANVector(0.3f, -0.5f, 0.8f));
  tilted.addCoat(kTint, kCoatAlpha, kCoatEta);
  check(vectorExactly(tilted.withFlatCoats().shadingNormal(), tilted.shadingNormal()),
        "C7: the flattened closure's shadingNormal is bit-equal to the input's");

  auto twoCoats = gman::BSDF(kNormal);
  twoCoats.addLambert(kRho);
  twoCoats.addCoat(kHalf, kCoatAlpha, kCoatEta);
  twoCoats.addCoat(kHalf, kCoatAlpha, kCoatEta);
  const auto flatTwo = twoCoats.withFlatCoats();
  auto sums = GMANColor(0.0f, 0.0f, 0.0f);
  for (auto i = std::size_t{0}; i < flatTwo.lobeCount(); ++i) {
    sums = sums + flatTwo.lobe(i).weight;
  }
  check(flatTwo.lobeCount() == 3 && flatTwo.lobe(1).kind == gman::LobeKind::ggx &&
            flatTwo.lobe(2).kind == gman::LobeKind::ggx && sums.getRed() <= 1.0f && sums.getGreen() <= 1.0f &&
            sums.getBlue() <= 1.0f,
        "C7: two coats flatten to two GGX lobes whose weights and the Lambert weight sum to at most 1");
}

bool sameDraw(gman::BSDFSample const& a, gman::BSDFSample const& b) {
  if (!(a.pdf > 0.0f) || !(b.pdf > 0.0f)) {
    return !(a.pdf > 0.0f) && !(b.pdf > 0.0f);
  }
  return vectorExactly(a.wi, b.wi) && colorExactly(a.f, b.f) && a.pdf == b.pdf && a.isDelta == b.isDelta &&
         a.lobeIndex == b.lobeIndex;
}

void checkBlackCoatDrawsAsBlackGgx() {
  auto withCoat = gman::BSDF(kNormal);
  withCoat.addLambert(kRho);
  withCoat.addDiffuseTransmission(kTransmittance);
  withCoat.addCoat(kBlack, kCoatAlpha, kCoatEta);
  auto withGgx = gman::BSDF(kNormal);
  withGgx.addLambert(kRho);
  withGgx.addDiffuseTransmission(kTransmittance);
  withGgx.addGGX(kBlack, kCoatAlpha);
  for (const auto angle : kAnglesDegrees) {
    const auto wo = direction(angle, 0.0);
    auto identical = true;
    for (auto i = std::uint32_t{0}; i < kPairedDraws; ++i) {
      const auto u1 = uniform(i, kDimPaired);
      const auto u2 = uniform(i, kDimPaired + 1u);
      identical = identical && sameDraw(withCoat.sample(wo, u1, u2), withGgx.sample(wo, u1, u2));
    }
    check(identical, "C8: a black-tinted coat draws exactly what a black GGX lobe in its place draws, for 64 (u1, u2) "
                     "pairs " +
                         where(angle));
  }
}

double channelMean(GMANColor const& color) {
  return (static_cast<double>(color.getRed()) + static_cast<double>(color.getGreen()) +
          static_cast<double>(color.getBlue())) /
         3.0;
}

gman::BSDF lambertAlone(GMANColor const& rho) {
  auto closure = gman::BSDF(kNormal);
  closure.addLambert(rho);
  return closure;
}

gman::BSDF lambertUnderCoat(GMANColor const& rho, GMANColor const& tint) {
  auto closure = lambertAlone(rho);
  closure.addCoat(tint, kCoatAlpha, kCoatEta);
  return closure;
}

// The probability sample() picks the coat of a closure with one other lobe of weight beneath: the mean of tint times
// F over that mean plus the other lobe's mean.
double coatShare(GMANColor const& beneath, GMANColor const& tint, double fresnel) {
  const auto coat = channelMean(tint) * fresnel;
  return coat / (channelMean(beneath) + coat);
}

void checkCoatAloneHasGgxDensity() {
  const auto alone = coatOnly(kTint, kCoatAlpha, kCoatEta);
  const auto ggx = unitGgx(kCoatAlpha);
  for (const auto angle : kAnglesDegrees) {
    const auto wo = direction(angle, 0.0);
    auto equal = true;
    for (auto const& polar : samplePolars(angle)) {
      const auto wi = direction(polar);
      equal = equal && ggx.pdf(wo, wi) > 0.0f && nearRel(alone.pdf(wo, wi), ggx.pdf(wo, wi), kEvalTolerance);
    }
    check(equal, "a coat alone has the pdf of a unit GGX lobe of its alpha, since a sole lobe is picked with "
                 "probability 1 " +
                     where(angle));
  }
}

void checkPdfMixesAtFresnelWeight() {
  for (auto const& each : kSelectionCases) {
    const auto closure = lambertUnderCoat(each.rho, each.tint);
    const auto lambert = lambertAlone(each.rho);
    const auto ggx = unitGgx(kCoatAlpha);
    for (const auto angle : kAnglesDegrees) {
      const auto wo = direction(angle, 0.0);
      const auto coat = coatShare(each.rho, each.tint, fresnelBySnell(kCoatEta, cosAgainstNormal(wo)));
      auto mixes = true;
      for (auto const& polar : samplePolars(angle)) {
        const auto wi = direction(polar);
        const auto expected =
            (1.0 - coat) * static_cast<double>(lambert.pdf(wo, wi)) + coat * static_cast<double>(ggx.pdf(wo, wi));
        mixes = mixes && expected > 0.0 && nearRel(closure.pdf(wo, wi), expected, kEvalTolerance);
      }
      check(mixes, std::format("Lambert({:.3f}) under coat({:.3f}) has pdf (1 - p_C) * pdf_Lambert + p_C * pdf_GGX at "
                               "p_C = {:.6f}, mean(tint) * F over the sum of the lobes' selection weights {}",
                               channelMean(each.rho), channelMean(each.tint), coat, where(angle)));
    }
  }
}

void checkSampleDrawsLambertAtFresnelWeight() {
  auto caseIndex = std::uint32_t{0};
  for (auto const& each : kSelectionCases) {
    const auto closure = lambertUnderCoat(each.rho, each.tint);
    for (const auto angle : kAnglesDegrees) {
      const auto wo = direction(angle, 0.0);
      const auto lambertShare = 1.0 - coatShare(each.rho, each.tint, fresnelBySnell(kCoatEta, cosAgainstNormal(wo)));
      const auto dimension = kDimSelection + 2u * caseIndex;
      auto lambertDraws = std::uint32_t{0};
      for (auto i = std::uint32_t{0}; i < kSelectionDraws; ++i) {
        const auto draw = closure.sample(wo, uniform(i, dimension), uniform(i, dimension + 1u));
        if (draw.pdf > 0.0f && draw.lobeIndex == kLambertLobe) {
          ++lambertDraws;
        }
      }
      const auto draws = static_cast<double>(kSelectionDraws);
      const auto fraction = static_cast<double>(lambertDraws) / draws;
      const auto sigma = std::sqrt(lambertShare * (1.0 - lambertShare) / draws);
      checkNear(fraction, lambertShare, sigma, 0.0,
                std::format("sample() draws the Lambert lobe of Lambert({:.3f}) under coat({:.3f}) at {:.4f} of {} "
                            "draws, p_L = {:.4f} within 5 standard errors {}",
                            channelMean(each.rho), channelMean(each.tint), fraction, kSelectionDraws, lambertShare,
                            where(angle)));
    }
    ++caseIndex;
  }
}

void checkDeltaDrawReportsFresnelWeightedProbability() {
  auto closure = gman::BSDF(kNormal);
  closure.addMirror(kMirrorWeight);
  closure.addCoat(kTint, kCoatAlpha, kCoatEta);
  for (const auto angle : kAnglesDegrees) {
    const auto wo = direction(angle, 0.0);
    const auto coat = coatShare(kMirrorWeight, kTint, fresnelBySnell(kCoatEta, cosAgainstNormal(wo)));
    auto reported = true;
    auto delta = std::uint32_t{0};
    for (auto i = std::uint32_t{0}; i < kReportDraws; ++i) {
      const auto draw = closure.sample(wo, uniform(i, kDimDeltaReports), uniform(i, kDimDeltaReports + 1u));
      if (!draw.isDelta || !(draw.pdf > 0.0f)) {
        continue;
      }
      ++delta;
      reported = reported && nearRel(draw.pdf, 1.0 - coat, kEvalTolerance);
    }
    check(reported && delta > 0,
          std::format("each of {} mirror draws beneath a coat reports pdf {:.6f}, the mirror's selection "
                      "probability m_M / (m_M + m_C * F) {}",
                      delta, 1.0 - coat, where(angle)));
  }
}

} // namespace

int main() {
  checkEvalIsFresnelTimesGgx();
  checkTwoSided();
  checkLayering();
  checkAlbedo();
  checkDrawsReportEval();
  checkDeltaDrawsAreScaled();
  checkClamps();
  checkEtaOne();
  checkSummariesIgnoreCoat();
  checkFlatCoats();
  checkBlackCoatDrawsAsBlackGgx();
  checkCoatAloneHasGgxDensity();
  checkPdfMixesAtFresnelWeight();
  checkSampleDrawsLambertAtFresnelWeight();
  checkDeltaDrawReportsFresnelWeightedProbability();
  return checkSummary("a coat reflects through Fresnel, scales the lobes beneath it, conserves energy and flattens on "
                      "request");
}
