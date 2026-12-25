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
 * A closure's base normal and the BSDFView toward one wo. The constructor and
 * BSDFBuilder::build() set the base normal to the shading normal,
 * withBaseNormal stores its argument bit for bit and leaves its source
 * unchanged, and gman::bsdf stamps the hit's N on the closure of a null
 * shader and of a shader that builds at another normal.
 *
 * A view's eval is f * |n_s . wi| * gman::bumpShadowing(n_b, n_s, wi), n_s the
 * shading normal and n_b the base normal. Against the closure restamped with
 * its own shading normal as base normal, whose terminator factor is exactly
 * 1, a view's eval and sample weight are that closure's times bumpShadowing,
 * and its pdf, wi, isDelta, lobeIndex and failures are that closure's bit for
 * bit. On a closure with no base normal stamped, eval is a closed-form f
 * times the cosine exactly. A weight of f * |n_s . wi| * bumpShadowing / pdf
 * holds for every draw, a delta draw's included, grouped as (f *
 * bumpShadowing) * (|n_s . wi| / pdf) as a path tracer's throughput update
 * groups it. A lone dielectric's reflection branch weighs its reflection
 * weight, its transmission branch weighs its transmission weight times (eta_o
 * / eta_i)^2, and etaScale is eta^2 entering, 1 / eta^2 leaving and 1
 * otherwise, the side judged against the base normal. A view holds no
 * reference to its closure. A BSDF with no dielectric draws bit for bit as one
 * of the same lobes and base normal built on the opposite shading normal. A
 * non-delta draw stands only on its lobe's side of the shading normal, a GGX
 * reflection's on wo's and a diffuse transmission's on the far one, from
 * grazing wo to steep.
 */

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <numbers>
#include <random>

#include "check.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanmatrix4.h"
#include "gmannormal.h"
#include "gmansampling.h"
#include "gmanshaderenvironment.h"
#include "gmanshading.h"
#include "gmanshadingnormal.h"
#include "gmansurfaceshader.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

GMANMatrix4 const kIdentity;

GMANVector const kUnitNormal(0.0f, 0.0f, 1.0f);
GMANVector const kBentNormal(0.3f, -0.5f, 0.8f);
GMANVector const kZeroNormal(0.0f, 0.0f, 0.0f);
GMANVector const kNormals[] = {kUnitNormal, kBentNormal, kZeroNormal};

GMANVector const kStampedNormal(0.7f, 0.1f, 2.3f);
GMANNormal const kHitNormal(0.2f, 0.4f, 1.7f);
GMANVector const kShaderNormal(0.0f, 1.0f, 0.0f);

GMANColor const kReflectance(0.6f, 0.3f, 0.8f);
GMANColor const kTint(0.9f, 0.5f, 0.2f);
constexpr RtFloat kAlpha = 0.3f;
constexpr RtFloat kEta = 1.5f;

constexpr std::uint32_t kSeed = 20261220u;
constexpr std::uint32_t kTrials = 12000u;
constexpr std::uint32_t kTrialsPerView = 1000u;
constexpr double kViewCosines[] = {0.02, 0.05, 0.15, 0.4, 0.7, 0.95};
constexpr std::size_t kMinimumInteresting = 100;
constexpr double kRelativeTolerance = 1e-5;
constexpr double kEtaScaleTolerance = 1e-6;
constexpr double kTiltDegrees = 40.0;
constexpr double kMinimumTiltDegrees = 30.0;
constexpr double kDegreesPerHalfTurn = 180.0;
constexpr double kBaseNormalLength = 1.7;
constexpr double kUnitFloatScale = 1.0 / 16777216.0;

constexpr RtFloat kReflectWeight = 0.3f;
constexpr RtFloat kTransmitWeight = 0.6f;
constexpr double kGlassEtaSquared = 2.25;

GMANVector const kShadingNormal(0.2f, 0.3f, 0.9f);
GMANColor const kRho(0.6f, 0.3f, 0.8f);
GMANColor const kTau(0.2f, 0.5f, 0.1f);
GMANColor const kGray(0.5f, 0.5f, 0.5f);

GMANVector const kLevelNormal(0.6f, 0.8f, 0.0f);

bool colorExactly(GMANColor const& a, GMANColor const& b) {
  return a.getRed() == b.getRed() && a.getGreen() == b.getGreen() && a.getBlue() == b.getBlue();
}

bool vectorExactly(GMANVector const& a, GMANVector const& b) {
  return a.getX() == b.getX() && a.getY() == b.getY() && a.getZ() == b.getZ();
}

bool lobesExactly(gman::BSDF const& a, gman::BSDF const& b) {
  if (a.lobeCount() != b.lobeCount()) {
    return false;
  }
  for (auto i = std::size_t{0}; i < a.lobeCount(); ++i) {
    auto const& la = a.lobe(i);
    auto const& lb = b.lobe(i);
    if (la.kind != lb.kind || !colorExactly(la.weight, lb.weight) || la.alpha != lb.alpha || la.eta != lb.eta ||
        !colorExactly(la.transmitWeight, lb.transmitWeight)) {
      return false;
    }
  }
  return true;
}

gman::BSDF layeredClosure(GMANVector const& normal) {
  auto builder = gman::BSDFBuilder(normal);
  builder.addLambert(kReflectance);
  builder.addDiffuseTransmission(kReflectance);
  builder.addCoat(kTint, kAlpha, kEta);
  return builder.build();
}

void checkBaseNormalOfABuiltClosure() {
  for (auto const& normal : kNormals) {
    const auto byConstructor = gman::BSDF(normal);
    check(vectorExactly(byConstructor.baseNormal(), byConstructor.shadingNormal()),
          "a closure from the constructor has its base normal equal to its shading normal exactly");
    const auto byBuilder = layeredClosure(normal);
    check(vectorExactly(byBuilder.baseNormal(), byBuilder.shadingNormal()),
          "a closure from BSDFBuilder::build() has its base normal equal to its shading normal exactly");
  }
}

void checkWithBaseNormal() {
  const auto source = layeredClosure(kBentNormal);
  const auto stamped = source.withBaseNormal(kStampedNormal);
  check(vectorExactly(stamped.baseNormal(), kStampedNormal),
        "withBaseNormal returns a closure whose base normal is its argument bit for bit, unnormalized");
  check(lobesExactly(stamped, source) && vectorExactly(stamped.shadingNormal(), source.shadingNormal()),
        "withBaseNormal leaves the lobes and the shading normal unchanged");
  check(vectorExactly(source.baseNormal(), source.shadingNormal()) && lobesExactly(source, layeredClosure(kBentNormal)),
        "withBaseNormal leaves its source unchanged");
}

class BentNormalShader : public GMANSurfaceShader {
public:
  GMANColor computeCi(GMANSurfaceEnv const& se) const override { return se.Cs; }
  GMANColor computeOi(GMANSurfaceEnv const& se) const override { return se.Os; }
  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override {
    auto builder = gman::BSDFBuilder(kShaderNormal);
    builder.addLambert(se.Cs);
    builder.addCoat(kTint, kAlpha, kEta);
    return builder.build();
  }
};

std::shared_ptr<GMANSurfaceShader const> asAppearanceShader(GMANSurfaceShader const& shader) {
  return std::shared_ptr<GMANSurfaceShader const>(&shader, [](GMANSurfaceShader const*) {});
}

gman::SurfacePoint hitAt(GMANNormal const& normal) {
  auto point = gman::SurfacePoint();
  point.N = normal;
  point.Ng = normal;
  return point;
}

void checkBsdfStampsTheHitNormal() {
  const auto point = hitAt(kHitNormal);

  auto nullShader = gman::Appearance();
  nullShader.Cs = kReflectance;
  const auto fromNullShader = gman::bsdf(nullShader, point, kIdentity);
  check(fromNullShader.lobeCount() == 1 && vectorExactly(fromNullShader.baseNormal(), kHitNormal),
        "gman::bsdf with a null shader returns its Lambert lobe with the hit's N as the base normal, bit for bit");
  check(vectorExactly(fromNullShader.shadingNormal(), gman::BSDFBuilder(kHitNormal).build().shadingNormal()),
        "gman::bsdf with a null shader keeps the normalized N as the shading normal");

  const auto shader = BentNormalShader();
  auto shaded = gman::Appearance();
  shaded.shader = asAppearanceShader(shader);
  shaded.Cs = kReflectance;
  const auto fromShader = gman::bsdf(shaded, point, kIdentity);
  check(fromShader.lobeCount() == 2 && vectorExactly(fromShader.baseNormal(), kHitNormal),
        "gman::bsdf returns a shader's closure with the hit's N as the base normal, bit for bit");
  check(vectorExactly(fromShader.shadingNormal(), gman::BSDFBuilder(kShaderNormal).build().shadingNormal()),
        "gman::bsdf leaves the shading normal the shader built at");
}

GMANVector unit(GMANVector const& v) { return gman::normalized(v).value_or(v); }

RtFloat unitFloat(std::mt19937& rng) { return static_cast<RtFloat>((rng() >> 8) * kUnitFloatScale); }

GMANVector randomDirection(std::mt19937& rng) {
  const auto z = 1.0f - 2.0f * unitFloat(rng);
  const auto phi = static_cast<RtFloat>(2.0 * std::numbers::pi) * unitFloat(rng);
  const auto r = std::sqrt(std::fmax(0.0f, 1.0f - z * z));
  return GMANVector(r * std::cos(phi), r * std::sin(phi), z);
}

GMANVector tiltedNormal(GMANVector const& normal) {
  const auto angle = kTiltDegrees * std::numbers::pi / kDegreesPerHalfTurn;
  const auto frame = gman::tangentFrame(unit(normal));
  const auto tilted =
      unit(normal) * static_cast<RtFloat>(std::cos(angle)) + frame.t * static_cast<RtFloat>(std::sin(angle));
  return tilted * static_cast<RtFloat>(kBaseNormalLength);
}

double degreesBetween(GMANVector const& a, GMANVector const& b) {
  const auto cosine = static_cast<double>(unit(a).dot(unit(b)));
  return std::acos(cosine) * kDegreesPerHalfTurn / std::numbers::pi;
}

double channelOf(GMANColor const& color, int index) {
  if (index == 0) {
    return color.getRed();
  }
  return index == 1 ? color.getGreen() : color.getBlue();
}

bool nearRelative(double value, double expected, double tolerance) {
  if (expected == 0.0) {
    return value == 0.0;
  }
  return std::fabs(value - expected) <= tolerance * std::fabs(expected);
}

bool colorNearRelative(GMANColor const& value, GMANColor const& expected, double tolerance) {
  for (auto i = 0; i < 3; ++i) {
    if (!nearRelative(channelOf(value, i), channelOf(expected, i), tolerance)) {
      return false;
    }
  }
  return true;
}

bool colorNearProduct(GMANColor const& value, GMANColor const& f, double scale, double tolerance) {
  for (auto i = 0; i < 3; ++i) {
    if (!nearRelative(channelOf(value, i), channelOf(f, i) * scale, tolerance)) {
      return false;
    }
  }
  return true;
}

gman::BSDF coatedLambertOn(GMANVector const& normal) {
  auto builder = gman::BSDFBuilder(normal);
  builder.addLambert(kRho);
  builder.addCoat(kTint, kAlpha, kEta);
  return builder.build();
}

gman::BSDF lambertUnderCoat() { return coatedLambertOn(kShadingNormal); }

gman::BSDF ggxPlusDiffuseTransmission() {
  auto builder = gman::BSDFBuilder(kShadingNormal);
  builder.addGGX(kRho, kAlpha);
  builder.addDiffuseTransmission(kTau);
  return builder.build();
}

gman::BSDF mirrorUnderCoat() {
  auto builder = gman::BSDFBuilder(kShadingNormal);
  builder.addMirror(kRho);
  builder.addCoat(kTint, kAlpha, kEta);
  return builder.build();
}

gman::BSDF dielectricUnderCoat() {
  auto builder = gman::BSDFBuilder(kShadingNormal);
  builder.addDielectric(kGray, kRho, kEta);
  builder.addCoat(kTint, kAlpha, kEta);
  return builder.build();
}

gman::BSDF loneDielectric(GMANVector const& normal) {
  auto builder = gman::BSDFBuilder(normal);
  const auto reflect = GMANColor(kReflectWeight, kReflectWeight, kReflectWeight);
  const auto transmit = GMANColor(kTransmitWeight, kTransmitWeight, kTransmitWeight);
  builder.addDielectric(reflect, transmit, kEta);
  return builder.build();
}

gman::BSDF diffuseTransmissionWithLambert() {
  auto builder = gman::BSDFBuilder(kShadingNormal);
  builder.addLambert(kRho);
  builder.addDiffuseTransmission(kTau);
  return builder.build();
}

void checkTiltIsLargeEnough() {
  check(degreesBetween(tiltedNormal(kShadingNormal), kShadingNormal) >= kMinimumTiltDegrees,
        "the base normal the view checks use is tilted at least 30 degrees from the shading normal");
}

gman::BSDF unshadowed(gman::BSDF const& closure) { return closure.withBaseNormal(closure.shadingNormal()); }

// The f of diffuseTransmissionWithLambert() in closed form: the Lambert weight
// over pi where wo and wi lie on one side of the shading normal, the
// transmission weight over pi where they lie on opposite sides, black where
// either lies in the tangent plane.
GMANColor lambertWithTransmissionF(gman::BSDF const& closure, GMANVector const& wo, GMANVector const& wi) {
  const auto side = closure.shadingNormal().dot(wo) * closure.shadingNormal().dot(wi);
  if (side > 0.0f) {
    return kRho * std::numbers::inv_pi_v<RtFloat>;
  }
  if (side < 0.0f) {
    return kTau * std::numbers::inv_pi_v<RtFloat>;
  }
  return GMANColor(0.0f, 0.0f, 0.0f);
}

struct EvalCounts {
  std::size_t attenuated = 0;
  std::size_t cutOff = 0;
};

EvalCounts checkViewEval(char const* label, gman::BSDF const& closure) {
  auto rng = std::mt19937(kSeed);
  auto counts = EvalCounts{};
  auto matches = true;
  auto exactZero = true;
  auto pdfBitForBit = true;
  const auto reference = unshadowed(closure);
  for (auto trial = std::uint32_t{0}; trial < kTrials; ++trial) {
    const auto wo = randomDirection(rng);
    const auto wi = randomDirection(rng);
    const auto view = closure.toward(wo);
    const auto referenceView = reference.toward(wo);
    const auto referenceAnswer = referenceView.eval(wi);
    const auto factor = gman::bumpShadowing(closure.baseNormal(), closure.shadingNormal(), wi);
    const auto answer = view.eval(wi);
    matches = matches && colorNearProduct(answer, referenceAnswer, static_cast<double>(factor), kRelativeTolerance);
    if (!gman::isBlack(referenceAnswer) && factor > 0.0f && factor < 1.0f) {
      ++counts.attenuated;
    }
    if (!gman::isBlack(referenceAnswer) && factor == 0.0f) {
      ++counts.cutOff;
      exactZero = exactZero && gman::isBlack(answer);
    }
    pdfBitForBit = pdfBitForBit && view.pdf(wi) == referenceView.pdf(wi);
  }
  check(matches, std::format("{}: view.eval equals the unshadowed closure's view.eval times bumpShadowing within 1e-5 "
                             "relative per channel over {} random (wo, wi) pairs",
                             label, kTrials));
  check(exactZero, std::format("{}: view.eval is exactly black where the terminator factor is 0", label));
  check(counts.attenuated >= kMinimumInteresting && counts.cutOff >= kMinimumInteresting,
        std::format("{}: the pairs include {} where the factor lies strictly between 0 and 1 and {} where it is 0, "
                    "each at least 100",
                    label, counts.attenuated, counts.cutOff));
  check(pdfBitForBit,
        std::format("{}: view.pdf equals the unshadowed closure's view.pdf bit for bit at every pair", label));
  return counts;
}

void checkViewEvalWithoutABaseNormal() {
  auto rng = std::mt19937(kSeed);
  const auto closure = diffuseTransmissionWithLambert();
  auto exact = true;
  for (auto trial = std::uint32_t{0}; trial < kTrials; ++trial) {
    const auto wo = randomDirection(rng);
    const auto wi = randomDirection(rng);
    const auto expected = lambertWithTransmissionF(closure, wo, wi) * std::fabs(closure.shadingNormal().dot(wi));
    const auto answer = closure.toward(wo).eval(wi);
    exact = exact && colorExactly(answer, expected);
  }
  check(exact, "on a closure with no base normal stamped, view.eval equals a closed-form f * |n_s . wi| exactly");
}

struct DrawCounts {
  std::size_t checked = 0;
  std::size_t delta = 0;
};

DrawCounts checkViewDraws(char const* label, gman::BSDF const& closure) {
  auto rng = std::mt19937(kSeed);
  auto counts = DrawCounts{};
  auto failsTogether = true;
  auto reportsTheSameDraw = true;
  auto weightNearOracle = true;
  auto const& shading = closure.shadingNormal();
  auto const& base = closure.baseNormal();
  const auto reference = unshadowed(closure);
  for (auto trial = std::uint32_t{0}; trial < kTrials; ++trial) {
    const auto wo = randomDirection(rng);
    const auto u1 = unitFloat(rng);
    const auto u2 = unitFloat(rng);
    const auto expected = reference.toward(wo).sample(u1, u2);
    const auto draw = closure.toward(wo).sample(u1, u2);
    const auto failed = !(expected.pdf > 0.0f);
    failsTogether = failsTogether && failed == !(draw.pdf > 0.0f);
    if (failed) {
      failsTogether = failsTogether && draw.pdf == 0.0f && gman::isBlack(draw.weight);
      continue;
    }
    ++counts.checked;
    counts.delta += expected.isDelta ? 1 : 0;
    reportsTheSameDraw = reportsTheSameDraw && vectorExactly(draw.wi, expected.wi) && draw.pdf == expected.pdf &&
                         draw.isDelta == expected.isDelta && draw.lobeIndex == expected.lobeIndex;
    const auto factor = gman::bumpShadowing(base, shading, expected.wi);
    weightNearOracle = weightNearOracle &&
                       colorNearProduct(draw.weight, expected.weight, static_cast<double>(factor), kRelativeTolerance);
  }
  check(failsTogether,
        std::format("{}: view.sample fails exactly where the unshadowed closure's view.sample fails", label));
  check(reportsTheSameDraw,
        std::format("{}: view.sample reports the unshadowed closure's wi, pdf, isDelta and lobeIndex bit for bit over "
                    "{} draws",
                    label, counts.checked));
  check(weightNearOracle, std::format("{}: draw.weight equals the unshadowed closure's draw.weight times "
                                      "bumpShadowing within 1e-5 relative per channel",
                                      label));
  return counts;
}

void checkWeightRoundingOrder(char const* label, gman::BSDF const& closure) {
  auto rng = std::mt19937(kSeed);
  auto weightBitForBit = true;
  auto checked = std::size_t{0};
  auto const& shading = closure.shadingNormal();
  auto const& base = closure.baseNormal();
  for (auto trial = std::uint32_t{0}; trial < kTrials; ++trial) {
    const auto wo = randomDirection(rng);
    const auto draw = closure.toward(wo).sample(unitFloat(rng), unitFloat(rng));
    if (!(draw.pdf > 0.0f)) {
      continue;
    }
    ++checked;
    const auto f = lambertWithTransmissionF(closure, wo, draw.wi);
    const auto grouped =
        (f * gman::bumpShadowing(base, shading, draw.wi)) * (std::fabs(shading.dot(draw.wi)) / draw.pdf);
    weightBitForBit = weightBitForBit && colorExactly(draw.weight, grouped);
  }
  check(weightBitForBit && checked > 0,
        std::format("{}: draw.weight equals (f * bumpShadowing) * (|n_s . wi| / pdf) in RtFloat, f in closed form, bit "
                    "for bit at every draw",
                    label));
}

void checkViewsAgainstTheClosure() {
  const auto tilt = tiltedNormal(kShadingNormal);
  const auto lambertCoat = lambertUnderCoat().withBaseNormal(tilt);
  const auto ggxTransmission = ggxPlusDiffuseTransmission().withBaseNormal(tilt);
  const auto mirrorCoat = mirrorUnderCoat().withBaseNormal(tilt);
  const auto dielectricCoat = dielectricUnderCoat().withBaseNormal(tilt);
  const auto dielectric = loneDielectric(kShadingNormal).withBaseNormal(tilt);
  const auto transmissionLambert = diffuseTransmissionWithLambert().withBaseNormal(tilt);

  checkViewEval("Lambert under a coat", lambertCoat);
  checkViewEval("GGX with diffuse transmission", ggxTransmission);
  checkViewEvalWithoutABaseNormal();

  checkViewDraws("Lambert under a coat", lambertCoat);
  auto delta = std::size_t{0};
  delta += checkViewDraws("mirror under a coat", mirrorCoat).delta;
  delta += checkViewDraws("dielectric under a coat", dielectricCoat).delta;
  delta += checkViewDraws("a lone dielectric", dielectric).delta;
  checkViewDraws("diffuse transmission with Lambert", transmissionLambert);
  checkWeightRoundingOrder("diffuse transmission with Lambert", transmissionLambert);
  check(delta >= kMinimumInteresting, std::format("the delta lobes' draws number {}, at least 100", delta));
}

GMANVector directionAt(GMANVector const& normal, double cosine) {
  const auto frame = gman::tangentFrame(unit(normal));
  const auto sine = std::sqrt(1.0 - cosine * cosine);
  return unit(unit(normal) * static_cast<RtFloat>(cosine) + frame.t * static_cast<RtFloat>(sine));
}

void checkDrawsKeepTheirLobesSide() {
  const auto closure = ggxPlusDiffuseTransmission();
  auto const& shading = closure.shadingNormal();
  auto rng = std::mt19937(kSeed);
  auto drawn = std::array<std::size_t, 2>{};
  auto keepsItsSide = true;
  for (auto const cosine : kViewCosines) {
    for (auto const& normal : {shading, -shading}) {
      const auto wo = directionAt(normal, cosine);
      const auto view = closure.toward(wo);
      for (auto trial = std::uint32_t{0}; trial < kTrialsPerView; ++trial) {
        const auto u1 = unitFloat(rng);
        const auto u2 = unitFloat(rng);
        const auto draw = view.sample(u1, u2);
        if (!(draw.pdf > 0.0f)) {
          continue;
        }
        ++drawn[draw.lobeIndex];
        const auto side = shading.dot(wo) * shading.dot(draw.wi);
        const auto reflects = draw.lobeIndex == 0;
        keepsItsSide = keepsItsSide && (reflects ? side > 0.0f : side < 0.0f);
      }
    }
  }
  check(keepsItsSide, "every successful GGX draw lies on wo's side of the shading normal, and every successful diffuse "
                      "transmission draw on the far side");
  check(drawn[0] >= kMinimumInteresting && drawn[1] >= kMinimumInteresting,
        std::format("GGX draws {} times and diffuse transmission {} times, each at least {}", drawn[0], drawn[1],
                    kMinimumInteresting));
}

struct Branches {
  gman::BSDFDraw reflection;
  gman::BSDFDraw transmission;
};

Branches branchesFrom(gman::BSDF const& closure, GMANVector const& wo) {
  const auto view = closure.toward(wo);
  return {view.sample(0.001f, 0.5f), view.sample(0.95f, 0.5f)};
}

void checkLoneDielectricClosedForm() {
  const auto closure = loneDielectric(kShadingNormal);
  const auto above = branchesFrom(closure, directionAt(kShadingNormal, 0.8));
  const auto below = branchesFrom(closure, directionAt(-kShadingNormal, 0.8));
  const auto reflectWeight = GMANColor(kReflectWeight, kReflectWeight, kReflectWeight);
  constexpr double enteringTransmit = kTransmitWeight / kGlassEtaSquared;
  constexpr double leavingTransmit = kTransmitWeight * kGlassEtaSquared;

  check(above.reflection.isDelta && colorNearRelative(above.reflection.weight, reflectWeight, kRelativeTolerance),
        "a lone dielectric's reflection draw from above weighs its reflection weight, 0.3 per channel, not 0.3 * F");
  check(below.reflection.isDelta && colorNearRelative(below.reflection.weight, reflectWeight, kRelativeTolerance),
        "a lone dielectric's reflection draw from below weighs its reflection weight, 0.3 per channel");
  check(above.transmission.isDelta && colorNearProduct(above.transmission.weight, GMANColor(1.0f, 1.0f, 1.0f),
                                                       enteringTransmit, kRelativeTolerance),
        "a lone dielectric's transmission draw entering weighs 0.6 / 2.25 per channel");
  check(below.transmission.isDelta && colorNearProduct(below.transmission.weight, GMANColor(1.0f, 1.0f, 1.0f),
                                                       leavingTransmit, kRelativeTolerance),
        "a lone dielectric's transmission draw leaving weighs 0.6 * 2.25 per channel");
}

void checkEtaScale() {
  const auto closure = loneDielectric(kShadingNormal);
  const auto above = branchesFrom(closure, directionAt(kShadingNormal, 0.8));
  const auto below = branchesFrom(closure, directionAt(-kShadingNormal, 0.8));
  check(nearRelative(above.transmission.etaScale, kGlassEtaSquared, kEtaScaleTolerance),
        "a transmission entering a dielectric reports eta^2, 2.25");
  check(nearRelative(below.transmission.etaScale, 1.0 / kGlassEtaSquared, kEtaScaleTolerance),
        "a transmission leaving a dielectric reports 1 / eta^2");
  check(above.reflection.etaScale == 1.0f && below.reflection.etaScale == 1.0f,
        "a dielectric's reflection draws report etaScale 1");

  const auto opposed = closure.withBaseNormal(-kShadingNormal);
  const auto fromAbove = branchesFrom(opposed, directionAt(kShadingNormal, 0.8));
  check(fromAbove.transmission.isDelta &&
            nearRelative(fromAbove.transmission.etaScale, 1.0 / kGlassEtaSquared, kEtaScaleTolerance),
        "with the base normal opposite the shading normal, the side test reads the base normal: a wo above the "
        "shading normal leaves, and reports 1 / eta^2");
  const auto tilt = tiltedNormal(kShadingNormal);
  const auto others = {lambertUnderCoat().withBaseNormal(tilt), mirrorUnderCoat().withBaseNormal(tilt),
                       ggxPlusDiffuseTransmission().withBaseNormal(-kShadingNormal),
                       diffuseTransmissionWithLambert().withBaseNormal(-kShadingNormal),
                       mirrorUnderCoat().withBaseNormal(-kShadingNormal)};
  auto rng = std::mt19937(kSeed);
  auto everyOtherDrawIsOne = true;
  auto drawn = std::size_t{0};
  for (auto const& other : others) {
    for (auto trial = std::uint32_t{0}; trial < kTrials; ++trial) {
      const auto draw = other.toward(randomDirection(rng)).sample(unitFloat(rng), unitFloat(rng));
      if (!(draw.pdf > 0.0f)) {
        continue;
      }
      ++drawn;
      everyOtherDrawIsOne = everyOtherDrawIsOne && draw.etaScale == 1.0f;
    }
  }
  check(everyOtherDrawIsOne && drawn > 0,
        std::format("every draw from a closure with no dielectric lobe reports etaScale 1, over {} draws", drawn));
}

void checkViewOwnsItsLobes() {
  const auto tilt = tiltedNormal(kShadingNormal);
  auto rng = std::mt19937(kSeed);
  const auto wo = randomDirection(rng);
  const auto wi = randomDirection(rng);
  const auto view = lambertUnderCoat().withBaseNormal(tilt).toward(wo);
  const auto copy = view;
  const auto equal = lambertUnderCoat().withBaseNormal(tilt);
  const auto reference = equal.toward(wo);
  check(colorExactly(view.eval(wi), reference.eval(wi)) && colorExactly(copy.eval(wi), reference.eval(wi)) &&
            vectorExactly(view.sample(0.3f, 0.6f).wi, reference.sample(0.3f, 0.6f).wi) &&
            view.pdf(wi) == reference.pdf(wi) && copy.pdf(wi) == reference.pdf(wi),
        "a view of a closure that no longer exists, and a copy of it, answer as a view of an equal closure");
}

gman::BSDF fourLobesOn(GMANVector const& normal) {
  auto builder = gman::BSDFBuilder(normal);
  builder.addLambert(kRho);
  builder.addDiffuseTransmission(kTau);
  builder.addGGX(kRho, kAlpha);
  builder.addMirror(kRho);
  return builder.build();
}

void checkOppositeNormalDraws(char const* label, gman::BSDF (*bsdfOn)(GMANVector const&), GMANVector const& normal) {
  auto rng = std::mt19937(kSeed);
  const auto base = tiltedNormal(normal);
  const auto built = bsdfOn(normal).withBaseNormal(base);
  const auto opposed = bsdfOn(-normal).withBaseNormal(base);
  auto drawn = std::array<std::size_t, gman::kMaxLobes>{};
  auto same = true;
  for (auto trial = std::uint32_t{0}; trial < kTrials; ++trial) {
    const auto wo = randomDirection(rng);
    const auto u1 = static_cast<gman::Real>(unitFloat(rng));
    const auto u2 = static_cast<gman::Real>(unitFloat(rng));
    const auto draw = built.toward(wo).sample(u1, u2);
    const auto other = opposed.toward(wo).sample(u1, u2);
    same = same && other.pdf == draw.pdf && colorExactly(other.weight, draw.weight);
    if (!(draw.pdf > gman::Real{0})) {
      continue;
    }
    ++drawn[draw.lobeIndex];
    same = same && vectorExactly(other.wi, draw.wi) && other.lobeIndex == draw.lobeIndex &&
           other.isDelta == draw.isDelta && other.etaScale == draw.etaScale;
  }
  check(same, std::format("{}: a BSDF built on the opposite shading normal draws the same bit for bit over {} random "
                          "(wo, u1, u2)",
                          label, kTrials));
  for (auto i = std::size_t{0}; i < built.lobeCount(); ++i) {
    check(drawn[i] >= kMinimumInteresting,
          std::format("{}: lobe {} draws {} times, at least {}", label, i, drawn[i], kMinimumInteresting));
  }
}

void checkOppositeNormals() {
  checkOppositeNormalDraws("Lambert under a coat", coatedLambertOn, kShadingNormal);
  checkOppositeNormalDraws("Lambert under a coat, normal z 0", coatedLambertOn, kLevelNormal);
  checkOppositeNormalDraws("Lambert, diffuse transmission, GGX and mirror", fourLobesOn, kShadingNormal);
  checkOppositeNormalDraws("Lambert, diffuse transmission, GGX and mirror, normal z 0", fourLobesOn, kLevelNormal);
}

} // namespace

int main() {
  checkBaseNormalOfABuiltClosure();
  checkWithBaseNormal();
  checkBsdfStampsTheHitNormal();
  checkTiltIsLargeEnough();
  checkViewsAgainstTheClosure();
  checkDrawsKeepTheirLobesSide();
  checkLoneDielectricClosedForm();
  checkEtaScale();
  checkViewOwnsItsLobes();
  checkOppositeNormals();
  return checkSummary("a view answers the closure's f with the cosine and the terminator factor, and draws with a "
                      "finished weight");
}
