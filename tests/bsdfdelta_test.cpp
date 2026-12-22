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
 * gman::BSDF's two delta lobes: a double-precision reference for exact
 * Fresnel, reflection and Snell refraction; direction, Fresnel, energy and
 * reciprocity for the mirror and the dielectric alone; a three-lobe
 * mixture's selection, histogram and weighted-estimator statistics;
 * clamping, eta bounds, capacity and failed draws; shadowTransmittance; a
 * dielectric's reflection and transmission weights apart; and no heap
 * allocation.
 *
 * Every statistical check draws i.i.d. samples,
 * unitFloat(sampleHash(kSeed, 0, 0, i, dimension)) with a distinct
 * dimension per random number, so its 5-sigma bound uses the real standard
 * error. raybvhallocator.cpp's counting operator new brackets the
 * allocation check, as bsdf_test.cpp's does.
 */

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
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
#include "samplingstats.h"
#include "sanitizer.h"

// Defined in raybvhallocator.cpp, alongside the replacement operator
// new/delete it counts.
extern long raybvhAllocationCount();

namespace {

constexpr std::uint32_t kSeed = 20260927u;

constexpr std::uint32_t kMirrorDraws = 1u << 12;
constexpr std::uint32_t kDielectricDraws = 1u << 16;
constexpr std::uint32_t kSphereDraws = 1u << 12;
constexpr std::uint32_t kReciprocityDraws = 1u << 12;
constexpr std::uint32_t kMixtureDraws = 1u << 16;
constexpr std::uint32_t kEtaOneDraws = 256u;
constexpr std::uint32_t kTangentDraws = 256u;
constexpr std::uint32_t kBranchDraws = 1u << 12;
constexpr std::uint32_t kMixtureBranchDraws = 1u << 14;
constexpr std::uint32_t kForwardU1Steps = 16u;
constexpr std::uint32_t kForwardU2Steps = 4u;
constexpr int kNoAllocCalls = 1000;

constexpr int kBins = 8;
constexpr int kMassPoints = 8;

constexpr double kReferenceTol = 1e-7;
constexpr double kDirTol = 1e-5;
constexpr double kPdfExactTol = 1e-6;
constexpr double kWeightRelTol = 1e-5;
constexpr double kFAbsTol = 1e-5;
constexpr double kEnergyRatioRelTol = 1e-5;
constexpr double kTightRelTol = 1e-6;
constexpr double kRelTol = 1e-6;
constexpr double kAbsTol = 1e-7;
constexpr double kMassSumTol = 1e-4;
constexpr double kEnergyFloor = 1e-4;
constexpr double kFractionFloor = 1e-4;
constexpr double kDeltaPdfTol = 1e-5;
constexpr double kShadowAbsTol = 1e-5;
constexpr double kShadowTightTol = 1e-6;
constexpr double kMinSuccessFraction = 0.9999;
constexpr double kMinBinCount = 20.0;

constexpr RtFloat kEta = 1.5f;

constexpr double kMirrorAnglesDeg[] = {0.0, 60.0, 89.0, 120.0};
constexpr std::size_t kMirrorAngleCount = sizeof(kMirrorAnglesDeg) / sizeof(kMirrorAnglesDeg[0]);
constexpr double kDielectricAnglesDeg[] = {0.0, 45.0, 60.0, 89.0, 120.0, 139.0, 150.0, 180.0};
constexpr std::size_t kDielectricAngleCount = sizeof(kDielectricAnglesDeg) / sizeof(kDielectricAnglesDeg[0]);
constexpr double kTirAngleDeg = 120.0;
// Refracting back from this angle's transmission direction lands 9.1e-5
// away in cosine from the critical angle, cos(theta_t) 0.74544680 against
// 0.74535599; F's slope there, dF/d(cosine) about -498 against -1.2 at 60
// degrees: one float ulp of cosine (about 6e-8) moves F by about 3e-5
// there, past the reciprocity check's 1e-5 tolerance. checkDielectric
// excludes it, as it excludes kTirAngleDeg, which transmits nothing.
constexpr double kNearCriticalAngleDeg = 89.0;

// Dimension bases, one block per statistical draw so no two random numbers
// in this file share one.
constexpr std::uint32_t kDimMirrorMain = 0u;          // 4 angles * 2
constexpr std::uint32_t kDimMirrorSphere = 16u;       // 4 angles * 2
constexpr std::uint32_t kDimDielectricMain = 32u;     // 8 angles * 2
constexpr std::uint32_t kDimDielectricSphere = 64u;   // 8 angles * 2
constexpr std::uint32_t kDimReciprocityBack = 96u;    // 6 angles * 2
constexpr std::uint32_t kDimMixtureMain = 128u;       // 2 angles * 2
constexpr std::uint32_t kDimEtaOne = 144u;            // 2
constexpr std::uint32_t kDimTangentMirror = 160u;     // 2
constexpr std::uint32_t kDimTangentDielectric = 164u; // 2
constexpr std::uint32_t kDimNoAlloc = 180u;           // 2

GMANVector const kN0Unnormalized(0.3f, -0.5f, 0.8f);
GMANColor const kR(0.8f, 0.5f, 0.2f);
GMANColor const kWhite(1.0f, 1.0f, 1.0f);
GMANColor const kBlack(0.0f, 0.0f, 0.0f);
GMANColor const kOutOfRangeWeight(1.4f, 0.2f, -0.3f);
GMANColor const kOutOfRangeClamped(1.0f, 0.2f, 0.0f);
GMANVector const kAxisNormal(0.0f, 0.0f, 1.0f);
GMANVector const kTangentWo(1.0f, 0.0f, 0.0f);

const auto kReflectWeight = GMANColor(0.8f, 0.5f, 0.2f);
const auto kTransmitWeight = GMANColor(0.6f, 0.3f, 0.1f);
const auto kReflectWeightMean = 0.5;
const auto kTransmitWeightMean = 1.0 / 3.0;
const auto kMixtureLambertMean = 0.2;

GMANColor const kMixtureLambert(0.3f, 0.2f, 0.1f);
GMANColor const kMixtureMirror(0.1f, 0.2f, 0.3f);
GMANColor const kMixtureDielectric(0.6f, 0.6f, 0.6f);
constexpr double kMixtureAnglesDeg[] = {60.0, 150.0};
constexpr double kMixtureExpectedMean[] = {0.6963956, 1.7086074};

// A fixed pair of draws for a check whose closure ignores them entirely (a
// mirror lobe's deterministic direction): no statistical claim is made, so
// no sampleHash dimension is spent on it.
constexpr RtFloat kFixedU1 = 0.37f;
constexpr RtFloat kFixedU2 = 0.61f;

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

std::string angleName(double degrees) { return "wo at " + std::to_string(static_cast<int>(degrees)) + " degrees"; }

double channelD(GMANColor const& c, int i) {
  if (i == 0) {
    return c.getRed();
  }
  return i == 1 ? c.getGreen() : c.getBlue();
}

// c = f * |cos(theta_i)|, a draw's branch coefficient.
GMANColor drawC(gman::BSDFDraw const& draw) { return draw.weight * draw.pdf; }

RtFloat absCosine(gman::BSDF const& closure, GMANVector const& w) { return std::fabs(closure.shadingNormal().dot(w)); }

bool nearRel(double value, double expected, double rel) {
  return std::fabs(value - expected) <= rel * std::max(std::fabs(value), std::fabs(expected));
}

bool nearRelOrAbs(double value, double expected, double rel, double abs) {
  return nearRel(value, expected, rel) || std::fabs(value - expected) <= abs;
}

bool colorNearRelOrAbs(GMANColor const& a, GMANColor const& b, double rel, double abs) {
  for (auto c = 0; c < 3; ++c) {
    if (!nearRelOrAbs(channelD(a, c), channelD(b, c), rel, abs)) {
      return false;
    }
  }
  return true;
}

bool colorNearRel(GMANColor const& a, GMANColor const& b, double rel) {
  for (auto c = 0; c < 3; ++c) {
    if (!nearRel(channelD(a, c), channelD(b, c), rel)) {
      return false;
    }
  }
  return true;
}

// Every channel of a near a single scalar, relatively.
bool colorNearRelScalar(GMANColor const& a, double expected, double rel) {
  for (auto c = 0; c < 3; ++c) {
    if (!nearRel(channelD(a, c), expected, rel)) {
      return false;
    }
  }
  return true;
}

bool colorNearAbs(GMANColor const& a, GMANColor const& b, double abs) {
  for (auto c = 0; c < 3; ++c) {
    if (std::fabs(channelD(a, c) - channelD(b, c)) > abs) {
      return false;
    }
  }
  return true;
}

bool colorExactly(GMANColor const& a, GMANColor const& b) {
  return a.getRed() == b.getRed() && a.getGreen() == b.getGreen() && a.getBlue() == b.getBlue();
}

gman::BSDF buildMirror(GMANColor const& weight) {
  auto builder = gman::BSDFBuilder(n0());
  builder.addMirror(weight);
  return builder.build();
}

gman::BSDF buildDielectric(GMANColor const& weight, RtFloat eta) {
  auto builder = gman::BSDFBuilder(n0());
  builder.addDielectric(weight, eta);
  return builder.build();
}

gman::BSDF buildDielectricPair(GMANColor const& reflectWeight, GMANColor const& transmitWeight, RtFloat eta) {
  auto builder = gman::BSDFBuilder(n0());
  builder.addDielectric(reflectWeight, transmitWeight, eta);
  return builder.build();
}

gman::BSDF buildMixture() {
  auto builder = gman::BSDFBuilder(n0());
  builder.addLambert(kMixtureLambert);
  builder.addMirror(kMixtureMirror);
  builder.addDielectric(kMixtureDielectric, kEta);
  return builder.build();
}

// ---- A double-precision vector and Fresnel/Snell reference, the test's
// own, apart from libgman. ----

struct Vec3 {
  double x, y, z;
};

Vec3 vAdd(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 vSub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 vScale(Vec3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
Vec3 vNeg(Vec3 a) { return {-a.x, -a.y, -a.z}; }
double vDot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 toVec3(GMANVector const& v) { return {v.getX(), v.getY(), v.getZ()}; }

bool vectorNear(GMANVector const& a, Vec3 const& b, double tol) {
  return std::fabs(static_cast<double>(a.getX()) - b.x) <= tol &&
         std::fabs(static_cast<double>(a.getY()) - b.y) <= tol && std::fabs(static_cast<double>(a.getZ()) - b.z) <= tol;
}

// wo reflected about n: invariant to n's sign.
Vec3 refReflect(Vec3 const& n, Vec3 const& wo) {
  const auto cosThetaO = vDot(n, wo);
  return vSub(vScale(n, 2.0 * cosThetaO), wo);
}

// Which side of normal is index 1 and which is eta, the normal oriented
// onto wo's side, and wo's cosine against it.
struct RefGeometry {
  double etaO;
  double etaI;
  Vec3 nOriented;
  double cosThetaO;
};

RefGeometry refGeometry(Vec3 const& normal, Vec3 const& wo, double eta) {
  const auto cosWoN = vDot(normal, wo);
  const auto entering = cosWoN > 0.0;
  return {entering ? 1.0 : eta, entering ? eta : 1.0, entering ? normal : vNeg(normal), std::fabs(cosWoN)};
}

// wo transmitted across nOriented's side at ratio = etaO / etaI, given
// Snell's own transmitted cosine.
Vec3 refRefract(Vec3 const& nOriented, Vec3 const& wo, double ratio, double cosThetaO, double cosThetaT) {
  return vAdd(vScale(wo, -ratio), vScale(nOriented, ratio * cosThetaO - cosThetaT));
}

struct FRef {
  double f;
  double cosThetaT;
  bool tir;
};

// The exact unpolarized Fresnel reflectance and Snell's transmitted
// cosine, from the two sides' relative indices and wo's cosine against
// the normal oriented onto wo's side.
FRef refFresnelFromCos(double etaO, double etaI, double cosThetaO) {
  const auto sinThetaO2 = std::max(0.0, 1.0 - cosThetaO * cosThetaO);
  const auto ratio = etaO / etaI;
  const auto sinThetaT2 = ratio * ratio * sinThetaO2;
  if (sinThetaT2 >= 1.0) {
    return {1.0, 0.0, true};
  }
  const auto cosThetaT = std::sqrt(1.0 - sinThetaT2);
  const auto rs = (etaO * cosThetaO - etaI * cosThetaT) / (etaO * cosThetaO + etaI * cosThetaT);
  const auto rp = (etaI * cosThetaO - etaO * cosThetaT) / (etaI * cosThetaO + etaO * cosThetaT);
  return {0.5 * (rs * rs + rp * rp), cosThetaT, false};
}

// F at the exact double angle degrees from N0, eta the dielectric's
// relative index: checkReference's own self-check uses this apart from any
// float wo.
FRef refFAtAngle(double degrees, double eta) {
  const auto theta = degrees * std::numbers::pi / 180.0;
  const auto cosWoN = std::cos(theta);
  const auto entering = cosWoN > 0.0;
  const auto etaO = entering ? 1.0 : eta;
  const auto etaI = entering ? eta : 1.0;
  return refFresnelFromCos(etaO, etaI, std::fabs(cosWoN));
}

// ---- The reference's own pinned values. ----

void checkReference() {
  struct FCase {
    double angleDeg;
    double expectedF;
  };
  FCase const cases[] = {
      {0.0, 0.04},         {45.0, 0.05023991},  {60.0, 0.08918671}, {89.0, 0.90418495},
      {139.0, 0.37975127}, {150.0, 0.05519017}, {180.0, 0.04},
  };
  auto fOk = true;
  for (auto const& c : cases) {
    fOk = fOk && std::fabs(refFAtAngle(c.angleDeg, kEta).f - c.expectedF) <= kReferenceTol;
  }
  check(fOk, "reference: F at 0, 45, 60, 89, 139, 150 and 180 degrees matches the pinned values within 1e-7");

  const auto tir = refFAtAngle(kTirAngleDeg, kEta);
  check(tir.tir && tir.f == 1.0, "reference: F at 120 degrees is total internal reflection, F exactly 1");

  const auto enter41 = refFresnelFromCos(1.0, kEta, std::cos(41.0 * std::numbers::pi / 180.0));
  const auto enter30 = refFresnelFromCos(1.0, kEta, std::cos(30.0 * std::numbers::pi / 180.0));
  check(std::fabs(enter41.f - 0.04646058) <= kReferenceTol,
        "reference: F entering from index 1 at 41 degrees incidence matches 0.04646058 within 1e-7");
  check(std::fabs(enter30.f - 0.04152263) <= kReferenceTol,
        "reference: F entering from index 1 at 30 degrees incidence matches 0.04152263 within 1e-7");

  const auto scaleAt0 = 1.0 / (static_cast<double>(kEta) * static_cast<double>(kEta));
  const auto scaleAt180 = static_cast<double>(kEta) * static_cast<double>(kEta);
  check(std::fabs(scaleAt0 - 0.44444444) <= kReferenceTol,
        "reference: the scale at 0 degrees is 0.44444444 within 1e-7");
  check(std::fabs(scaleAt180 - 2.25) <= kReferenceTol, "reference: the scale at 180 degrees is 2.25 within 1e-7");
  check(std::fabs((1.0 - 0.04) * scaleAt0 - 0.42666667) <= kReferenceTol,
        "reference: a white transmission's c at 0 degrees is 0.42666667 within 1e-7");
  check(std::fabs((1.0 - 0.04) * scaleAt180 - 2.16) <= kReferenceTol,
        "reference: a white transmission's c at 180 degrees is 2.16 within 1e-7");

  const auto criticalAngleDeg = std::asin(1.0 / static_cast<double>(kEta)) * 180.0 / std::numbers::pi;
  check(std::fabs(criticalAngleDeg - 41.8103149) <= kReferenceTol,
        "reference: the critical angle inside is 41.8103149 degrees within 1e-7");
}

// ---- The mirror. ----

void checkMirror() {
  const auto closure = buildMirror(kR);
  const auto n0d = toVec3(n0());

  for (auto k = std::size_t{0}; k < kMirrorAngleCount; ++k) {
    const auto angle = kMirrorAnglesDeg[k];
    const auto wo = woAt(angle);
    const auto woD = toVec3(wo);
    const auto reflectedD = refReflect(n0d, woD);
    const auto name = "mirror, " + angleName(angle);
    const auto dim = kDimMirrorMain + 2u * static_cast<std::uint32_t>(k);

    const auto view = closure.toward(wo);
    auto succOk = true;
    auto deltaOk = true;
    auto dirOk = true;
    auto pdfOk = true;
    auto cOk = true;
    auto wis = std::vector<GMANVector>();
    wis.reserve(kMirrorDraws);
    for (auto i = std::uint32_t{0}; i < kMirrorDraws; ++i) {
      const auto s = view.sample(uniform(i, dim), uniform(i, dim + 1u));
      succOk = succOk && s.pdf > 0.0f;
      if (!(s.pdf > 0.0f)) {
        continue;
      }
      deltaOk = deltaOk && s.isDelta && s.lobeIndex == 0;
      dirOk = dirOk && vectorNear(s.wi, reflectedD, kDirTol);
      pdfOk = pdfOk && std::fabs(static_cast<double>(s.pdf) - 1.0) <= kPdfExactTol;
      cOk = cOk && colorNearRel(drawC(s), kR, kWeightRelTol);
      wis.push_back(s.wi);
    }
    check(succOk, name + ": every draw succeeds");
    check(deltaOk, name + ": every draw reports isDelta true and lobeIndex 0");
    check(dirOk, name + ": every draw's wi equals the reference reflection within 1e-5 per component");
    check(pdfOk, name + ": every draw's pdf is 1 within 1e-6");
    check(cOk, name + ": every draw's c equals R within 1e-5 relative per channel");

    auto ownOffOk = true;
    for (auto const& wi : wis) {
      ownOffOk = ownOffOk && colorExactly(view.eval(wi), kBlack) && view.pdf(wi) == 0.0f;
    }
    check(ownOffOk, name + ": eval is black and pdf is 0 at each draw's own wi");

    const auto sphereDim = kDimMirrorSphere + 2u * static_cast<std::uint32_t>(k);
    auto sphereOffOk = true;
    for (auto i = std::uint32_t{0}; i < kSphereDraws; ++i) {
      const auto dir = gman::uniformSphere(uniform(i, sphereDim), uniform(i, sphereDim + 1u));
      sphereOffOk = sphereOffOk && colorExactly(view.eval(dir), kBlack) && view.pdf(dir) == 0.0f;
    }
    check(sphereOffOk, name + ": eval is black and pdf is 0 at 2^12 uniformSphere directions");
  }
}

// The mirror's own reciprocity: the draw from wi returns wo with the same c.
void checkMirrorReciprocity() {
  const auto closure = buildMirror(kR);
  auto ok = true;
  for (auto k = std::size_t{0}; k < kMirrorAngleCount; ++k) {
    const auto wo = woAt(kMirrorAnglesDeg[k]);
    const auto forward = closure.toward(wo).sample(kFixedU1, kFixedU2);
    const auto c1 = drawC(forward);
    const auto backward = closure.toward(forward.wi).sample(kFixedU1, kFixedU2);
    const auto c2 = drawC(backward);
    ok = ok && vectorNear(backward.wi, toVec3(wo), kDirTol) && colorNearRel(c2, c1, kWeightRelTol);
  }
  check(ok, "reciprocity, mirror: at each of the mirror's own wo angles, the draw from wi returns wo within 1e-5 "
            "with the same c within 1e-5 relative");
}

// ---- The dielectric: direction, energy and reciprocity. ----

// What the energy and reciprocity checks need from a dielectric angle's
// main draws pass.
struct DielectricAngleResult {
  bool hasFirstReflected = false;
  GMANColor firstReflectedC{0.0f, 0.0f, 0.0f};
  bool hasFirstTransmitted = false;
  GMANVector firstTransmittedWi;
  GMANColor firstTransmittedC{0.0f, 0.0f, 0.0f};
};

// The dielectric's own checks for one angle, over kDielectricDraws draws of
// a white closure; returns what the energy and reciprocity checks need from
// those same draws.
DielectricAngleResult checkDielectricAngle(double angle, RefGeometry const& geo, FRef const& fr, double scale,
                                           std::size_t angleIndex) {
  const auto wo = woAt(angle);
  const auto cosThetaO = n0().dot(wo);
  const auto name = "dielectric, " + angleName(angle);
  const auto pairedCheck = angle == 60.0;
  const auto dim = kDimDielectricMain + 2u * static_cast<std::uint32_t>(angleIndex);
  const auto sphereDim = kDimDielectricSphere + 2u * static_cast<std::uint32_t>(angleIndex);

  const auto view = buildDielectric(kWhite, kEta).toward(wo);
  const auto viewR = buildDielectric(kR, kEta).toward(wo);
  const auto n0d = toVec3(n0());
  const auto woD = toVec3(wo);
  const auto reflectedD = refReflect(n0d, woD);
  const auto transmittedD =
      fr.tir ? Vec3{0.0, 0.0, 0.0} : refRefract(geo.nOriented, woD, geo.etaO / geo.etaI, geo.cosThetaO, fr.cosThetaT);

  auto result = DielectricAngleResult();
  auto successes = std::uint32_t{0};
  auto reflected = std::uint32_t{0};
  auto deltaOk = true;
  auto reflectDirOk = true;
  auto reflectPdfOk = true;
  auto reflectCOk = true;
  auto transmitDirOk = true;
  auto transmitPdfOk = true;
  auto transmitCOk = true;
  auto ownOffOk = true;
  auto energyRatioOk = true;
  auto pairedOk = true;

  for (auto i = std::uint32_t{0}; i < kDielectricDraws; ++i) {
    const auto u1 = uniform(i, dim);
    const auto u2 = uniform(i, dim + 1u);
    const auto s = view.sample(u1, u2);
    if (!(s.pdf > 0.0f)) {
      continue;
    }
    ++successes;
    deltaOk = deltaOk && s.isDelta && s.lobeIndex == 0;

    const auto cosThetaI = n0().dot(s.wi);
    const auto isReflected = cosThetaO * cosThetaI > 0.0f;
    const auto c = drawC(s);
    const auto drawScale = isReflected ? 1.0 : scale;
    for (auto ch = 0; ch < 3; ++ch) {
      energyRatioOk = energyRatioOk && nearRel(channelD(s.weight, ch) / drawScale, 1.0, kEnergyRatioRelTol);
    }

    if (isReflected) {
      ++reflected;
      reflectDirOk = reflectDirOk && vectorNear(s.wi, reflectedD, kDirTol);
      reflectPdfOk = reflectPdfOk && std::fabs(static_cast<double>(s.pdf) - fr.f) <= kFAbsTol;
      reflectCOk = reflectCOk && colorNearRelScalar(c, fr.f, kWeightRelTol);
      if (!result.hasFirstReflected) {
        result.hasFirstReflected = true;
        result.firstReflectedC = c;
      }
    } else {
      transmitDirOk = transmitDirOk && !fr.tir && vectorNear(s.wi, transmittedD, kDirTol);
      transmitPdfOk = transmitPdfOk && std::fabs(static_cast<double>(s.pdf) - (1.0 - fr.f)) <= kFAbsTol;
      transmitCOk = transmitCOk && colorNearRelScalar(c, (1.0 - fr.f) * scale, kWeightRelTol);
      if (!result.hasFirstTransmitted) {
        result.hasFirstTransmitted = true;
        result.firstTransmittedWi = s.wi;
        result.firstTransmittedC = c;
      }
    }
    ownOffOk = ownOffOk && colorExactly(view.eval(s.wi), kBlack) && view.pdf(s.wi) == 0.0f;

    if (pairedCheck) {
      const auto sR = viewR.sample(u1, u2);
      const auto cR = drawC(sR);
      const auto expectedCR = GMANColor(static_cast<RtFloat>(channelD(c, 0) * kR.getRed()),
                                        static_cast<RtFloat>(channelD(c, 1) * kR.getGreen()),
                                        static_cast<RtFloat>(channelD(c, 2) * kR.getBlue()));
      pairedOk = pairedOk && sR.pdf > 0.0f && colorNearRel(cR, expectedCR, kWeightRelTol);
    }
  }

  check(successes == kDielectricDraws, name + ": every draw succeeds");
  check(deltaOk, name + ": every draw reports isDelta true and lobeIndex 0");
  check(reflectDirOk, name + ": every reflected draw's wi equals the reference reflection within 1e-5 per component");
  check(reflectPdfOk, name + ": every reflected draw's pdf equals F within 1e-5 absolute");
  check(reflectCOk, name + ": every reflected draw's c equals F within 1e-5 relative");
  check(transmitDirOk,
        name + ": every transmitted draw's wi equals the reference refraction within 1e-5 per component");
  check(transmitPdfOk, name + ": every transmitted draw's pdf equals 1 - F within 1e-5 absolute");
  check(transmitCOk, name + ": every transmitted draw's c equals (1 - F) times the scale within 1e-5 relative");
  check(ownOffOk, name + ": eval is black and pdf is 0 at each draw's own wi");
  check(energyRatioOk, name + ": every draw's c/pdf divided by its scale is 1 within 1e-5 relative");
  if (pairedCheck) {
    check(pairedOk, name + ": at weight R, every draw's c is the white closure's c times R within 1e-5 relative");
  }

  if (fr.tir) {
    check(reflected == successes && successes == kDielectricDraws,
          name + ": at total internal reflection, every draw reflects");
  } else {
    const auto n = static_cast<double>(successes);
    const auto fraction = static_cast<double>(reflected) / n;
    const auto sigma = std::sqrt(fr.f * (1.0 - fr.f) / n);
    std::printf("info: %s: reflected fraction %.6f against F %.6f, sigma %.6f (%.3f sigma)\n", name.c_str(), fraction,
                fr.f, sigma, sigma > 0.0 ? std::fabs(fraction - fr.f) / sigma : 0.0);
    check(std::fabs(fraction - fr.f) <= std::max(5.0 * sigma, kFractionFloor),
          name + ": the reflected fraction of all draws is within 5sigma of F");
  }

  auto sphereOffOk = true;
  for (auto i = std::uint32_t{0}; i < kSphereDraws; ++i) {
    const auto dir = gman::uniformSphere(uniform(i, sphereDim), uniform(i, sphereDim + 1u));
    sphereOffOk = sphereOffOk && colorExactly(view.eval(dir), kBlack) && view.pdf(dir) == 0.0f;
  }
  check(sphereOffOk, name + ": eval is black and pdf is 0 at 2^12 uniformSphere directions");

  return result;
}

// Energy, from the same first-reflected/first-transmitted draws the
// dielectric's own checks captured.
void checkDielectricEnergy(DielectricAngleResult const& result, FRef const& fr, double scale, double angle) {
  const auto name = "energy, dielectric, " + angleName(angle);
  if (fr.tir) {
    check(result.hasFirstReflected && colorNearAbs(result.firstReflectedC, kWhite, kWeightRelTol),
          name + ": at total internal reflection, the reflected c alone is 1 within 1e-5");
    return;
  }
  const auto bothOccurred = result.hasFirstReflected && result.hasFirstTransmitted;
  check(bothOccurred, name + ": both a reflected and a transmitted draw occur");
  if (!bothOccurred) {
    return;
  }
  const auto transmittedOverScale = result.firstTransmittedC * static_cast<RtFloat>(1.0 / scale);
  const auto sum = result.firstReflectedC + transmittedOverScale;
  check(colorNearAbs(sum, kWhite, kWeightRelTol),
        name + ": the first reflected draw's c plus the first transmitted draw's c divided by its scale is 1 "
               "within 1e-5");
}

// Reciprocity's dielectric half, skipped at 89 degrees (see
// checkDielectric): from the first transmitted draw's wi, 2^12 draws whose
// transmitted ones return wo and whose reflected ones report the forward
// reflected pdf, and Veach's generalized reciprocity on c and c'.
void checkDielectricReciprocity(DielectricAngleResult const& result, RefGeometry const& geo, FRef const& fr,
                                double angle, std::uint32_t dim) {
  const auto name = "reciprocity, dielectric, " + angleName(angle);
  if (!result.hasFirstTransmitted) {
    check(false, name + ": a transmitted draw exists to test reciprocity from");
    return;
  }
  const auto wi = result.firstTransmittedWi;
  const auto view = buildDielectric(kWhite, kEta).toward(wi);
  const auto woRef = toVec3(woAt(angle));

  auto backDirOk = true;
  auto reflectPdfOk = true;
  auto foundBack = false;
  auto cPrime = GMANColor(0.0f, 0.0f, 0.0f);
  for (auto i = std::uint32_t{0}; i < kReciprocityDraws; ++i) {
    const auto s = view.sample(uniform(i, dim), uniform(i, dim + 1u));
    if (!(s.pdf > 0.0f)) {
      continue;
    }
    const auto cosThetaO2 = n0().dot(wi);
    const auto cosThetaI2 = n0().dot(s.wi);
    if (cosThetaO2 * cosThetaI2 > 0.0f) {
      reflectPdfOk = reflectPdfOk && std::fabs(static_cast<double>(s.pdf) - fr.f) <= kFAbsTol;
    } else {
      backDirOk = backDirOk && vectorNear(s.wi, woRef, kDirTol);
      if (!foundBack) {
        foundBack = true;
        cPrime = drawC(s);
      }
    }
  }
  check(backDirOk, name + ": every transmitted draw from wi returns wo within 1e-5 per component");
  check(reflectPdfOk, name + ": every reflected draw from wi reports the forward reflected pdf within 1e-5");
  check(foundBack, name + ": a transmitted draw from wi occurs");
  if (!foundBack) {
    return;
  }
  const auto lhsFactor = (geo.etaI / geo.etaO) * (geo.etaI / geo.etaO);
  const auto rhsFactor = (geo.etaO / geo.etaI) * (geo.etaO / geo.etaI);
  auto reciprocityOk = true;
  for (auto ch = 0; ch < 3; ++ch) {
    const auto lhs = channelD(result.firstTransmittedC, ch) * lhsFactor;
    const auto rhs = channelD(cPrime, ch) * rhsFactor;
    reciprocityOk = reciprocityOk && nearRel(lhs, rhs, kWeightRelTol);
  }
  check(reciprocityOk, name + ": c * (eta_i / eta_o)^2 equals c' * (eta_o / eta_i)^2 within 1e-5 relative");
}

void checkDielectric() {
  const auto n0d = toVec3(n0());
  DielectricAngleResult results[kDielectricAngleCount];
  RefGeometry geos[kDielectricAngleCount];
  FRef frs[kDielectricAngleCount];
  double scales[kDielectricAngleCount];

  for (auto k = std::size_t{0}; k < kDielectricAngleCount; ++k) {
    const auto angle = kDielectricAnglesDeg[k];
    const auto wo = woAt(angle);
    const auto woD = toVec3(wo);
    const auto geo = refGeometry(n0d, woD, static_cast<double>(kEta));
    const auto fr = refFresnelFromCos(geo.etaO, geo.etaI, geo.cosThetaO);
    const auto ratio = geo.etaO / geo.etaI;
    const auto scale = ratio * ratio;

    geos[k] = geo;
    frs[k] = fr;
    scales[k] = scale;
    results[k] = checkDielectricAngle(angle, geo, fr, scale, k);
  }

  for (auto k = std::size_t{0}; k < kDielectricAngleCount; ++k) {
    checkDielectricEnergy(results[k], frs[k], scales[k], kDielectricAnglesDeg[k]);
  }

  auto backCounter = std::uint32_t{0};
  for (auto k = std::size_t{0}; k < kDielectricAngleCount; ++k) {
    if (kDielectricAnglesDeg[k] == kTirAngleDeg || kDielectricAnglesDeg[k] == kNearCriticalAngleDeg) {
      continue;
    }
    const auto dim = kDimReciprocityBack + 2u * backCounter;
    ++backCounter;
    checkDielectricReciprocity(results[k], geos[k], frs[k], kDielectricAnglesDeg[k], dim);
  }

  checkMirrorReciprocity();
}

// ---- The mixture. ----

// A midpoint-rule mass of the closure's own pdf, and the deviation of a
// real sample() run's counts from N * mass, over the 64 Lambert bins plus
// one pooled delta bin, bins below 20 expected pooled into one.
void checkMixtureAngle(double angle, std::uint32_t dim) {
  const auto wo = woAt(angle);
  const auto closure = buildMixture();
  const auto cosThetaO = n0().dot(wo);
  const auto name = "mixture, " + angleName(angle);

  const auto n0d = toVec3(n0());
  const auto woD = toVec3(wo);
  const auto geo = refGeometry(n0d, woD, static_cast<double>(kEta));
  const auto fr = refFresnelFromCos(geo.etaO, geo.etaI, geo.cosThetaO);
  const auto ratio = geo.etaO / geo.etaI;
  const auto scale = ratio * ratio;

  check(colorExactly(closure.rhoD(), kMixtureLambert), name + ": rhoD is exactly (0.3, 0.2, 0.1)");
  check(closure.lobeCount() == 3, name + ": lobeCount is 3");
  const auto view = closure.toward(wo);
  const auto expectedEval = kMixtureLambert * static_cast<RtFloat>(std::numbers::inv_pi) * absCosine(closure, wo);
  check(colorNearRel(view.eval(wo), expectedEval, kTightRelTol),
        name + ": eval on wo's side is (0.3, 0.2, 0.1) * |cos(theta_i)| / pi within 1e-6 relative");
  const auto expectedPdf = 0.2 * std::fabs(static_cast<double>(cosThetaO)) / std::numbers::pi;
  check(nearRel(static_cast<double>(view.pdf(wo)), expectedPdf, kTightRelTol),
        name + ": pdf is 0.2 * |cos(theta_i)| / pi within 1e-6 relative");

  auto successes = std::uint32_t{0};
  auto lobe0 = std::uint32_t{0};
  auto lobe1 = std::uint32_t{0};
  auto lobe2Reflected = std::uint32_t{0};
  auto lobe2Transmitted = std::uint32_t{0};
  auto deltaSuccesses = std::uint32_t{0};
  auto lambertReportOk = true;
  auto mirrorReportOk = true;
  auto dielectricReportOk = true;
  auto lambertWis = std::vector<GMANVector>();
  std::vector<double> energyTerms[3];
  for (auto& t : energyTerms) {
    t.assign(kMixtureDraws, 0.0);
  }

  for (auto i = std::uint32_t{0}; i < kMixtureDraws; ++i) {
    const auto s = view.sample(uniform(i, dim), uniform(i, dim + 1u));
    if (!(s.pdf > 0.0f)) {
      continue;
    }
    ++successes;
    const auto cosThetaI = n0().dot(s.wi);
    for (auto ch = 0; ch < 3; ++ch) {
      energyTerms[ch][i] = channelD(s.weight, ch);
    }

    if (s.lobeIndex == 0) {
      ++lobe0;
      lambertReportOk = lambertReportOk && !s.isDelta &&
                        colorNearRelOrAbs(drawC(s), view.eval(s.wi), kRelTol, kAbsTol * absCosine(closure, s.wi)) &&
                        nearRelOrAbs(static_cast<double>(s.pdf), static_cast<double>(view.pdf(s.wi)), kRelTol, kAbsTol);
      lambertWis.push_back(s.wi);
    } else if (s.lobeIndex == 1) {
      ++lobe1;
      ++deltaSuccesses;
      const auto c = drawC(s);
      mirrorReportOk = mirrorReportOk && s.isDelta && std::fabs(static_cast<double>(s.pdf) - 0.2) <= kDeltaPdfTol &&
                       colorNearRel(c, kMixtureMirror, kWeightRelTol);
    } else {
      ++deltaSuccesses;
      const auto c = drawC(s);
      const auto isReflected = cosThetaO * cosThetaI > 0.0f;
      if (isReflected) {
        ++lobe2Reflected;
        dielectricReportOk = dielectricReportOk && s.isDelta &&
                             std::fabs(static_cast<double>(s.pdf) - 0.6 * fr.f) <= kDeltaPdfTol &&
                             colorNearRelScalar(c, 0.6 * fr.f, kWeightRelTol);
      } else {
        ++lobe2Transmitted;
        dielectricReportOk = dielectricReportOk && s.isDelta &&
                             std::fabs(static_cast<double>(s.pdf) - 0.6 * (1.0 - fr.f)) <= kDeltaPdfTol &&
                             colorNearRelScalar(c, 0.6 * (1.0 - fr.f) * scale, kWeightRelTol);
      }
    }
  }

  check(successes >= static_cast<std::uint32_t>(kMinSuccessFraction * kMixtureDraws),
        name + ": at least 99.99% of draws succeed");
  check(lambertReportOk, name + ": a lambert draw reports isDelta false and matches eval/pdf at its wi");
  check(mirrorReportOk,
        name + ": a mirror draw reports isDelta true, pdf 0.2 within 1e-5 and c (0.1, 0.2, 0.3) within 1e-5 "
               "relative");
  check(dielectricReportOk, name + ": a dielectric draw reports isDelta true and its branch's pdf and c within 1e-5");

  const auto n = static_cast<double>(kMixtureDraws);
  struct FractionCase {
    std::uint32_t count;
    double p;
    char const* label;
  };
  FractionCase const fractionCases[] = {
      {lobe0, 0.2, "lobeIndex 0"},
      {lobe1, 0.2, "lobeIndex 1"},
      {lobe2Reflected, 0.6 * fr.f, "lobeIndex 2 reflected"},
      {lobe2Transmitted, 0.6 * (1.0 - fr.f), "lobeIndex 2 transmitted"},
  };
  for (auto const& fc : fractionCases) {
    const auto fraction = static_cast<double>(fc.count) / n;
    const auto sigma = std::sqrt(fc.p * (1.0 - fc.p) / n);
    std::printf("info: %s, %s: fraction %.7f against %.7f, sigma %.7f (%.3f sigma)\n", name.c_str(), fc.label, fraction,
                fc.p, sigma, sigma > 0.0 ? std::fabs(fraction - fc.p) / sigma : 0.0);
    check(std::fabs(fraction - fc.p) <= std::max(5.0 * sigma, kFractionFloor),
          name + ": the fraction with " + fc.label + " is within 5sigma of its target");
  }

  // The 64 Lambert bins plus the delta successes' pooled bin.
  const auto normal = woNormal(wo);
  const auto frame = gman::tangentFrame(normal);
  const auto dCos = 1.0 / kBins;
  const auto dPhi = 2.0 * std::numbers::pi / kBins;
  const auto cellArea = (dCos / kMassPoints) * (dPhi / kMassPoints);

  auto counts = std::vector<double>(static_cast<std::size_t>(kBins) * static_cast<std::size_t>(kBins), 0.0);
  for (auto const& wi : lambertWis) {
    const auto local = frame.toLocal(wi);
    auto phi = std::atan2(static_cast<double>(local.getY()), static_cast<double>(local.getX()));
    if (phi < 0.0) {
      phi += 2.0 * std::numbers::pi;
    }
    const auto cosBin = std::clamp(static_cast<int>(static_cast<double>(local.getZ()) / dCos), 0, kBins - 1);
    const auto phiBin = std::clamp(static_cast<int>(phi / dPhi), 0, kBins - 1);
    counts[static_cast<std::size_t>(cosBin * kBins + phiBin)] += 1.0;
  }

  const auto nSuccesses = static_cast<double>(successes);
  auto lambertMassSum = 0.0;
  auto pooledMass = 0.0;
  auto pooledCount = 0.0;
  auto binsOk = true;
  auto maxDeviationSigma = 0.0;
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
      lambertMassSum += mass;
      const auto expected = nSuccesses * mass;
      const auto count = counts[static_cast<std::size_t>(i * kBins + j)];
      if (expected < kMinBinCount) {
        pooledMass += mass;
        pooledCount += count;
        continue;
      }
      const auto sigma = std::sqrt(expected * (1.0 - mass));
      const auto deviation = std::fabs(count - expected);
      binsOk = binsOk && deviation <= 5.0 * sigma;
      if (sigma > 0.0) {
        maxDeviationSigma = std::max(maxDeviationSigma, deviation / sigma);
      }
    }
  }

  const auto deltaMass = 0.8;
  const auto deltaExpected = nSuccesses * deltaMass;
  const auto deltaCount = static_cast<double>(deltaSuccesses);
  if (deltaExpected < kMinBinCount) {
    pooledMass += deltaMass;
    pooledCount += deltaCount;
  } else {
    const auto sigma = std::sqrt(deltaExpected * (1.0 - deltaMass));
    const auto deviation = std::fabs(deltaCount - deltaExpected);
    binsOk = binsOk && deviation <= 5.0 * sigma;
    if (sigma > 0.0) {
      maxDeviationSigma = std::max(maxDeviationSigma, deviation / sigma);
    }
  }
  if (pooledMass > 0.0) {
    const auto expected = nSuccesses * pooledMass;
    const auto sigma = std::sqrt(expected * (1.0 - pooledMass));
    const auto deviation = std::fabs(pooledCount - expected);
    binsOk = binsOk && deviation <= 5.0 * sigma;
    if (sigma > 0.0) {
      maxDeviationSigma = std::max(maxDeviationSigma, deviation / sigma);
    }
  }
  std::printf("info: %s: %u successes, lambert mass sum %.8f, largest bin deviation %.3f sigma\n", name.c_str(),
              successes, lambertMassSum, maxDeviationSigma);
  check(std::fabs(lambertMassSum - 0.2) <= kMassSumTol, name + ": the lambert masses sum to 0.2 within 1e-4");
  check(binsOk, name + ": every bin count, the delta bin included, is within 5sigma of N * mass");

  const auto expectedMean = angle == kMixtureAnglesDeg[0] ? kMixtureExpectedMean[0] : kMixtureExpectedMean[1];
  for (auto ch = 0; ch < 3; ++ch) {
    const auto stat = meanStderr(energyTerms[ch]);
    std::printf("info: %s, channel %d: mean %.7f, sigma %.7f, expected %.7f\n", name.c_str(), ch, stat.mean,
                stat.stderrOfMean, expectedMean);
    checkNear(stat.mean, expectedMean, stat.stderrOfMean, kEnergyFloor,
              name + ", channel " + std::to_string(ch) +
                  ": the mean of f * |cos(theta_i)| / pdf is within 5sigma of the target, floor 1e-4");
  }
}

void checkMixture() {
  for (auto k = std::size_t{0}; k < 2; ++k) {
    const auto dim = kDimMixtureMain + 2u * static_cast<std::uint32_t>(k);
    checkMixtureAngle(kMixtureAnglesDeg[k], dim);
  }
}

// ---- Clamps, eta, capacity and failed draws. ----

void checkClampsEtaCapacityFailedDraws() {
  auto mirrorClosureBuilder = gman::BSDFBuilder(n0());
  mirrorClosureBuilder.addMirror(kOutOfRangeWeight);
  const auto mirrorClosure = mirrorClosureBuilder.build();
  check(mirrorClosure.lobeCount() == 1 && mirrorClosure.lobe(0).kind == gman::LobeKind::mirror &&
            colorExactly(mirrorClosure.lobe(0).weight, kOutOfRangeClamped) && mirrorClosure.lobe(0).alpha == 0.0f &&
            mirrorClosure.lobe(0).eta == 0.0f,
        "addMirror((1.4, 0.2, -0.3)) yields weight exactly (1, 0.2, 0), alpha 0 and eta 0");

  auto dielectricClosureBuilder = gman::BSDFBuilder(n0());
  dielectricClosureBuilder.addDielectric(kOutOfRangeWeight, kEta);
  const auto dielectricClosure = dielectricClosureBuilder.build();
  check(dielectricClosure.lobeCount() == 1 && dielectricClosure.lobe(0).kind == gman::LobeKind::dielectric &&
            colorExactly(dielectricClosure.lobe(0).weight, kOutOfRangeClamped) &&
            dielectricClosure.lobe(0).alpha == 0.0f && dielectricClosure.lobe(0).eta == kEta,
        "addDielectric((1.4, 0.2, -0.3), 1.5) yields weight exactly (1, 0.2, 0), alpha 0 and eta exactly 1.5");

  const auto nan = std::nanf("");
  auto mirrorNaNBuilder = gman::BSDFBuilder(n0());
  mirrorNaNBuilder.addMirror(GMANColor(nan, 0.2f, -0.3f));
  const auto mirrorNaN = mirrorNaNBuilder.build();
  auto dielectricNaNBuilder = gman::BSDFBuilder(n0());
  dielectricNaNBuilder.addDielectric(GMANColor(nan, 0.2f, -0.3f), kEta);
  const auto dielectricNaN = dielectricNaNBuilder.build();
  check(mirrorNaN.lobe(0).weight.getRed() == 0.0f && dielectricNaN.lobe(0).weight.getRed() == 0.0f,
        "a NaN weight channel stores 0 in both addMirror and addDielectric");

  struct EtaCase {
    RtFloat input;
    RtFloat expected;
  };
  EtaCase const etaCases[] = {
      {nan, 1.0f},    {0.0f, 1.0f},   {-1.0f, 1.0f},
      {1e-3f, 0.01f}, {1e3f, 100.0f}, {std::numeric_limits<RtFloat>::infinity(), 100.0f},
  };
  auto etaOk = true;
  for (auto const& c : etaCases) {
    auto closureBuilder = gman::BSDFBuilder(n0());
    closureBuilder.addDielectric(kWhite, c.input);
    const auto closure = closureBuilder.build();
    etaOk = etaOk && closure.lobe(0).eta == c.expected;
  }
  check(etaOk, "eta of NaN, 0 and -1 store exactly 1; 1e-3 stores exactly 0.01; 1e3 and infinity store exactly 100");

  const auto wo60 = woAt(60.0);
  const auto indexMatched = buildDielectric(kR, 1.0f).toward(wo60);
  const auto negWo60D = vNeg(toVec3(wo60));
  auto transmitOk = true;
  auto pdfOneOk = true;
  auto cOk = true;
  for (auto i = std::uint32_t{0}; i < kEtaOneDraws; ++i) {
    const auto s = indexMatched.sample(uniform(i, kDimEtaOne), uniform(i, kDimEtaOne + 1u));
    transmitOk = transmitOk && s.pdf > 0.0f && s.isDelta && vectorNear(s.wi, negWo60D, kDirTol);
    pdfOneOk = pdfOneOk && std::fabs(static_cast<double>(s.pdf) - 1.0) <= kPdfExactTol;
    cOk = cOk && colorNearRel(drawC(s), kR, kWeightRelTol);
  }
  check(transmitOk, "at eta 1 and the 60-degree wo, every draw transmits with wi = -wo within 1e-5");
  check(pdfOneOk, "at eta 1 and the 60-degree wo, every draw's pdf is 1 within 1e-6");
  check(cOk, "at eta 1 and the 60-degree wo, every draw's c is the weight within 1e-5 relative");

  auto lambertOnlyBuilder = gman::BSDFBuilder(n0());
  lambertOnlyBuilder.addLambert(kR);
  const auto lambertOnly = lambertOnlyBuilder.build();
  auto ggxOnlyBuilder = gman::BSDFBuilder(n0());
  ggxOnlyBuilder.addGGX(kR, 0.3f);
  const auto ggxOnly = ggxOnlyBuilder.build();
  check(lambertOnly.lobe(0).eta == 0.0f && ggxOnly.lobe(0).eta == 0.0f, "a lambert and a ggx lobe each read eta 0");

  auto fullBuilder = gman::BSDFBuilder(n0());
  auto addsOk = true;
  for (auto i = std::size_t{0}; i < gman::BSDF::kMaxLobes; ++i) {
    try {
      switch (i % 4) {
      case 0:
        fullBuilder.addLambert(kR);
        break;
      case 1:
        fullBuilder.addGGX(kR, 0.3f);
        break;
      case 2:
        fullBuilder.addMirror(kR);
        break;
      default:
        fullBuilder.addDielectric(kWhite, kEta);
        break;
      }
    } catch (GMANError const&) {
      addsOk = false;
    }
  }
  check(addsOk && fullBuilder.build().lobeCount() == gman::BSDF::kMaxLobes,
        "kMaxLobes calls mixing all four adders succeed");

  auto mirrorThrew = false;
  auto dielectricThrew = false;
  try {
    fullBuilder.addMirror(kR);
  } catch (GMANError const& e) {
    mirrorThrew = e.getCode() == RIE_LIMIT;
  }
  try {
    fullBuilder.addDielectric(kWhite, kEta);
  } catch (GMANError const& e) {
    dielectricThrew = e.getCode() == RIE_LIMIT;
  }
  check(mirrorThrew && dielectricThrew && fullBuilder.build().lobeCount() == gman::BSDF::kMaxLobes,
        "one more addMirror and one more addDielectric each throw GMANError RIE_LIMIT, and lobeCount stays "
        "kMaxLobes");

  auto tangentMirrorBuilder = gman::BSDFBuilder(kAxisNormal);
  tangentMirrorBuilder.addMirror(kR);
  const auto tangentMirror = tangentMirrorBuilder.build().toward(kTangentWo);
  auto tangentDielectricBuilder = gman::BSDFBuilder(kAxisNormal);
  tangentDielectricBuilder.addDielectric(kWhite, kEta);
  const auto tangentDielectric = tangentDielectricBuilder.build().toward(kTangentWo);
  auto mirrorZero = true;
  auto dielectricZero = true;
  for (auto i = std::uint32_t{0}; i < kTangentDraws; ++i) {
    const auto s1 = tangentMirror.sample(uniform(i, kDimTangentMirror), uniform(i, kDimTangentMirror + 1u));
    mirrorZero = mirrorZero && s1.pdf == 0.0f;
    const auto s2 = tangentDielectric.sample(uniform(i, kDimTangentDielectric), uniform(i, kDimTangentDielectric + 1u));
    dielectricZero = dielectricZero && s2.pdf == 0.0f;
  }
  check(mirrorZero, "at normal (0, 0, 1) with wo = (1, 0, 0), 256 draws from a mirror closure all answer pdf 0");
  check(dielectricZero,
        "at normal (0, 0, 1) with wo = (1, 0, 0), 256 draws from a dielectric closure all answer pdf 0");
}

// ---- Shadow transmittance. ----

double fAir(GMANVector const& w) {
  const auto cosTheta = static_cast<double>(std::fabs(n0().dot(w)));
  return refFresnelFromCos(1.0, static_cast<double>(kEta), cosTheta).f;
}

void checkShadowTransmittance() {
  const auto white = buildDielectric(kWhite, kEta);
  const auto withR = buildDielectric(kR, kEta);

  for (auto k = std::size_t{0}; k < kDielectricAngleCount; ++k) {
    const auto angle = kDielectricAnglesDeg[k];
    const auto w = woAt(angle);
    const auto transmittance = 1.0 - fAir(w);
    const auto expected = kWhite * static_cast<RtFloat>(transmittance);
    check(colorNearAbs(white.shadowTransmittance(w), expected, kShadowAbsTol),
          "shadow, " + angleName(angle) + ": a white dielectric answers 1 - F_air within 1e-5 absolute");
    if (angle == 60.0) {
      const auto expectedR = kR * static_cast<RtFloat>(transmittance);
      check(colorNearRel(withR.shadowTransmittance(w), expectedR, kWeightRelTol),
            "shadow, " + angleName(angle) +
                ": at weight R, the answer is R times the white answer within 1e-5 "
                "relative");
    }
  }

  const auto indexMatched = buildDielectric(kWhite, 1.0f);
  check(colorNearAbs(indexMatched.shadowTransmittance(woAt(60.0)), kWhite, kShadowTightTol),
        "shadow: a dielectric of eta 1 answers white within 1e-6");

  auto axisWhiteBuilder = gman::BSDFBuilder(kAxisNormal);
  axisWhiteBuilder.addDielectric(kWhite, kEta);
  const auto axisWhite = axisWhiteBuilder.build();
  check(colorExactly(axisWhite.shadowTransmittance(kTangentWo), kBlack),
        "shadow: at normal (0, 0, 1) with w = (1, 0, 0), a white dielectric answers black exactly");

  auto noDielectricBuilder = gman::BSDFBuilder(n0());
  noDielectricBuilder.addLambert(kR);
  noDielectricBuilder.addGGX(kR, 0.3f);
  noDielectricBuilder.addMirror(kR);
  const auto noDielectric = noDielectricBuilder.build();
  check(colorExactly(noDielectric.shadowTransmittance(woAt(0.0)), kBlack),
        "shadow: a closure of lambert, ggx and mirror lobes answers black exactly");

  const auto mixture = buildMixture();
  for (auto k = std::size_t{0}; k < 2; ++k) {
    const auto angle = kMixtureAnglesDeg[k];
    const auto w = woAt(angle);
    const auto expected = 0.6 * (1.0 - fAir(w));
    check(colorNearAbs(
              mixture.shadowTransmittance(w),
              GMANColor(static_cast<RtFloat>(expected), static_cast<RtFloat>(expected), static_cast<RtFloat>(expected)),
              kShadowAbsTol),
          "shadow: the mixture answers 0.6 * (1 - F_air) within 1e-5 at " + angleName(angle));
  }

  auto twoDielectricBuilder = gman::BSDFBuilder(n0());
  twoDielectricBuilder.addDielectric(GMANColor(0.5f, 0.5f, 0.5f), kEta);
  twoDielectricBuilder.addDielectric(GMANColor(0.3f, 0.3f, 0.3f), kEta);
  const auto twoDielectric = twoDielectricBuilder.build();
  const auto w60 = woAt(60.0);
  const auto expectedTwo = 0.8 * (1.0 - fAir(w60));
  check(colorNearAbs(twoDielectric.shadowTransmittance(w60),
                     GMANColor(static_cast<RtFloat>(expectedTwo), static_cast<RtFloat>(expectedTwo),
                               static_cast<RtFloat>(expectedTwo)),
                     kShadowAbsTol),
        "shadow: two dielectric lobes answer 0.8 * (1 - F_air) within 1e-5: the query sums its dielectric lobes");
}

// ---- A dielectric's reflection and transmission weights. ----

bool sameBits(RtFloat a, RtFloat b) { return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b); }

bool sameBits(GMANColor const& a, GMANColor const& b) {
  return sameBits(a.getRed(), b.getRed()) && sameBits(a.getGreen(), b.getGreen()) && sameBits(a.getBlue(), b.getBlue());
}

bool sameBits(GMANVector const& a, GMANVector const& b) {
  return sameBits(a.getX(), b.getX()) && sameBits(a.getY(), b.getY()) && sameBits(a.getZ(), b.getZ());
}

bool sameSample(gman::BSDFDraw const& a, gman::BSDFDraw const& b) {
  return sameBits(a.wi, b.wi) && sameBits(a.weight, b.weight) && sameBits(a.pdf, b.pdf) && a.isDelta == b.isDelta &&
         a.lobeIndex == b.lobeIndex;
}

RtFloat gridU1(std::uint32_t index, std::uint32_t steps) {
  return (static_cast<RtFloat>(index) + 0.5f) / static_cast<RtFloat>(steps);
}

gman::BSDFBuilder buildForwardBuilder() {
  auto builder = gman::BSDFBuilder(n0());
  builder.addLambert(kMixtureLambert);
  builder.addGGX(kR, 0.3f);
  return builder;
}

// addDielectric(weight, eta) is addDielectric(weight, weight, eta): the two
// closures answer eval, pdf, sample and shadowTransmittance bit for bit over
// a grid of wo, u1 and u2.
void checkOneWeightForwards() {
  auto oneWeightBuilder = buildForwardBuilder();
  oneWeightBuilder.addDielectric(kR, kEta);
  const auto oneWeight = oneWeightBuilder.build();
  auto twoWeightsBuilder = buildForwardBuilder();
  twoWeightsBuilder.addDielectric(kR, kR, kEta);
  const auto twoWeights = twoWeightsBuilder.build();

  auto samplesOk = true;
  auto evalOk = true;
  auto pdfOk = true;
  auto shadowOk = true;
  for (const auto angle : kDielectricAnglesDeg) {
    const auto wo = woAt(angle);
    const auto oneWeightView = oneWeight.toward(wo);
    const auto twoWeightsView = twoWeights.toward(wo);
    shadowOk = shadowOk && sameBits(oneWeight.shadowTransmittance(wo), twoWeights.shadowTransmittance(wo));
    for (auto i = std::uint32_t{0}; i < kForwardU1Steps; ++i) {
      for (auto j = std::uint32_t{0}; j < kForwardU2Steps; ++j) {
        const auto u1 = gridU1(i, kForwardU1Steps);
        const auto u2 = gridU1(j, kForwardU2Steps);
        samplesOk = samplesOk && sameSample(oneWeightView.sample(u1, u2), twoWeightsView.sample(u1, u2));
      }
    }
    for (const auto wiAngle : kDielectricAnglesDeg) {
      const auto wi = woAt(wiAngle);
      evalOk = evalOk && sameBits(oneWeightView.eval(wi), twoWeightsView.eval(wi));
      pdfOk = pdfOk && sameBits(oneWeightView.pdf(wi), twoWeightsView.pdf(wi));
    }
  }
  check(samplesOk, "addDielectric(w, eta) and addDielectric(w, w, eta) draw bit-identical samples over 8 wo, 16 u1 "
                   "and 4 u2");
  check(evalOk, "addDielectric(w, eta) and addDielectric(w, w, eta) answer bit-identical eval over 8 wo and 8 wi");
  check(pdfOk, "addDielectric(w, eta) and addDielectric(w, w, eta) answer bit-identical pdf over 8 wo and 8 wi");
  check(shadowOk, "addDielectric(w, eta) and addDielectric(w, w, eta) answer bit-identical shadowTransmittance");
}

// The draws of a regular u1 grid, u1 = (i + 0.5) / draws, that land on
// lobeIndex: how many succeed into each branch and the sum of each branch's
// f * |cos(theta_i)| / pdf per channel.
struct BranchTally {
  std::uint32_t reflected = 0;
  std::uint32_t transmitted = 0;
  std::array<double, 3> reflectedSum{};
  std::array<double, 3> transmittedSum{};
};

BranchTally tallyBranches(gman::BSDF const& closure, GMANVector const& wo, std::size_t lobeIndex, std::uint32_t draws) {
  auto tally = BranchTally();
  const auto cosThetaO = n0().dot(wo);
  const auto view = closure.toward(wo);
  for (auto i = std::uint32_t{0}; i < draws; ++i) {
    const auto s = view.sample(gridU1(i, draws), kFixedU2);
    if (!(s.pdf > 0.0f) || s.lobeIndex != lobeIndex) {
      continue;
    }
    const auto cosThetaI = n0().dot(s.wi);
    const auto isReflected = cosThetaO * cosThetaI > 0.0f;
    auto& sum = isReflected ? tally.reflectedSum : tally.transmittedSum;
    for (auto ch = 0; ch < 3; ++ch) {
      sum[ch] += channelD(s.weight, ch);
    }
    if (isReflected) {
      ++tally.reflected;
    } else {
      ++tally.transmitted;
    }
  }
  return tally;
}

struct BranchReference {
  double reflectance;
  double scale;
};

BranchReference branchReferenceAt(double angle) {
  const auto geo = refGeometry(toVec3(n0()), toVec3(woAt(angle)), static_cast<double>(kEta));
  const auto fr = refFresnelFromCos(geo.etaO, geo.etaI, geo.cosThetaO);
  const auto ratio = geo.etaO / geo.etaI;
  return {fr.f, ratio * ratio};
}

// Each branch's mean over the grid, failed draws counting 0, equals its
// coefficient: F times the reflect weight, (1 - F) times the scale times the
// transmit weight. A lobe picked with probability pick puts weight / pick on
// each of its draws, and a regular grid puts within one draw of pick * F * N
// of them in the reflect branch, so a mean errs by at most weight / (pick *
// N), plus 1e-5 relative for float rounding.
bool branchMeansMatch(BranchTally const& tally, std::uint32_t draws, BranchReference const& ref, double pick) {
  const auto n = static_cast<double>(draws);
  auto ok = true;
  for (auto ch = 0; ch < 3; ++ch) {
    const auto reflectW = channelD(kReflectWeight, ch);
    const auto transmitW = channelD(kTransmitWeight, ch) * ref.scale;
    const auto reflectWant = ref.reflectance * reflectW;
    const auto transmitWant = (1.0 - ref.reflectance) * transmitW;
    const auto reflectTol = reflectW / (pick * n) + kWeightRelTol * reflectWant;
    const auto transmitTol = transmitW / (pick * n) + kWeightRelTol * transmitWant;
    ok = ok && std::fabs(tally.reflectedSum[ch] / n - reflectWant) <= reflectTol &&
         std::fabs(tally.transmittedSum[ch] / n - transmitWant) <= transmitTol;
  }
  return ok;
}

// One branch's weight black and the other white: draws succeed, none takes
// the black branch, the live branch's draws number its probability within
// one draw of the grid, and the shadow answer follows the transmit weight.
void checkBlackBranch(gman::BSDF const& closure, bool reflectBlack, std::string const& label) {
  const auto white = buildDielectric(kWhite, kEta);
  auto onlyLiveBranchOk = true;
  auto countOk = true;
  auto anySucceeds = false;
  auto shadowOk = true;
  for (const auto angle : kDielectricAnglesDeg) {
    const auto wo = woAt(angle);
    const auto tally = tallyBranches(closure, wo, 0, kBranchDraws);
    const auto ref = branchReferenceAt(angle);
    const auto transmitProbability = 1.0 - ref.reflectance;
    const auto live = reflectBlack ? tally.transmitted : tally.reflected;
    const auto dead = reflectBlack ? tally.reflected : tally.transmitted;
    const auto liveProbability = reflectBlack ? transmitProbability : ref.reflectance;
    anySucceeds = anySucceeds || live > 0;
    onlyLiveBranchOk = onlyLiveBranchOk && dead == 0;
    countOk = countOk && std::fabs(static_cast<double>(live) - liveProbability * kBranchDraws) <= 1.0;
    auto expectedShadow = kBlack;
    if (reflectBlack) {
      expectedShadow = white.shadowTransmittance(wo);
    }
    shadowOk = shadowOk && colorExactly(closure.shadowTransmittance(wo), expectedShadow);
  }
  check(anySucceeds, label + ": draws succeed");
  check(onlyLiveBranchOk, label + ": no draw takes the black branch");
  check(countOk, label + ": the live branch's draws number its probability within one draw of the grid");
  check(shadowOk, label + ": shadowTransmittance is the white closure's for a white transmit weight, black for a "
                          "black one");
}

// Unequal nonzero weights stay unbiased: alone, and in a mixture, where the
// lobe's pick probability is the mean of its two weights' means over the
// closure's total.
void checkUnequalWeightsUnbiased() {
  const auto alone = buildDielectricPair(kReflectWeight, kTransmitWeight, kEta);
  auto aloneOk = true;
  for (const auto angle : kDielectricAnglesDeg) {
    const auto tally = tallyBranches(alone, woAt(angle), 0, kBranchDraws);
    aloneOk = aloneOk && branchMeansMatch(tally, kBranchDraws, branchReferenceAt(angle), 1.0);
  }
  check(aloneOk, "unequal weights alone: each branch's mean of f * |cos(theta_i)| / pdf over a regular u1 grid "
                 "equals its coefficient at 8 wo");

  auto mixtureBuilder = gman::BSDFBuilder(n0());
  mixtureBuilder.addLambert(kMixtureLambert);
  mixtureBuilder.addDielectric(kReflectWeight, kTransmitWeight, kEta);
  const auto mixture = mixtureBuilder.build();
  const auto dielectricShare = 0.5 * (kReflectWeightMean + kTransmitWeightMean);
  const auto pick = dielectricShare / (kMixtureLambertMean + dielectricShare);
  auto mixtureOk = true;
  for (const auto angle : kMixtureAnglesDeg) {
    const auto tally = tallyBranches(mixture, woAt(angle), 1, kMixtureBranchDraws);
    mixtureOk = mixtureOk && branchMeansMatch(tally, kMixtureBranchDraws, branchReferenceAt(angle), pick);
  }
  check(mixtureOk, "unequal weights beside a Lambert lobe: each branch's mean over a regular u1 grid equals its "
                   "coefficient at 60 and 150 degrees");

  const auto shadowWant = kTransmitWeight * static_cast<RtFloat>(1.0 - fAir(woAt(60.0)));
  check(colorNearRel(alone.shadowTransmittance(woAt(60.0)), shadowWant, kWeightRelTol),
        "unequal weights: shadowTransmittance at 60 degrees is the transmit weight times 1 - F_air");
}

// Both weights black: the lobe is picked with probability zero and its closure draws nothing.
void checkBothBranchesBlack() {
  const auto alone = buildDielectricPair(kBlack, kBlack, kEta);
  auto aloneFails = true;
  auto shadowBlack = true;
  for (const auto angle : kDielectricAnglesDeg) {
    const auto wo = woAt(angle);
    const auto view = alone.toward(wo);
    for (auto i = std::uint32_t{0}; i < kBranchDraws; ++i) {
      aloneFails = aloneFails && !(view.sample(gridU1(i, kBranchDraws), kFixedU2).pdf > 0.0f);
    }
    shadowBlack = shadowBlack && colorExactly(alone.shadowTransmittance(wo), kBlack);
  }
  check(aloneFails, "both dielectric weights black: every draw of the lone lobe fails at 8 wo");
  check(shadowBlack, "both dielectric weights black: shadowTransmittance is black exactly");

  auto mixtureBuilder = gman::BSDFBuilder(n0());
  mixtureBuilder.addLambert(kMixtureLambert);
  mixtureBuilder.addDielectric(kBlack, kBlack, kEta);
  const auto mixture = mixtureBuilder.build();
  const auto mixtureView = mixture.toward(woAt(60.0));
  auto lambertOnly = true;
  for (auto i = std::uint32_t{0}; i < kBranchDraws; ++i) {
    const auto s = mixtureView.sample(gridU1(i, kBranchDraws), kFixedU2);
    lambertOnly = lambertOnly && s.pdf > 0.0f && s.lobeIndex == 0;
  }
  check(lambertOnly, "both dielectric weights black beside a Lambert lobe: every draw is the Lambert lobe's");
}

// transmitWeight is black for every other kind, each weight clamps as
// addLambert's reflectance does, the one-weight overload copies weight, and
// the capacity throw is addDielectric's own.
void checkLobeTransmitWeight() {
  auto lambertBuilder = gman::BSDFBuilder(n0());
  lambertBuilder.addLambert(kR);
  const auto lambert = lambertBuilder.build();
  auto ggxBuilder = gman::BSDFBuilder(n0());
  ggxBuilder.addGGX(kR, 0.3f);
  const auto ggx = ggxBuilder.build();
  auto mirrorBuilder = gman::BSDFBuilder(n0());
  mirrorBuilder.addMirror(kR);
  const auto mirror = mirrorBuilder.build();
  check(colorExactly(lambert.lobe(0).transmitWeight, kBlack) && colorExactly(ggx.lobe(0).transmitWeight, kBlack) &&
            colorExactly(mirror.lobe(0).transmitWeight, kBlack),
        "a lambert, a ggx and a mirror lobe each store transmitWeight black");

  const auto nan = std::nanf("");
  auto pairBuilder = gman::BSDFBuilder(n0());
  pairBuilder.addDielectric(kOutOfRangeWeight, GMANColor(0.3f, nan, 2.0f), 1e3f);
  const auto pair = pairBuilder.build();
  check(colorExactly(pair.lobe(0).weight, kOutOfRangeClamped) &&
            colorExactly(pair.lobe(0).transmitWeight, GMANColor(0.3f, 0.0f, 1.0f)) && pair.lobe(0).eta == 100.0f,
        "addDielectric clamps each weight as addLambert does and eta to 100: (1.4, 0.2, -0.3) stores (1, 0.2, 0) and "
        "(0.3, NaN, 2) stores (0.3, 0, 1)");

  auto singleBuilder = gman::BSDFBuilder(n0());
  singleBuilder.addDielectric(kOutOfRangeWeight, kEta);
  const auto single = singleBuilder.build();
  check(colorExactly(single.lobe(0).weight, single.lobe(0).transmitWeight),
        "addDielectric(weight, eta) stores transmitWeight equal to weight");

  auto fullBuilder = gman::BSDFBuilder(n0());
  for (auto i = std::size_t{0}; i < gman::BSDF::kMaxLobes; ++i) {
    fullBuilder.addDielectric(kReflectWeight, kTransmitWeight, kEta);
  }
  auto threw = false;
  try {
    fullBuilder.addDielectric(kReflectWeight, kTransmitWeight, kEta);
  } catch (GMANError const& e) {
    threw = e.getCode() == RIE_LIMIT;
  }
  check(threw && fullBuilder.build().lobeCount() == gman::BSDF::kMaxLobes,
        "one more addDielectric(reflectWeight, transmitWeight, eta) throws GMANError RIE_LIMIT, and lobeCount stays "
        "kMaxLobes");
}

void checkDielectricWeights() {
  checkOneWeightForwards();
  checkBlackBranch(buildDielectricPair(kBlack, kWhite, kEta), true, "reflect weight black, transmit weight white");
  checkBlackBranch(buildDielectricPair(kWhite, kBlack, kEta), false, "reflect weight white, transmit weight black");
  checkUnequalWeightsUnbiased();
  checkBothBranchesBlack();
  checkLobeTransmitWeight();
}

// ---- No allocation. ----

void checkNoAllocation() {
  auto fullBuilder = gman::BSDFBuilder(n0());
  for (auto i = std::size_t{0}; i < gman::BSDF::kMaxLobes; ++i) {
    switch (i % 4) {
    case 0:
      fullBuilder.addLambert(kR);
      break;
    case 1:
      fullBuilder.addGGX(kR, 0.3f);
      break;
    case 2:
      fullBuilder.addMirror(kR);
      break;
    default:
      fullBuilder.addDielectric(kWhite, kEta);
      break;
    }
  }
  const auto full = fullBuilder.build();

  const auto wo = woAt(60.0);
  const auto wi = woAt(0.0);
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
  for (auto i = 0; i < kNoAllocCalls; ++i) {
    sink += full.shadowTransmittance(wo).getRed();
  }
  const auto after = raybvhAllocationCount();

  check(sink >= 0.0, "the counted calls answered");
  checkAllocationCount(after == before, "1000 calls each of eval, pdf, sample and shadowTransmittance on a full "
                                        "closure allocate nothing");
}

} // namespace

int main() {
  checkReference();
  checkMirror();
  checkDielectric();
  checkMixture();
  checkClampsEtaCapacityFailedDraws();
  checkShadowTransmittance();
  checkDielectricWeights();
  checkNoAllocation();

  return checkSummary("gman::BSDF's mirror and dielectric delta lobes match exact Fresnel and Snell reflection and "
                      "refraction, conserve energy, are reciprocal, combine correctly in a mixture, and weight a "
                      "dielectric's reflection and transmission apart");
}
