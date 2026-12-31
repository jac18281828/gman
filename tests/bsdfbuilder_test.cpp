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
 * gman::BSDFBuilder against the contract gmanbsdf.h states: build() holds one
 * lobe per adder call, in order, each field its kind reads clamped and every
 * other 0 or black, over in-range arguments and over every argument a clamp
 * changes, at the shading normal normalized, a zero normal kept; an adder past
 * kMaxLobes throws GMANError with code RIE_LIMIT and leaves the builder as it
 * was; and a builder reused after build() leaves the closure it built
 * unchanged. gman::BSDF takes no lobe and no shading normal of its own: each
 * such call is unavailable on it and available on the builder.
 */

#include <cmath>
#include <cstddef>
#include <format>
#include <limits>
#include <string>
#include <type_traits>
#include <vector>

#include "check.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanerror.h"
#include "gmanreal.h"
#include "gmanshaderparams.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

template <typename Target>
concept AddsLambert = requires(Target& target, GMANColor color) { target.addLambert(color); };

template <typename Target>
concept AddsDiffuseTransmission = requires(Target& target, GMANColor color) { target.addDiffuseTransmission(color); };

template <typename Target>
concept AddsGGX = requires(Target& target, GMANColor color, gman::Real real) { target.addGGX(color, real); };

template <typename Target>
concept AddsMirror = requires(Target& target, GMANColor color) { target.addMirror(color); };

template <typename Target>
concept AddsCoat = requires(Target& target, GMANColor color, gman::Real real) { target.addCoat(color, real, real); };

template <typename Target>
concept AddsDielectric =
    requires(Target& target, GMANColor color, gman::Real real) { target.addDielectric(color, color, real); };

template <typename Target>
concept AddsSharedDielectric =
    requires(Target& target, GMANColor color, gman::Real real) { target.addDielectric(color, real); };

template <typename Target>
concept TakesPlasticLobes = requires(Target& target, GMANColor color, gman::Real real) {
  gmanshader::addPlasticLobes(target, color, color, real, real);
};

static_assert(!std::is_constructible_v<gman::BSDF, GMANVector const&> &&
                  std::is_constructible_v<gman::BSDFBuilder, GMANVector const&>,
              "a shading normal constructs a BSDFBuilder and no BSDF");
static_assert(!AddsLambert<gman::BSDF> && AddsLambert<gman::BSDFBuilder>, "addLambert is BSDFBuilder's alone");
static_assert(!AddsDiffuseTransmission<gman::BSDF> && AddsDiffuseTransmission<gman::BSDFBuilder>,
              "addDiffuseTransmission is BSDFBuilder's alone");
static_assert(!AddsGGX<gman::BSDF> && AddsGGX<gman::BSDFBuilder>, "addGGX is BSDFBuilder's alone");
static_assert(!AddsMirror<gman::BSDF> && AddsMirror<gman::BSDFBuilder>, "addMirror is BSDFBuilder's alone");
static_assert(!AddsCoat<gman::BSDF> && AddsCoat<gman::BSDFBuilder>, "addCoat is BSDFBuilder's alone");
static_assert(!AddsDielectric<gman::BSDF> && AddsDielectric<gman::BSDFBuilder>,
              "addDielectric of two weights is BSDFBuilder's alone");
static_assert(!AddsSharedDielectric<gman::BSDF> && AddsSharedDielectric<gman::BSDFBuilder>,
              "addDielectric of one weight is BSDFBuilder's alone");
static_assert(!TakesPlasticLobes<gman::BSDF> && TakesPlasticLobes<gman::BSDFBuilder>,
              "addPlasticLobes takes a BSDFBuilder alone");

constexpr gman::Real kNotANumber = std::numeric_limits<gman::Real>::quiet_NaN();
constexpr gman::Real kInfinity = std::numeric_limits<gman::Real>::infinity();
constexpr gman::Real kNormalTolerance = 1e-6f;
constexpr gman::Real kSlotRedStep = 1.0f / 16.0f;

struct ShadingNormal {
  GMANVector given;
  GMANVector stored;
};

ShadingNormal const kUnitNormal{GMANVector(0.0f, 0.0f, 1.0f), GMANVector(0.0f, 0.0f, 1.0f)};
ShadingNormal const kBentNormal{GMANVector(0.3f, -0.5f, 0.8f), GMANVector(0.30304576f, -0.50507627f, 0.80812204f)};
ShadingNormal const kZeroNormal{GMANVector(0.0f, 0.0f, 0.0f), GMANVector(0.0f, 0.0f, 0.0f)};
ShadingNormal const kNormals[] = {kUnitNormal, kBentNormal, kZeroNormal};

struct ClampedColor {
  GMANColor given;
  GMANColor stored;
};

GMANColor const kInRange(0.6f, 0.3f, 0.8f);
GMANColor const kOtherInRange(0.2f, 0.5f, 0.1f);
ClampedColor const kBadColors[] = {
    {GMANColor(1.4f, 0.2f, 0.9f), GMANColor(1.0f, 0.2f, 0.9f)},
    {GMANColor(0.4f, -0.3f, 0.9f), GMANColor(0.4f, 0.0f, 0.9f)},
    {GMANColor(0.4f, 0.2f, kNotANumber), GMANColor(0.4f, 0.2f, 0.0f)},
    {GMANColor(kInfinity, -kInfinity, 0.5f), GMANColor(1.0f, 0.0f, 0.5f)},
    {GMANColor(-0.3f, 1.4f, 0.9f), GMANColor(0.0f, 1.0f, 0.9f)},
    {GMANColor(kNotANumber, 0.2f, 1.4f), GMANColor(0.0f, 0.2f, 1.0f)},
    {GMANColor(0.4f, kNotANumber, -0.3f), GMANColor(0.4f, 0.0f, 0.0f)},
};

struct ClampedReal {
  gman::Real given;
  gman::Real stored;
};

constexpr gman::Real kInRangeAlpha = 0.3f;
constexpr ClampedReal kBadAlphas[] = {
    {0.001f, gman::BSDF::kMinGGXAlpha},      {3.0f, 1.0f},
    {0.0f, gman::BSDF::kMinGGXAlpha},        {-1.0f, gman::BSDF::kMinGGXAlpha},
    {kNotANumber, gman::BSDF::kMinGGXAlpha}, {kInfinity, 1.0f},
};
constexpr gman::Real kInRangeEta = 1.5f;
constexpr ClampedReal kBadCoatEtas[] = {
    {0.0f, 1.0f},   {-2.0f, 1.0f}, {kNotANumber, 1.0f}, {1000.0f, 100.0f},
    {0.001f, 1.0f}, {0.5f, 1.0f},  {kInfinity, 100.0f},
};
constexpr ClampedReal kBadDielectricEtas[] = {
    {0.0f, 1.0f}, {-2.0f, 1.0f}, {kNotANumber, 1.0f}, {1000.0f, 100.0f}, {0.001f, 0.01f}, {kInfinity, 100.0f},
};

enum class Adder { lambert, diffuseTransmission, ggx, mirror, coat, dielectric, dielectricShared };

constexpr Adder kAdders[] = {Adder::lambert,    Adder::diffuseTransmission, Adder::ggx, Adder::mirror, Adder::coat,
                             Adder::dielectric, Adder::dielectricShared};

struct Call {
  Adder adder;
  GMANColor weight;
  GMANColor transmit;
  gman::Real alpha;
  gman::Real eta;
};

struct Case {
  Call given;
  Call stored;
};

using Recipe = std::vector<Case>;

Call callOf(Adder adder) { return {adder, kInRange, kOtherInRange, kInRangeAlpha, kInRangeEta}; }

Case inRangeCaseOf(Adder adder) { return {callOf(adder), callOf(adder)}; }

Case caseAtSlot(Adder adder, std::size_t slot) {
  auto call = callOf(adder);
  call.weight = GMANColor(static_cast<gman::Real>(slot + 1) * kSlotRedStep, 0.3f, 0.8f);
  return {call, call};
}

gman::Lobe lobeOf(Call const& stored) {
  const auto black = GMANColor();
  const auto unread = gman::Real{0};
  switch (stored.adder) {
  case Adder::lambert:
    return {gman::LobeKind::lambert, stored.weight, unread, unread, black};
  case Adder::diffuseTransmission:
    return {gman::LobeKind::diffuseTransmission, stored.weight, unread, unread, black};
  case Adder::ggx:
    return {gman::LobeKind::ggx, stored.weight, stored.alpha, unread, black};
  case Adder::mirror:
    return {gman::LobeKind::mirror, stored.weight, unread, unread, black};
  case Adder::coat:
    return {gman::LobeKind::coat, stored.weight, stored.alpha, stored.eta, black};
  case Adder::dielectric:
    return {gman::LobeKind::dielectric, stored.weight, unread, stored.eta, stored.transmit};
  case Adder::dielectricShared:
    break;
  }
  return {gman::LobeKind::dielectric, stored.weight, unread, stored.eta, stored.weight};
}

void apply(gman::BSDFBuilder& builder, Call const& call) {
  switch (call.adder) {
  case Adder::lambert:
    builder.addLambert(call.weight);
    return;
  case Adder::diffuseTransmission:
    builder.addDiffuseTransmission(call.weight);
    return;
  case Adder::ggx:
    builder.addGGX(call.weight, call.alpha);
    return;
  case Adder::mirror:
    builder.addMirror(call.weight);
    return;
  case Adder::coat:
    builder.addCoat(call.weight, call.alpha, call.eta);
    return;
  case Adder::dielectric:
    builder.addDielectric(call.weight, call.transmit, call.eta);
    return;
  case Adder::dielectricShared:
    builder.addDielectric(call.weight, call.eta);
    return;
  }
}

gman::BSDFBuilder builderOf(GMANVector const& normal, Recipe const& recipe) {
  auto builder = gman::BSDFBuilder(normal);
  for (auto const& each : recipe) {
    apply(builder, each.given);
  }
  return builder;
}

bool colorExactly(GMANColor const& a, GMANColor const& b) {
  return a.getRed() == b.getRed() && a.getGreen() == b.getGreen() && a.getBlue() == b.getBlue();
}

bool vectorExactly(GMANVector const& a, GMANVector const& b) {
  return a.getX() == b.getX() && a.getY() == b.getY() && a.getZ() == b.getZ();
}

bool lobeExactly(gman::Lobe const& a, gman::Lobe const& b) {
  return a.kind == b.kind && colorExactly(a.weight, b.weight) && a.alpha == b.alpha && a.eta == b.eta &&
         colorExactly(a.transmitWeight, b.transmitWeight);
}

bool closuresExactly(gman::BSDF const& a, gman::BSDF const& b) {
  if (a.lobeCount() != b.lobeCount() || !vectorExactly(a.shadingNormal(), b.shadingNormal())) {
    return false;
  }
  for (auto i = std::size_t{0}; i < a.lobeCount(); ++i) {
    if (!lobeExactly(a.lobe(i), b.lobe(i))) {
      return false;
    }
  }
  return true;
}

bool holdsLobes(gman::BSDF const& closure, Recipe const& recipe) {
  if (closure.lobeCount() != recipe.size()) {
    return false;
  }
  for (auto i = std::size_t{0}; i < recipe.size(); ++i) {
    if (!lobeExactly(closure.lobe(i), lobeOf(recipe[i].stored))) {
      return false;
    }
  }
  return true;
}

bool vectorNear(GMANVector const& a, GMANVector const& b) {
  return std::fabs(a.getX() - b.getX()) <= kNormalTolerance && std::fabs(a.getY() - b.getY()) <= kNormalTolerance &&
         std::fabs(a.getZ() - b.getZ()) <= kNormalTolerance;
}

std::string where(GMANVector const& normal) {
  return std::format("at the shading normal ({}, {}, {})", normal.getX(), normal.getY(), normal.getZ());
}

void checkRecipe(std::string const& label, Recipe const& recipe) {
  for (auto const& normal : kNormals) {
    const auto built = builderOf(normal.given, recipe).build();
    check(holdsLobes(built, recipe) && vectorNear(built.shadingNormal(), normal.stored),
          std::format("build() holds the contract's lobes and normal, {} {}", label, where(normal.given)));
  }
}

Recipe everyAdder() {
  auto recipe = Recipe{};
  for (const auto adder : kAdders) {
    recipe.push_back(caseAtSlot(adder, recipe.size()));
  }
  return recipe;
}

void checkInRangeArguments() {
  checkRecipe("one call of every adder with in-range arguments", everyAdder());
  for (const auto adder : kAdders) {
    checkRecipe("one adder alone, in range", {inRangeCaseOf(adder)});
  }
}

void checkClampedColors() {
  for (auto const& bad : kBadColors) {
    for (const auto adder : kAdders) {
      auto each = inRangeCaseOf(adder);
      each.given.weight = bad.given;
      each.given.transmit = bad.given;
      each.stored.weight = bad.stored;
      each.stored.transmit = bad.stored;
      checkRecipe(std::format("with a weight the clamp changes, ({}, {}, {})", bad.given.getRed(), bad.given.getGreen(),
                              bad.given.getBlue()),
                  {each});
    }
  }
}

void checkClampedAlphas() {
  for (auto const& bad : kBadAlphas) {
    for (const auto adder : {Adder::ggx, Adder::coat}) {
      auto each = inRangeCaseOf(adder);
      each.given.alpha = bad.given;
      each.stored.alpha = bad.stored;
      checkRecipe(std::format("with alpha {}", bad.given), {each});
    }
  }
}

void checkClampedEta(Adder adder, ClampedReal const& bad) {
  auto each = inRangeCaseOf(adder);
  each.given.eta = bad.given;
  each.stored.eta = bad.stored;
  checkRecipe(std::format("with eta {}", bad.given), {each});
}

void checkClampedEtas() {
  for (auto const& bad : kBadCoatEtas) {
    checkClampedEta(Adder::coat, bad);
  }
  for (auto const& bad : kBadDielectricEtas) {
    for (const auto adder : {Adder::dielectric, Adder::dielectricShared}) {
      checkClampedEta(adder, bad);
    }
  }
}

void checkEmptyBuilder() {
  const auto closure = gman::BSDFBuilder(kBentNormal.given).build();
  check(closure.lobeCount() == 0 && vectorNear(closure.shadingNormal(), kBentNormal.stored),
        "a builder with no lobe builds the closure of no lobe, at the normalized shading normal");
}

Recipe fullClosure() {
  auto recipe = Recipe{};
  for (auto i = std::size_t{0}; i < gman::BSDF::kMaxLobes; ++i) {
    recipe.push_back(caseAtSlot(Adder::lambert, i));
  }
  return recipe;
}

void checkLobeLimit() {
  auto builder = builderOf(kBentNormal.given, fullClosure());
  const auto before = builder.build();
  check(holdsLobes(before, fullClosure()), "a builder holds kMaxLobes lobes, each in the order added");
  for (const auto adder : kAdders) {
    auto threwLimit = false;
    try {
      apply(builder, callOf(adder));
    } catch (GMANError const& error) {
      threwLimit = error.getCode() == RIE_LIMIT;
    }
    check(threwLimit, "an adder past kMaxLobes throws GMANError with code RIE_LIMIT");
    check(closuresExactly(builder.build(), before), "the builder's next build() equals the one before the throw");
  }
}

void checkReusedBuilder() {
  const auto recipe = Recipe{inRangeCaseOf(Adder::lambert), inRangeCaseOf(Adder::ggx)};
  auto builder = builderOf(kBentNormal.given, recipe);
  const auto first = builder.build();

  builder.addCoat(kInRange, kInRangeAlpha, kInRangeEta);
  const auto second = builder.build();

  check(holdsLobes(first, recipe) && vectorNear(first.shadingNormal(), kBentNormal.stored),
        "a closure built before the builder adds a lobe keeps its lobes exactly");
  auto sharesFirstLobes = second.lobeCount() == first.lobeCount() + 1;
  for (auto i = std::size_t{0}; sharesFirstLobes && i < first.lobeCount(); ++i) {
    sharesFirstLobes = lobeExactly(second.lobe(i), first.lobe(i));
  }
  check(sharesFirstLobes && second.lobe(first.lobeCount()).kind == gman::LobeKind::coat,
        "the closure built after one more lobe holds the first closure's lobes and the new one");
  check(closuresExactly(builder.build(), second), "build() answers the same closure each time it is called");
}

} // namespace

int main() {
  checkInRangeArguments();
  checkClampedColors();
  checkClampedAlphas();
  checkClampedEtas();
  checkEmptyBuilder();
  checkLobeLimit();
  checkReusedBuilder();
  return checkSummary("a BSDFBuilder builds the closure its contract states, and a closure built never changes");
}
