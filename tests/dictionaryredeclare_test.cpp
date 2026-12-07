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
 * RiDeclare binds a name to its latest declaration, wherever that
 * declaration sits in the dictionary: redeclaring a name as an earlier
 * declaration, or as an inline entry the name has not yet bound, makes the
 * bare name resolve to it.
 */

#include <string>

#include "check.h"
#include "gmandictionary.h"
#include "ri.h"

namespace {

void checkRedeclaringAnEarlierDeclarationRebinds() {
  GMANDictionary dictionary;
  const auto first = dictionary.addToken("density", GMANTokenEntry::UNIFORM, GMANTokenEntry::FLOAT);
  dictionary.addToken("density", GMANTokenEntry::VARYING, GMANTokenEntry::FLOAT);
  const auto again = dictionary.addToken("density", GMANTokenEntry::UNIFORM, GMANTokenEntry::FLOAT);
  check(again == first, "redeclaring a declaration returns its id");
  check(dictionary.getTokenId("density") == first, "the bare name resolves to the redeclared declaration");
}

void checkDeclaringAnInlineEntryBindsItsName() {
  GMANDictionary dictionary;
  const auto inlined = dictionary.getTokenId("uniform float density");
  dictionary.addToken("density", GMANTokenEntry::VARYING, GMANTokenEntry::FLOAT);
  const auto declared = dictionary.addToken("density", GMANTokenEntry::UNIFORM, GMANTokenEntry::FLOAT);
  check(declared == inlined, "declaring what an inline entry holds returns that entry's id");
  check(dictionary.getTokenId("density") == inlined, "the bare name resolves to the newly declared entry");
}

} // namespace

int main() {
  checkRedeclaringAnEarlierDeclarationRebinds();
  checkDeclaringAnInlineEntryBindsItsName();

  return checkSummary("a redeclaration rebinds the name to the declaration it names");
}
