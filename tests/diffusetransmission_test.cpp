/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026 Shriraj <shriraj399@gmail.com>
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
 * gman::BSDF's diffuse transmission lobe: the five LobeKind values, f and pdf
 * on the side opposite wo, a wo below the normal, the weight clamp, the lobe
 * limit, tauD, a histogram of sample against pdf and the white-furnace energy
 * of a closure that pairs the lobe with a Lambert lobe.
 */

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <string>
#include <vector>

#include "check.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanerror.h"
#include "gmansampling.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

constexpr RtFloat kTolerance = 1.0e-6f;
constexpr RtFloat kFurnaceTolerance = 1.0e-3f;
constexpr std::size_t kFurnaceDraws = 4096;
constexpr RtFloat kFurnaceU2 = 0.37f;
constexpr RtFloat kNotANumber = std::numeric_limits<RtFloat>::quiet_NaN();

constexpr std::uint32_t kSeed = 20261216u;
constexpr std::uint32_t kHistogramDraws = 1u << 16;
constexpr std::uint32_t kHistogramDimension = 0u;
constexpr int kCosineBins = 16;
constexpr int kAzimuthBins = 8;
constexpr int kMassPoints = 8;
constexpr double kSigmaBound = 5.0;
constexpr double kMassSumTolerance = 1.0e-4;
constexpr double kMinSuccessFraction = 0.9999;
constexpr std::size_t kBelowNormalDraws = 64;
constexpr std::size_t kTransmissionLobeIndex = 1;
constexpr RtFloat kGlassEta = 1.5f;

GMANVector const kAxisNormal(0.0f, 0.0f, 1.0f);
GMANVector const kOppositeAxis(0.0f, 0.0f, -1.0f);
GMANVector const kObliqueNormal(0.3f, -0.5f, 0.8f);
GMANVector const kWoAbove(0.6f, 0.2f, 0.8f);
GMANVector const kWoBelowNormal(0.6f, 0.2f, -0.8f);
GMANColor const kTransmittance(0.4f, 0.6f, 0.8f);
GMANColor const kOutOfRange(1.5f, -0.2f, kNotANumber);
GMANColor const kOutOfRangeClamped(1.0f, 0.0f, 0.0f);
GMANColor const kSecondTransmittance(0.1f, 0.2f, 0.3f);
GMANColor const kLambertWeight(0.35f, 0.5f, 0.2f);
GMANColor const kComplementWeight(0.65f, 0.5f, 0.8f);
GMANColor const kBlack(0.0f, 0.0f, 0.0f);

bool equalColors(GMANColor const& a, GMANColor const& b) {
  return a.getRed() == b.getRed() && a.getGreen() == b.getGreen() && a.getBlue() == b.getBlue();
}

GMANVector unit(GMANVector const& v) { return gman::normalized(v).value_or(v); }

void checkLobeKindValues() {
  check(static_cast<int>(gman::LobeKind::lambert) == 0 && static_cast<int>(gman::LobeKind::ggx) == 1 &&
            static_cast<int>(gman::LobeKind::mirror) == 2 && static_cast<int>(gman::LobeKind::dielectric) == 3 &&
            static_cast<int>(gman::LobeKind::diffuseTransmission) == 4 && static_cast<int>(gman::LobeKind::coat) == 5,
        "LobeKind values are lambert 0, ggx 1, mirror 2, dielectric 3, diffuseTransmission 4 and coat 5");
}

void checkOppositeHemisphere() {
  const auto wo = kAxisNormal;
  const auto wi = kOppositeAxis;
  auto closureBuilder = gman::BSDFBuilder(kAxisNormal);
  closureBuilder.addDiffuseTransmission(kTransmittance);
  const auto closure = closureBuilder.build();

  const auto view = closure.toward(wo);
  const auto value = view.eval(wi);
  check(std::fabs(value.getRed() - kTransmittance.getRed() * std::numbers::inv_pi_v<RtFloat>) < kTolerance,
        "diffuse transmission evaluates transmittance / pi on the opposite hemisphere");
  check(view.eval(kAxisNormal).getRed() == 0.0f, "diffuse transmission evaluates black on the same hemisphere");
  check(std::fabs(view.pdf(wi) - std::numbers::inv_pi_v<RtFloat>) < kTolerance,
        "normal incidence has the cosine hemisphere density");
  check(closure.rhoD().getRed() == 0.0f, "diffuse transmission does not count as diffuse reflectance");

  const auto draw = view.sample(0.5f, 0.25f);
  check(draw.pdf > 0.0f && !draw.isDelta && draw.wi.dot(kAxisNormal) < 0.0f,
        "the transmission lobe cosine-samples below the normal");
  const auto cosine = std::fabs(draw.wi.dot(closure.shadingNormal()));
  check(std::fabs(draw.weight.getGreen() * draw.pdf -
                  kTransmittance.getGreen() * std::numbers::inv_pi_v<RtFloat> * cosine) < kTolerance * cosine,
        "the sampled transmission carries the closure evaluation");
}

void checkFurnaceEnergy() {
  auto closureBuilder = gman::BSDFBuilder(kAxisNormal);
  closureBuilder.addLambert(kLambertWeight);
  closureBuilder.addDiffuseTransmission(kComplementWeight);
  const auto closure = closureBuilder.build();

  const auto view = closure.toward(kAxisNormal);
  auto mean = GMANColor();
  auto everyDrawSucceeds = true;
  for (auto i = std::size_t{0}; i < kFurnaceDraws; ++i) {
    const auto u1 = (static_cast<RtFloat>(i) + 0.5f) / static_cast<RtFloat>(kFurnaceDraws);
    const auto draw = view.sample(u1, kFurnaceU2);
    everyDrawSucceeds = everyDrawSucceeds && draw.pdf > 0.0f;
    mean = mean + draw.weight;
  }
  mean = mean / static_cast<RtFloat>(kFurnaceDraws);
  check(everyDrawSucceeds && std::fabs(mean.getRed() - 1.0f) < kFurnaceTolerance &&
            std::fabs(mean.getGreen() - 1.0f) < kFurnaceTolerance &&
            std::fabs(mean.getBlue() - 1.0f) < kFurnaceTolerance,
        "a white furnace of draws that all succeed returns unit radiance when diffuse reflection plus transmission "
        "equals one");
}

void checkWoBelowNormal() {
  auto closureBuilder = gman::BSDFBuilder(kAxisNormal);
  closureBuilder.addDiffuseTransmission(kTransmittance);
  const auto closure = closureBuilder.build();
  const auto wo = unit(kWoBelowNormal);

  const auto view = closure.toward(wo);
  auto allSucceed = true;
  auto allAboveNormal = true;
  for (auto i = std::size_t{0}; i < kBelowNormalDraws; ++i) {
    const auto u1 = (static_cast<RtFloat>(i) + 0.5f) / static_cast<RtFloat>(kBelowNormalDraws);
    const auto draw = view.sample(u1, kFurnaceU2);
    allSucceed = allSucceed && draw.pdf > 0.0f;
    allAboveNormal = allAboveNormal && draw.wi.dot(kAxisNormal) > 0.0f;
  }
  check(allSucceed, "a wo below the normal draws a transmitted direction every time");
  check(allAboveNormal, "a wo below the normal transmits to the side above the normal");
  check(view.eval(unit(kWoAbove)).getRed() > 0.0f && view.eval(wo).getRed() == 0.0f,
        "a wo below the normal evaluates above the normal and black below it");
}

void checkWeightClamp() {
  auto closureBuilder = gman::BSDFBuilder(kAxisNormal);
  closureBuilder.addDiffuseTransmission(kOutOfRange);
  const auto closure = closureBuilder.build();
  check(equalColors(closure.lobe(0).weight, kOutOfRangeClamped),
        "addDiffuseTransmission clamps a channel above 1 to 1 and a negative or NaN channel to 0");
}

void checkLobeLimit() {
  auto closureBuilder = gman::BSDFBuilder(kAxisNormal);
  for (auto i = std::size_t{0}; i < gman::BSDF::kMaxLobes; ++i) {
    closureBuilder.addDiffuseTransmission(kTransmittance);
  }
  const auto before = closureBuilder.build().toward(kAxisNormal).eval(kOppositeAxis);

  auto threwLimit = false;
  try {
    closureBuilder.addDiffuseTransmission(kSecondTransmittance);
  } catch (GMANError const& error) {
    threwLimit = error.getCode() == RIE_LIMIT;
  }
  check(threwLimit, "addDiffuseTransmission past kMaxLobes throws GMANError with code RIE_LIMIT");
  const auto closure = closureBuilder.build();
  check(closure.lobeCount() == gman::BSDF::kMaxLobes &&
            equalColors(closure.toward(kAxisNormal).eval(kOppositeAxis), before),
        "the closure is unchanged after addDiffuseTransmission is refused");
}

void checkTauD() {
  auto lambertOnlyBuilder = gman::BSDFBuilder(kAxisNormal);
  lambertOnlyBuilder.addLambert(kLambertWeight);
  const auto lambertOnly = lambertOnlyBuilder.build();
  auto dielectricOnlyBuilder = gman::BSDFBuilder(kAxisNormal);
  dielectricOnlyBuilder.addDielectric(kComplementWeight, kLambertWeight, kGlassEta);
  const auto dielectricOnly = dielectricOnlyBuilder.build();
  check(equalColors(lambertOnly.tauD(), kBlack) && equalColors(dielectricOnly.tauD(), kBlack),
        "tauD is black for a Lambert lobe and for a dielectric lobe");

  auto mixedBuilder = gman::BSDFBuilder(kAxisNormal);
  mixedBuilder.addLambert(kLambertWeight);
  mixedBuilder.addDiffuseTransmission(kTransmittance);
  mixedBuilder.addDielectric(kComplementWeight, kLambertWeight, kGlassEta);
  mixedBuilder.addDiffuseTransmission(kSecondTransmittance);
  const auto mixed = mixedBuilder.build();
  check(equalColors(mixed.tauD(), kTransmittance + kSecondTransmittance),
        "tauD sums the diffuse transmission lobes' weights and no others");
}

struct HistogramResult {
  bool binsOk = true;
  double massSum = 0.0;
};

// Bins directions over the whole sphere in (cosTheta, phi) about the closure's normal and compares each count with
// N * mass, mass integrated from pdf by a midpoint rule of kMassPoints^2 points per bin.
HistogramResult histogram(gman::BSDF const& closure, GMANVector const& wo, std::vector<GMANVector> const& wis) {
  const auto view = closure.toward(wo);
  const auto frame = gman::tangentFrame(closure.shadingNormal());
  const auto dCos = 2.0 / kCosineBins;
  const auto dPhi = 2.0 * std::numbers::pi / kAzimuthBins;

  auto counts = std::vector<double>(kCosineBins * kAzimuthBins, 0.0);
  for (auto const& wi : wis) {
    const auto local = frame.toLocal(wi);
    auto phi = std::atan2(static_cast<double>(local.getY()), static_cast<double>(local.getX()));
    if (phi < 0.0) {
      phi += 2.0 * std::numbers::pi;
    }
    const auto cosBin = std::clamp(static_cast<int>((local.getZ() + 1.0) / dCos), 0, kCosineBins - 1);
    const auto phiBin = std::clamp(static_cast<int>(phi / dPhi), 0, kAzimuthBins - 1);
    counts[cosBin * kAzimuthBins + phiBin] += 1.0;
  }

  const auto n = static_cast<double>(wis.size());
  const auto cellArea = (dCos / kMassPoints) * (dPhi / kMassPoints);
  auto result = HistogramResult();
  for (auto i = 0; i < kCosineBins; ++i) {
    for (auto j = 0; j < kAzimuthBins; ++j) {
      auto mass = 0.0;
      for (auto a = 0; a < kMassPoints; ++a) {
        const auto cosTheta = -1.0 + (i + (a + 0.5) / kMassPoints) * dCos;
        const auto sinTheta = std::sqrt(std::max(0.0, 1.0 - cosTheta * cosTheta));
        for (auto b = 0; b < kMassPoints; ++b) {
          const auto phi = (j + (b + 0.5) / kMassPoints) * dPhi;
          const auto local = GMANVector(static_cast<RtFloat>(sinTheta * std::cos(phi)),
                                        static_cast<RtFloat>(sinTheta * std::sin(phi)), static_cast<RtFloat>(cosTheta));
          mass += static_cast<double>(view.pdf(frame.toWorld(local))) * cellArea;
        }
      }
      result.massSum += mass;
      const auto sigma = std::sqrt(n * mass * (1.0 - mass));
      result.binsOk = result.binsOk && std::fabs(counts[i * kAzimuthBins + j] - n * mass) <= kSigmaBound * sigma;
    }
  }
  return result;
}

RtFloat uniform(std::uint32_t index, std::uint32_t dimension) {
  return gman::unitFloat(gman::sampleHash(kSeed, 0, 0, index, dimension));
}

void checkSampleMatchesPdf(GMANVector const& wo, std::string const& name) {
  auto closureBuilder = gman::BSDFBuilder(kObliqueNormal);
  closureBuilder.addLambert(kLambertWeight);
  closureBuilder.addDiffuseTransmission(kComplementWeight);
  const auto closure = closureBuilder.build();

  const auto view = closure.toward(wo);
  auto wis = std::vector<GMANVector>();
  auto transmitted = std::size_t{0};
  for (auto i = std::uint32_t{0}; i < kHistogramDraws; ++i) {
    const auto draw = view.sample(uniform(i, kHistogramDimension), uniform(i, kHistogramDimension + 1u));
    if (!(draw.pdf > 0.0f)) {
      continue;
    }
    wis.push_back(draw.wi);
    if (draw.lobeIndex == kTransmissionLobeIndex) {
      ++transmitted;
    }
  }
  const auto h = histogram(closure, wo, wis);
  check(static_cast<double>(wis.size()) >= kMinSuccessFraction * kHistogramDraws,
        name + ": at least 99.99% of sample draws succeed");
  check(transmitted > 0, name + ": the transmission lobe is drawn");
  check(std::fabs(h.massSum - 1.0) <= kMassSumTolerance, name + ": the pdf's bin masses sum to 1 within 1e-4");
  check(h.binsOk, name + ": every (cosTheta, phi) bin count is within 5 sigma of N * mass");
}

} // namespace

int main() {
  checkLobeKindValues();
  checkOppositeHemisphere();
  checkFurnaceEnergy();
  checkWoBelowNormal();
  checkWeightClamp();
  checkLobeLimit();
  checkTauD();
  checkSampleMatchesPdf(unit(kWoAbove), "wo above the normal");
  checkSampleMatchesPdf(unit(kWoBelowNormal), "wo below the normal");
  return checkSummary("diffuse transmission scatters to the far hemisphere, samples as it evaluates and conserves "
                      "white-furnace energy");
}
