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
 * gman::BSDF and its Lambert lobe: energy, reciprocity, sidedness, sample
 * against pdf by histogram, lobe selection, clamping, failed draws,
 * capacity and no heap allocation. Every statistical check draws i.i.d.
 * inputs, unitFloat(sampleHash(kSeed, 0, 0, i, dimension)) with a distinct
 * dimension per random number, so its 5-sigma bound uses the real
 * standard error. The histograms take their expected mass from the
 * closure's own pdf, so they tie sample() to pdf().
 *
 * raybvhallocator.cpp's counting operator new brackets the allocation
 * check. AddressSanitizer replaces allocation below that override. A Windows
 * DLL allocates through a C runtime that differs from the test executable's.
 * In both builds the counting checks print a skip line.
 */

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <numbers>
#include <string>
#include <vector>

#include "check.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanerror.h"
#include "gmansampling.h"
#include "gmanshadingnormal.h"
#include "gmanvector.h"
#include "ri.h"
#include "samplingstats.h"
#include "sanitizer.h"

// Defined in raybvhallocator.cpp, alongside the replacement operator
// new/delete it counts.
extern long raybvhAllocationCount();

namespace {

constexpr std::uint32_t kSeed = 20260925u;

constexpr std::uint32_t kDraws = 1u << 16;
constexpr std::uint32_t kPairs = 1u << 12;
constexpr std::uint32_t kFailedDraws = 256u;
constexpr int kNoAllocCalls = 1000;

constexpr int kBins = 8;
// Midpoints per bin along each of cosTheta and phi.
constexpr int kMassPoints = 8;

constexpr double kMinSuccessFraction = 0.9999;
constexpr double kEnergyCosFloor = 1e-2;
constexpr double kEnergyRelTol = 1e-5;
constexpr double kSphereFloor = 1e-4;
constexpr double kRelTol = 1e-6;
constexpr double kAbsTol = 1e-7;
constexpr double kMassSumTol = 1e-4;
constexpr double kUnitLengthTol = 1e-5;

constexpr double kWoAnglesDegrees[] = {0.0, 60.0, 89.0, 120.0};
constexpr std::size_t kWoCount = sizeof(kWoAnglesDegrees) / sizeof(kWoAnglesDegrees[0]);
constexpr std::size_t kTwoLobeWoIndex = 1; // 60 degrees

// One pair of sampleHash dimensions per (check, closure, wo), so no two
// random numbers in this file share one.
constexpr std::uint32_t kDimEnergySample = 0u;
constexpr std::uint32_t kDimEnergySphere = 16u;
constexpr std::uint32_t kDimReciprocity = 32u;
constexpr std::uint32_t kDimSides = 40u;
constexpr std::uint32_t kDimHistogram = 48u;
constexpr std::uint32_t kDimTwoLobe = 56u;
constexpr std::uint32_t kDimFailedDraws = 60u;
constexpr std::uint32_t kDimNoAlloc = 70u;

GMANVector const kN0Unnormalized(0.3f, -0.5f, 0.8f);
GMANColor const kR(0.8f, 0.5f, 0.2f);
GMANColor const kWhite(1.0f, 1.0f, 1.0f);
GMANColor const kBlack(0.0f, 0.0f, 0.0f);
GMANColor const kR1(0.1f, 0.2f, 0.0f);
GMANColor const kR2(0.6f, 0.3f, 0.6f);
// The mean of kR1's channels over the sum of both weights' means.
constexpr double kLobe0Probability = 1.0 / 6.0;
GMANColor const kOutOfRange(1.4f, 0.2f, -0.3f);
GMANColor const kOutOfRangeClamped(1.0f, 0.2f, 0.0f);
GMANVector const kAxisNormal(0.0f, 0.0f, 1.0f);
GMANVector const kTangentWo(1.0f, 0.0f, 0.0f);

RtFloat uniform(std::uint32_t index, std::uint32_t dimension) {
  return gman::unitFloat(gman::sampleHash(kSeed, 0, 0, index, dimension));
}

GMANVector normalized(GMANVector v) {
  v = gman::normalized(v).value_or(v);
  return v;
}

GMANVector n0() { return normalized(kN0Unnormalized); }

// tangentFrame(N0).toWorld((sin(theta), 0, cos(theta))).
GMANVector woAt(double degrees) {
  const auto theta = degrees * std::numbers::pi / 180.0;
  const auto local = GMANVector(static_cast<RtFloat>(std::sin(theta)), 0.0f, static_cast<RtFloat>(std::cos(theta)));
  return gman::tangentFrame(n0()).toWorld(local);
}

// N0 flipped to wo's side.
GMANVector woNormal(GMANVector const& wo) {
  const auto n = n0();
  return n.dot(wo) < 0.0f ? -n : n;
}

double channel(GMANColor const& c, int i) {
  if (i == 0) {
    return c.getRed();
  }
  return i == 1 ? c.getGreen() : c.getBlue();
}

bool nearRel(double value, double expected, double rel) {
  return std::fabs(value - expected) <= rel * std::max(std::fabs(value), std::fabs(expected));
}

bool nearRelOrAbs(double value, double expected, double rel, double abs) {
  return nearRel(value, expected, rel) || std::fabs(value - expected) <= abs;
}

bool colorNearRel(GMANColor const& a, GMANColor const& b, double rel) {
  for (auto c = 0; c < 3; ++c) {
    if (!nearRel(channel(a, c), channel(b, c), rel)) {
      return false;
    }
  }
  return true;
}

bool colorNearRelOrAbs(GMANColor const& a, GMANColor const& b, double rel, double abs) {
  for (auto c = 0; c < 3; ++c) {
    if (!nearRelOrAbs(channel(a, c), channel(b, c), rel, abs)) {
      return false;
    }
  }
  return true;
}

bool colorExactly(GMANColor const& a, GMANColor const& b) {
  return a.getRed() == b.getRed() && a.getGreen() == b.getGreen() && a.getBlue() == b.getBlue();
}

bool enoughSuccesses(std::uint32_t successes, std::uint32_t draws) {
  return static_cast<double>(successes) >= kMinSuccessFraction * static_cast<double>(draws);
}

RtFloat absCosine(gman::BSDF const& closure, GMANVector const& w) { return std::fabs(closure.shadingNormal().dot(w)); }

gman::BSDF singleLobe(GMANVector const& normal, GMANColor const& weight) {
  auto builder = gman::BSDFBuilder(normal);
  builder.addLambert(weight);
  return builder.build();
}

gman::BSDF twoLobe() {
  auto builder = gman::BSDFBuilder(n0());
  builder.addLambert(kR1);
  builder.addLambert(kR2);
  return builder.build();
}

std::string woName(std::size_t woIndex) {
  return "wo at " + std::to_string(static_cast<int>(kWoAnglesDegrees[woIndex])) + " degrees";
}

// A sample's weight equals the lobe's weight on every draw, and a
// uniform-sphere estimate of the integral of eval, spanning both sides,
// converges to the weight.
void checkEnergy() {
  GMANColor const weights[] = {kR, kWhite};
  for (auto w = std::size_t{0}; w < 2; ++w) {
    const auto bsdf = singleLobe(n0(), weights[w]);
    const auto closureName = std::string(w == 0 ? "R" : "white");
    for (auto k = std::size_t{0}; k < kWoCount; ++k) {
      const auto wo = woAt(kWoAnglesDegrees[k]);
      const auto name = "energy, " + closureName + ", " + woName(k);
      const auto dim = kDimEnergySample + 8u * static_cast<std::uint32_t>(w) + 2u * static_cast<std::uint32_t>(k);

      const auto view = bsdf.toward(wo);
      auto successes = std::uint32_t{0};
      auto ratioOk = true;
      for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
        const auto s = view.sample(uniform(i, dim), uniform(i, dim + 1u));
        if (!(s.pdf > 0.0f)) {
          continue;
        }
        ++successes;
        const auto cosThetaI = static_cast<double>(std::fabs(n0().dot(s.wi)));
        if (cosThetaI < kEnergyCosFloor) {
          continue;
        }
        for (auto c = 0; c < 3; ++c) {
          ratioOk = ratioOk && nearRel(channel(s.weight, c), channel(weights[w], c), kEnergyRelTol);
        }
      }
      check(enoughSuccesses(successes, kDraws), name + ": at least 99.99% of sample draws succeed");
      check(ratioOk, name + ": f * |cos(theta_i)| / pdf equals the weight within 1e-5 relative");

      const auto sphereDim = kDimEnergySphere + 8u * static_cast<std::uint32_t>(w) + 2u * static_cast<std::uint32_t>(k);
      std::vector<double> terms[3];
      for (auto& t : terms) {
        t.resize(kDraws);
      }
      for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
        const auto wi = gman::uniformSphere(uniform(i, sphereDim), uniform(i, sphereDim + 1u));
        const auto answer = view.eval(wi);
        for (auto c = 0; c < 3; ++c) {
          terms[c][i] = channel(answer, c) / gman::uniformSpherePdf();
        }
      }
      for (auto c = 0; c < 3; ++c) {
        const auto stat = meanStderr(terms[c]);
        std::printf("info: %s, channel %d: sphere estimate %.6f, sigma %.6f, expected %.6f\n", name.c_str(), c,
                    stat.mean, stat.stderrOfMean, channel(weights[w], c));
        checkNear(stat.mean, channel(weights[w], c), stat.stderrOfMean, kSphereFloor,
                  name + ", channel " + std::to_string(c) +
                      ": the sphere estimate of the integral of eval * |cos(theta_i)| is the weight within 5sigma");
      }
    }
  }
}

// Reciprocity: eval(wo, wi) == eval(wi, wo).
void checkReciprocity() {
  gman::BSDF const closures[] = {singleLobe(n0(), kR), twoLobe()};
  for (auto n = std::size_t{0}; n < 2; ++n) {
    const auto dim = kDimReciprocity + 4u * static_cast<std::uint32_t>(n);
    auto ok = true;
    for (auto i = std::uint32_t{0}; i < kPairs; ++i) {
      const auto wo = gman::uniformSphere(uniform(i, dim), uniform(i, dim + 1u));
      const auto wi = gman::uniformSphere(uniform(i, dim + 2u), uniform(i, dim + 3u));
      const auto cosineO = absCosine(closures[n], wo);
      const auto cosineI = absCosine(closures[n], wi);
      ok = ok && colorNearRelOrAbs(closures[n].toward(wo).eval(wi) * cosineO, closures[n].toward(wi).eval(wo) * cosineI,
                                   kRelTol, kAbsTol * cosineO * cosineI);
    }
    check(ok, std::string("reciprocity, ") + (n == 0 ? "R" : "two-lobe") +
                  ": the view's eval at wo times |cos(theta_o)| equals its eval at wi times |cos(theta_i)| within 1e-6 "
                  "relative or 1e-7 times both cosines absolute");
  }
}

// R / pi on wo's side, black with pdf 0 on the far side, and a closure
// built at 2 * N0 answering as one built at N0.
void checkSides() {
  const auto atN0 = singleLobe(n0(), kR);
  const auto atTwiceN0 = singleLobe(n0() * 2.0f, kR);
  const auto expected = kR * static_cast<RtFloat>(std::numbers::inv_pi);

  for (auto k = std::size_t{0}; k < kWoCount; ++k) {
    const auto wo = woAt(kWoAnglesDegrees[k]);
    const auto name = "sides, " + woName(k);
    const auto dim = kDimSides + 2u * static_cast<std::uint32_t>(k);
    const auto cosThetaO = n0().dot(wo);
    const auto atN0View = atN0.toward(wo);
    const auto atTwiceN0View = atTwiceN0.toward(wo);

    auto nearSideOk = true;
    auto farSideOk = true;
    auto normalizedOk = true;
    for (auto i = std::uint32_t{0}; i < kPairs; ++i) {
      const auto wi = gman::uniformSphere(uniform(i, dim), uniform(i, dim + 1u));
      const auto side = cosThetaO * n0().dot(wi);
      const auto f = atN0View.eval(wi);
      const auto p = atN0View.pdf(wi);
      if (side > 0.0f) {
        nearSideOk = nearSideOk && colorNearRel(f, expected * absCosine(atN0, wi), kRelTol);
      } else if (side < 0.0f) {
        farSideOk = farSideOk && colorExactly(f, kBlack) && p == 0.0f;
      }
      normalizedOk = normalizedOk && colorNearRel(atTwiceN0View.eval(wi), f, kRelTol) &&
                     nearRel(atTwiceN0View.pdf(wi), p, kRelTol);
    }
    check(nearSideOk, name + ": eval on wo's side is R * |cos(theta_i)| / pi within 1e-6 relative");
    check(farSideOk, name + ": eval on the far side is black and pdf is 0");
    check(normalizedOk, name + ": a closure built at 2 * N0 answers eval and pdf as one at N0 within 1e-6 relative");
  }
}

struct HistogramResult {
  bool binsOk;
  double massSum;
  double maxDeviationSigma;
};

// Bins wis 8x8 in (cosTheta, phi) about wo's normal and compares each count
// with N * mass, mass integrated from the view's pdf by a midpoint rule of
// kMassPoints^2 points per bin.
HistogramResult histogram(gman::BSDF const& bsdf, GMANVector const& wo, std::vector<GMANVector> const& wis) {
  const auto view = bsdf.toward(wo);
  const auto frame = gman::tangentFrame(woNormal(wo));
  const auto dCos = 1.0 / kBins;
  const auto dPhi = 2.0 * std::numbers::pi / kBins;

  auto counts = std::vector<double>(kBins * kBins, 0.0);
  for (auto const& wi : wis) {
    const auto local = frame.toLocal(wi);
    auto phi = std::atan2(static_cast<double>(local.getY()), static_cast<double>(local.getX()));
    if (phi < 0.0) {
      phi += 2.0 * std::numbers::pi;
    }
    const auto cosBin = std::clamp(static_cast<int>(local.getZ() / dCos), 0, kBins - 1);
    const auto phiBin = std::clamp(static_cast<int>(phi / dPhi), 0, kBins - 1);
    counts[cosBin * kBins + phiBin] += 1.0;
  }

  const auto n = static_cast<double>(wis.size());
  const auto cellArea = (dCos / kMassPoints) * (dPhi / kMassPoints);
  auto result = HistogramResult{true, 0.0, 0.0};
  for (auto i = 0; i < kBins; ++i) {
    for (auto j = 0; j < kBins; ++j) {
      auto mass = 0.0;
      for (auto a = 0; a < kMassPoints; ++a) {
        const auto cosTheta = (i + (a + 0.5) / kMassPoints) * dCos;
        const auto sinTheta = std::sqrt(std::max(0.0, 1.0 - cosTheta * cosTheta));
        for (auto b = 0; b < kMassPoints; ++b) {
          const auto phi = (j + (b + 0.5) / kMassPoints) * dPhi;
          const auto local = GMANVector(static_cast<RtFloat>(sinTheta * std::cos(phi)),
                                        static_cast<RtFloat>(sinTheta * std::sin(phi)), static_cast<RtFloat>(cosTheta));
          mass += static_cast<double>(view.pdf(frame.toWorld(local))) * cellArea;
        }
      }
      result.massSum += mass;
      const auto expected = n * mass;
      const auto sigma = std::sqrt(n * mass * (1.0 - mass));
      const auto deviation = std::fabs(counts[i * kBins + j] - expected);
      result.binsOk = result.binsOk && deviation <= 5.0 * sigma;
      if (sigma > 0.0) {
        result.maxDeviationSigma = std::max(result.maxDeviationSigma, deviation / sigma);
      }
    }
  }
  return result;
}

// Every success lies strictly on wo's side, has unit length, is no delta,
// carries expectedLobe when one is given, and reports the closure's eval
// and pdf at its wi.
bool successHolds(gman::BSDF const& bsdf, gman::BSDFView const& view, GMANVector const& wo, gman::BSDFDraw const& s,
                  bool checkLobe, std::size_t expectedLobe) {
  const auto n = n0();
  const auto onWoSide = n.dot(wo) * n.dot(s.wi) > 0.0f;
  const auto unit = std::fabs(std::sqrt(static_cast<double>(s.wi.dot(s.wi))) - 1.0) <= kUnitLengthTol;
  const auto lobeOk = !checkLobe || s.lobeIndex == expectedLobe;
  const auto cosine = absCosine(bsdf, s.wi);
  const auto reportsEval = colorNearRelOrAbs(s.weight * s.pdf, view.eval(s.wi), kRelTol, kAbsTol * cosine);
  const auto reportsPdf = nearRelOrAbs(s.pdf, view.pdf(s.wi), kRelTol, kAbsTol);
  return onWoSide && unit && !s.isDelta && lobeOk && reportsEval && reportsPdf;
}

// sample's directions match pdf by histogram.
void checkSamplingMatchesPdf() {
  const auto bsdf = singleLobe(n0(), kR);
  for (auto k = std::size_t{0}; k < kWoCount; ++k) {
    const auto wo = woAt(kWoAnglesDegrees[k]);
    const auto name = "sampling, " + woName(k);
    const auto dim = kDimHistogram + 2u * static_cast<std::uint32_t>(k);

    const auto view = bsdf.toward(wo);
    auto wis = std::vector<GMANVector>();
    auto successesOk = true;
    for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
      const auto s = view.sample(uniform(i, dim), uniform(i, dim + 1u));
      if (!(s.pdf > 0.0f)) {
        continue;
      }
      wis.push_back(s.wi);
      successesOk = successesOk && successHolds(bsdf, view, wo, s, true, 0);
    }
    const auto h = histogram(bsdf, wo, wis);
    std::printf("info: %s: %zu successes, mass sum %.8f, largest bin deviation %.3f sigma\n", name.c_str(), wis.size(),
                h.massSum, h.maxDeviationSigma);

    check(enoughSuccesses(static_cast<std::uint32_t>(wis.size()), kDraws),
          name + ": at least 99.99% of sample draws succeed");
    check(std::fabs(h.massSum - 1.0) <= kMassSumTol, name + ": the pdf's bin masses sum to 1 within 1e-4");
    check(h.binsOk, name + ": every 8x8 (cosTheta, phi) bin count is within 5sigma of N * mass");
    check(successesOk, name + ": every success lies strictly on wo's side, has unit length, is no delta, has lobe "
                              "index 0 and reports eval and pdf at its wi");
  }
}

// Two lobes at N0, wo at 60 degrees: selection follows the weights, and
// each lobe alone samples the closure's pdf.
void checkTwoLobes() {
  const auto bsdf = twoLobe();
  const auto wo = woAt(kWoAnglesDegrees[kTwoLobeWoIndex]);
  const auto sum = kR1 + kR2;
  const auto expectedEval = sum * static_cast<RtFloat>(std::numbers::inv_pi);
  const auto view = bsdf.toward(wo);

  check(colorExactly(bsdf.rhoD(), sum), "two lobes: rhoD is R1 + R2");
  check(bsdf.lobeCount() == 2, "two lobes: lobeCount is 2");

  std::vector<GMANVector> byLobe[2];
  auto successes = std::uint32_t{0};
  auto successesOk = true;
  auto evalOk = true;
  for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
    const auto s = view.sample(uniform(i, kDimTwoLobe), uniform(i, kDimTwoLobe + 1u));
    if (!(s.pdf > 0.0f)) {
      continue;
    }
    ++successes;
    successesOk = successesOk && s.lobeIndex < 2 && successHolds(bsdf, view, wo, s, false, 0);
    evalOk = evalOk && colorNearRel(view.eval(s.wi), expectedEval * absCosine(bsdf, s.wi), kRelTol);
    if (s.lobeIndex < 2) {
      byLobe[s.lobeIndex].push_back(s.wi);
    }
  }
  check(enoughSuccesses(successes, kDraws), "two lobes: at least 99.99% of sample draws succeed");
  check(evalOk, "two lobes: eval on wo's side is (R1 + R2) * |cos(theta_i)| / pi within 1e-6 relative");
  check(successesOk, "two lobes: every success reports the closure's eval and pdf at its wi");

  const auto n = static_cast<double>(successes);
  const auto fraction = static_cast<double>(byLobe[0].size()) / n;
  const auto sigma = std::sqrt(kLobe0Probability * (1.0 - kLobe0Probability) / n);
  std::printf("info: two lobes: lobe 0 fraction %.6f against %.6f, sigma %.6f\n", fraction, kLobe0Probability, sigma);
  check(std::fabs(fraction - kLobe0Probability) <= 5.0 * sigma,
        "two lobes: the fraction of successes from lobe 0 is within 5sigma of 1/6");

  for (auto lobe = std::size_t{0}; lobe < 2; ++lobe) {
    const auto h = histogram(bsdf, wo, byLobe[lobe]);
    std::printf("info: two lobes, lobe %zu: %zu successes, largest bin deviation %.3f sigma\n", lobe,
                byLobe[lobe].size(), h.maxDeviationSigma);
    check(h.binsOk, "two lobes, lobe " + std::to_string(lobe) +
                        ": its successes alone match the closure's pdf in every 8x8 bin within 5sigma");
  }
}

bool everyDrawFails(gman::BSDF const& bsdf, GMANVector const& wo, std::uint32_t dim) {
  const auto view = bsdf.toward(wo);
  auto ok = true;
  for (auto i = std::uint32_t{0}; i < kFailedDraws; ++i) {
    const auto s = view.sample(uniform(i, dim), uniform(i, dim + 1u));
    ok = ok && s.pdf == 0.0f && colorExactly(s.weight, kBlack);
  }
  return ok;
}

// The clamp, failed draws and capacity.
void checkClampFailuresCapacity() {
  const auto wo = woAt(kWoAnglesDegrees[kTwoLobeWoIndex]);

  const auto clamped = singleLobe(n0(), kOutOfRange);
  check(clamped.lobeCount() == 1 && clamped.lobe(0).kind == gman::LobeKind::lambert &&
            colorExactly(clamped.lobe(0).weight, kOutOfRangeClamped),
        "addLambert((1.4, 0.2, -0.3)) yields one lambert lobe of weight exactly (1, 0.2, 0)");

  const auto empty = gman::BSDFBuilder(n0()).build();
  check(colorExactly(empty.rhoD(), kBlack), "a BSDF with no lobes has a black rhoD");
  check(colorExactly(empty.toward(wo).eval(wo), kBlack), "a BSDF with no lobes evaluates to black");
  check(empty.toward(wo).pdf(wo) == 0.0f, "a BSDF with no lobes has a pdf of 0");
  check(everyDrawFails(empty, wo, kDimFailedDraws), "256 draws from a BSDF with no lobes all report pdf 0");

  const auto zeroWeight = singleLobe(n0(), kBlack);
  check(everyDrawFails(zeroWeight, wo, kDimFailedDraws + 2u),
        "256 draws from a BSDF whose one lobe has weight 0 all report pdf 0");

  const auto grazing = singleLobe(kAxisNormal, kR);
  check(everyDrawFails(grazing, kTangentWo, kDimFailedDraws + 4u),
        "wo in the tangent plane answers pdf 0 from 256 draws");

  auto fullBuilder = gman::BSDFBuilder(n0());
  auto addsOk = true;
  for (auto i = std::size_t{0}; i < gman::BSDF::kMaxLobes; ++i) {
    try {
      fullBuilder.addLambert(kR);
    } catch (GMANError const&) {
      addsOk = false;
    }
  }
  check(addsOk && fullBuilder.build().lobeCount() == gman::BSDF::kMaxLobes, "kMaxLobes calls to addLambert succeed");

  auto threwLimit = false;
  try {
    fullBuilder.addLambert(kR);
  } catch (GMANError const& e) {
    threwLimit = e.getCode() == RIE_LIMIT;
  }
  check(threwLimit, "addLambert past kMaxLobes throws GMANError with code RIE_LIMIT");
  check(fullBuilder.build().lobeCount() == gman::BSDF::kMaxLobes, "a refused addLambert leaves lobeCount at kMaxLobes");
}

// Building a full closure and calling eval, pdf and sample make no heap
// allocation. The counter is first shown to see libgman's own: a refused
// addLambert builds its GMANError's message there.
void checkNoAllocation() {
  auto fullBuilder = gman::BSDFBuilder(n0());
  for (auto i = std::size_t{0}; i < gman::BSDF::kMaxLobes; ++i) {
    fullBuilder.addLambert(kR);
  }
  const auto beforeThrow = raybvhAllocationCount();
  try {
    fullBuilder.addLambert(kR);
  } catch (GMANError const&) {
  }
  const auto afterThrow = raybvhAllocationCount();

  const auto normal = n0();
  const auto wo = woAt(kWoAnglesDegrees[kTwoLobeWoIndex]);
  const auto wi = woAt(kWoAnglesDegrees[0]);
  RtFloat u1[kNoAllocCalls];
  RtFloat u2[kNoAllocCalls];
  for (auto i = 0; i < kNoAllocCalls; ++i) {
    u1[i] = uniform(static_cast<std::uint32_t>(i), kDimNoAlloc);
    u2[i] = uniform(static_cast<std::uint32_t>(i), kDimNoAlloc + 1u);
  }

  auto sink = 0.0;
  const auto before = raybvhAllocationCount();
  {
    auto builder = gman::BSDFBuilder(normal);
    for (auto i = std::size_t{0}; i < gman::BSDF::kMaxLobes; ++i) {
      builder.addLambert(kR);
    }
    const auto bsdf = builder.build();
    for (auto i = 0; i < kNoAllocCalls; ++i) {
      sink += bsdf.toward(wo).eval(wi).getRed();
    }
    for (auto i = 0; i < kNoAllocCalls; ++i) {
      sink += bsdf.toward(wo).pdf(wi);
    }
    for (auto i = 0; i < kNoAllocCalls; ++i) {
      sink += bsdf.toward(wo).sample(u1[i], u2[i]).pdf;
    }
  }
  const auto after = raybvhAllocationCount();

  check(sink > 0.0, "the counted calls answered");
  checkAllocationCount(afterThrow > beforeThrow, "the allocation count rises when libgman allocates");
  checkAllocationCount(after == before,
                       "building a kMaxLobes closure and 1000 calls each of eval, pdf and sample allocate nothing");
}

struct Vec3 {
  double x;
  double y;
  double z;
};

Vec3 toVec3(GMANVector const& v) { return {v.getX(), v.getY(), v.getZ()}; }

GMANVector toVector(Vec3 const& v) {
  return GMANVector(static_cast<RtFloat>(v.x), static_cast<RtFloat>(v.y), static_cast<RtFloat>(v.z));
}

double dot3(Vec3 const& a, Vec3 const& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

Vec3 unit3(Vec3 const& v) {
  const auto length = std::sqrt(dot3(v, v));
  return {v.x / length, v.y / length, v.z / length};
}

Vec3 scaled3(Vec3 const& v, double factor) { return {v.x * factor, v.y * factor, v.z * factor}; }

Vec3 sum3(Vec3 const& a, Vec3 const& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }

Vec3 cross3(Vec3 const& a, Vec3 const& b) {
  return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

Vec3 inPlane(double degrees, Vec3 const& along, Vec3 const& across) {
  const auto radians = degrees * std::numbers::pi / 180.0;
  return sum3(scaled3(along, std::cos(radians)), scaled3(across, std::sin(radians)));
}

double unclampedRatio(Vec3 const& base, Vec3 const& shading, Vec3 const& w) {
  const auto b = unit3(base);
  const auto s = unit3(shading);
  return dot3(b, w) / (dot3(s, w) * dot3(b, s));
}

double chiangTerm(double g) {
  if (g <= 0.0) {
    return 0.0;
  }
  if (g >= 1.0) {
    return 1.0;
  }
  return -g * g * g + g * g + g;
}

constexpr double kBumpTol = 1e-5;

Vec3 const kBumpBase{0.0, 0.0, 1.0};

void checkBumpParallel() {
  const auto shading = n0();
  const auto w = woAt(70.0);
  check(gman::bumpShadowing(shading, shading, w) == 1.0f, "bumpShadowing: a base equal to the shading normal is 1");
  check(gman::bumpShadowing(-shading, shading, w) == 1.0f, "bumpShadowing: a base opposite the shading normal is 1");
  check(gman::bumpShadowing(shading * 3.0f, shading, w) == 1.0f,
        "bumpShadowing: a base three times the shading normal's length is 1");

  const auto v = GMANVector(-0.00430628425f, -0.961476743f, 0.274852514f);
  auto twiceNormalized = v;
  twiceNormalized = gman::normalized(twiceNormalized).value_or(twiceNormalized);
  twiceNormalized = gman::normalized(twiceNormalized).value_or(twiceNormalized);
  check(twiceNormalized.getX() != v.getX() || twiceNormalized.getY() != v.getY() || twiceNormalized.getZ() != v.getZ(),
        "bumpShadowing: normalize(normalize(v)) differs from v in float");
  const auto grazing = GMANVector(-4.30628475e-08f, 0.274845451f, 0.961488426f);
  check(unclampedRatio(toVec3(v), toVec3(twiceNormalized), toVec3(grazing)) < 1.0 - 1e-3,
        "bumpShadowing: the unclamped ratio of that pair at the grazing direction falls below 1");
  check(gman::bumpShadowing(v, twiceNormalized, grazing) == 1.0f,
        "bumpShadowing: a base and its twice-normalized shading normal give 1 at a grazing direction");

  const auto leaning = Vec3{0.003, 0.0, 1.0};
  const auto low = Vec3{1.0, 0.0, 0.003};
  const auto faded = chiangTerm(unclampedRatio(kBumpBase, leaning, low));
  check(std::fabs(gman::bumpShadowing(toVector(kBumpBase), toVector(leaning), toVector(low)) - faded) <= kBumpTol,
        "bumpShadowing: a shading normal 0.17 degrees off the base still fades");
}

void checkBumpBeyondHorizon() {
  const auto shading = inPlane(30.0, {0.0, 0.0, 1.0}, {1.0, 0.0, 0.0});
  const auto w = inPlane(100.0, {0.0, 0.0, 1.0}, {1.0, 0.0, 0.0});
  check(dot3(kBumpBase, w) < 0.0 && dot3(shading, w) > 0.0, "bumpShadowing: w lies beyond the base's horizon only");
  check(gman::bumpShadowing(toVector(kBumpBase), toVector(shading), toVector(w)) == 0.0f,
        "bumpShadowing: a w beyond the base's horizon is 0");
}

void checkBumpFade() {
  const auto shading = inPlane(30.0, {0.0, 0.0, 1.0}, {1.0, 0.0, 0.0});
  const auto w = inPlane(60.0, {0.0, 0.0, 1.0}, {1.0, 0.0, 0.0});
  const auto g = unclampedRatio(kBumpBase, shading, w);
  check(g > 0.0 && g < 1.0, "bumpShadowing: the fade triple's ratio lies in (0, 1), got " + std::to_string(g));
  const auto got = static_cast<double>(gman::bumpShadowing(toVector(kBumpBase), toVector(shading), toVector(w)));
  check(std::fabs(got - chiangTerm(g)) <= kBumpTol, "bumpShadowing: the fade follows -G^3 + G^2 + G, got " +
                                                        std::to_string(got) + " vs " + std::to_string(chiangTerm(g)));
  check(got > 0.0f && got < 1.0f, "bumpShadowing: the fade lies strictly between 0 and 1");

  const auto scaledW = scaled3(w, 7.5);
  const auto gotScaled =
      static_cast<double>(gman::bumpShadowing(toVector(kBumpBase), toVector(shading), toVector(scaledW)));
  check(std::fabs(gotScaled - got) <= kBumpTol, "bumpShadowing: a w of any length gives the same term");

  const auto turned = gman::bumpShadowing(toVector(scaled3(kBumpBase, -1.0)), toVector(shading), toVector(w));
  check(std::fabs(turned - got) <= kBumpTol, "bumpShadowing: a base turned opposite gives the same term");
}

void checkBumpTiltedAway() {
  const auto shading = inPlane(-30.0, {0.0, 0.0, 1.0}, {1.0, 0.0, 0.0});
  const auto w = inPlane(45.0, {0.0, 0.0, 1.0}, {1.0, 0.0, 0.0});
  check(unclampedRatio(kBumpBase, shading, w) >= 1.0, "bumpShadowing: the tilted-away triple's ratio reaches 1");
  check(gman::bumpShadowing(toVector(kBumpBase), toVector(shading), toVector(w)) == 1.0f,
        "bumpShadowing: a shading normal tilted away from w is 1");
}

void checkBumpTurnedBase() {
  const auto shading = unit3({0.3, -0.5, 0.8});
  const auto across = unit3(cross3(shading, {0.0, 0.0, 1.0}));
  const auto out = unit3(cross3(shading, across));
  const auto base = scaled3(inPlane(0.05, shading, across), -1.0);
  const auto w = sum3(sum3(scaled3(shading, 0.01), scaled3(across, -0.5)), scaled3(out, 0.8));

  check(dot3(base, shading) < -(1.0 - 1e-6) && dot3(base, shading) > -1.0,
        "bumpShadowing: the turned base lies within 0.08 degrees of the shading normal's opposite");
  check(unclampedRatio(base, shading, w) < 1.0 - 1e-3,
        "bumpShadowing: the turned base's unclamped ratio at the grazing w falls below 1");
  check(gman::bumpShadowing(toVector(base), toVector(shading), toVector(w)) == 1.0f,
        "bumpShadowing: a base within 0.08 degrees of the shading normal's opposite is 1");
}

void checkBumpDegenerate() {
  const auto zero = GMANVector(0.0f, 0.0f, 0.0f);
  const auto tilted = GMANVector(0.3f, 0.0f, 1.0f);
  const auto w = GMANVector(0.6f, 0.2f, 0.7f);
  check(gman::bumpShadowing(zero, tilted, w) == 1.0f, "bumpShadowing: a zero base is 1");
  check(gman::bumpShadowing(tilted, zero, w) == 1.0f, "bumpShadowing: a zero shading normal is 1");
  check(gman::bumpShadowing(tilted, kAxisNormal, GMANVector(1.0f, 0.0f, 0.0f)) == 1.0f,
        "bumpShadowing: a w perpendicular to the shading normal is 1");
  check(gman::bumpShadowing(tilted, kAxisNormal, GMANVector(-1.0f, 0.0f, 0.0f)) == 1.0f,
        "bumpShadowing: a w perpendicular to the shading normal and behind the base is 1");
  check(gman::bumpShadowing(GMANVector(1.0f, 0.0f, 0.0f), kAxisNormal, GMANVector(0.2f, 0.0f, 0.9f)) == 0.0f,
        "bumpShadowing: a base perpendicular to the shading normal is 0");
}

constexpr double kReflectionFloor = 0.01;
constexpr double kPlaneTol = 1e-6;

Vec3 reflected(Vec3 const& wo, Vec3 const& n) { return sum3(scaled3(n, 2.0 * dot3(n, wo)), scaled3(wo, -1.0)); }

bool sameVector(GMANVector const& a, GMANVector const& b) {
  return a.getX() == b.getX() && a.getY() == b.getY() && a.getZ() == b.getZ();
}

void checkValidReflectionUnchanged() {
  const auto up = Vec3{0.0, 0.0, 1.0};
  const auto wo = inPlane(20.0, up, {1.0, 0.0, 0.0});
  const auto bent = inPlane(30.0, up, {1.0, 0.0, 0.0});
  check(dot3(reflected(wo, bent), up) > kReflectionFloor,
        "ensureValidReflection: the valid triple's reflection lies above Ng");
  const auto n = toVector(bent);
  check(sameVector(gman::ensureValidReflection(toVector(up), toVector(wo), n), n),
        "ensureValidReflection: a valid normal comes back bit-identical");
  const auto unnormalized = n * 3.0f;
  check(sameVector(gman::ensureValidReflection(toVector(up) * 2.0f, toVector(wo) * 5.0f, unnormalized), unnormalized),
        "ensureValidReflection: a valid normal of any length comes back bit-identical");

  const auto skimming = GMANVector(-0.5f, -0.3f, 1e-5f);
  check(sameVector(gman::ensureValidReflection(kN0Unnormalized, skimming, kN0Unnormalized), kN0Unnormalized),
        "ensureValidReflection: N equal to Ng at a grazing wo comes back bit-identical");
  check(sameVector(gman::ensureValidReflection(kN0Unnormalized, skimming, -kN0Unnormalized), -kN0Unnormalized),
        "ensureValidReflection: N opposite Ng at a grazing wo comes back bit-identical");
}

void checkValidReflectionBent() {
  const auto up = Vec3{0.0, 0.0, 1.0};
  const auto across = Vec3{1.0, 0.0, 0.0};
  const auto wo = unit3(sum3(inPlane(-50.0, up, across), {0.0, 0.3, 0.0}));
  const auto bent = inPlane(80.0, up, across);
  check(dot3(bent, wo) < 0.0, "ensureValidReflection: the invalid normal faces away from the viewer");

  const auto result = toVec3(gman::ensureValidReflection(toVector(up), toVector(wo), toVector(bent)));
  check(dot3(result, wo) > 0.0, "ensureValidReflection: the bent normal faces the viewer");
  check(std::fabs(dot3(result, result) - 1.0) <= kPlaneTol, "ensureValidReflection: the result has unit length");
  check(std::fabs(dot3(result, cross3(bent, up))) <= kPlaneTol,
        "ensureValidReflection: the result stays in the plane of the normal and Ng");
  check(dot3(result, up) > dot3(bent, up), "ensureValidReflection: the result turns toward Ng");
  const auto floor = std::fmin(0.9 * dot3(wo, up), kReflectionFloor);
  check(std::fabs(dot3(reflected(wo, result), up) - floor) <= 1e-5,
        "ensureValidReflection: the reflection sits at the floor above Ng, the least turn that clears it");
}

void checkValidReflectionGrazing() {
  const auto up = Vec3{0.0, 0.0, 1.0};
  const auto across = Vec3{1.0, 0.0, 0.0};
  const auto elevation = 0.005;
  const auto wo = Vec3{-std::sqrt(1.0 - elevation * elevation), 0.0, elevation};
  const auto bent = inPlane(40.0, up, across);
  const auto floor = 0.9 * dot3(wo, up);
  check(floor < kReflectionFloor, "ensureValidReflection: the grazing wo's floor lies below the fixed floor");
  check(dot3(reflected(wo, bent), up) < floor, "ensureValidReflection: the grazing normal is invalid");

  const auto viewAngle = std::atan2(dot3(wo, across), dot3(wo, up));
  const auto reach = std::acos(floor);
  const auto nearTilt = 0.5 * (viewAngle + reach);
  const auto farTilt = 0.5 * (viewAngle - reach);
  const auto farSolution = sum3(scaled3(up, std::cos(farTilt)), scaled3(across, std::sin(farTilt)));

  const auto result = toVec3(gman::ensureValidReflection(toVector(up), toVector(wo), toVector(bent)));
  check(std::fabs(dot3(reflected(wo, result), up) - floor) <= 1e-5,
        "ensureValidReflection: a grazing wo puts the reflection at 0.9 (wo . Ng) above Ng");
  check(dot3(result, wo) > 0.0, "ensureValidReflection: the grazing result faces the viewer");
  check(std::fabs(std::atan2(dot3(result, across), dot3(result, up)) - nearTilt) <= 1e-5,
        "ensureValidReflection: the result is the floor solution nearer the input");
  check(dot3(result, up) > dot3(farSolution, up) && dot3(result, bent) > dot3(farSolution, bent),
        "ensureValidReflection: the result turns less than the other floor solution");
}

void checkValidReflectionSides() {
  const auto up = Vec3{0.0, 0.0, 1.0};
  const auto across = Vec3{1.0, 0.0, 0.0};
  const auto wo = inPlane(-50.0, up, across);
  const auto bent = inPlane(80.0, up, across);
  const auto result = toVec3(gman::ensureValidReflection(toVector(up), toVector(wo), toVector(bent)));

  const auto flippedNormal =
      toVec3(gman::ensureValidReflection(toVector(up), toVector(wo), toVector(scaled3(bent, -1.0))));
  check(std::fabs(flippedNormal.x + result.x) <= kPlaneTol && std::fabs(flippedNormal.z + result.z) <= kPlaneTol,
        "ensureValidReflection: a normal on the far side of Ng keeps its side");

  const auto behind =
      toVec3(gman::ensureValidReflection(toVector(scaled3(up, -1.0)), toVector(wo), toVector(scaled3(bent, -1.0))));
  check(std::fabs(behind.x + result.x) <= kPlaneTol && std::fabs(behind.z + result.z) <= kPlaneTol,
        "ensureValidReflection: a wo behind Ng bends the normal on that side");

  const auto zero = GMANVector(0.0f, 0.0f, 0.0f);
  const auto n = toVector(bent);
  check(sameVector(gman::ensureValidReflection(zero, toVector(wo), n), n),
        "ensureValidReflection: a zero Ng returns N");
  check(sameVector(gman::ensureValidReflection(toVector(up), zero, n), n),
        "ensureValidReflection: a zero wo returns N");
  check(sameVector(gman::ensureValidReflection(toVector(up), toVector(wo), zero), zero),
        "ensureValidReflection: a zero N returns N");
}

bool liesAlong(Vec3 const& v, Vec3 const& axis) {
  const auto across = cross3(unit3(v), unit3(axis));
  return dot3(v, axis) > 0.0 && std::sqrt(dot3(across, across)) <= 1e-5;
}

void checkValidReflectionNearParallel() {
  const auto up = Vec3{1.0, 2.0, 2.0};
  const auto skimming = Vec3{-2.0, 1.0, 1e-5};
  const auto near = Vec3{1.000002, 2.0, 2.0};
  const auto result = toVec3(gman::ensureValidReflection(toVector(up), toVector(skimming), toVector(near)));
  check(std::fabs(dot3(result, result) - 1.0) <= kPlaneTol,
        "ensureValidReflection: a normal near Ng bends to unit length");
  check(liesAlong(result, up), "ensureValidReflection: a normal near Ng bends to lie along Ng");

  const auto diagonal = Vec3{1.0, -1.0, -1.0};
  const auto n = GMANVector(3.0f, -3.0f, -3.0f);
  const auto parallel = gman::ensureValidReflection(toVector(diagonal), GMANVector(-3.0f, -3.0f, 0.0f), n);
  const auto got = toVec3(parallel);
  check(sameVector(parallel, n) || std::fabs(dot3(got, got) - 1.0) <= kPlaneTol,
        "ensureValidReflection: a normal parallel to Ng comes back unchanged or at unit length");
  check(liesAlong(got, diagonal), "ensureValidReflection: a normal parallel to Ng stays along Ng");
}

void checkValidReflectionRightAngles() {
  const auto up = Vec3{0.0, 0.0, 1.0};
  const auto away = GMANVector(0.5f, 0.0f, 1.0f);
  const auto lifted = toVec3(gman::ensureValidReflection(kAxisNormal, -kTangentWo, away));
  check(std::fabs(lifted.x) <= kPlaneTol && std::fabs(lifted.z - 1.0) <= kPlaneTol,
        "ensureValidReflection: a wo in Ng's plane turns a normal leaning away onto Ng");

  const auto wo = Vec3{-0.6, 0.0, 0.8};
  const auto result = toVec3(gman::ensureValidReflection(kAxisNormal, toVector(wo), kTangentWo));
  check(std::fabs(dot3(result, result) - 1.0) <= kPlaneTol,
        "ensureValidReflection: a normal perpendicular to Ng bends to unit length");
  check(dot3(result, wo) > 0.0, "ensureValidReflection: a normal perpendicular to Ng bends to face wo");
  check(std::fabs(dot3(reflected(wo, result), up) - kReflectionFloor) <= 1e-5,
        "ensureValidReflection: a normal perpendicular to Ng puts the reflection at the floor above Ng");
}

} // namespace

int main() {
  checkEnergy();
  checkReciprocity();
  checkSides();
  checkSamplingMatchesPdf();
  checkTwoLobes();
  checkClampFailuresCapacity();
  checkNoAllocation();
  checkBumpParallel();
  checkBumpBeyondHorizon();
  checkBumpFade();
  checkBumpTiltedAway();
  checkBumpTurnedBase();
  checkBumpDegenerate();
  checkValidReflectionUnchanged();
  checkValidReflectionBent();
  checkValidReflectionGrazing();
  checkValidReflectionSides();
  checkValidReflectionNearParallel();
  checkValidReflectionRightAngles();

  return checkSummary("gman::BSDF's Lambert closure conserves energy, is reciprocal and samples its own pdf");
}
