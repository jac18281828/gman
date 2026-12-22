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
 * gman::BSDF's GGX lobe: energy by quadrature and by sample(), sample()
 * against pdf() by histogram, and a two-lobe mixture.
 *
 * Every statistical check draws i.i.d. samples,
 * unitFloat(sampleHash(kSeed, 0, 0, i, dimension)) with a distinct
 * dimension per random number, so its 5-sigma bound uses the real standard
 * error. Two deterministic quadratures, both independent of sample(),
 * stand in for exact integrals: a directional-albedo estimate over
 * wo's whole hemisphere (energy), which draws its nodes from GGX's own
 * distribution of visible normals (Heitz, "Sampling the GGX Distribution
 * of Visible Normals", JCGT 7(4), 2018, a reimplementation local to this
 * file, apart from libgman) since a uniform grid resolves the lobe far
 * too slowly near a grazing wo; and a per-bin mass integral that reads
 * pdf() directly (the sampling-matches-pdf histogram), which
 * sub-samples each bin on a plain (cosTheta, phi) grid, denser only for
 * the 89-degree wo. Each quadrature shows its own convergence by doubling
 * resolution.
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
#include "gmansampling.h"
#include "gmanvector.h"
#include "ri.h"
#include "samplingstats.h"

namespace {

constexpr std::uint32_t kSeed = 20260925u;

constexpr std::uint32_t kDraws = 1u << 16;

constexpr int kBins = 8;

constexpr double kRelTol = 1e-6;
constexpr double kAbsTol = 1e-7;
constexpr double kMassSumTol = 1e-4;
constexpr double kMassDoubleTol = 1e-5;
constexpr double kMassSumDoubleTol = 1e-4;
constexpr double kQuadDoubleTol = 1e-4;
constexpr double kAlbedoBoundTol = 1e-4;
constexpr double kPerDrawBoundTol = 1e-5;
constexpr double kEnergyFloor = 1e-4;
constexpr double kUnitLengthTol = 1e-5;
constexpr double kMinSuccessBinCount = 20.0;

// The VNDF quadrature's radial substitution, u1 = 1 - (1 - v1)^kQuadPower:
// concentrates nodes where u1 approaches 1 (a visible normal near wo's own
// horizon), the region a plain uniform grid resolves too slowly.
constexpr double kQuadPower = 4.0;
constexpr int kQuadN1 = 256;
constexpr int kQuadN2 = 128;

// The plain (cosTheta, phi) sub-sampling within each of the 8x8 bins;
// refined only for the 89-degree wo, whose pdf a coarse submesh cannot
// resolve.
constexpr int kMassPointsNormal = 32;
constexpr int kMassPointsRefined = 128;
constexpr std::size_t kRefinedWoIndex = 2; // 89 degrees

constexpr double kWoAnglesDegrees[] = {0.0, 60.0, 89.0, 120.0};
constexpr std::size_t kWoCount = sizeof(kWoAnglesDegrees) / sizeof(kWoAnglesDegrees[0]);
constexpr std::size_t kTwoLobeWoIndices[] = {1, 3}; // 60 and 120 degrees

constexpr RtFloat kEnergyAlphas[] = {0.05f, 0.3f, 1.0f};
constexpr RtFloat kHistogramAlphas[] = {0.3f, 1.0f};

GMANVector const kN0Unnormalized(0.3f, -0.5f, 0.8f);
GMANColor const kR(0.8f, 0.5f, 0.2f);
GMANColor const kWhite(1.0f, 1.0f, 1.0f);
GMANColor const kR1(0.5f, 0.4f, 0.3f);
GMANColor const kR2(0.5f, 0.5f, 0.5f);
constexpr RtFloat kTwoLobeAlpha = 0.3f;
// The mean of kR1's channels over the sum of both weights' means: the
// probability sample() picks the Lambert lobe.
constexpr double kLobe0Probability = 4.0 / 9.0;

RtFloat uniform(std::uint32_t index, std::uint32_t dimension) {
  return gman::unitFloat(gman::sampleHash(kSeed, 0, 0, index, dimension));
}

// Dimension bases, one block per statistical draw so no two random numbers
// in this file share one, save the two-lobe mixture's dim: reused
// deliberately across its lobe-selection, histogram and Monte Carlo
// passes, so all three read the very same draws.
constexpr std::uint32_t kDimEnergyMC = 24u;       // 3 alphas * 4 wo * 2
constexpr std::uint32_t kDimHistogramDraws = 48u; // 2 alphas * 4 wo * 2
constexpr std::uint32_t kDimTwoLobeDraws = 100u;  // 2 wo * 2

GMANVector normalized(GMANVector v) {
  v = gman::normalized(v).value_or(v);
  return v;
}

GMANVector n0() { return normalized(kN0Unnormalized); }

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

gman::BSDF singleGgx(GMANVector const& normal, GMANColor const& weight, RtFloat alpha) {
  auto builder = gman::BSDFBuilder(normal);
  builder.addGGX(weight, alpha);
  return builder.build();
}

gman::BSDF twoLobe() {
  auto builder = gman::BSDFBuilder(n0());
  builder.addLambert(kR1);
  builder.addGGX(kR2, kTwoLobeAlpha);
  return builder.build();
}

std::string woName(std::size_t woIndex) {
  return "wo at " + std::to_string(static_cast<int>(kWoAnglesDegrees[woIndex])) + " degrees";
}

// ---- A double-precision vector, the test's own, apart from libgman. ----

struct Vec3 {
  double x, y, z;
};

Vec3 vAdd(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 vSub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 vScale(Vec3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
Vec3 vNeg(Vec3 a) { return {-a.x, -a.y, -a.z}; }
double vDot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 vCross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
Vec3 vNormalize(Vec3 a) {
  const auto m = std::sqrt(vDot(a, a));
  return {a.x / m, a.y / m, a.z / m};
}
Vec3 toVec3(GMANVector const& v) { return {v.getX(), v.getY(), v.getZ()}; }
GMANVector toGMANVector(Vec3 const& v) {
  return GMANVector(static_cast<RtFloat>(v.x), static_cast<RtFloat>(v.y), static_cast<RtFloat>(v.z));
}

// An orthonormal basis (t, b) about n, any convention: quadrature nodes'
// azimuth is arbitrary as long as it is consistent within one integral.
struct Basis {
  Vec3 t, b;
};

Basis buildBasis(Vec3 n) {
  const auto seed = std::fabs(n.z) < 0.9 ? Vec3{0.0, 0.0, 1.0} : Vec3{1.0, 0.0, 0.0};
  const auto b = vNormalize(vCross(n, seed));
  const auto t = vCross(b, n);
  return {t, b};
}

Vec3 toLocal(Basis const& frame, Vec3 n, Vec3 v) { return {vDot(v, frame.t), vDot(v, frame.b), vDot(v, n)}; }
Vec3 toWorld(Basis const& frame, Vec3 n, Vec3 v) {
  return vAdd(vAdd(vScale(frame.t, v.x), vScale(frame.b, v.y)), vScale(n, v.z));
}

// ---- The height-correlated Smith GGX lobe's D and Lambda, in double,
// independent of libgman. ----

double refD(double alpha, double cosThetaH) {
  const auto alpha2 = alpha * alpha;
  const auto denom = cosThetaH * cosThetaH * (alpha2 - 1.0) + 1.0;
  return alpha2 / (std::numbers::pi * denom * denom);
}

double refLambda(double alpha, double cosTheta) {
  const auto sinTheta2 = std::max(0.0, 1.0 - cosTheta * cosTheta);
  const auto tanTheta2 = sinTheta2 / (cosTheta * cosTheta);
  return 0.5 * (-1.0 + std::sqrt(1.0 + alpha * alpha * tanTheta2));
}

// ---- The test's own reimplementation of Heitz's visible-normal sample,
// used only to place quadrature nodes; libgman's own sampler is what the
// sampling-matches-pdf histogram checks against these integrals. ----

Vec3 visibleNormalLocal(Vec3 woLocal, double alpha, double u1, double u2) {
  auto vh = vNormalize({alpha * woLocal.x, alpha * woLocal.y, woLocal.z});
  const auto lengthSq = vh.x * vh.x + vh.y * vh.y;
  const auto t1 = lengthSq > 0.0 ? vScale({-vh.y, vh.x, 0.0}, 1.0 / std::sqrt(lengthSq)) : Vec3{1.0, 0.0, 0.0};
  const auto t2 = vCross(vh, t1);

  const auto r = std::sqrt(u1);
  const auto phi = 2.0 * std::numbers::pi * u2;
  const auto t1Coord = r * std::cos(phi);
  auto t2Coord = r * std::sin(phi);
  const auto s = 0.5 * (1.0 + vh.z);
  t2Coord = (1.0 - s) * std::sqrt(std::max(0.0, 1.0 - t1Coord * t1Coord)) + s * t2Coord;

  const auto nz = std::sqrt(std::max(0.0, 1.0 - t1Coord * t1Coord - t2Coord * t2Coord));
  const auto nh = vAdd(vAdd(vScale(t1, t1Coord), vScale(t2, t2Coord)), vScale(vh, nz));
  return vNormalize({alpha * nh.x, alpha * nh.y, std::max(0.0, nh.z)});
}

// ---- The directional-albedo quadrature: E = integral of eval * |cos
// theta_i| over wo's hemisphere, by importance-sampling a deterministic
// (v1, u2) grid through the visible-normal construction above. The node
// density this grid induces is exactly known in closed form -- the GGX
// lobe's own pdf -- so dividing by it and averaging is a valid, unbiased
// quadrature for any integrable eval at any resolution. ----

struct Channels3 {
  double c[3];
};

Channels3 quadratureEnergy(gman::BSDF const& bsdf, GMANVector const& normal, GMANVector const& wo, RtFloat alpha,
                           int n1, int n2) {
  const auto nD = toVec3(normal);
  const auto woD = toVec3(wo);
  const auto nf = vDot(nD, woD) < 0.0 ? vNeg(nD) : nD;
  const auto frame = buildBasis(nf);
  const auto woLocal = toLocal(frame, nf, woD);
  const auto cosThetaO = woLocal.z;
  const auto g1O = 1.0 / (1.0 + refLambda(alpha, cosThetaO));
  const auto view = bsdf.toward(wo);

  double sum[3] = {0.0, 0.0, 0.0};
  const auto dv1 = 1.0 / n1;
  const auto du2 = 1.0 / n2;
  for (auto i = 0; i < n1; ++i) {
    const auto v1 = (i + 0.5) * dv1;
    const auto u1 = 1.0 - std::pow(1.0 - v1, kQuadPower);
    const auto jacobian = kQuadPower * std::pow(1.0 - v1, kQuadPower - 1.0);
    for (auto j = 0; j < n2; ++j) {
      const auto u2 = (j + 0.5) * du2;
      const auto hLocal = visibleNormalLocal(woLocal, alpha, u1, u2);
      const auto woDotH = vDot(woLocal, hLocal);
      if (!(woDotH > 0.0)) {
        continue;
      }
      const auto wiLocal = vSub(vScale(hLocal, 2.0 * woDotH), woLocal);
      const auto cosThetaI = wiLocal.z;
      if (!(cosThetaI > 0.0)) {
        continue;
      }
      const auto d = refD(alpha, hLocal.z);
      const auto pdfNode = g1O * d / (4.0 * cosThetaO);
      if (!(pdfNode > 0.0)) {
        continue;
      }
      const auto wi = toGMANVector(toWorld(frame, nf, wiLocal));
      const auto answer = view.eval(wi);
      const auto weight = jacobian / pdfNode;
      for (auto c = 0; c < 3; ++c) {
        sum[c] += channel(answer, c) * weight;
      }
    }
  }
  const auto norm = 1.0 / (static_cast<double>(n1) * static_cast<double>(n2));
  return {{sum[0] * norm, sum[1] * norm, sum[2] * norm}};
}

// ---- The per-bin pdf mass, a plain nested (cosTheta, phi) sub-sample of
// the closure's own pdf, as bsdf_test.cpp's Lambert histogram integrates.
// ----

struct BinMasses {
  double mass[kBins][kBins];
};

BinMasses computeBinMasses(gman::BSDF const& bsdf, GMANVector const& wo, int massPoints) {
  const auto normal = woNormal(wo);
  const auto frame = gman::tangentFrame(normal);
  const auto dCos = 1.0 / kBins;
  const auto dPhi = 2.0 * std::numbers::pi / kBins;
  const auto cellArea = (dCos / massPoints) * (dPhi / massPoints);
  const auto view = bsdf.toward(wo);

  auto result = BinMasses{};
  for (auto i = 0; i < kBins; ++i) {
    for (auto j = 0; j < kBins; ++j) {
      auto mass = 0.0;
      for (auto a = 0; a < massPoints; ++a) {
        const auto cosTheta = (i + (a + 0.5) / massPoints) * dCos;
        const auto sinTheta = std::sqrt(std::max(0.0, 1.0 - cosTheta * cosTheta));
        for (auto b = 0; b < massPoints; ++b) {
          const auto phi = (j + (b + 0.5) / massPoints) * dPhi;
          const auto local = GMANVector(static_cast<RtFloat>(sinTheta * std::cos(phi)),
                                        static_cast<RtFloat>(sinTheta * std::sin(phi)), static_cast<RtFloat>(cosTheta));
          mass += static_cast<double>(view.pdf(frame.toWorld(local))) * cellArea;
        }
      }
      result.mass[i][j] = mass;
    }
  }
  return result;
}

double maxAbsDiff(BinMasses const& a, BinMasses const& b) {
  auto worst = 0.0;
  for (auto i = 0; i < kBins; ++i) {
    for (auto j = 0; j < kBins; ++j) {
      worst = std::max(worst, std::fabs(a.mass[i][j] - b.mass[i][j]));
    }
  }
  return worst;
}

double sumMasses(BinMasses const& m) {
  auto total = 0.0;
  for (auto i = 0; i < kBins; ++i) {
    for (auto j = 0; j < kBins; ++j) {
      total += m.mass[i][j];
    }
  }
  return total;
}

int massPointsFor(std::size_t woIndex) { return woIndex == kRefinedWoIndex ? kMassPointsRefined : kMassPointsNormal; }

// A convergence-checked bin-mass table: asserts the doubled-resolution
// rule agrees with the base one, then returns the finer table.
BinMasses convergedBinMasses(gman::BSDF const& bsdf, GMANVector const& wo, std::size_t woIndex,
                             std::string const& label) {
  const auto base = massPointsFor(woIndex);
  const auto coarse = computeBinMasses(bsdf, wo, base);
  const auto fine = computeBinMasses(bsdf, wo, base * 2);
  const auto maxDiff = maxAbsDiff(coarse, fine);
  const auto sumDiff = std::fabs(sumMasses(coarse) - sumMasses(fine));
  check(maxDiff <= kMassDoubleTol, label + ": doubling the bin-mass submesh agrees on every mass within 1e-5");
  check(sumDiff <= kMassSumDoubleTol, label + ": doubling the bin-mass submesh agrees on the sum within 1e-4");
  return fine;
}

// Every success lies strictly on wo's side, has unit length, is no delta,
// carries expectedLobe, and reports the closure's eval and pdf at its wi.
bool successHolds(gman::BSDF const& bsdf, gman::BSDFView const& view, GMANVector const& wo, gman::BSDFDraw const& s,
                  bool checkLobe, std::size_t expectedLobe) {
  const auto n = n0();
  const auto onWoSide = n.dot(wo) * n.dot(s.wi) > 0.0f;
  const auto unit = std::fabs(std::sqrt(static_cast<double>(s.wi.dot(s.wi))) - 1.0) <= kUnitLengthTol;
  const auto lobeOk = !checkLobe || s.lobeIndex == expectedLobe;
  const auto cosine = std::fabs(bsdf.shadingNormal().dot(s.wi));
  const auto reportsEval = colorNearRelOrAbs(s.weight * s.pdf, view.eval(s.wi), kRelTol, kAbsTol * cosine);
  const auto reportsPdf = nearRelOrAbs(s.pdf, view.pdf(s.wi), kRelTol, kAbsTol);
  return onWoSide && unit && !s.isDelta && lobeOk && reportsEval && reportsPdf;
}

// Bins a real sample() run and compares its counts with masses' N * mass,
// pooling any bin (including the failure bin) whose expected count is
// below 20 into one.
void checkHistogramAgainstMasses(gman::BSDF const& bsdf, GMANVector const& wo, BinMasses const& masses,
                                 std::uint32_t dim, std::string const& name, bool checkLobe, std::size_t expectedLobe) {
  const auto normal = woNormal(wo);
  const auto frame = gman::tangentFrame(normal);
  const auto dCos = 1.0 / kBins;
  const auto dPhi = 2.0 * std::numbers::pi / kBins;

  const auto view = bsdf.toward(wo);
  auto counts = std::vector<double>(kBins * kBins, 0.0);
  auto successes = std::uint32_t{0};
  auto successesOk = true;
  for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
    const auto s = view.sample(uniform(i, dim), uniform(i, dim + 1u));
    if (!(s.pdf > 0.0f)) {
      continue;
    }
    ++successes;
    successesOk = successesOk && successHolds(bsdf, view, wo, s, checkLobe, expectedLobe);
    const auto local = frame.toLocal(s.wi);
    auto cosTheta = static_cast<double>(local.getZ());
    auto phi = std::atan2(static_cast<double>(local.getY()), static_cast<double>(local.getX()));
    if (phi < 0.0) {
      phi += 2.0 * std::numbers::pi;
    }
    const auto cosBin = std::clamp(static_cast<int>(cosTheta / dCos), 0, kBins - 1);
    const auto phiBin = std::clamp(static_cast<int>(phi / dPhi), 0, kBins - 1);
    counts[cosBin * kBins + phiBin] += 1.0;
  }
  check(successesOk, name + ": every success lies strictly on wo's side, has unit length, is no delta and reports "
                            "eval and pdf at its wi");

  const auto n = static_cast<double>(kDraws);
  const auto massSum = sumMasses(masses);
  check(massSum <= 1.0 + kMassSumTol, name + ": the pdf's bin masses sum to at most 1 within 1e-4");

  auto failureCount = n - static_cast<double>(successes);
  auto failureMass = std::max(0.0, 1.0 - massSum);

  auto pooledCount = 0.0;
  auto pooledMass = 0.0;
  auto binsOk = true;
  auto maxDeviationSigma = 0.0;
  for (auto i = 0; i < kBins; ++i) {
    for (auto j = 0; j < kBins; ++j) {
      const auto mass = masses.mass[i][j];
      const auto expected = n * mass;
      if (expected < kMinSuccessBinCount) {
        pooledCount += counts[i * kBins + j];
        pooledMass += mass;
        continue;
      }
      const auto sigma = std::sqrt(expected * (1.0 - mass));
      const auto deviation = std::fabs(counts[i * kBins + j] - expected);
      binsOk = binsOk && deviation <= 5.0 * sigma;
      if (sigma > 0.0) {
        maxDeviationSigma = std::max(maxDeviationSigma, deviation / sigma);
      }
    }
  }
  if (n * failureMass < kMinSuccessBinCount) {
    pooledCount += failureCount;
    pooledMass += failureMass;
  } else {
    const auto expected = n * failureMass;
    const auto sigma = std::sqrt(expected * (1.0 - failureMass));
    const auto deviation = std::fabs(failureCount - expected);
    binsOk = binsOk && deviation <= 5.0 * sigma;
    if (sigma > 0.0) {
      maxDeviationSigma = std::max(maxDeviationSigma, deviation / sigma);
    }
  }
  if (pooledMass > 0.0 || pooledCount > 0.0) {
    const auto expected = n * pooledMass;
    const auto sigma = std::sqrt(expected * (1.0 - pooledMass));
    const auto deviation = std::fabs(pooledCount - expected);
    binsOk = binsOk && deviation <= 5.0 * sigma;
    if (sigma > 0.0) {
      maxDeviationSigma = std::max(maxDeviationSigma, deviation / sigma);
    }
  }
  std::printf("info: %s: %u successes, mass sum %.8f, largest bin deviation %.3f sigma\n", name.c_str(), successes,
              massSum, maxDeviationSigma);
  check(binsOk, name + ": every 8x8 (cosTheta, phi) bin count, the failure bin and the pooled bin included, is "
                       "within 5sigma of N * mass");
}

// Energy, by per-draw bound, quadrature and Monte Carlo agreement.
void checkEnergy() {
  for (auto a = std::size_t{0}; a < 3; ++a) {
    const auto alpha = kEnergyAlphas[a];
    const auto bsdf = singleGgx(n0(), kWhite, alpha);
    for (auto k = std::size_t{0}; k < kWoCount; ++k) {
      const auto wo = woAt(kWoAnglesDegrees[k]);
      const auto name = "energy, alpha " + std::to_string(alpha) + ", " + woName(k);

      const auto coarse = quadratureEnergy(bsdf, n0(), wo, alpha, kQuadN1, kQuadN2);
      const auto fine = quadratureEnergy(bsdf, n0(), wo, alpha, 2 * kQuadN1, 2 * kQuadN2);
      auto quadConverged = true;
      for (auto c = 0; c < 3; ++c) {
        quadConverged = quadConverged && std::fabs(coarse.c[c] - fine.c[c]) <= kQuadDoubleTol;
      }
      check(quadConverged, name + ": doubling the energy quadrature's resolution agrees within 1e-4 absolute");
      auto albedoBoundOk = true;
      for (auto c = 0; c < 3; ++c) {
        albedoBoundOk = albedoBoundOk && fine.c[c] <= 1.0 + kAlbedoBoundTol;
      }
      check(albedoBoundOk, name + ": the quadrature estimate E is at most 1 + 1e-4 per channel");

      const auto dim = kDimEnergyMC + 2u * (4u * static_cast<std::uint32_t>(a) + static_cast<std::uint32_t>(k));
      const auto view = bsdf.toward(wo);
      auto successes = std::uint32_t{0};
      auto perDrawOk = true;
      std::vector<double> terms[3];
      for (auto& t : terms) {
        t.resize(kDraws, 0.0);
      }
      for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
        const auto s = view.sample(uniform(i, dim), uniform(i, dim + 1u));
        if (!(s.pdf > 0.0f)) {
          continue;
        }
        ++successes;
        for (auto c = 0; c < 3; ++c) {
          const auto ratio = channel(s.weight, c);
          perDrawOk = perDrawOk && ratio <= 1.0 + kPerDrawBoundTol;
          terms[c][i] = ratio;
        }
      }
      check(perDrawOk, name + ": every successful draw's f * |cos(theta_i)| / pdf is at most 1 + 1e-5 per channel");

      auto mcOk = true;
      auto mcBoundOk = true;
      for (auto c = 0; c < 3; ++c) {
        const auto stat = meanStderr(terms[c]);
        std::printf("info: %s, channel %d: quadrature E coarse %.6f, fine %.6f, Monte Carlo estimate %.6f, sigma "
                    "%.6f\n",
                    name.c_str(), c, coarse.c[c], fine.c[c], stat.mean, stat.stderrOfMean);
        mcOk = mcOk && std::fabs(stat.mean - fine.c[c]) <= std::max(5.0 * stat.stderrOfMean, kEnergyFloor);
        mcBoundOk = mcBoundOk && stat.mean <= 1.0 + 5.0 * stat.stderrOfMean;
      }
      check(mcOk, name + ": the Monte Carlo estimate is within 5sigma of E per channel, floor 1e-4");
      check(mcBoundOk, name + ": the Monte Carlo estimate is at most 1 + 5sigma per channel");
      (void)successes;
    }
  }
}

// sample()'s directions match pdf() by histogram.
void checkSamplingMatchesPdf() {
  for (auto a = std::size_t{0}; a < 2; ++a) {
    const auto alpha = kHistogramAlphas[a];
    const auto bsdf = singleGgx(n0(), kR, alpha);
    for (auto k = std::size_t{0}; k < kWoCount; ++k) {
      const auto wo = woAt(kWoAnglesDegrees[k]);
      const auto name = "sampling, alpha " + std::to_string(alpha) + ", " + woName(k);
      const auto masses = convergedBinMasses(bsdf, wo, k, name);
      const auto dim = kDimHistogramDraws + 2u * (4u * static_cast<std::uint32_t>(a) + static_cast<std::uint32_t>(k));
      checkHistogramAgainstMasses(bsdf, wo, masses, dim, name, true, 0);
    }
  }
}

// A two-lobe closure -- Lambert then GGX.
void checkTwoLobes() {
  const auto bsdf = twoLobe();
  check(colorExactly(bsdf.rhoD(), kR1), "two lobes: rhoD is exactly R1");
  check(bsdf.lobeCount() == 2, "two lobes: lobeCount is 2");

  for (auto idx = std::size_t{0}; idx < 2; ++idx) {
    const auto k = kTwoLobeWoIndices[idx];
    const auto wo = woAt(kWoAnglesDegrees[k]);
    const auto name = "two lobes, " + woName(k);

    const auto masses = convergedBinMasses(bsdf, wo, k, name);
    const auto dim = kDimTwoLobeDraws + 2u * static_cast<std::uint32_t>(idx);

    // A histogram-compatible pass counting lobe-0 successes, matching
    // checkHistogramAgainstMasses' own draws exactly (same dimension). A
    // failed draw's lobeIndex carries no meaning, so the denominator is
    // every draw, not just the successful ones.
    const auto view = bsdf.toward(wo);
    auto lobe0 = std::uint32_t{0};
    for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
      const auto s = view.sample(uniform(i, dim), uniform(i, dim + 1u));
      if (s.pdf > 0.0f && s.lobeIndex == 0) {
        ++lobe0;
      }
    }
    const auto n = static_cast<double>(kDraws);
    const auto fraction = static_cast<double>(lobe0) / n;
    const auto sigma = std::sqrt(kLobe0Probability * (1.0 - kLobe0Probability) / n);
    std::printf("info: %s: lobe 0 fraction %.6f against %.6f, sigma %.6f\n", name.c_str(), fraction, kLobe0Probability,
                sigma);
    check(std::fabs(fraction - kLobe0Probability) <= 5.0 * sigma,
          name + ": the fraction of all draws succeeding with lobeIndex 0 is within 5sigma of 4/9");

    checkHistogramAgainstMasses(bsdf, wo, masses, dim, name, false, 0);

    const auto coarse = quadratureEnergy(bsdf, n0(), wo, kTwoLobeAlpha, kQuadN1, kQuadN2);
    const auto fine = quadratureEnergy(bsdf, n0(), wo, kTwoLobeAlpha, 2 * kQuadN1, 2 * kQuadN2);
    auto quadConverged = true;
    for (auto c = 0; c < 3; ++c) {
      quadConverged = quadConverged && std::fabs(coarse.c[c] - fine.c[c]) <= kQuadDoubleTol;
    }
    check(quadConverged, name + ": doubling the energy quadrature's resolution agrees within 1e-4 absolute");

    std::vector<double> terms[3];
    for (auto& t : terms) {
      t.resize(kDraws, 0.0);
    }
    for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
      const auto s = view.sample(uniform(i, dim), uniform(i, dim + 1u));
      if (!(s.pdf > 0.0f)) {
        continue;
      }
      for (auto c = 0; c < 3; ++c) {
        terms[c][i] = channel(s.weight, c);
      }
    }
    auto mcOk = true;
    for (auto c = 0; c < 3; ++c) {
      const auto stat = meanStderr(terms[c]);
      mcOk = mcOk && std::fabs(stat.mean - fine.c[c]) <= std::max(5.0 * stat.stderrOfMean, kEnergyFloor);
      if (c == 0) { // red: weights sum to exactly 1
        mcOk = mcOk && stat.mean <= 1.0 + 5.0 * stat.stderrOfMean;
      }
    }
    check(mcOk, name + ": the Monte Carlo estimate is within 5sigma of E per channel, and the red channel is at "
                       "most 1 + 5sigma");
  }
}

} // namespace

int main() {
  checkEnergy();
  checkSamplingMatchesPdf();
  checkTwoLobes();

  return checkSummary("gman::BSDF's GGX lobe conserves energy and samples its own pdf, alone and in a mixture");
}
