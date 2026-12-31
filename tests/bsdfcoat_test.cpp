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
 * gman::BSDF's coat lobe. A coat evaluates tint * F(wo . h) * g, F the
 * unpolarized Fresnel reflectance of an interface from index 1 into eta, h the
 * half vector of wo and wi and g the f of a unit GGX lobe, so its f is
 * reciprocal. It scales every lobe added before it by 1 - tint * F(wo . n) per
 * channel and no lobe added after it. For eta from 1 to 3 a closure that
 * reflects and transmits at most 1 beneath a coat returns at most 1.001. A coat
 * does not enter the summaries.
 * sample() picks a coat with probability proportional to mean(tint) *
 * F(wo . n), and pdf mixes the lobes with that same probability.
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
#include "gmanreal.h"
#include "gmansampling.h"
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
constexpr double kReciprocityTolerance = 2e-5;
constexpr double kAlbedoCeiling = 1.001;
constexpr double kDegreesPerHalfTurn = 180.0;

constexpr double kAnglesDegrees[] = {0.0, 45.0, 75.0, 89.0};
constexpr RtFloat kEtas[] = {1.5f, 1.33f};
constexpr RtFloat kCoatEta = 1.5f;
constexpr RtFloat kCoatAlpha = 0.3f;
constexpr RtFloat kAlbedoAlphas[] = {gman::BSDF::kMinGGXAlpha, 0.25f, 1.0f};
constexpr RtFloat kNotANumber = std::numeric_limits<RtFloat>::quiet_NaN();
constexpr RtFloat kReuseU1[] = {0.1f, 0.99f};
constexpr RtFloat kReuseU2[] = {0.3f, 0.7f};
constexpr double kGrazingDegrees = 89.0;
constexpr double kHeadOnDegrees = 0.0;
constexpr double kReciprocityCosines[] = {0.03, 0.1, 0.35, 0.7, 1.0};
constexpr double kReciprocityAzimuths[] = {0.0, 70.0, 180.0};
constexpr gman::Real kSubUnitEta = 0.5f;
constexpr gman::Real kSubUnitAlpha = 0.2f;
constexpr double kSubUnitCosine = 0.9;
// The eta, alpha and view cosine of the largest excess over 1 for eta from 1 to 3.
constexpr gman::Real kExcessEta = 1.33f;
constexpr gman::Real kExcessAlpha = 0.1f;
constexpr double kExcessCosine = 0.68;

constexpr std::uint32_t kDimCoatedAlbedo = 0u;
constexpr std::uint32_t kDimUnitGgxAlbedo = 100u;
constexpr std::uint32_t kDimLayeredAlbedo = 200u;
constexpr std::uint32_t kDimReports = 300u;
constexpr std::uint32_t kDimDeltaReports = 400u;
constexpr std::uint32_t kDimPaired = 500u;
constexpr std::uint32_t kDimSelection = 600u;
constexpr std::uint32_t kDimExcessAlbedo = 700u;
constexpr std::uint32_t kDimSubUnitAlbedo = 800u;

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

RtFloat absCosine(gman::BSDF const& closure, GMANVector const& w) { return std::fabs(closure.shadingNormal().dot(w)); }

// The cosine of wo against the half vector of wo and wi.
double cosAgainstHalfVector(GMANVector const& wo, GMANVector const& wi) {
  const auto x = static_cast<double>(wo.getX()) + wi.getX();
  const auto y = static_cast<double>(wo.getY()) + wi.getY();
  const auto z = static_cast<double>(wo.getZ()) + wi.getZ();
  return (wo.getX() * x + wo.getY() * y + wo.getZ() * z) / std::sqrt(x * x + y * y + z * z);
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
  auto builder = gman::BSDFBuilder(kNormal);
  builder.addGGX(kWhite, alpha);
  return builder.build();
}

gman::BSDF coatOnly(GMANColor const& tint, RtFloat alpha, RtFloat eta) {
  auto builder = gman::BSDFBuilder(kNormal);
  builder.addCoat(tint, alpha, eta);
  return builder.build();
}

// The test directions for a wo at woDegrees: its mirror direction and three away from it.
std::vector<Polar> samplePolars(double woDegrees) {
  return {{woDegrees, kDegreesPerHalfTurn}, {20.0, 0.0}, {60.0, 90.0}, {80.0, 200.0}};
}

void checkEvalIsFresnelTimesGgx() {
  for (const auto eta : kEtas) {
    for (const auto angle : kAnglesDegrees) {
      const auto wo = direction(angle, 0.0);
      const auto coat = coatOnly(kWhite, kCoatAlpha, eta).toward(wo);
      const auto ggx = unitGgx(kCoatAlpha).toward(wo);
      auto matches = true;
      for (auto const& polar : samplePolars(angle)) {
        const auto wi = direction(polar);
        const auto fresnel = fresnelBySnell(eta, cosAgainstHalfVector(wo, wi));
        const auto expected = ggx.eval(wi) * static_cast<RtFloat>(fresnel);
        matches = matches && expected.getRed() > 0.0f && colorNearRel(coat.eval(wi), expected, kEvalTolerance);
      }
      check(matches, std::format("C1: a coat of tint 1 at eta {} evaluates F(wo . h) times a unit GGX lobe {}", eta,
                                 where(angle)));
    }
    const auto n = direction(0.0, 0.0);
    const auto ratio = static_cast<double>(coatOnly(kWhite, kCoatAlpha, eta).toward(n).eval(n).getRed()) /
                       static_cast<double>(unitGgx(kCoatAlpha).toward(n).eval(n).getRed());
    check(nearRel(ratio, fresnelFacing(eta), kEvalTolerance),
          std::format("C1: the ratio of a coat to a unit GGX lobe at wi = wo = n is ((eta - 1) / (eta + 1))^2 at "
                      "eta {}",
                      eta));
  }
}

std::vector<GMANVector> reciprocityDirections(double phi) {
  auto directions = std::vector<GMANVector>();
  for (const auto cosine : kReciprocityCosines) {
    directions.push_back(direction(std::acos(cosine) * kDegreesPerHalfTurn / std::numbers::pi, phi));
  }
  return directions;
}

void checkReciprocity() {
  for (const auto eta : kEtas) {
    const auto closure = coatOnly(kTint, kCoatAlpha, eta);
    for (const auto phi : kReciprocityAzimuths) {
      auto reciprocal = true;
      for (auto const& wo : reciprocityDirections(0.0)) {
        for (auto const& wi : reciprocityDirections(phi)) {
          const auto forward = closure.toward(wo).eval(wi) * absCosine(closure, wo);
          const auto backward = closure.toward(wi).eval(wo) * absCosine(closure, wi);
          reciprocal = reciprocal && forward.getRed() > 0.0f && colorNearRel(forward, backward, kReciprocityTolerance);
        }
      }
      check(reciprocal, std::format("C1: a coat at eta {} has f(wo, wi) equal to f(wi, wo) with wi {} degrees of "
                                    "azimuth from wo",
                                    eta, static_cast<int>(phi)));
    }
  }
}

void checkTwoSided() {
  const auto closure = coatOnly(kTint, kCoatAlpha, kCoatEta);
  for (const auto angle : kAnglesDegrees) {
    const auto woPolar = Polar{angle, 0.0};
    const auto viewAbove = closure.toward(direction(woPolar));
    const auto viewBelow = closure.toward(direction(belowNormal(woPolar)));
    auto matches = true;
    for (auto const& polar : samplePolars(angle)) {
      const auto wiAbove = direction(polar);
      const auto wiBelow = direction(belowNormal(polar));
      const auto above = viewAbove.eval(wiAbove);
      const auto below = viewBelow.eval(wiBelow);
      matches = matches && above.getRed() > 0.0f &&
                colorNearRel(above * absCosine(closure, wiBelow), below * absCosine(closure, wiAbove), kEvalTolerance);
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
    const auto referenceClosure = coatOnly(kTint, kCoatAlpha, kCoatEta);
    const auto reference = referenceClosure.toward(wo);

    auto layeredBuilder = gman::BSDFBuilder(kNormal);
    layeredBuilder.addLambert(kRho);
    layeredBuilder.addDiffuseTransmission(kTransmittance);
    layeredBuilder.addCoat(kTint, kCoatAlpha, kCoatEta);
    const auto layeredClosure = layeredBuilder.build();
    const auto layered = layeredClosure.toward(wo);
    const auto lambertPart = layered.eval(wiSame) - reference.eval(wiSame);
    const auto expectedLambert = beneath * kRho * std::numbers::inv_pi_v<RtFloat> * absCosine(layeredClosure, wiSame);
    check(colorNearRel(lambertPart, expectedLambert, kEvalTolerance),
          "C2: a Lambert lobe beneath a coat evaluates (1 - tint * F) * rho * |cos(theta_i)| / pi per channel " +
              where(angle));

    const auto transmissionPart = layered.eval(wiOpposite);
    const auto expectedTransmission =
        beneath * kTransmittance * std::numbers::inv_pi_v<RtFloat> * absCosine(layeredClosure, wiOpposite);
    check(colorNearRel(transmissionPart, expectedTransmission, kEvalTolerance),
          "C2: a diffuse transmission lobe beneath a coat evaluates (1 - tint * F) * t * |cos(theta_i)| / pi on the "
          "far side " +
              where(angle));

    auto aboveBuilder = gman::BSDFBuilder(kNormal);
    aboveBuilder.addCoat(kTint, kCoatAlpha, kCoatEta);
    aboveBuilder.addLambert(kRho);
    const auto aboveClosure = aboveBuilder.build();
    const auto afterPart = aboveClosure.toward(wo).eval(wiSame) - reference.eval(wiSame);
    check(colorNearRel(afterPart, kRho * std::numbers::inv_pi_v<RtFloat> * absCosine(aboveClosure, wiSame),
                       kEvalTolerance),
          "C2: a Lambert lobe added after a coat evaluates rho * |cos(theta_i)| / pi " + where(angle));
  }
}

struct Albedo {
  double mean;
  double error;
};

// The directional albedo of closure at wo by sample(): the mean of f * |cos(theta_i)| / pdf over i.i.d. draws, a
// failed draw counting 0.
Albedo albedoBySampling(gman::BSDF const& closure, GMANVector const& wo, std::uint32_t dimension) {
  const auto view = closure.toward(wo);
  auto values = std::vector<double>(kAlbedoDraws);
  for (auto i = std::uint32_t{0}; i < kAlbedoDraws; ++i) {
    const auto draw = view.sample(uniform(i, dimension), uniform(i, dimension + 1u));
    if (!(draw.pdf > 0.0f)) {
      continue;
    }
    values[i] = static_cast<double>(draw.weight.getRed());
  }
  const auto stats = meanStderr(values);
  return {stats.mean, stats.stderrOfMean};
}

// The mean of weight * F(wo . h) over a unit GGX lobe's draws at wo, a failed draw counting 0.
Albedo fresnelWeightedGgxAlbedo(gman::Real alpha, gman::Real eta, GMANVector const& wo, std::uint32_t dimension) {
  const auto closure = unitGgx(alpha);
  const auto view = closure.toward(wo);
  auto values = std::vector<double>(kAlbedoDraws);
  for (auto i = std::uint32_t{0}; i < kAlbedoDraws; ++i) {
    const auto draw = view.sample(uniform(i, dimension), uniform(i, dimension + 1u));
    if (!(draw.pdf > 0.0f)) {
      continue;
    }
    values[i] = draw.weight.getRed() * fresnelBySnell(eta, cosAgainstHalfVector(wo, draw.wi));
  }
  const auto stats = meanStderr(values);
  return {stats.mean, stats.stderrOfMean};
}

bool atMostCeiling(Albedo const& albedo) { return albedo.mean <= kAlbedoCeiling + kSigmaBound * albedo.error; }

GMANVector directionAtCosine(double cosine) {
  return direction(std::acos(cosine) * kDegreesPerHalfTurn / std::numbers::pi, 0.0);
}

gman::BSDF whiteUnderWhiteCoat(gman::Real alpha, gman::Real eta) {
  auto builder = gman::BSDFBuilder(kNormal);
  builder.addLambert(kWhite);
  builder.addCoat(kWhite, alpha, eta);
  return builder.build();
}

void checkAlbedo() {
  auto alphaIndex = std::uint32_t{0};
  for (const auto alpha : kAlbedoAlphas) {
    auto angleIndex = std::uint32_t{0};
    for (const auto angle : kAnglesDegrees) {
      const auto slot = 2u * (alphaIndex * 4u + angleIndex);
      const auto wo = direction(angle, 0.0);
      const auto fresnel = fresnelBySnell(kCoatEta, cosAgainstNormal(wo));
      const auto label = std::format("alpha {} {}", alpha, where(angle));

      const auto coatedAlbedo = albedoBySampling(whiteUnderWhiteCoat(alpha, kCoatEta), wo, kDimCoatedAlbedo + slot);
      const auto reflected = fresnelWeightedGgxAlbedo(alpha, kCoatEta, wo, kDimUnitGgxAlbedo + slot);
      check(atMostCeiling(coatedAlbedo),
            std::format("C3: Lambert(1) under coat(1) returns {:.4f}, at most 1.001 within 5 sigma, {}",
                        coatedAlbedo.mean, label));
      const auto expected = (1.0 - fresnel) + reflected.mean;
      const auto sigma = std::hypot(coatedAlbedo.error, reflected.error);
      checkNear(coatedAlbedo.mean, expected, sigma, kAlbedoFloor,
                std::format("C3: Lambert(1) under coat(1) returns 1 - F(wo . n) plus the mean of weight * F(wo . h) = "
                            "{:.4f}, {}",
                            expected, label));

      auto layeredBuilder = gman::BSDFBuilder(kNormal);
      layeredBuilder.addLambert(kHalf);
      layeredBuilder.addDiffuseTransmission(kHalf);
      layeredBuilder.addCoat(kWhite, alpha, kCoatEta);
      const auto layered = layeredBuilder.build();
      const auto layeredAlbedo = albedoBySampling(layered, wo, kDimLayeredAlbedo + slot);
      check(atMostCeiling(layeredAlbedo),
            std::format("C3: Lambert(0.5) and diffuse transmission(0.5) under coat(1) return {:.4f}, at most 1.001 "
                        "within 5 sigma, {}",
                        layeredAlbedo.mean, label));
      ++angleIndex;
    }
    ++alphaIndex;
  }
  const auto excess = albedoBySampling(whiteUnderWhiteCoat(kExcessAlpha, kExcessEta), directionAtCosine(kExcessCosine),
                                       kDimExcessAlbedo);
  check(atMostCeiling(excess),
        std::format("C3: Lambert(1) under coat(1) returns {:.4f}, at most 1.001 within 5 sigma, at eta {}, alpha {} "
                    "and a cosine of {}",
                    excess.mean, kExcessEta, kExcessAlpha, kExcessCosine));
  const auto subUnit = albedoBySampling(whiteUnderWhiteCoat(kSubUnitAlpha, kSubUnitEta),
                                        directionAtCosine(kSubUnitCosine), kDimSubUnitAlbedo);
  check(atMostCeiling(subUnit),
        std::format("C3: Lambert(1) under coat(1) returns {:.4f}, at most 1.001 within 5 sigma, at eta {}, alpha {} "
                    "and a cosine of {}",
                    subUnit.mean, kSubUnitEta, kSubUnitAlpha, kSubUnitCosine));
}

void checkDrawsReportEval() {
  auto closureBuilder = gman::BSDFBuilder(kNormal);
  closureBuilder.addLambert(kRho);
  closureBuilder.addDiffuseTransmission(kTransmittance);
  closureBuilder.addCoat(kTint, kCoatAlpha, kCoatEta);
  const auto closure = closureBuilder.build();
  for (const auto angle : kAnglesDegrees) {
    const auto view = closure.toward(direction(angle, 0.0));
    auto reported = true;
    auto drawn = std::uint32_t{0};
    for (auto i = std::uint32_t{0}; i < kReportDraws; ++i) {
      const auto draw = view.sample(uniform(i, kDimReports), uniform(i, kDimReports + 1u));
      if (!(draw.pdf > 0.0f)) {
        continue;
      }
      ++drawn;
      reported = reported && colorNearRel(draw.weight * draw.pdf, view.eval(draw.wi), kDrawTolerance) &&
                 nearRel(draw.pdf, view.pdf(draw.wi), kDrawTolerance);
    }
    check(reported && drawn > 0,
          std::format("C4: each of {} successful draws reports weight * pdf and pdf equal to eval and pdf at its wi {}",
                      drawn, where(angle)));
  }
}

void checkDeltaDrawsAreScaled() {
  auto closureBuilder = gman::BSDFBuilder(kNormal);
  closureBuilder.addMirror(kMirrorWeight);
  closureBuilder.addCoat(kTint, kCoatAlpha, kCoatEta);
  const auto closure = closureBuilder.build();
  for (const auto angle : kAnglesDegrees) {
    const auto wo = direction(angle, 0.0);
    const auto view = closure.toward(wo);
    const auto fresnel = fresnelBySnell(kCoatEta, cosAgainstNormal(wo));
    auto scaled = true;
    auto delta = std::uint32_t{0};
    for (auto i = std::uint32_t{0}; i < kReportDraws; ++i) {
      const auto draw = view.sample(uniform(i, kDimDeltaReports), uniform(i, kDimDeltaReports + 1u));
      if (!draw.isDelta || !(draw.pdf > 0.0f)) {
        continue;
      }
      ++delta;
      const auto coefficient = draw.weight * draw.pdf;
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
  auto wideBuilder = gman::BSDFBuilder(kNormal);
  wideBuilder.addCoat(GMANColor(1.5f, -0.2f, kNotANumber), 5.0f, 1000.0f);
  const auto wide = wideBuilder.build();
  auto const& clamped = wide.lobe(0);
  check(clamped.kind == gman::LobeKind::coat && colorExactly(clamped.weight, GMANColor(1.0f, 0.0f, 0.0f)) &&
            clamped.alpha == 1.0f && clamped.eta == 100.0f && colorExactly(clamped.transmitWeight, kBlack),
        "C5: addCoat clamps tint (1.5, -0.2, NaN) to (1, 0, 0), alpha 5 to 1 and eta 1000 to 100, with transmitWeight "
        "black");

  auto narrowBuilder = gman::BSDFBuilder(kNormal);
  narrowBuilder.addCoat(kTint, kNotANumber, kNotANumber);
  narrowBuilder.addCoat(kTint, 0.0f, 0.0f);
  narrowBuilder.addCoat(kTint, -1.0f, -2.0f);
  narrowBuilder.addCoat(kTint, 0.001f, 0.001f);
  const auto narrow = narrowBuilder.build();
  auto narrowOk = colorExactly(narrow.lobe(0).weight, kTint);
  narrowOk = narrowOk && narrow.lobe(0).alpha == gman::BSDF::kMinGGXAlpha && narrow.lobe(0).eta == 1.0f;
  narrowOk = narrowOk && narrow.lobe(1).alpha == gman::BSDF::kMinGGXAlpha && narrow.lobe(1).eta == 1.0f;
  narrowOk = narrowOk && narrow.lobe(2).alpha == gman::BSDF::kMinGGXAlpha && narrow.lobe(2).eta == 1.0f;
  narrowOk = narrowOk && narrow.lobe(3).alpha == gman::BSDF::kMinGGXAlpha && narrow.lobe(3).eta == 1.0f;
  check(narrowOk,
        "C5: addCoat maps a NaN, zero or negative alpha to kMinGGXAlpha, a NaN, zero or negative eta to 1 and "
        "eta 0.001 to 1");

  auto fullBuilder = gman::BSDFBuilder(kNormal);
  for (auto i = std::size_t{0}; i < gman::BSDF::kMaxLobes; ++i) {
    fullBuilder.addCoat(kHalf, kCoatAlpha, kCoatEta);
  }
  const auto wo = direction(45.0, 0.0);
  const auto wi = direction(45.0, kDegreesPerHalfTurn);
  const auto before = fullBuilder.build().toward(wo).eval(wi);
  auto threwLimit = false;
  try {
    fullBuilder.addCoat(kHalf, kCoatAlpha, kCoatEta);
  } catch (GMANError const& error) {
    threwLimit = error.getCode() == RIE_LIMIT;
  }
  check(threwLimit, "C5: addCoat past kMaxLobes throws GMANError with code RIE_LIMIT");
  const auto full = fullBuilder.build();
  check(full.lobeCount() == gman::BSDF::kMaxLobes && colorExactly(full.toward(wo).eval(wi), before),
        "C5: the closure is unchanged after addCoat is refused");
}

void checkEtaOne() {
  for (const auto angle : kAnglesDegrees) {
    const auto wo = direction(angle, 0.0);
    const auto peak = direction(angle, kDegreesPerHalfTurn);
    const auto offPeak = direction(40.0, 0.0);
    const auto flat = coatOnly(kWhite, kCoatAlpha, 1.0f).toward(wo).eval(peak).getRed();
    const auto ggx = unitGgx(kCoatAlpha).toward(wo).eval(peak).getRed();
    check(ggx > 0.0f && flat <= kEtaOneTolerance * ggx,
          "C5: a coat at eta 1 evaluates below 1e-6 of a unit GGX lobe's f " + where(angle));

    auto beneathBuilder = gman::BSDFBuilder(kNormal);
    beneathBuilder.addLambert(kRho);
    const auto beneath = beneathBuilder.build();
    auto coatedBuilder = beneathBuilder;
    coatedBuilder.addCoat(kWhite, kCoatAlpha, 1.0f);
    const auto coated = coatedBuilder.build();
    check(colorNearRel(coated.toward(wo).eval(offPeak), beneath.toward(wo).eval(offPeak), kEtaOneTolerance),
          "C5: the lobes beneath a coat at eta 1 evaluate as without it within 1e-6 relative " + where(angle));
  }
}

void checkSummariesIgnoreCoat() {
  auto bareBuilder = gman::BSDFBuilder(kNormal);
  bareBuilder.addLambert(kRho);
  bareBuilder.addDiffuseTransmission(kTransmittance);
  bareBuilder.addDielectric(kHalf, kTransmittance, kCoatEta);
  const auto bare = bareBuilder.build();
  auto coatedBuilder = bareBuilder;
  coatedBuilder.addCoat(kTint, kCoatAlpha, kCoatEta);
  const auto coated = coatedBuilder.build();
  const auto w = direction(45.0, 0.0);
  check(colorExactly(coated.rhoD(), bare.rhoD()), "C6: rhoD of a coated closure equals the uncoated closure's");
  check(colorExactly(coated.tauD(), bare.tauD()), "C6: tauD of a coated closure equals the uncoated closure's");
  check(colorExactly(coated.shadowTransmittance(w), bare.shadowTransmittance(w)),
        "C6: shadowTransmittance of a coated closure equals the uncoated closure's");

  auto coatFirstBuilder = gman::BSDFBuilder(kNormal);
  coatFirstBuilder.addCoat(kTint, kCoatAlpha, kCoatEta);
  coatFirstBuilder.addLambert(kRho);
  const auto coatFirst = coatFirstBuilder.build();
  auto lambertOnlyBuilder = gman::BSDFBuilder(kNormal);
  lambertOnlyBuilder.addLambert(kRho);
  const auto lambertOnly = lambertOnlyBuilder.build();
  check(colorExactly(coatFirst.rhoD(), lambertOnly.rhoD()),
        "C6: rhoD of a coat followed by a Lambert lobe equals the Lambert lobe's alone");
}

bool sameDraw(gman::BSDFDraw const& a, gman::BSDFDraw const& b) {
  if (!(a.pdf > 0.0f) || !(b.pdf > 0.0f)) {
    return !(a.pdf > 0.0f) && !(b.pdf > 0.0f);
  }
  return vectorExactly(a.wi, b.wi) && colorExactly(a.weight, b.weight) && a.pdf == b.pdf && a.isDelta == b.isDelta &&
         a.lobeIndex == b.lobeIndex;
}

void checkBlackCoatDrawsAsBlackGgx() {
  auto withCoatBuilder = gman::BSDFBuilder(kNormal);
  withCoatBuilder.addLambert(kRho);
  withCoatBuilder.addDiffuseTransmission(kTransmittance);
  withCoatBuilder.addCoat(kBlack, kCoatAlpha, kCoatEta);
  const auto withCoat = withCoatBuilder.build();
  auto withGgxBuilder = gman::BSDFBuilder(kNormal);
  withGgxBuilder.addLambert(kRho);
  withGgxBuilder.addDiffuseTransmission(kTransmittance);
  withGgxBuilder.addGGX(kBlack, kCoatAlpha);
  const auto withGgx = withGgxBuilder.build();
  for (const auto angle : kAnglesDegrees) {
    const auto wo = direction(angle, 0.0);
    const auto coatView = withCoat.toward(wo);
    const auto ggxView = withGgx.toward(wo);
    auto identical = true;
    for (auto i = std::uint32_t{0}; i < kPairedDraws; ++i) {
      const auto u1 = uniform(i, kDimPaired);
      const auto u2 = uniform(i, kDimPaired + 1u);
      identical = identical && sameDraw(coatView.sample(u1, u2), ggxView.sample(u1, u2));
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
  auto builder = gman::BSDFBuilder(kNormal);
  builder.addLambert(rho);
  return builder.build();
}

gman::BSDF lambertUnderCoat(GMANColor const& rho, GMANColor const& tint) {
  auto builder = gman::BSDFBuilder(kNormal);
  builder.addLambert(rho);
  builder.addCoat(tint, kCoatAlpha, kCoatEta);
  return builder.build();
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
    const auto aloneView = alone.toward(wo);
    const auto ggxView = ggx.toward(wo);
    auto equal = true;
    for (auto const& polar : samplePolars(angle)) {
      const auto wi = direction(polar);
      equal = equal && ggxView.pdf(wi) > 0.0f && nearRel(aloneView.pdf(wi), ggxView.pdf(wi), kEvalTolerance);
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
      const auto closureView = closure.toward(wo);
      const auto lambertView = lambert.toward(wo);
      const auto ggxView = ggx.toward(wo);
      const auto coat = coatShare(each.rho, each.tint, fresnelBySnell(kCoatEta, cosAgainstNormal(wo)));
      auto mixes = true;
      for (auto const& polar : samplePolars(angle)) {
        const auto wi = direction(polar);
        const auto expected =
            (1.0 - coat) * static_cast<double>(lambertView.pdf(wi)) + coat * static_cast<double>(ggxView.pdf(wi));
        mixes = mixes && expected > 0.0 && nearRel(closureView.pdf(wi), expected, kEvalTolerance);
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
      const auto view = closure.toward(wo);
      auto lambertDraws = std::uint32_t{0};
      for (auto i = std::uint32_t{0}; i < kSelectionDraws; ++i) {
        const auto draw = view.sample(uniform(i, dimension), uniform(i, dimension + 1u));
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
  auto closureBuilder = gman::BSDFBuilder(kNormal);
  closureBuilder.addMirror(kMirrorWeight);
  closureBuilder.addCoat(kTint, kCoatAlpha, kCoatEta);
  const auto closure = closureBuilder.build();
  for (const auto angle : kAnglesDegrees) {
    const auto wo = direction(angle, 0.0);
    const auto view = closure.toward(wo);
    const auto coat = coatShare(kMirrorWeight, kTint, fresnelBySnell(kCoatEta, cosAgainstNormal(wo)));
    auto reported = true;
    auto delta = std::uint32_t{0};
    for (auto i = std::uint32_t{0}; i < kReportDraws; ++i) {
      const auto draw = view.sample(uniform(i, kDimDeltaReports), uniform(i, kDimDeltaReports + 1u));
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

struct AnswersAtWo {
  GMANColor eval;
  RtFloat pdf;
  std::vector<gman::BSDFDraw> draws;
};

AnswersAtWo answersAt(gman::BSDF const& closure, GMANVector const& wo, GMANVector const& wi) {
  const auto view = closure.toward(wo);
  auto answers = AnswersAtWo{view.eval(wi), view.pdf(wi), {}};
  for (const auto u1 : kReuseU1) {
    for (const auto u2 : kReuseU2) {
      answers.draws.push_back(view.sample(u1, u2));
    }
  }
  return answers;
}

bool sameAnswers(AnswersAtWo const& a, AnswersAtWo const& b) {
  auto same = colorExactly(a.eval, b.eval) && a.pdf == b.pdf && a.draws.size() == b.draws.size();
  for (auto i = std::size_t{0}; same && i < a.draws.size(); ++i) {
    same = sameDraw(a.draws[i], b.draws[i]);
  }
  return same;
}

void checkAnswersFollowEachCallsWo() {
  const auto closure = lambertUnderCoat(kHalf, kHalf);
  const auto lambert = lambertAlone(kHalf);
  const auto ggx = unitGgx(kCoatAlpha);
  const auto wi = direction(60.0, 90.0);

  const auto grazing = direction(kGrazingDegrees, 0.0);
  const auto headOn = direction(kHeadOnDegrees, 0.0);
  const auto first = answersAt(closure, grazing, wi);
  const auto middle = answersAt(closure, headOn, wi);
  const auto last = answersAt(closure, grazing, wi);

  struct Visit {
    GMANVector const& wo;
    AnswersAtWo const& answers;
    double degrees;
  };
  for (auto const& visit : {Visit{grazing, first, kGrazingDegrees}, Visit{headOn, middle, kHeadOnDegrees},
                            Visit{grazing, last, kGrazingDegrees}}) {
    const auto wo = visit.wo;
    const auto view = closure.toward(wo);
    const auto lambertView = lambert.toward(wo);
    const auto ggxView = ggx.toward(wo);
    const auto fresnel = fresnelBySnell(kCoatEta, cosAgainstNormal(wo));
    const auto beneath = 1.0 - channelMean(kHalf) * fresnel;
    const auto reflectance = fresnelBySnell(kCoatEta, cosAgainstHalfVector(wo, wi));
    const auto expectedEval = beneath * static_cast<double>(lambertView.eval(wi).getRed()) +
                              channelMean(kHalf) * reflectance * static_cast<double>(ggxView.eval(wi).getRed());
    check(nearRel(visit.answers.eval.getRed(), expectedEval, kEvalTolerance),
          "a coated closure evaluates F and the beneath factor of the call's own wo " + where(visit.degrees));

    const auto coat = coatShare(kHalf, kHalf, fresnel);
    const auto expectedPdf =
        (1.0 - coat) * static_cast<double>(lambertView.pdf(wi)) + coat * static_cast<double>(ggxView.pdf(wi));
    check(nearRel(visit.answers.pdf, expectedPdf, kEvalTolerance),
          "a coated closure mixes its lobes at the selection weights of the call's own wo " + where(visit.degrees));

    auto reported = true;
    auto drawn = std::uint32_t{0};
    for (auto const& draw : visit.answers.draws) {
      if (!(draw.pdf > 0.0f)) {
        continue;
      }
      ++drawn;
      reported = reported && colorNearRel(draw.weight * draw.pdf, view.eval(draw.wi), kDrawTolerance) &&
                 nearRel(draw.pdf, view.pdf(draw.wi), kDrawTolerance);
    }
    check(
        reported && drawn > 0,
        std::format(
            "each of {} draws reports weight * pdf and pdf equal to eval and pdf at its wi, after calls at another wo "
            "{}",
            drawn, where(visit.degrees)));
  }
  check(sameAnswers(first, last),
        "a coated closure answers a wo bit for bit the same after calls at another wo as before them");
}

} // namespace

int main() {
  checkEvalIsFresnelTimesGgx();
  checkReciprocity();
  checkTwoSided();
  checkLayering();
  checkAlbedo();
  checkDrawsReportEval();
  checkDeltaDrawsAreScaled();
  checkClamps();
  checkEtaOne();
  checkSummariesIgnoreCoat();
  checkBlackCoatDrawsAsBlackGgx();
  checkCoatAloneHasGgxDensity();
  checkPdfMixesAtFresnelWeight();
  checkSampleDrawsLambertAtFresnelWeight();
  checkDeltaDrawReportsFresnelWeightedProbability();
  checkAnswersFollowEachCallsWo();
  return checkSummary("a coat reflects through Fresnel, scales the lobes beneath it and returns at most 1.001");
}
