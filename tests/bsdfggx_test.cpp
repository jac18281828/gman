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
 * gman::BSDF's GGX lobe: a double-precision reference for D, Lambda, G2
 * and f; reciprocity; sidedness; the eval underflow guard; clamping,
 * failed draws and capacity; and no heap allocation. bsdfggxstats_test.cpp
 * covers the energy, sample()-against-pdf() and two-lobe statistics.
 *
 * Every statistical check draws i.i.d. samples,
 * unitFloat(sampleHash(kSeed, 0, 0, i, dimension)) with a distinct
 * dimension per random number, so its 5-sigma bound uses the real standard
 * error.
 *
 * raybvhallocator.cpp's counting operator new brackets the allocation
 * check, as bsdf_test.cpp's does.
 */

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <string>

#include "check.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanerror.h"
#include "gmansampling.h"
#include "gmanvector.h"
#include "ri.h"
#include "sanitizer.h"

// Defined in raybvhallocator.cpp, alongside the replacement operator
// new/delete it counts.
extern long raybvhAllocationCount();

namespace {

constexpr std::uint32_t kSeed = 20260925u;

constexpr std::uint32_t kPairs = 1u << 12;
constexpr std::uint32_t kReferencePairs = 1u << 10;
constexpr std::uint32_t kFailedDraws = 256u;
constexpr int kNoAllocCalls = 1000;

constexpr double kRelTol = 1e-6;
constexpr double kAbsTol = 1e-7;
constexpr double kReferenceRelTol = 1e-5;
constexpr double kReferencePairRelTol = 1e-3;
constexpr double kReferencePairAbsTol = 1e-6;

constexpr double kWoAnglesDegrees[] = {0.0, 60.0, 89.0, 120.0};
constexpr std::size_t kWoCount = sizeof(kWoAnglesDegrees) / sizeof(kWoAnglesDegrees[0]);

constexpr RtFloat kReferenceAlpha = 0.3f;
RtFloat const kUnderflowingCosine = std::sqrt(std::numeric_limits<RtFloat>::denorm_min()) / RtFloat(1000.0);
constexpr RtFloat kEnergyAlphas[] = {0.05f, 0.3f, 1.0f};

GMANVector const kN0Unnormalized(0.3f, -0.5f, 0.8f);
GMANColor const kR(0.8f, 0.5f, 0.2f);
GMANColor const kBlack(0.0f, 0.0f, 0.0f);
GMANColor const kR1(0.5f, 0.4f, 0.3f);
GMANColor const kR2(0.5f, 0.5f, 0.5f);
constexpr RtFloat kTwoLobeAlpha = 0.3f;
GMANColor const kOutOfRange(1.4f, 0.2f, -0.3f);
GMANColor const kOutOfRangeClamped(1.0f, 0.2f, 0.0f);
GMANVector const kAxisNormal(0.0f, 0.0f, 1.0f);
GMANVector const kTangentWo(1.0f, 0.0f, 0.0f);

RtFloat uniform(std::uint32_t index, std::uint32_t dimension) {
  return gman::unitFloat(gman::sampleHash(kSeed, 0, 0, index, dimension));
}

// Dimension bases, one block per statistical draw so no two random numbers
// in this file share one.
constexpr std::uint32_t kDimReferencePairs = 0u; // 3 alphas * 4
constexpr std::uint32_t kDimReciprocity = 16u;   // 4
constexpr std::uint32_t kDimSidesFar = 64u;      // 4 wo * 2
constexpr std::uint32_t kDimSidesNorm = 72u;     // 4 wo * 2
constexpr std::uint32_t kDimGrazing = 80u;       // 2
constexpr std::uint32_t kDimClampSample = 84u;   // 4 wo * 2
constexpr std::uint32_t kDimClampEval = 92u;     // 4 wo * 2
constexpr std::uint32_t kDimNoAlloc = 104u;      // 2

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

RtFloat absCosine(gman::BSDF const& closure, GMANVector const& w) { return std::fabs(closure.shadingNormal().dot(w)); }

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
double vDot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 vNeg(Vec3 a) { return {-a.x, -a.y, -a.z}; }
Vec3 vNormalize(Vec3 a) {
  const auto m = std::sqrt(vDot(a, a));
  return {a.x / m, a.y / m, a.z / m};
}
Vec3 toVec3(GMANVector const& v) { return {v.getX(), v.getY(), v.getZ()}; }

// ---- The height-correlated Smith GGX lobe's D, Lambda and f, in double,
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

struct RefFactor {
  bool sideOk;
  double factor; // D * G2 / (4 cosThetaO cosThetaI), meaningless unless sideOk
};

RefFactor refFactor(double alpha, Vec3 n, Vec3 wo, Vec3 wi) {
  const auto nf = vDot(n, wo) < 0.0 ? vNeg(n) : n;
  const auto cosThetaO = vDot(nf, wo);
  const auto cosThetaI = vDot(nf, wi);
  if (!(cosThetaO > 0.0) || !(cosThetaI > 0.0)) {
    return {false, 0.0};
  }
  const auto h = vNormalize(vAdd(wo, wi));
  const auto cosThetaH = vDot(nf, h);
  const auto d = refD(alpha, cosThetaH);
  const auto g2 = 1.0 / (1.0 + refLambda(alpha, cosThetaO) + refLambda(alpha, cosThetaI));
  return {true, d * g2 / (4.0 * cosThetaO * cosThetaI)};
}

// The height-correlated Smith GGX reference, in double, independent of
// libgman.
void checkReference() {
  const auto wo = n0();
  const auto bsdf = singleGgx(wo, kR, kReferenceAlpha);
  const auto expectedFactor = 1.0 / (4.0 * std::numbers::pi * kReferenceAlpha * kReferenceAlpha);

  const auto view = bsdf.toward(wo);
  const auto evalResult = view.eval(wo);
  const auto pdfResult = view.pdf(wo);
  const auto cosine = static_cast<double>(absCosine(bsdf, wo));
  auto evalOk = true;
  for (auto c = 0; c < 3; ++c) {
    evalOk = evalOk && nearRel(channel(evalResult, c), channel(kR, c) * expectedFactor * cosine, kReferenceRelTol);
  }
  check(evalOk, "reference: eval at wo = wi = N0, alpha 0.3 is R * |cos(theta_i)| / (4 pi alpha^2) within 1e-5 "
                "relative");
  check(nearRel(pdfResult, expectedFactor, kReferenceRelTol),
        "reference: pdf at wo = wi = N0, alpha 0.3 is 1 / (4 pi alpha^2) within 1e-5 relative");

  const auto n0d = toVec3(n0());
  for (auto a = std::size_t{0}; a < 3; ++a) {
    const auto alpha = kEnergyAlphas[a];
    const auto closure = singleGgx(n0(), kR, alpha);
    const auto dim = kDimReferencePairs + 4u * static_cast<std::uint32_t>(a);
    auto ok = true;
    for (auto i = std::uint32_t{0}; i < kReferencePairs; ++i) {
      const auto wo2 = gman::uniformSphere(uniform(i, dim), uniform(i, dim + 1u));
      const auto wi2 = gman::uniformSphere(uniform(i, dim + 2u), uniform(i, dim + 3u));
      const auto ref = refFactor(alpha, n0d, toVec3(wo2), toVec3(wi2));
      const auto actual = closure.toward(wo2).eval(wi2);
      if (!ref.sideOk) {
        ok = ok && colorExactly(actual, kBlack);
        continue;
      }
      const auto cosine = static_cast<double>(absCosine(closure, wi2));
      for (auto c = 0; c < 3; ++c) {
        const auto expected = channel(kR, c) * ref.factor * cosine;
        ok = ok && nearRelOrAbs(channel(actual, c), expected, kReferencePairRelTol, kReferencePairAbsTol * cosine);
      }
    }
    check(ok, "reference: eval over " + std::to_string(kReferencePairs) + " uniform-sphere pairs at alpha " +
                  std::to_string(alpha) +
                  " matches the reference within 1e-3 relative or 1e-6 absolute, black off wo's side");
  }
}

// Reciprocity: eval(wo, wi) == eval(wi, wo), for the two-lobe closure.
void checkReciprocity() {
  const auto closure = twoLobe();
  auto ok = true;
  for (auto i = std::uint32_t{0}; i < kPairs; ++i) {
    const auto wo = gman::uniformSphere(uniform(i, kDimReciprocity), uniform(i, kDimReciprocity + 1u));
    const auto wi = gman::uniformSphere(uniform(i, kDimReciprocity + 2u), uniform(i, kDimReciprocity + 3u));
    const auto cosineO = absCosine(closure, wo);
    const auto cosineI = absCosine(closure, wi);
    ok = ok && colorNearRelOrAbs(closure.toward(wo).eval(wi) * cosineO, closure.toward(wi).eval(wo) * cosineI, kRelTol,
                                 kAbsTol * cosineO * cosineI);
  }
  check(ok, "reciprocity: the view's eval at wo times |cos(theta_o)| equals its eval at wi times |cos(theta_i)| within "
            "1e-6 relative or 1e-7 times both cosines absolute, two-lobe closure");
}

// Sides, and a closure built at 2 * N0 answering as one at N0.
void checkSides() {
  const auto atN0 = singleGgx(n0(), kR, kReferenceAlpha);
  const auto atTwiceN0 = singleGgx(n0() * 2.0f, kR, kReferenceAlpha);

  for (auto k = std::size_t{0}; k < kWoCount; ++k) {
    const auto wo = woAt(kWoAnglesDegrees[k]);
    const auto normal = woNormal(wo);
    const auto atN0View = atN0.toward(wo);
    const auto atTwiceN0View = atTwiceN0.toward(wo);
    const auto name = "sides, " + woName(k);

    const auto farDim = kDimSidesFar + 2u * static_cast<std::uint32_t>(k);
    auto farSideOk = true;
    for (auto i = std::uint32_t{0}; i < kPairs; ++i) {
      const auto raw = gman::uniformSphere(uniform(i, farDim), uniform(i, farDim + 1u));
      const auto wi = normal.dot(raw) > 0.0f ? -raw : raw;
      farSideOk = farSideOk && colorExactly(atN0View.eval(wi), kBlack) && atN0View.pdf(wi) == 0.0f;
    }
    check(farSideOk, name + ": eval is black and pdf is 0 on the far side of wo's normal");

    const auto normDim = kDimSidesNorm + 2u * static_cast<std::uint32_t>(k);
    auto normalizedOk = true;
    for (auto i = std::uint32_t{0}; i < kPairs; ++i) {
      const auto wi = gman::uniformSphere(uniform(i, normDim), uniform(i, normDim + 1u));
      const auto f = atN0View.eval(wi);
      const auto p = atN0View.pdf(wi);
      normalizedOk = normalizedOk &&
                     colorNearRelOrAbs(atTwiceN0View.eval(wi), f, kRelTol, kAbsTol * absCosine(atN0, wi)) &&
                     nearRelOrAbs(atTwiceN0View.pdf(wi), p, kRelTol, kAbsTol);
    }
    check(normalizedOk, name + ": a closure built at 2 * N0 answers eval and pdf as one at N0 within 1e-6 relative");
  }

  const auto grazing = singleGgx(kAxisNormal, kR, kReferenceAlpha).toward(kTangentWo);
  auto grazingOk = true;
  for (auto i = std::uint32_t{0}; i < kFailedDraws; ++i) {
    const auto s = grazing.sample(uniform(i, kDimGrazing), uniform(i, kDimGrazing + 1u));
    grazingOk = grazingOk && s.pdf == 0.0f;
  }
  check(grazingOk, "sides: wo in the tangent plane answers pdf 0 from 256 draws");
}

// At cosines a thousandth of the one whose square is RtFloat's smallest
// subnormal, each Lambda is infinite, so G2 is 0, and the cosine product
// underflows to 0; eval answers black instead of 0/0's NaN.
void checkUnderflowGuard() {
  const auto closure = singleGgx(kAxisNormal, kR, kReferenceAlpha);
  auto wo = GMANVector(1.0f, 0.0f, kUnderflowingCosine);
  wo = gman::normalized(wo).value_or(wo);
  auto wi = GMANVector(0.0f, 1.0f, kUnderflowingCosine);
  wi = gman::normalized(wi).value_or(wi);
  const auto f = closure.toward(wo).eval(wi);
  const auto finite = std::isfinite(f.getRed()) && std::isfinite(f.getGreen()) && std::isfinite(f.getBlue());
  check(finite && colorExactly(f, kBlack),
        "underflow: eval at cosThetaO and cosThetaI whose squares underflow is finite and black");
}

// Clamps, failed draws and capacity.
void checkClampsAndCapacity() {
  const auto nan = std::nanf("");

  const auto clamped = singleGgx(n0(), kOutOfRange, kReferenceAlpha);
  check(clamped.lobeCount() == 1 && clamped.lobe(0).kind == gman::LobeKind::ggx &&
            colorExactly(clamped.lobe(0).weight, kOutOfRangeClamped),
        "addGGX((1.4, 0.2, -0.3), 0.3) yields one ggx lobe of weight exactly (1, 0.2, 0)");

  const auto nanWeight = singleGgx(n0(), GMANColor(nan, 0.2f, -0.3f), kReferenceAlpha);
  check(nanWeight.lobe(0).weight.getRed() == 0.0f, "a NaN weight channel stores 0");

  struct AlphaCase {
    RtFloat input;
    RtFloat expected;
  };
  AlphaCase const alphaCases[] = {{0.0f, gman::BSDF::kMinGGXAlpha},
                                  {-1.0f, gman::BSDF::kMinGGXAlpha},
                                  {nan, gman::BSDF::kMinGGXAlpha},
                                  {5.0f, 1.0f}};
  auto alphaOk = true;
  for (auto const& c : alphaCases) {
    const auto b = singleGgx(n0(), kR, c.input);
    alphaOk = alphaOk && b.lobe(0).alpha == c.expected;
  }
  check(alphaOk, "alpha 0, -1 and NaN store kMinGGXAlpha exactly; alpha 5 stores 1");

  const auto atMin = singleGgx(n0(), kR, gman::BSDF::kMinGGXAlpha);
  auto finiteOk = true;
  for (auto k = std::size_t{0}; k < kWoCount; ++k) {
    const auto view = atMin.toward(woAt(kWoAnglesDegrees[k]));
    const auto sampleDim = kDimClampSample + 2u * static_cast<std::uint32_t>(k);
    for (auto i = std::uint32_t{0}; i < kPairs; ++i) {
      const auto s = view.sample(uniform(i, sampleDim), uniform(i, sampleDim + 1u));
      finiteOk = finiteOk && std::isfinite(s.pdf) && std::isfinite(s.weight.getRed()) &&
                 std::isfinite(s.weight.getGreen()) && std::isfinite(s.weight.getBlue());
    }
    const auto evalDim = kDimClampEval + 2u * static_cast<std::uint32_t>(k);
    for (auto i = std::uint32_t{0}; i < kPairs; ++i) {
      const auto wi = gman::uniformSphere(uniform(i, evalDim), uniform(i, evalDim + 1u));
      const auto f = view.eval(wi);
      const auto p = view.pdf(wi);
      finiteOk = finiteOk && std::isfinite(f.getRed()) && std::isfinite(f.getGreen()) && std::isfinite(f.getBlue()) &&
                 std::isfinite(p);
    }
  }
  check(finiteOk, "at kMinGGXAlpha, sample, eval and pdf are all finite over 2^12 draws and directions per wo");

  auto lambertOnlyBuilder = gman::BSDFBuilder(n0());
  lambertOnlyBuilder.addLambert(kR);
  const auto lambertOnly = lambertOnlyBuilder.build();
  check(lambertOnly.lobe(0).alpha == 0.0f, "a lambert lobe's alpha reads 0");

  auto fullBuilder = gman::BSDFBuilder(n0());
  auto addsOk = true;
  for (auto i = std::size_t{0}; i < gman::BSDF::kMaxLobes; ++i) {
    try {
      if (i % 2 == 0) {
        fullBuilder.addLambert(kR);
      } else {
        fullBuilder.addGGX(kR, kReferenceAlpha);
      }
    } catch (GMANError const&) {
      addsOk = false;
    }
  }
  check(addsOk && fullBuilder.build().lobeCount() == gman::BSDF::kMaxLobes,
        "kMaxLobes calls mixing addLambert and addGGX succeed");

  auto threwLimit = false;
  try {
    fullBuilder.addGGX(kR, kReferenceAlpha);
  } catch (GMANError const& e) {
    threwLimit = e.getCode() == RIE_LIMIT;
  }
  check(threwLimit, "addGGX past kMaxLobes throws GMANError with code RIE_LIMIT");
  check(fullBuilder.build().lobeCount() == gman::BSDF::kMaxLobes, "a refused addGGX leaves lobeCount at kMaxLobes");
}

// No heap allocation.
void checkNoAllocation() {
  auto fullBuilder = gman::BSDFBuilder(n0());
  for (auto i = std::size_t{0}; i < gman::BSDF::kMaxLobes; ++i) {
    if (i % 2 == 0) {
      fullBuilder.addLambert(kR);
    } else {
      fullBuilder.addGGX(kR, kReferenceAlpha);
    }
  }
  const auto full = fullBuilder.build();

  const auto wo = woAt(kWoAnglesDegrees[1]);
  const auto wi = woAt(kWoAnglesDegrees[0]);
  RtFloat u1[kNoAllocCalls];
  RtFloat u2[kNoAllocCalls];
  for (auto i = 0; i < kNoAllocCalls; ++i) {
    u1[i] = uniform(static_cast<std::uint32_t>(i), kDimNoAlloc);
    u2[i] = uniform(static_cast<std::uint32_t>(i), kDimNoAlloc + 1u);
  }

  auto sink = 0.0;
  const auto before = raybvhAllocationCount();
  for (auto i = 0; i < kNoAllocCalls; ++i) {
    sink += full.toward(wo).eval(wi).getRed();
  }
  for (auto i = 0; i < kNoAllocCalls; ++i) {
    sink += full.toward(wo).pdf(wi);
  }
  for (auto i = 0; i < kNoAllocCalls; ++i) {
    sink += full.toward(wo).sample(u1[i], u2[i]).pdf;
  }
  const auto after = raybvhAllocationCount();

  check(sink >= 0.0, "the counted calls answered");
  checkAllocationCount(after == before, "1000 calls each of eval, pdf and sample on a full closure allocate nothing");
}

} // namespace

int main() {
  checkReference();
  checkReciprocity();
  checkSides();
  checkUnderflowGuard();
  checkClampsAndCapacity();
  checkNoAllocation();

  return checkSummary("gman::BSDF's GGX lobe is reciprocal, sided and finite, and its closure clamps and bounds");
}
