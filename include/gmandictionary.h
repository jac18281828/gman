/* SPDX-License-Identifier: LGPL-2.1-or-later */

/*----------------------------------------------------------
  Copyright (C) Lionel Joseph Lacour 2000, 2001
  ----------------------------------------------------------
  This Dictionary can handle inline declaration as described in the
  RenderMan Spec v3.2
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
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "gman/export.h"
#include "gmantypes.h"
#include "ri.h"

typedef GMANUInt GMANTokenId;

class GMANTokenEntry {
  // public types
public:
  typedef enum : std::uint8_t { CONSTANT, UNIFORM, VARYING, VERTEX, FACEVARYING } TokenClass;
  typedef enum : std::uint8_t { FLOAT, POINT, VECTOR, NORMAL, COLOR, STRING, MATRIX, HPOINT, INTEGER } TokenType;

private:
  std::string name;
  RtInt quantity;
  TokenClass tclass;
  TokenType ttype;
  bool in_line;

public:
  GMANTokenEntry(std::string n, TokenClass tc, TokenType tt, RtInt qnt = 1, bool inln = false);
  GMANTokenEntry();
  // copy ctor
  GMANTokenEntry(const GMANTokenEntry& ent);

  const GMANTokenEntry& operator=(const GMANTokenEntry& ent);

  bool operator<(const GMANTokenEntry& ent) const {
    return ((name < ent.name) && (tclass < ent.tclass) && (ttype < ent.ttype) && (quantity < ent.quantity));
  }

  bool operator==(const GMANTokenEntry& ent) const {
    return ((name == ent.name) && (tclass == ent.tclass) && (ttype == ent.ttype) && (quantity == ent.quantity));
  }

  const std::string& getName(void) const { return name; }
  TokenClass getClass(void) const { return tclass; }
  TokenType getType(void) const { return ttype; }
  RtInt getQuantity(void) const { return quantity; }
  bool isInline(void) const { return in_line; }
  RtVoid inlineOff(void) { in_line = false; }
};

class GMAN_EXPORT GMANDictionary {
private:
  struct NameHash {
    using is_transparent = void;
    std::size_t operator()(std::string_view name) const { return std::hash<std::string_view>{}(name); }
  };

  // Every entry that carries a name, and the one a bare use of the name means.
  struct NameSlot {
    std::vector<GMANTokenId> entries;
    GMANTokenId declared = 0;
  };

  // An id is its entry's position plus one; entries are never removed.
  std::vector<GMANTokenEntry> te;
  std::unordered_map<std::string, NameSlot, NameHash, std::equal_to<>> byName;

public:
  GMANDictionary();

  // A declaration (inln false) binds n to the entry it returns, whether the
  // entry is new or an existing one with the same class, type and quantity.
  // An inline declaration finds or creates its entry and leaves n's binding
  // alone. getTokenId(n) resolves to n's bound entry and throws RIE_BADTOKEN
  // for a name never declared; an id issued earlier keeps its entry.
  GMANTokenId addToken(std::string n, GMANTokenEntry::TokenClass tc, GMANTokenEntry::TokenType tt, RtInt qnt = 1,
                       bool inln = false);
  GMANTokenId getTokenId(std::string_view token);
  GMANTokenEntry::TokenClass getClass(GMANTokenId id);
  GMANTokenEntry::TokenType getType(GMANTokenId id);
  // The element count of token id's array: its type's width times the count
  // of its class times its quantity. facevarying defaults to 1 -- only
  // PointsPolygons/PointsGeneralPolygons meshes have a real facevarying
  // count. Throws GMANError RIE_RANGE at RIE_ERROR for a negative vertex,
  // varying, uniform or facevarying, for a negative quantity, and for a
  // result above INT_MAX, the largest count RtInt holds; a result of exactly
  // INT_MAX is returned.
  RtInt allocSize(GMANTokenId id, RtInt vertex, RtInt varying, RtInt uniform, RtInt facevarying = 1);
  RtInt getTypeSize(GMANTokenEntry::TokenType);
  RtInt getQuantity(GMANTokenId id);
};
