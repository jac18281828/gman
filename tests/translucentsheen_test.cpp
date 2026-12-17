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
 * translucent's closure with plastic's highlight. Ks absent, 0, negative or
 * NaN builds the two diffuse lobes alone. A positive Ks adds one coat last, of
 * tint Ks * specularcolor clamped to [0, 1], at the alpha roughness maps to
 * and the index eta. Through withFlatCoats the coat is a GGX lobe of the
 * fraction of that tint that fits in 1 minus the diffuse weights, so the lobe
 * weights sum to at most 1 per channel. The two diffuse lobes and the
 * closure's rhoD, tauD and shadowTransmittance do not depend on Ks. The plugin
 * loads through GMANAttributes::setSurface, the path of an RiSurfaceV
 * request.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "check.h"
#include "gmanattributes.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmandictionary.h"
#include "gmannormal.h"
#include "gmanparameterlist.h"
#include "gmanshaderenvironment.h"
#include "gmansurfaceshader.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

constexpr double kTolerance = 1e-6;
constexpr double kSumTolerance = 1e-6;
constexpr std::size_t kDiffuseLobeCount = 2;
constexpr std::size_t kHighlightLobeIndex = 2;

constexpr RtFloat kFrontKd = 0.3f;
constexpr RtFloat kFrontKt = 0.6f;
constexpr RtFloat kFrontKs = 0.5f;
constexpr RtFloat kFrontRoughness = 0.2f;
constexpr RtFloat kFrontGgxAlpha = 0.607387f;
constexpr RtFloat kDefaultEta = 1.5f;
constexpr RtFloat kMaxEta = 100.0f;
constexpr RtFloat kSweepCoefficients[] = {0.0f, 0.5f, 1.0f, 2.0f};

GMANColor const kFrontCs(0.8f, 0.6f, 0.4f);
GMANColor const kFrontSpecularColor(1.0f, 0.5f, 0.25f);
GMANColor const kFrontLambertWeight(0.24f, 0.18f, 0.12f);
GMANColor const kFrontTransmissionWeight(0.48f, 0.36f, 0.24f);
GMANColor const kFrontGgxWeight(0.28f, 0.14f, 0.07f);
GMANColor const kFrontCoatTint(0.5f, 0.25f, 0.125f);

GMANColor const kWhite(1.0f, 1.0f, 1.0f);
GMANColor const kOrangeSpecularColor(1.0f, 0.5f, 0.0f);
GMANColor const kSweepSurfaceColors[] = {GMANColor(0.5f, 0.4f, 0.3f), GMANColor(1.0f, 0.0f, 0.0f), kWhite};
GMANColor const kSweepSpecularColors[] = {kWhite, kOrangeSpecularColor};

GMANNormal const kUpNormal(0.0f, 0.0f, 1.0f);
GMANVector const kFrontLightDirection(0.0f, 0.6f, -0.8f);

GMANDictionary kDictionary;

struct Settings {
  RtFloat kd = 0.5f;
  RtFloat kt = 0.5f;
  std::optional<RtFloat> ks;
  std::optional<RtFloat> eta;
  GMANColor specularcolor = kWhite;
  RtFloat roughness = 0.1f;
};

Settings frontSettings() {
  auto settings = Settings();
  settings.kd = kFrontKd;
  settings.kt = kFrontKt;
  settings.ks = kFrontKs;
  settings.specularcolor = kFrontSpecularColor;
  settings.roughness = kFrontRoughness;
  return settings;
}

Settings withKs(Settings settings, std::optional<RtFloat> ks) {
  settings.ks = ks;
  return settings;
}

GMANParameterList parametersOf(Settings const& settings) {
  auto kd = settings.kd;
  auto kt = settings.kt;
  auto roughness = settings.roughness;
  auto specularcolor =
      std::array{settings.specularcolor.getRed(), settings.specularcolor.getGreen(), settings.specularcolor.getBlue()};
  auto tokens = std::vector<RtToken>{RI_KD, "float Kt", RI_SPECULARCOLOR, RI_ROUGHNESS};
  auto values = std::vector<RtPointer>{&kd, &kt, specularcolor.data(), &roughness};
  auto ks = settings.ks.value_or(RtFloat{0});
  if (settings.ks) {
    tokens.push_back(RI_KS);
    values.push_back(&ks);
  }
  auto eta = settings.eta.value_or(RtFloat{0});
  if (settings.eta) {
    tokens.push_back("float eta");
    values.push_back(&eta);
  }
  return GMANParameterList(kDictionary, static_cast<RtInt>(tokens.size()), tokens.data(), values.data());
}

std::shared_ptr<GMANSurfaceShader const> loadTranslucent(Settings const& settings) {
  auto attributes = GMANAttributes();
  attributes.setSurface("translucent", parametersOf(settings));
  return attributes.getSurface(0.0);
}

GMANSurfaceEnv envWith(GMANColor const& cs) {
  auto se = GMANSurfaceEnv();
  se.Cs = cs;
  se.Os = kWhite;
  se.N = kUpNormal;
  se.Ng = kUpNormal;
  return se;
}

RtFloat clampToUnit(RtFloat value) { return std::clamp(value, RtFloat{0}, RtFloat{1}); }

GMANColor scaledAndClamped(RtFloat factor, GMANColor const& color) {
  return GMANColor(clampToUnit(factor * color.getRed()), clampToUnit(factor * color.getGreen()),
                   clampToUnit(factor * color.getBlue()));
}

bool colorExactly(GMANColor const& a, GMANColor const& b) {
  return a.getRed() == b.getRed() && a.getGreen() == b.getGreen() && a.getBlue() == b.getBlue();
}

bool colorNear(GMANColor const& a, GMANColor const& b, double tolerance) {
  return std::fabs(a.getRed() - b.getRed()) <= tolerance && std::fabs(a.getGreen() - b.getGreen()) <= tolerance &&
         std::fabs(a.getBlue() - b.getBlue()) <= tolerance;
}

bool isDiffusePair(gman::BSDF const& closure, GMANColor const& lambert, GMANColor const& transmission) {
  return closure.lobe(0).kind == gman::LobeKind::lambert && colorExactly(closure.lobe(0).weight, lambert) &&
         closure.lobe(1).kind == gman::LobeKind::diffuseTransmission &&
         colorExactly(closure.lobe(1).weight, transmission);
}

bool sharesDiffuseLobes(gman::BSDF const& closure, gman::BSDF const& twin) {
  return closure.lobe(0).kind == twin.lobe(0).kind && colorExactly(closure.lobe(0).weight, twin.lobe(0).weight) &&
         closure.lobe(1).kind == twin.lobe(1).kind && colorExactly(closure.lobe(1).weight, twin.lobe(1).weight);
}

bool weightsSumToAtMostOne(gman::BSDF const& closure) {
  auto sum = GMANColor(0.0f, 0.0f, 0.0f);
  for (auto i = std::size_t{0}; i < closure.lobeCount(); ++i) {
    sum = sum + closure.lobe(i).weight;
  }
  return sum.getRed() <= 1.0 + kSumTolerance && sum.getGreen() <= 1.0 + kSumTolerance &&
         sum.getBlue() <= 1.0 + kSumTolerance;
}

void checkDiffuseLobesAlone(std::string const& what, Settings const& settings) {
  auto const shader = loadTranslucent(settings);
  check(shader != nullptr, what + ": loads through setSurface");
  if (shader == nullptr) {
    return;
  }
  const auto closure = shader->bsdf(envWith(kFrontCs));
  const auto lambert = scaledAndClamped(settings.kd, kFrontCs);
  const auto transmission = scaledAndClamped(settings.kt, kFrontCs);
  check(closure.lobeCount() == kDiffuseLobeCount && isDiffusePair(closure, lambert, transmission),
        what + ": the closure is a Lambert lobe of Kd * Cs then a diffuse transmission lobe of Kt * Cs, and no more");
}

void checkNoHighlightLobe() {
  auto const base = withKs(frontSettings(), std::nullopt);
  checkDiffuseLobesAlone("Ks absent", base);
  checkDiffuseLobesAlone("Ks 0", withKs(base, RtFloat{0}));
  checkDiffuseLobesAlone("Ks -0.5", withKs(base, RtFloat{-0.5f}));
  checkDiffuseLobesAlone("Ks NaN", withKs(base, std::numeric_limits<RtFloat>::quiet_NaN()));
}

void checkFrontClosure() {
  auto const shader = loadTranslucent(frontSettings());
  check(shader != nullptr, "front parameters: loads through setSurface");
  if (shader == nullptr) {
    return;
  }
  const auto closure = shader->bsdf(envWith(kFrontCs));
  check(closure.lobeCount() == kHighlightLobeIndex + 1, "front parameters: the closure has three lobes");
  if (closure.lobeCount() != kHighlightLobeIndex + 1) {
    return;
  }
  check(closure.lobe(0).kind == gman::LobeKind::lambert &&
            colorNear(closure.lobe(0).weight, kFrontLambertWeight, kTolerance),
        "front parameters: lobe 0 is Lambert of (0.24, 0.18, 0.12) within 1e-6");
  check(closure.lobe(1).kind == gman::LobeKind::diffuseTransmission &&
            colorNear(closure.lobe(1).weight, kFrontTransmissionWeight, kTolerance),
        "front parameters: lobe 1 is diffuse transmission of (0.48, 0.36, 0.24) within 1e-6");
  const auto& highlight = closure.lobe(kHighlightLobeIndex);
  check(highlight.kind == gman::LobeKind::coat && colorNear(highlight.weight, kFrontCoatTint, kTolerance) &&
            std::fabs(highlight.alpha - kFrontGgxAlpha) <= kTolerance && highlight.eta == kDefaultEta,
        "front parameters: lobe 2 is a coat of tint (0.5, 0.25, 0.125) at alpha 0.607387 and eta 1.5 within 1e-6");
  const auto flat = closure.withFlatCoats();
  const auto& flatHighlight = flat.lobe(kHighlightLobeIndex);
  check(flat.lobeCount() == kHighlightLobeIndex + 1 && flatHighlight.kind == gman::LobeKind::ggx &&
            colorNear(flatHighlight.weight, kFrontGgxWeight, kTolerance) &&
            std::fabs(flatHighlight.alpha - kFrontGgxAlpha) <= kTolerance,
        "front parameters: through withFlatCoats, lobe 2 is GGX of (0.28, 0.14, 0.07) at alpha 0.607387 within 1e-6");
}

void checkCoatEta() {
  struct EtaCase {
    std::optional<RtFloat> supplied;
    RtFloat stored;
    char const* label;
  };
  const auto notANumber = std::numeric_limits<RtFloat>::quiet_NaN();
  EtaCase const cases[] = {
      {std::nullopt, kDefaultEta, "absent"}, {RtFloat{1.33f}, RtFloat{1.33f}, "1.33"}, {notANumber, kDefaultEta, "NaN"},
      {RtFloat{0}, kDefaultEta, "0"},        {RtFloat{-1}, kDefaultEta, "-1"},         {RtFloat{1000}, kMaxEta, "1000"},
  };
  for (auto const& each : cases) {
    auto settings = frontSettings();
    settings.eta = each.supplied;
    auto const shader = loadTranslucent(settings);
    check(shader != nullptr, std::string("eta ") + each.label + ": loads through setSurface");
    if (shader == nullptr) {
      continue;
    }
    const auto closure = shader->bsdf(envWith(kFrontCs));
    check(closure.lobeCount() == kHighlightLobeIndex + 1 && closure.lobe(kHighlightLobeIndex).eta == each.stored,
          std::string("eta ") + each.label + ": the coat's index is " + std::to_string(each.stored));
  }
}

void checkEnergySweep() {
  auto weightsOk = true;
  auto diffuseLobesOk = true;
  auto lobeCountOk = true;
  for (const auto kd : kSweepCoefficients) {
    for (const auto kt : kSweepCoefficients) {
      auto settings = Settings();
      settings.kd = kd;
      settings.kt = kt;
      auto const twin = loadTranslucent(withKs(settings, RtFloat{0}));
      for (const auto ks : kSweepCoefficients) {
        for (auto const& specularcolor : kSweepSpecularColors) {
          settings.specularcolor = specularcolor;
          auto const shader = loadTranslucent(withKs(settings, ks));
          if (shader == nullptr || twin == nullptr) {
            check(false, "sweep: the plugin loads");
            return;
          }
          for (auto const& cs : kSweepSurfaceColors) {
            const auto closure = shader->bsdf(envWith(cs));
            const auto expectedLobes = ks > 0.0f ? kDiffuseLobeCount + 1 : kDiffuseLobeCount;
            lobeCountOk = lobeCountOk && closure.lobeCount() == expectedLobes;
            if (closure.lobeCount() < kDiffuseLobeCount) {
              continue;
            }
            weightsOk = weightsOk && weightsSumToAtMostOne(closure.withFlatCoats());
            diffuseLobesOk = diffuseLobesOk && sharesDiffuseLobes(closure, twin->bsdf(envWith(cs)));
          }
        }
      }
    }
  }
  check(lobeCountOk, "sweep: a closure has three lobes at Ks above 0 and two at Ks 0");
  check(weightsOk, "sweep: over Kd, Kt, Ks, Cs and specularcolor, the flattened lobe weights sum to at most 1 per "
                   "channel");
  check(diffuseLobesOk, "sweep: lobes 0 and 1 equal the Ks 0 closure's exactly at every Ks");
}

void checkSummaries() {
  auto const shader = loadTranslucent(frontSettings());
  auto const twin = loadTranslucent(withKs(frontSettings(), RtFloat{0}));
  check(shader != nullptr && twin != nullptr, "summaries: both shaders load through setSurface");
  if (shader == nullptr || twin == nullptr) {
    return;
  }
  const auto se = envWith(kFrontCs);
  const auto closure = shader->bsdf(se);
  const auto reference = twin->bsdf(se);
  const auto wi = gman::normalized(kFrontLightDirection).value_or(kFrontLightDirection);
  check(colorExactly(closure.rhoD(), reference.rhoD()), "summaries: rhoD equals the Ks 0 closure's exactly");
  check(colorExactly(closure.tauD(), reference.tauD()), "summaries: tauD equals the Ks 0 closure's exactly");
  check(colorExactly(closure.shadowTransmittance(wi), reference.shadowTransmittance(wi)),
        "summaries: shadowTransmittance equals the Ks 0 closure's exactly");
  check(colorExactly(shader->albedo(se), twin->albedo(se)), "summaries: albedo equals the Ks 0 shader's exactly");
  check(colorExactly(shader->albedo(se), closure.lobe(0).weight), "summaries: albedo equals the Lambert lobe's weight");
}

} // namespace

int main() {
  checkNoHighlightLobe();
  checkFrontClosure();
  checkCoatEta();
  checkEnergySweep();
  checkSummaries();
  return checkSummary("translucent adds a coat last at Ks above 0, flat within the diffuse lobes' headroom");
}
