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
 * GMANParameterList's own contract: a default or moved-from list answers
 * every lookup with NULL, a present zero-length entry still answers
 * non-NULL, a copy shares its source's storage and outlives it, a negative
 * vertex count throws RIE_RANGE and a supplied length below the declared one
 * throws RIE_CONSISTENCY. floatData answers only for reals.
 */

#include <optional>
#include <string>

#include "check.h"
#include "gmandictionary.h"
#include "gmanerror.h"
#include "gmanparameterlist.h"
#include "gmanreal.h"

namespace {

void checkDefaultAndMoved() {
  auto dictionary = GMANDictionary();
  const auto kaId = dictionary.getTokenId(std::string(RI_KA));

  const auto empty = GMANParameterList();
  check(empty.getPointer(kaId) == nullptr, "a default list answers every lookup with NULL");

  auto ka = RtFloat{1};
  RtToken tokens[1] = {RI_KA};
  RtPointer parms[1] = {&ka};

  auto movedFromByCtor = GMANParameterList(dictionary, 1, tokens, parms);
  auto movedInto = GMANParameterList(std::move(movedFromByCtor));
  check(movedFromByCtor.getPointer(kaId) == nullptr, "a list moved-from by construction answers NULL");
  check(movedInto.getPointer(kaId) != nullptr, "the list moved into holds the data");

  auto movedFromByAssign = GMANParameterList(dictionary, 1, tokens, parms);
  auto assignTarget = GMANParameterList();
  assignTarget = std::move(movedFromByAssign);
  check(movedFromByAssign.getPointer(kaId) == nullptr, "a list moved-from by assignment answers NULL");
  check(assignTarget.getPointer(kaId) != nullptr, "the list assigned into holds the data");
}

void checkZeroLengthEntry() {
  auto dictionary = GMANDictionary();
  const auto widthId = dictionary.getTokenId(std::string(RI_WIDTH));

  RtToken tokens[1] = {RI_WIDTH};
  RtPointer parms[1] = {nullptr};
  auto pl = GMANParameterList(dictionary, 1, tokens, parms, /*vertex=*/1, /*varying=*/0);

  check(pl.getPointer(widthId) != nullptr, "a present zero-length entry still answers non-NULL");
}

void checkCopyOutlivesSource() {
  auto dictionary = GMANDictionary();
  const auto kaId = dictionary.getTokenId(std::string(RI_KA));

  auto ka = RtFloat{2.5};
  RtToken tokens[1] = {RI_KA};
  RtPointer parms[1] = {&ka};

  auto source = std::make_optional<GMANParameterList>(dictionary, 1, tokens, parms);
  auto copy = *source;
  const auto sourcePointer = source->getPointer(kaId);
  const auto copyPointer = copy.getPointer(kaId);
  check(copyPointer == sourcePointer, "a copy starts out sharing its source's pointer");

  source.reset(); // the source is gone; the copy must still own the data

  check(copy.getPointer(kaId) == copyPointer, "a copy's pointer survives its source's destruction");
}

// RI_P is a VERTEX POINT: allocSize multiplies its type size by vertex, so
// vertex=-1 yields a negative element count, which allocSize rejects with
// RIE_RANGE after the first entry's array is allocated.
void checkNegativeVertexCountThrowsRange() {
  auto dictionary = GMANDictionary();

  auto ka = RtFloat{1};
  RtFloat point[3] = {0.0f, 0.0f, 0.0f};
  RtToken tokens[2] = {RI_KA, RI_P};
  RtPointer parms[2] = {&ka, point};

  auto threw = false;
  try {
    auto pl = GMANParameterList(dictionary, 2, tokens, parms, /*vertex=*/-1);
  } catch (GMANError const& error) {
    threw = error.getCode() == RIE_RANGE;
  }

  check(threw, "a negative vertex count is rejected with RIE_RANGE");
}

// A supplied length below the declared one stops the construction with
// RIE_CONSISTENCY at the short entry, after the entry before it was built.
void checkShortfallThrowsConsistency() {
  auto dictionary = GMANDictionary();

  auto ka = RtFloat{1};
  RtFloat points[6] = {0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f};
  RtToken tokens[2] = {RI_KA, RI_P};
  RtPointer parms[2] = {&ka, points};
  const int supplied[2] = {1, 3};

  auto threw = false;
  try {
    auto pl = GMANParameterList(dictionary, 2, tokens, parms, /*vertex=*/2, 1, 1, 1, supplied);
  } catch (GMANError const& error) {
    threw = error.getCode() == RIE_CONSISTENCY;
  }

  check(threw, "a short P after an allocated Ka is rejected with RIE_CONSISTENCY");
}

GMANParameterList singleNormal(GMANDictionary& dictionary, RtToken token) {
  RtFloat normal[3] = {0.0f, 0.0f, 1.0f};
  RtToken tokens[1] = {token};
  RtPointer parms[1] = {normal};
  return GMANParameterList(dictionary, 1, tokens, parms);
}

void checkStorageClassRecord() {
  auto dictionary = GMANDictionary();
  const auto uniform = singleNormal(dictionary, "uniform normal N");
  const auto facevarying = singleNormal(dictionary, "facevarying normal N");
  const auto vertex = singleNormal(dictionary, "vertex normal N");
  const auto predeclared = singleNormal(dictionary, RI_N);

  check(uniform.storageClass("N") == GMANTokenEntry::UNIFORM, "an inline uniform normal N records UNIFORM");
  check(facevarying.storageClass("N") == GMANTokenEntry::FACEVARYING,
        "an inline facevarying normal N records FACEVARYING");
  check(vertex.storageClass("N") == GMANTokenEntry::VERTEX, "an inline vertex normal N records VERTEX");
  check(predeclared.storageClass("N") == GMANTokenEntry::VARYING, "the predeclared N records VARYING");
  check(!uniform.storageClass("Cs").has_value(), "a name the list lacks answers empty");
  check(!GMANParameterList().storageClass("N").has_value(), "a default list answers empty");

  const auto copy = uniform;
  check(copy.storageClass("N") == GMANTokenEntry::UNIFORM, "a copy of the uniform list records UNIFORM");
}

// floatData answers only for a parameter gman stores as reals.
void checkFloatData() {
  auto dictionary = GMANDictionary();
  const auto kaId = dictionary.getTokenId(std::string(RI_KA));
  const auto kdId = dictionary.getTokenId(std::string(RI_KD));

  auto ka = RtFloat{0.25};
  auto count = 7;
  RtToken tokens[2] = {RI_KA, const_cast<RtToken>("integer count")};
  RtPointer parms[2] = {&ka, &count};
  const auto list = GMANParameterList(dictionary, 2, tokens, parms);
  const auto countId = dictionary.getTokenId(std::string("integer count"));

  auto const* const values = list.floatData(kaId);
  check(values != nullptr && values[0] == gman::Real{0.25}, "floatData returns a float parameter's values");
  check(list.floatData(countId) == nullptr, "floatData answers NULL for an integer parameter");
  check(list.floatData(kdId) == nullptr, "floatData answers NULL for an absent parameter");
  check(GMANParameterList().floatData(kaId) == nullptr, "floatData answers NULL on a default list");
}

} // namespace

int main() {
  checkDefaultAndMoved();
  checkZeroLengthEntry();
  checkCopyOutlivesSource();
  checkNegativeVertexCountThrowsRange();
  checkShortfallThrowsConsistency();
  checkStorageClassRecord();
  checkFloatData();

  return checkSummary("GMANParameterList's contract holds");
}
