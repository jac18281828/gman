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
 * GMANRIBTokenize::getNext returns an integer token for a numeric literal
 * that is wholly an integer within RtInt's range. A literal with text after
 * its integer part gives a real token. A wholly integer literal beyond the
 * range raises RIE_RANGE. This test pins each kind of literal with its token
 * type, value and error code.
 *
 * RtInt has 32 bits on every platform and long does not, so the
 * out-of-range rows hold where long has 32 bits and where it has 64.
 */

#include <cstdint>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include "check.h"
#include "gmanerror.h"
#include "gmanribtokenize.h"
#include "ri.h"

namespace {

struct Outcome {
  bool threw = false;
  RtInt code = 0;
  RtInt severity = 0;
  std::string message;
  GMANToken::TokenType type = GMANToken::UNKNOWN;
  RtInt integer = 0;
  RtFloat real = 0;
};

Outcome tokenize(std::string const& literal) {
  auto stream = std::istringstream(literal);
  auto tokenizer = GMANRIBTokenize();
  auto outcome = Outcome();
  try {
    const auto token = tokenizer.getNext(stream);
    outcome.type = token.getType();
    if (outcome.type == GMANToken::LONGINT) {
      outcome.integer = token.getInt();
    }
    if (outcome.type == GMANToken::REAL) {
      outcome.real = token.getReal();
    }
  } catch (GMANError const& error) {
    outcome.threw = true;
    outcome.code = error.getCode();
    outcome.severity = error.getSeverity();
    outcome.message = error.getMessage();
  }
  return outcome;
}

struct IntegerRow {
  std::string literal;
  RtInt value;
};

struct RealRow {
  std::string literal;
  RtFloat value;
};

constexpr auto kMaxInt = std::numeric_limits<RtInt>::max();
constexpr auto kMinInt = std::numeric_limits<RtInt>::min();

std::string beyondMax() { return std::to_string(std::int64_t{kMaxInt} + 1); }

std::string beyondMin() { return std::to_string(std::int64_t{kMinInt} - 1); }

void checkIntegers() {
  const auto rows = std::vector<IntegerRow>{
      {"42", 42},
      {"-42", -42},
      {"+42", 42},
      {"007", 7},
      {std::to_string(kMaxInt), kMaxInt},
      {std::to_string(kMinInt), kMinInt},
  };
  for (auto const& row : rows) {
    const auto outcome = tokenize(row.literal);
    check(!outcome.threw, row.literal + ": no error");
    check(outcome.type == GMANToken::LONGINT, row.literal + ": an integer token");
    check(outcome.integer == row.value, row.literal + ": the integer's value");
  }
}

void checkOutOfRange() {
  const auto literals = std::vector<std::string>{beyondMax(), beyondMin(), "99999999999999999999", "+" + beyondMax(),
                                                 "-99999999999999999999"};
  for (auto const& literal : literals) {
    const auto outcome = tokenize(literal);
    check(outcome.threw, literal + ": an error");
    check(outcome.code == RIE_RANGE, literal + ": RIE_RANGE");
    check(outcome.severity == RIE_ERROR, literal + ": at RIE_ERROR");
    check(outcome.message.find("exceeds RtInt's range [" + std::to_string(kMinInt) + ", " + std::to_string(kMaxInt) +
                               "]") != std::string::npos,
          literal + ": the message gives RtInt's bounds");
  }
}

void checkReals() {
  const auto rows = std::vector<RealRow>{
      {"1.5", 1.5}, {"1e3", 1000.0}, {"4.", 4.0}, {".5", 0.5}, {"99999999999.5", 99999999999.5},
  };
  for (auto const& row : rows) {
    const auto outcome = tokenize(row.literal);
    check(!outcome.threw, row.literal + ": no error");
    check(outcome.type == GMANToken::REAL, row.literal + ": a real token");
    check(outcome.real == row.value, row.literal + ": the real's value");
  }
}

void checkNoNumber() {
  const auto literals = std::vector<std::string>{"+", "-", "+-5", "e"};
  for (auto const& literal : literals) {
    const auto outcome = tokenize(literal);
    check(outcome.threw, literal + ": an error");
    check(outcome.code == RIE_BADFILE, literal + ": RIE_BADFILE");
    check(outcome.message.find("Unparseable number") != std::string::npos, literal + ": Unparseable number");
  }
}

} // namespace

int main() {
  checkIntegers();
  checkOutOfRange();
  checkReals();
  checkNoNumber();

  return checkSummary("the RIB tokenizer parses integers straight into RtInt");
}
