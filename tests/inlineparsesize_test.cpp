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
 * gman::InlineParse::parse parses the size of a declared array, as in
 * Declare "x" "constant float[N]". A size is a plain run of digits, positive
 * and within RtInt: any other text is RIE_SYNTAX, and a run of digits beyond
 * RtInt is RIE_RANGE. This test pins each kind of size with its error code
 * and, for RIE_RANGE, its message, in the five-word and the six-word form.
 *
 * long has 32 bits on some platforms and 64 on others, so the range rows
 * hold on both.
 */

#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmandictionary.h"
#include "gmanerror.h"
#include "gmaninlineparse.h"
#include "ri.h"

namespace {

struct Outcome {
  bool threw = false;
  RtInt code = 0;
  RtInt severity = 0;
  std::string message;
  RtInt quantity = 0;
};

Outcome parseDeclaration(std::string const& declaration) {
  auto outcome = Outcome();
  try {
    auto parser = gman::InlineParse();
    parser.parse(declaration);
    outcome.quantity = parser.getQuantity();
  } catch (GMANError const& error) {
    outcome.threw = true;
    outcome.code = error.getCode();
    outcome.severity = error.getSeverity();
    outcome.message = error.getMessage();
  }
  return outcome;
}

const auto kForms = std::vector<std::string>{"float [", "constant float ["};

constexpr auto kMaxInt = std::numeric_limits<RtInt>::max();

std::string beyondMax() { return std::to_string(std::int64_t{kMaxInt} + 1); }

std::string declarationWithSize(std::string const& form, std::string const& size) { return form + size + "] x"; }

void checkSizesThatFit() {
  const auto sizes = std::vector<std::pair<std::string, RtInt>>{{"3", 3}, {std::to_string(kMaxInt), kMaxInt}};
  for (auto const& form : kForms) {
    for (auto const& [size, quantity] : sizes) {
      const auto declaration = declarationWithSize(form, size);
      const auto outcome = parseDeclaration(declaration);
      check(!outcome.threw, declaration + ": no error");
      check(outcome.quantity == quantity, declaration + ": the declared size");
    }
  }
}

void checkSyntaxErrors() {
  const auto sizes = std::vector<std::string>{"0", "-3", "-99999999999999999999", "4abc", "3.5", "+3"};
  for (auto const& form : kForms) {
    for (auto const& size : sizes) {
      const auto declaration = declarationWithSize(form, size);
      const auto outcome = parseDeclaration(declaration);
      check(outcome.threw, declaration + ": an error");
      check(outcome.code == RIE_SYNTAX, declaration + ": RIE_SYNTAX");
      check(outcome.message == "BAD_SYNTAX", declaration + ": BAD_SYNTAX");
    }
  }
}

void checkRangeErrors() {
  const auto sizes = std::vector<std::string>{beyondMax(), "99999999999999999999"};
  for (auto const& form : kForms) {
    for (auto const& size : sizes) {
      const auto declaration = declarationWithSize(form, size);
      const auto outcome = parseDeclaration(declaration);
      check(outcome.threw, declaration + ": an error");
      check(outcome.code == RIE_RANGE, declaration + ": RIE_RANGE");
      check(outcome.severity == RIE_ERROR, declaration + ": at RIE_ERROR");
      check(outcome.message ==
                "InlineParse: declared array size " + size + " exceeds RtInt's limit of " + std::to_string(kMaxInt),
            declaration + ": the message names the size and RtInt's limit");
    }
  }
}

void checkSyntaxPrecedesRange() {
  const auto size = beyondMax();
  const auto declarations = std::vector<std::string>{
      "floaty [ " + size + " ] x",
      "float [ " + size + " ) x",
      "wrong float [ " + size + " ] x",
      "constant float [ " + size + " ) x",
  };
  for (auto const& declaration : declarations) {
    const auto outcome = parseDeclaration(declaration);
    check(outcome.threw, declaration + ": an error");
    check(outcome.code == RIE_SYNTAX, declaration + ": RIE_SYNTAX, not RIE_RANGE");
  }
}

} // namespace

int main() {
  checkSizesThatFit();
  checkSyntaxErrors();
  checkRangeErrors();
  checkSyntaxPrecedesRange();

  return checkSummary("a declared array size is a plain run of positive digits within RtInt");
}
