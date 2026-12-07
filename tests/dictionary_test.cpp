/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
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
 * GMANDictionary's token table. A fresh dictionary holds the RenderMan
 * standard tokens with their class, type and quantity. addToken numbers
 * tokens from 1, returns the existing id for a repeated declaration and
 * keeps a token that differs in class, type or quantity apart. getTokenId
 * resolves a declared name, registers an inline declaration under the id it
 * returns without making its bare name resolvable, and throws RIE_BADTOKEN
 * for a name nobody declared. A RiDeclare of a name first seen inline makes
 * the name resolvable. GMANTokenEntry copies every field and compares by
 * name, class, type and quantity.
 */

#include <string>
#include <string_view>
#include <vector>

#include "check.h"
#include "gmandictionary.h"
#include "gmanerror.h"
#include "ri.h"

namespace {

template <typename Fn> RtInt thrownCode(Fn&& fn) {
  try {
    fn();
  } catch (GMANError const& error) {
    return error.getCode();
  }
  return RIE_NOERROR;
}

struct Standard {
  RtToken name;
  GMANTokenEntry::TokenClass tokenClass;
  GMANTokenEntry::TokenType tokenType;
  RtInt quantity;
};

void checkStandardTokens() {
  GMANDictionary dictionary;
  const Standard standard[] = {
      {RI_P, GMANTokenEntry::VERTEX, GMANTokenEntry::POINT, 1},
      {RI_PZ, GMANTokenEntry::VERTEX, GMANTokenEntry::FLOAT, 1},
      {RI_PW, GMANTokenEntry::VERTEX, GMANTokenEntry::HPOINT, 1},
      {RI_N, GMANTokenEntry::VARYING, GMANTokenEntry::NORMAL, 1},
      {RI_NP, GMANTokenEntry::UNIFORM, GMANTokenEntry::NORMAL, 1},
      {RI_CS, GMANTokenEntry::VARYING, GMANTokenEntry::COLOR, 1},
      {RI_OS, GMANTokenEntry::VARYING, GMANTokenEntry::COLOR, 1},
      {RI_S, GMANTokenEntry::VARYING, GMANTokenEntry::FLOAT, 1},
      {RI_T, GMANTokenEntry::VARYING, GMANTokenEntry::FLOAT, 1},
      {RI_ST, GMANTokenEntry::VARYING, GMANTokenEntry::FLOAT, 2},
      {RI_INTENSITY, GMANTokenEntry::CONSTANT, GMANTokenEntry::FLOAT, 1},
      {RI_LIGHTCOLOR, GMANTokenEntry::CONSTANT, GMANTokenEntry::COLOR, 1},
      {RI_FROM, GMANTokenEntry::CONSTANT, GMANTokenEntry::POINT, 1},
      {RI_TO, GMANTokenEntry::CONSTANT, GMANTokenEntry::POINT, 1},
      {RI_CONEANGLE, GMANTokenEntry::CONSTANT, GMANTokenEntry::FLOAT, 1},
      {RI_CONEDELTAANGLE, GMANTokenEntry::CONSTANT, GMANTokenEntry::FLOAT, 1},
      {RI_BEAMDISTRIBUTION, GMANTokenEntry::CONSTANT, GMANTokenEntry::FLOAT, 1},
      {RI_KA, GMANTokenEntry::CONSTANT, GMANTokenEntry::FLOAT, 1},
      {RI_KD, GMANTokenEntry::CONSTANT, GMANTokenEntry::FLOAT, 1},
      {RI_KS, GMANTokenEntry::CONSTANT, GMANTokenEntry::FLOAT, 1},
      {RI_KR, GMANTokenEntry::CONSTANT, GMANTokenEntry::FLOAT, 1},
      {RI_ROUGHNESS, GMANTokenEntry::CONSTANT, GMANTokenEntry::FLOAT, 1},
      {RI_SPECULARCOLOR, GMANTokenEntry::CONSTANT, GMANTokenEntry::COLOR, 1},
      {RI_TEXTURENAME, GMANTokenEntry::CONSTANT, GMANTokenEntry::STRING, 1},
      {RI_MINDISTANCE, GMANTokenEntry::CONSTANT, GMANTokenEntry::FLOAT, 1},
      {RI_MAXDISTANCE, GMANTokenEntry::CONSTANT, GMANTokenEntry::FLOAT, 1},
      {RI_BACKGROUND, GMANTokenEntry::CONSTANT, GMANTokenEntry::COLOR, 1},
      {RI_DISTANCE, GMANTokenEntry::CONSTANT, GMANTokenEntry::FLOAT, 1},
      {RI_AMPLITUDE, GMANTokenEntry::CONSTANT, GMANTokenEntry::FLOAT, 1},
      {RI_FOV, GMANTokenEntry::CONSTANT, GMANTokenEntry::FLOAT, 1},
      {RI_ORIGIN, GMANTokenEntry::CONSTANT, GMANTokenEntry::INTEGER, 2},
      {RI_WIDTH, GMANTokenEntry::VARYING, GMANTokenEntry::FLOAT, 1},
      {RI_CONSTANTWIDTH, GMANTokenEntry::CONSTANT, GMANTokenEntry::FLOAT, 1},
  };
  for (auto const& token : standard) {
    const std::string name = token.name;
    const auto id = dictionary.getTokenId(name);
    check(dictionary.getClass(id) == token.tokenClass, "standard token \"" + name + "\" has its class");
    check(dictionary.getType(id) == token.tokenType, "standard token \"" + name + "\" has its type");
    check(dictionary.getQuantity(id) == token.quantity, "standard token \"" + name + "\" has its quantity");
  }
}

void checkStandardIdsAreStable() {
  GMANDictionary first;
  GMANDictionary second;
  check(first.getTokenId(RI_P) == 1, "the first standard token, P, is id 1");
  check(first.getTokenId(RI_P) == second.getTokenId(RI_P), "two dictionaries number P alike");
  check(first.getTokenId(RI_CONSTANTWIDTH) == second.getTokenId(RI_CONSTANTWIDTH),
        "two dictionaries number constantwidth alike");
}

void checkAddTokenNumbersFromTheEnd() {
  GMANDictionary dictionary;
  const auto last = dictionary.getTokenId(RI_CONSTANTWIDTH);
  const auto added = dictionary.addToken("density", GMANTokenEntry::UNIFORM, GMANTokenEntry::FLOAT);
  check(added == last + 1, "a new token takes the next id");
  check(dictionary.getTokenId("density") == added, "a declared token resolves to its id");
  check(dictionary.getClass(added) == GMANTokenEntry::UNIFORM, "the added token keeps its class");
  check(dictionary.getType(added) == GMANTokenEntry::FLOAT, "the added token keeps its type");
  check(dictionary.getQuantity(added) == 1, "the quantity defaults to 1");
}

void checkAddTokenDeduplicates() {
  GMANDictionary dictionary;
  const auto first = dictionary.addToken("density", GMANTokenEntry::UNIFORM, GMANTokenEntry::FLOAT, 4);
  const auto again = dictionary.addToken("density", GMANTokenEntry::UNIFORM, GMANTokenEntry::FLOAT, 4);
  check(first == again, "an identical declaration returns the existing id");
  const auto standard = dictionary.addToken(RI_P, GMANTokenEntry::VERTEX, GMANTokenEntry::POINT);
  check(standard == dictionary.getTokenId(RI_P), "redeclaring a standard token returns its id");
}

void checkAddTokenKeepsDifferingTokensApart() {
  GMANDictionary dictionary;
  const auto base = dictionary.addToken("density", GMANTokenEntry::UNIFORM, GMANTokenEntry::FLOAT, 4);
  const auto otherClass = dictionary.addToken("density", GMANTokenEntry::VARYING, GMANTokenEntry::FLOAT, 4);
  const auto otherType = dictionary.addToken("density", GMANTokenEntry::UNIFORM, GMANTokenEntry::COLOR, 4);
  const auto otherQuantity = dictionary.addToken("density", GMANTokenEntry::UNIFORM, GMANTokenEntry::FLOAT, 5);
  check(otherClass != base, "a different class is a different token");
  check(otherType != base && otherType != otherClass, "a different type is a different token");
  check(otherQuantity != base && otherQuantity != otherClass && otherQuantity != otherType,
        "a different quantity is a different token");
  check(dictionary.getClass(otherClass) == GMANTokenEntry::VARYING, "each variant keeps its own class");
  check(dictionary.getType(otherType) == GMANTokenEntry::COLOR, "each variant keeps its own type");
  check(dictionary.getQuantity(otherQuantity) == 5, "each variant keeps its own quantity");
}

void checkUnknownTokenThrows() {
  GMANDictionary dictionary;
  check(thrownCode([&] { dictionary.getTokenId("nosuchtoken"); }) == RIE_BADTOKEN,
        "an undeclared name throws RIE_BADTOKEN");
  check(thrownCode([&] { dictionary.getTokenId("P "); }) == RIE_BADTOKEN, "a standard name with trailing space throws");
  check(thrownCode([&] { dictionary.getTokenId(""); }) == RIE_SYNTAX, "the empty name throws RIE_SYNTAX");
  check(thrownCode([&] { dictionary.getTokenId("p"); }) == RIE_BADTOKEN, "token names are case sensitive");
}

void checkTokenIdAcceptsAnyStringSource() {
  GMANDictionary dictionary;
  const auto id = dictionary.getTokenId(RI_KD);
  const std::string owned = "Kd";
  check(dictionary.getTokenId(owned) == id, "a std::string resolves");
  check(dictionary.getTokenId(std::string_view("Kd")) == id, "a std::string_view resolves");
  const std::string_view buffer = "Kd Ka";
  check(dictionary.getTokenId(buffer.substr(0, 2)) == id, "a view into a longer buffer resolves by its own length");
  check(dictionary.getTokenId(buffer.substr(3, 2)) == dictionary.getTokenId(RI_KA), "a view's offset is honoured");
  check(thrownCode([&] { dictionary.getTokenId(buffer); }) != RIE_NOERROR, "the whole buffer is not the token Kd");
  check(thrownCode([&] { dictionary.getTokenId(buffer.substr(0, 1)); }) == RIE_BADTOKEN,
        "a view shorter than a token name does not match its prefix");
}

void checkRepeatedMissesKeepThrowing() {
  GMANDictionary dictionary;
  for (auto attempt = 0; attempt < 3; ++attempt) {
    check(thrownCode([&] { dictionary.getTokenId("nosuchtoken"); }) == RIE_BADTOKEN,
          "every lookup of an undeclared name throws RIE_BADTOKEN");
  }
  check(dictionary.getTokenId(RI_P) == 1, "a hit after misses still resolves");
}

void checkMissCarriesErrorFields() {
  GMANDictionary dictionary;
  try {
    dictionary.getTokenId("nosuchtoken");
    check(false, "an undeclared name throws");
  } catch (GMANError const& error) {
    check(error.getCode() == RIE_BADTOKEN, "the miss carries RIE_BADTOKEN");
    check(error.getSeverity() == RIE_ERROR, "the miss carries RIE_ERROR");
  }
}

void checkInlineDeclaration() {
  GMANDictionary dictionary;
  const auto id = dictionary.getTokenId("uniform float[4] item");
  check(dictionary.getClass(id) == GMANTokenEntry::UNIFORM, "an inline declaration keeps its class");
  check(dictionary.getType(id) == GMANTokenEntry::FLOAT, "an inline declaration keeps its type");
  check(dictionary.getQuantity(id) == 4, "an inline declaration keeps its array size");
  check(dictionary.getTokenId("uniform float[4] item") == id, "repeating an inline declaration returns its id");
  check(thrownCode([&] { dictionary.getTokenId("item"); }) == RIE_BADTOKEN,
        "an inline name is not resolvable by its bare name");
}

void checkInlineDefaultsQuantityToOne() {
  GMANDictionary dictionary;
  const auto id = dictionary.getTokenId("vertex color tint");
  check(dictionary.getClass(id) == GMANTokenEntry::VERTEX, "an inline declaration without a size keeps its class");
  check(dictionary.getType(id) == GMANTokenEntry::COLOR, "an inline declaration without a size keeps its type");
  check(dictionary.getQuantity(id) == 1, "an inline declaration without a size holds one element");
}

void checkInlineDoesNotShadowStandard() {
  GMANDictionary dictionary;
  const auto standard = dictionary.getTokenId(RI_KD);
  const auto inlined = dictionary.getTokenId("varying float Kd");
  check(inlined != standard, "an inline redeclaration of Kd is its own token");
  check(dictionary.getTokenId(RI_KD) == standard, "the bare name still resolves to the standard Kd");
  check(dictionary.getClass(standard) == GMANTokenEntry::CONSTANT, "the standard Kd keeps its class");
  check(dictionary.getClass(inlined) == GMANTokenEntry::VARYING, "the inline Kd has the inline class");
}

void checkLatestDeclarationWins() {
  GMANDictionary dictionary;
  const auto uniformId = dictionary.addToken("density", GMANTokenEntry::UNIFORM, GMANTokenEntry::FLOAT);
  const auto varyingId = dictionary.addToken("density", GMANTokenEntry::VARYING, GMANTokenEntry::COLOR, 2);
  check(uniformId != varyingId, "two declarations of a name that differ are two tokens");
  check(dictionary.getTokenId("density") == varyingId, "the bare name resolves to the latest declaration");
  check(dictionary.getClass(uniformId) == GMANTokenEntry::UNIFORM, "an id issued earlier keeps its class");
  check(dictionary.getType(uniformId) == GMANTokenEntry::FLOAT, "an id issued earlier keeps its type");
  check(dictionary.getQuantity(uniformId) == 1, "an id issued earlier keeps its quantity");
}

void checkRedeclaringAStandardTokenRebindsIt() {
  GMANDictionary dictionary;
  const auto standard = dictionary.getTokenId(RI_KD);
  const auto redeclared = dictionary.addToken(RI_KD, GMANTokenEntry::VARYING, GMANTokenEntry::FLOAT);
  check(redeclared != standard, "a different declaration of Kd is a new token");
  check(dictionary.getTokenId(RI_KD) == redeclared, "the bare name Kd resolves to the redeclaration");
  check(dictionary.getClass(standard) == GMANTokenEntry::CONSTANT, "the standard Kd id keeps its class");
}

void checkInlineNeverRebindsAName() {
  GMANDictionary dictionary;
  const auto declared = dictionary.addToken("density", GMANTokenEntry::UNIFORM, GMANTokenEntry::FLOAT);
  const auto inlined = dictionary.getTokenId("varying color density");
  check(inlined != declared, "an inline declaration that differs is its own token");
  check(dictionary.getTokenId("density") == declared, "an inline declaration leaves the name's binding alone");
  const auto repeated = dictionary.getTokenId("uniform float density");
  check(repeated == declared, "an inline declaration equal to the declared token returns its id");
  check(dictionary.getTokenId("density") == declared, "the binding is unchanged after the repeat");
}

void checkManyTokensResolveToTheirOwnIds() {
  GMANDictionary dictionary;
  constexpr auto count = 2000;
  std::vector<GMANTokenId> ids;
  for (auto index = 0; index < count; ++index) {
    ids.push_back(dictionary.addToken("token" + std::to_string(index), GMANTokenEntry::UNIFORM, GMANTokenEntry::FLOAT,
                                      index + 1));
  }
  auto resolved = true;
  for (auto index = 0; index < count; ++index) {
    const auto id = dictionary.getTokenId("token" + std::to_string(index));
    resolved = resolved && id == ids[index] && dictionary.getQuantity(id) == index + 1;
  }
  check(resolved, "each of 2000 declared tokens resolves to its own id and quantity");
  check(dictionary.getTokenId(RI_P) == 1, "the standard tokens still resolve after many additions");
}

void checkDeclareMakesInlineNameResolvable() {
  GMANDictionary dictionary;
  const auto inlined = dictionary.getTokenId("uniform float[4] item");
  const auto declared = dictionary.addToken("item", GMANTokenEntry::UNIFORM, GMANTokenEntry::FLOAT, 4, false);
  check(declared == inlined, "a RiDeclare matching an inline declaration reuses its id");
  check(dictionary.getTokenId("item") == inlined, "after RiDeclare the bare name resolves");
}

void checkInlineAddKeepsDeclaredName() {
  GMANDictionary dictionary;
  const auto declared = dictionary.addToken("item", GMANTokenEntry::UNIFORM, GMANTokenEntry::FLOAT, 4, false);
  const auto inlined = dictionary.getTokenId("uniform float[4] item");
  check(inlined == declared, "an inline declaration matching a declared token reuses its id");
  check(dictionary.getTokenId("item") == declared, "the declared name keeps resolving after an inline repeat");
}

void checkMalformedInlineThrows() {
  GMANDictionary dictionary;
  check(thrownCode([&] { dictionary.getTokenId("uniform float[4]"); }) != RIE_NOERROR,
        "an inline declaration without an identifier throws");
  check(thrownCode([&] { dictionary.getTokenId("uniform float[x] item"); }) != RIE_NOERROR,
        "an inline declaration with a non-numeric size throws");
}

void checkTokenEntryAccessors() {
  const GMANTokenEntry entry("density", GMANTokenEntry::FACEVARYING, GMANTokenEntry::MATRIX, 3, true);
  check(entry.getName() == "density", "the entry keeps its name");
  check(entry.getClass() == GMANTokenEntry::FACEVARYING, "the entry keeps its class");
  check(entry.getType() == GMANTokenEntry::MATRIX, "the entry keeps its type");
  check(entry.getQuantity() == 3, "the entry keeps its quantity");
  check(entry.isInline(), "the entry keeps its inline flag");

  const GMANTokenEntry defaults("plain", GMANTokenEntry::CONSTANT, GMANTokenEntry::FLOAT);
  check(defaults.getQuantity() == 1, "the quantity defaults to 1");
  check(!defaults.isInline(), "the inline flag defaults to false");
}

void checkTokenEntryCopy() {
  const GMANTokenEntry original("density", GMANTokenEntry::VERTEX, GMANTokenEntry::HPOINT, 7, true);
  const GMANTokenEntry copied(original);
  check(copied.getName() == "density" && copied.getClass() == GMANTokenEntry::VERTEX &&
            copied.getType() == GMANTokenEntry::HPOINT && copied.getQuantity() == 7 && copied.isInline(),
        "the copy constructor copies every field");

  GMANTokenEntry assigned("other", GMANTokenEntry::CONSTANT, GMANTokenEntry::STRING);
  assigned = original;
  check(assigned.getName() == "density" && assigned.getClass() == GMANTokenEntry::VERTEX &&
            assigned.getType() == GMANTokenEntry::HPOINT && assigned.getQuantity() == 7 && assigned.isInline(),
        "assignment copies every field");
}

void checkTokenEntryInlineOff() {
  GMANTokenEntry entry("density", GMANTokenEntry::UNIFORM, GMANTokenEntry::FLOAT, 1, true);
  entry.inlineOff();
  check(!entry.isInline(), "inlineOff clears the inline flag");
  check(entry.getName() == "density" && entry.getQuantity() == 1, "inlineOff leaves the other fields");
}

void checkTokenEntryEquality() {
  const GMANTokenEntry base("density", GMANTokenEntry::UNIFORM, GMANTokenEntry::FLOAT, 2);
  check(base == GMANTokenEntry("density", GMANTokenEntry::UNIFORM, GMANTokenEntry::FLOAT, 2),
        "identical entries are equal");
  check(!(base == GMANTokenEntry("other", GMANTokenEntry::UNIFORM, GMANTokenEntry::FLOAT, 2)),
        "a different name is unequal");
  check(!(base == GMANTokenEntry("density", GMANTokenEntry::VARYING, GMANTokenEntry::FLOAT, 2)),
        "a different class is unequal");
  check(!(base == GMANTokenEntry("density", GMANTokenEntry::UNIFORM, GMANTokenEntry::COLOR, 2)),
        "a different type is unequal");
  check(!(base == GMANTokenEntry("density", GMANTokenEntry::UNIFORM, GMANTokenEntry::FLOAT, 3)),
        "a different quantity is unequal");
  check(base == GMANTokenEntry("density", GMANTokenEntry::UNIFORM, GMANTokenEntry::FLOAT, 2, true),
        "the inline flag does not affect equality");
}

void checkAllocSizeOfStandardTokens() {
  GMANDictionary dictionary;
  constexpr RtInt vertex = 8;
  constexpr RtInt varying = 5;
  constexpr RtInt uniform = 3;
  check(dictionary.allocSize(dictionary.getTokenId(RI_P), vertex, varying, uniform) == 3 * vertex,
        "P holds three floats per vertex");
  check(dictionary.allocSize(dictionary.getTokenId(RI_PW), vertex, varying, uniform) == 4 * vertex,
        "Pw holds four floats per vertex");
  check(dictionary.allocSize(dictionary.getTokenId(RI_ST), vertex, varying, uniform) == 2 * varying,
        "st holds two floats per varying");
  check(dictionary.allocSize(dictionary.getTokenId(RI_NP), vertex, varying, uniform) == 3 * uniform,
        "Np holds three floats per uniform");
  check(dictionary.allocSize(dictionary.getTokenId(RI_ORIGIN), vertex, varying, uniform) == 2,
        "origin holds two integers however many vertices there are");
}

} // namespace

int main() {
  checkStandardTokens();
  checkStandardIdsAreStable();
  checkAddTokenNumbersFromTheEnd();
  checkAddTokenDeduplicates();
  checkAddTokenKeepsDifferingTokensApart();
  checkUnknownTokenThrows();
  checkTokenIdAcceptsAnyStringSource();
  checkRepeatedMissesKeepThrowing();
  checkMissCarriesErrorFields();
  checkInlineDeclaration();
  checkInlineDefaultsQuantityToOne();
  checkInlineDoesNotShadowStandard();
  checkLatestDeclarationWins();
  checkRedeclaringAStandardTokenRebindsIt();
  checkInlineNeverRebindsAName();
  checkManyTokensResolveToTheirOwnIds();
  checkDeclareMakesInlineNameResolvable();
  checkInlineAddKeepsDeclaredName();
  checkMalformedInlineThrows();
  checkTokenEntryAccessors();
  checkTokenEntryCopy();
  checkTokenEntryInlineOff();
  checkTokenEntryEquality();
  checkAllocSizeOfStandardTokens();

  return checkSummary("GMANDictionary resolves, registers and sizes tokens");
}
