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
 * gman::BSDFBuilder against gman::BSDF's own adders: build() returns the
 * closure the adders build for the same calls, lobe field for lobe field and
 * shading normal bit for bit, over in-range arguments and over every argument
 * a clamp changes; an adder past kMaxLobes throws GMANError with code
 * RIE_LIMIT and leaves the builder as it was; and a builder reused after
 * build() leaves the closure it built unchanged.
 */

#include <cstddef>
#include <format>
#include <limits>
#include <string>
#include <vector>

#include "check.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanerror.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

constexpr RtFloat kNotANumber = std::numeric_limits<RtFloat>::quiet_NaN();
constexpr RtFloat kInfinity = std::numeric_limits<RtFloat>::infinity();

GMANVector const kUnitNormal(0.0f, 0.0f, 1.0f);
GMANVector const kBentNormal(0.3f, -0.5f, 0.8f);
GMANVector const kZeroNormal(0.0f, 0.0f, 0.0f);
GMANVector const kNormals[] = {kUnitNormal, kBentNormal, kZeroNormal};

GMANColor const kInRange(0.6f, 0.3f, 0.8f);
GMANColor const kOtherInRange(0.2f, 0.5f, 0.1f);
GMANColor const kBadColors[] = {GMANColor(1.4f, 0.2f, 0.9f), GMANColor(0.4f, -0.3f, 0.9f),
                                GMANColor(0.4f, 0.2f, kNotANumber), GMANColor(kInfinity, -kInfinity, 0.5f)};

constexpr RtFloat kInRangeAlpha = 0.3f;
constexpr RtFloat kBadAlphas[] = {0.001f, 3.0f, 0.0f, -1.0f, kNotANumber, kInfinity};
constexpr RtFloat kInRangeEta = 1.5f;
constexpr RtFloat kBadEtas[] = {0.0f, -2.0f, kNotANumber, 1000.0f, 0.001f, kInfinity};

enum class Adder { lambert, diffuseTransmission, ggx, mirror, coat, dielectric, dielectricShared };

constexpr Adder kAdders[] = {Adder::lambert,    Adder::diffuseTransmission, Adder::ggx, Adder::mirror, Adder::coat,
                             Adder::dielectric, Adder::dielectricShared};

struct Call {
  Adder adder;
  GMANColor weight;
  GMANColor transmit;
  RtFloat alpha;
  RtFloat eta;
};

using Recipe = std::vector<Call>;

Call callOf(Adder adder) { return {adder, kInRange, kOtherInRange, kInRangeAlpha, kInRangeEta}; }

template <typename Target> void apply(Target& target, Call const& call) {
  switch (call.adder) {
  case Adder::lambert:
    target.addLambert(call.weight);
    return;
  case Adder::diffuseTransmission:
    target.addDiffuseTransmission(call.weight);
    return;
  case Adder::ggx:
    target.addGGX(call.weight, call.alpha);
    return;
  case Adder::mirror:
    target.addMirror(call.weight);
    return;
  case Adder::coat:
    target.addCoat(call.weight, call.alpha, call.eta);
    return;
  case Adder::dielectric:
    target.addDielectric(call.weight, call.transmit, call.eta);
    return;
  case Adder::dielectricShared:
    target.addDielectric(call.weight, call.eta);
    return;
  }
}

gman::BSDF builtByAdders(GMANVector const& normal, Recipe const& recipe) {
  auto closure = gman::BSDF(normal);
  for (auto const& call : recipe) {
    apply(closure, call);
  }
  return closure;
}

gman::BSDFBuilder builderOf(GMANVector const& normal, Recipe const& recipe) {
  auto builder = gman::BSDFBuilder(normal);
  for (auto const& call : recipe) {
    apply(builder, call);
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

std::string where(GMANVector const& normal) {
  return std::format("at the shading normal ({}, {}, {})", normal.getX(), normal.getY(), normal.getZ());
}

void checkRecipe(std::string const& label, Recipe const& recipe) {
  for (auto const& normal : kNormals) {
    const auto built = builderOf(normal, recipe).build();
    const auto expected = builtByAdders(normal, recipe);
    check(built.lobeCount() == recipe.size() && closuresExactly(built, expected),
          std::format("build() equals the adder-built closure, {} {}", label, where(normal)));
  }
}

Recipe everyAdder() {
  auto recipe = Recipe{};
  for (const auto adder : kAdders) {
    recipe.push_back(callOf(adder));
  }
  return recipe;
}

void checkInRangeArguments() {
  checkRecipe("one call of every adder with in-range arguments", everyAdder());
  for (const auto adder : kAdders) {
    checkRecipe("one adder alone, in range", {callOf(adder)});
  }
}

void checkClampedColors() {
  for (auto const& bad : kBadColors) {
    for (const auto adder : kAdders) {
      auto call = callOf(adder);
      call.weight = bad;
      call.transmit = bad;
      checkRecipe(
          std::format("with a weight the clamp changes, ({}, {}, {})", bad.getRed(), bad.getGreen(), bad.getBlue()),
          {call});
    }
  }
}

void checkClampedAlphas() {
  for (const auto bad : kBadAlphas) {
    for (const auto adder : {Adder::ggx, Adder::coat}) {
      auto call = callOf(adder);
      call.alpha = bad;
      checkRecipe(std::format("with alpha {}", bad), {call});
    }
  }
}

void checkClampedEtas() {
  for (const auto bad : kBadEtas) {
    for (const auto adder : {Adder::coat, Adder::dielectric, Adder::dielectricShared}) {
      auto call = callOf(adder);
      call.eta = bad;
      checkRecipe(std::format("with eta {}", bad), {call});
    }
  }
}

void checkEmptyBuilder() {
  const auto closure = gman::BSDFBuilder(kBentNormal).build();
  check(closure.lobeCount() == 0 && closuresExactly(closure, gman::BSDF(kBentNormal)),
        "a builder with no lobe builds the closure of no lobe, at the normalized shading normal");
}

Recipe fullClosure() {
  auto recipe = Recipe{};
  for (auto i = std::size_t{0}; i < gman::BSDF::kMaxLobes; ++i) {
    recipe.push_back(callOf(Adder::lambert));
  }
  return recipe;
}

void checkLobeLimit() {
  auto builder = builderOf(kBentNormal, fullClosure());
  const auto before = builder.build();
  check(before.lobeCount() == gman::BSDF::kMaxLobes, "a builder holds kMaxLobes lobes");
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
  auto builder = builderOf(kBentNormal, {callOf(Adder::lambert), callOf(Adder::ggx)});
  const auto first = builder.build();
  const auto firstExpected = builtByAdders(kBentNormal, {callOf(Adder::lambert), callOf(Adder::ggx)});

  builder.addCoat(kInRange, kInRangeAlpha, kInRangeEta);
  const auto second = builder.build();

  check(first.lobeCount() == 2 && closuresExactly(first, firstExpected),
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
  return checkSummary("a BSDFBuilder builds the closure BSDF's adders build, and a closure built never changes");
}
