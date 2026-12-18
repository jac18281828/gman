/* SPDX-License-Identifier: LGPL-2.1-or-later */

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
 * gman::InlineParse reads the class and type words of an inline declaration
 * without regard to ASCII case, and leaves the identifier as written.
 */

#include <string>

#include "check.h"
#include "gmandictionary.h"
#include "gmanerror.h"
#include "gmaninlineparse.h"

namespace {

bool accepts(gman::InlineParse& inlineParse, std::string const& declaration) {
  try {
    inlineParse.parse(declaration);
  } catch (GMANError const&) {
    return false;
  }
  return true;
}

bool rejects(std::string const& declaration) {
  auto inlineParse = gman::InlineParse();
  return !accepts(inlineParse, declaration);
}

void checkTwoWords() {
  auto inlineParse = gman::InlineParse();
  check(accepts(inlineParse, "FLOAT Kd"), "\"FLOAT Kd\" parses");
  check(inlineParse.isInline(), "\"FLOAT Kd\" is an inline declaration");
  check(inlineParse.getClass() == GMANTokenEntry::UNIFORM, "\"FLOAT Kd\" defaults to uniform");
  check(inlineParse.getType() == GMANTokenEntry::FLOAT, "\"FLOAT Kd\" is a float");
  check(inlineParse.getIdentifier() == "Kd", "\"FLOAT Kd\" keeps the identifier's case");
}

void checkThreeWords() {
  auto inlineParse = gman::InlineParse();
  check(accepts(inlineParse, "Varying POINT Pref"), "\"Varying POINT Pref\" parses");
  check(inlineParse.isInline(), "\"Varying POINT Pref\" is an inline declaration");
  check(inlineParse.getClass() == GMANTokenEntry::VARYING, "\"Varying POINT Pref\" is varying");
  check(inlineParse.getType() == GMANTokenEntry::POINT, "\"Varying POINT Pref\" is a point");
  check(inlineParse.getIdentifier() == "Pref", "\"Varying POINT Pref\" keeps the identifier's case");
}

void checkFiveWords() {
  auto inlineParse = gman::InlineParse();
  check(accepts(inlineParse, "COLOR [3] Cs"), "\"COLOR [3] Cs\" parses");
  check(inlineParse.isInline(), "\"COLOR [3] Cs\" is an inline declaration");
  check(inlineParse.getType() == GMANTokenEntry::COLOR, "\"COLOR [3] Cs\" is a color");
  check(inlineParse.getQuantity() == 3, "\"COLOR [3] Cs\" holds three");
}

void checkSixWords() {
  auto inlineParse = gman::InlineParse();
  check(accepts(inlineParse, "VERTEX Normal [2] N"), "\"VERTEX Normal [2] N\" parses");
  check(inlineParse.isInline(), "\"VERTEX Normal [2] N\" is an inline declaration");
  check(inlineParse.getClass() == GMANTokenEntry::VERTEX, "\"VERTEX Normal [2] N\" is vertex");
  check(inlineParse.getType() == GMANTokenEntry::NORMAL, "\"VERTEX Normal [2] N\" is a normal");
  check(inlineParse.getQuantity() == 2, "\"VERTEX Normal [2] N\" holds two");
}

void checkUnknownWords() {
  check(rejects("Floats Kd"), "\"Floats Kd\": a longer type word is no type");
  check(rejects("Flo Kd"), "\"Flo Kd\": a shorter type word is no type");
  check(rejects("Uniforms Float Kd"), "\"Uniforms Float Kd\": a longer class word is no class");
}

} // namespace

int main() {
  checkTwoWords();
  checkThreeWords();
  checkFiveWords();
  checkSixWords();
  checkUnknownWords();

  return checkSummary("an inline declaration's class and type words match without regard to ASCII case");
}
