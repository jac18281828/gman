/* SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Copyright (c) 2027 John Cairns <john@2ad.com>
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
 * gman::rib::Reader gives the same tokens and values of a RIB text however the
 * text is cut into blocks. An array is read to its ']' and reports the first
 * wrong element, unless the text ends inside it, when it reports the line of
 * its first token. Each reader of a value takes what it returns and no more.
 */

#include <algorithm>
#include <cstddef>
#include <format>
#include <memory>
#include <optional>
#include <streambuf>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "check.h"
#include "gmanerror.h"
#include "gmanribread.h"
#include "gmanribtokenize.h"
#include "ri.h"

namespace {

using gman::rib::Reader;
using gman::rib::Values;
using Integers = std::vector<int>;
using Reals = std::vector<RtFloat>;
using Strings = std::vector<std::string>;

constexpr auto kWholeText = std::size_t{4096};
constexpr auto kUnterminated = "GMANRIBParse: unterminated array (missing ']')";
constexpr auto kShortMatrix = "GMANRIBParse: Transform matrix must have 16 elements";

// Serves a text in blocks of size bytes from one buffer, which each refill
// overwrites.
class Blocks : public std::streambuf {
public:
  Blocks(std::string characters, std::size_t size) : text(std::move(characters)), block(size) {}

protected:
  int_type underflow() override {
    std::ranges::fill(block, '?');
    const auto count = std::min(block.size(), text.size() - served);
    if (count == 0) {
      return traits_type::eof();
    }
    std::copy_n(text.data() + served, count, block.data());
    served += count;
    setg(block.data(), block.data(), block.data() + count);
    return traits_type::to_int_type(block.front());
  }

private:
  std::string text;
  std::vector<char> block;
  std::size_t served{0};
};

Reader readerOf(std::string const& text, std::size_t size = kWholeText) {
  return Reader(std::make_unique<Blocks>(text, size));
}

struct Seen {
  GMANToken::TokenType type;
  std::variant<std::monostate, std::string, int, RtFloat> value;
  int line;

  bool operator==(Seen const&) const = default;
};

Seen seen(GMANToken const& token) {
  auto result = Seen{token.getType(), std::monostate(), token.getLine()};
  if (result.type == GMANToken::WORD || result.type == GMANToken::STRING) {
    result.value = token.getString();
  } else if (result.type == GMANToken::LONGINT) {
    result.value = token.getInt();
  } else if (result.type == GMANToken::REAL) {
    result.value = token.getReal();
  }
  return result;
}

struct Refusal {
  int code;
  std::string message;
  int line;

  bool operator==(Refusal const&) const = default;
};

template <typename Read> std::optional<Refusal> refusalOf(Read read) {
  try {
    read();
  } catch (GMANError const& error) {
    return Refusal{error.getCode(), error.getMessage(), error.getLocation().line};
  }
  return std::nullopt;
}

bool wordFollows(Reader& in) { return seen(in.next()) == Seen{GMANToken::WORD, "after", 1}; }

// The tokens of a text, at most one more than limit of them, so a reader that
// never ends still returns.
std::vector<Seen> tokensOf(std::string const& text, std::size_t size, std::size_t limit) {
  auto tokens = std::vector<Seen>();
  auto in = readerOf(text, size);
  const auto refused = refusalOf([&] {
    while (tokens.size() <= limit) {
      tokens.push_back(seen(in.next()));
      if (tokens.back().type == GMANToken::END_OF_FILE) {
        break;
      }
    }
  });
  if (refused) {
    tokens.push_back({GMANToken::UNKNOWN, refused->message, refused->line});
  }
  return tokens;
}

void checkEveryCut() {
  const auto ordinary = std::string{'\xff', '\0'};
  const auto text = "Polygon 12 -7\n"
                    "-2.5 +1.5e2 [3]# " +
                    ordinary +
                    " Sphere\n"
                    "\n"
                    "  \n"
                    "\"two" +
                    ordinary +
                    "\n"
                    "lines\"\n"
                    "\"q\\\"u\\no\\101t\\\n"
                    "e\" End";
  const auto expected = std::vector<Seen>{
      {GMANToken::WORD, "Polygon", 1},
      {GMANToken::LONGINT, 12, 1},
      {GMANToken::LONGINT, -7, 1},
      {GMANToken::REAL, RtFloat{-2.5F}, 2},
      {GMANToken::REAL, RtFloat{150}, 2},
      {GMANToken::LEFT_BRACKET, std::monostate(), 2},
      {GMANToken::LONGINT, 3, 2},
      {GMANToken::RIGHT_BRACKET, std::monostate(), 2},
      {GMANToken::STRING, "two" + ordinary + "\nlines", 5},
      {GMANToken::STRING, "q\"u\noAte", 7},
      {GMANToken::WORD, "End", 8},
      {GMANToken::END_OF_FILE, std::monostate(), 8},
  };
  for (auto size = std::size_t{1}; size <= text.size(); ++size) {
    check(tokensOf(text, size, expected.size()) == expected,
          std::format("every cut: blocks of {} bytes give the tokens written out", size));
  }
}

void checkBytesThatAreNotText() {
  const auto unknown = Refusal{RIE_BADFILE, "Unknown character in ribfile", 2};
  for (auto const byte : {'\xff', '\0'}) {
    const auto text = std::string("Sides\n") + byte + " 1";
    for (auto const size : {std::size_t{1}, std::size_t{6}, kWholeText}) {
      const auto what = std::format("byte {} in blocks of {}", static_cast<unsigned char>(byte), size);
      auto in = readerOf(text, size);
      check(seen(in.next()) == Seen{GMANToken::WORD, "Sides", 1}, what + ": the word before it");
      check(refusalOf([&] { in.next(); }) == unknown, what + ": an unknown character, not the end");
    }
  }
}

template <typename T, typename Read>
void checkArray(std::string const& text, Read read, T const& expected, std::string const& what) {
  auto in = readerOf(text);
  check((in.*read)() == expected, what + ": its elements");
  check(wordFollows(in), what + ": the word after it");
}

void checkTypedArrays() {
  checkArray("[1 -2 +3] after", &Reader::integers, Integers{1, -2, 3}, "integers");
  checkArray("[1 2.5 -3] after", &Reader::reals, Reals{1, 2.5F, -3}, "reals from integers and reals");
  checkArray("[\"a\" \"b c\"] after", &Reader::strings, Strings{"a", "b c"}, "strings");
  checkArray("[] after", &Reader::integers, Integers{}, "no integers");
  checkArray("[] after", &Reader::reals, Reals{}, "no reals");
  checkArray("[] after", &Reader::strings, Strings{}, "no strings");
  checkArray("x 1 2] after", &Reader::integers, Integers{1, 2}, "a first token that is no bracket");

  for (auto const* const text : {"[Foo \"a\" [ 1 2.5 ] after", "[] after"}) {
    auto in = readerOf(text);
    in.skipArray();
    check(wordFollows(in), std::format("skipArray {}: the word after it", text));
  }
}

template <typename Read>
void checkRefuses(std::string const& text, Read read, Refusal const& expected, std::string const& what) {
  auto in = readerOf(text);
  check(refusalOf([&] { (in.*read)(); }) == expected, what);
}

void checkArrayErrors() {
  checkRefuses("[1\n2.5\n\"a\"]", &Reader::integers, {RIE_SYNTAX, "Non-integer in array.", 2},
               "integers: the first of two wrong elements");
  checkRefuses("[1\n\"a\"\nFoo]", &Reader::reals, {RIE_SYNTAX, "Non-number in array.", 2},
               "reals: the first of two wrong elements");
  checkRefuses("[\"a\"\n1\n2.5]", &Reader::strings, {RIE_SYNTAX, "Non-string in array.", 2},
               "strings: the first of two wrong elements");

  const auto open = Refusal{RIE_SYNTAX, kUnterminated, 2};
  checkRefuses("\n[1\nFoo\n2\n3", &Reader::integers, open, "integers: a wrong element and no ']'");
  checkRefuses("\n[1\nFoo\n2\n3", &Reader::reals, open, "reals: a wrong element and no ']'");
  checkRefuses("\n[\"a\"\n1\n\"b\"\n", &Reader::strings, open, "strings: a wrong element and no ']'");
  checkRefuses("\n[1\n2", &Reader::skipArray, open, "skipArray: no ']'");
}

void checkValues() {
  auto in = readerOf("3 after");
  check(in.real() == 3, "real takes an integer");
  check(wordFollows(in), "real: the word after it");

  checkRefuses("\nFoo", &Reader::real, {RIE_BADFILE, "Expecting float token", 2}, "real refuses a word");
  checkRefuses("1.5", &Reader::integer, {RIE_BADFILE, "Expecting int token", 1}, "integer refuses a real");
  checkRefuses("1", &Reader::string, {RIE_BADFILE, "Expecting string token", 1}, "string refuses a number");
}

void checkParameterValues() {
  struct Case {
    std::string text;
    bool integer;
    Values expected;
  };
  const auto cases = std::vector<Case>{
      {"[\"a\" \"b\"]", false, Strings{"a", "b"}},
      {"[\"a\" \"b\"]", true, Strings{"a", "b"}},
      {"[1 2]", true, Integers{1, 2}},
      {"[1 2]", false, Reals{1, 2}},
      {"[1 2.5]", false, Reals{1, 2.5F}},
      {"[]", true, Integers{}},
      {"[]", false, Reals{}},
      {"5", true, Integers{5}},
      {"5", false, Reals{5}},
      {"1.5", false, Reals{1.5F}},
      {"\"a\"", false, Strings{"a"}},
      {"\"a\"", true, Strings{"a"}},
  };
  for (auto const& row : cases) {
    const auto what = std::format("parameterValue({}) of {}", row.integer, row.text);
    auto in = readerOf(row.text + " after");
    check(in.parameterValue(row.integer) == row.expected, what);
    check(wordFollows(in), what + ": the word after it");
  }

  struct Wrong {
    std::string text;
    bool integer;
    Refusal expected;
  };
  const auto notInteger = Refusal{RIE_SYNTAX, "Non-integer in array.", 2};
  const auto notString = Refusal{RIE_BADFILE, "Expecting string token", 1};
  const auto wrongs = std::vector<Wrong>{
      {"[1\n2.5]", true, notInteger},
      {"\n1.5", true, notInteger},
      {"[1\n\"a\"]", false, {RIE_SYNTAX, "Non-number in array.", 2}},
      {"[\"a\"\n1]", true, {RIE_SYNTAX, "Non-string in array.", 2}},
      {"Foo", false, notString},
      {"]", true, notString},
  };
  for (auto const& row : wrongs) {
    auto in = readerOf(row.text);
    check(refusalOf([&] { in.parameterValue(row.integer); }) == row.expected,
          std::format("parameterValue({}) refuses {}", row.integer, row.text));
  }
}

void checkMatrix() {
  auto in = readerOf("[0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15] after");
  const auto matrix = in.matrix("Transform");
  auto inRowOrder = true;
  for (auto i = 0; i < 4; ++i) {
    for (auto j = 0; j < 4; ++j) {
      inRowOrder = inRowOrder && matrix.rows[i][j] == static_cast<RtFloat>(4 * i + j);
    }
  }
  check(inRowOrder, "matrix: the elements in row order");
  check(wordFollows(in), "matrix: the word after it");

  const auto wrongLength = Refusal{RIE_CONSISTENCY, kShortMatrix, 0};
  for (auto const* const text :
       {"[0 1 2 3 4 5 6 7 8 9 10 11 12 13 14]", "[0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16]"}) {
    auto wrong = readerOf(text);
    check(refusalOf([&] { wrong.matrix("Transform"); }) == wrongLength, std::format("matrix refuses {}", text));
  }
}

void checkColor() {
  const auto expected = Reals{0.25F, 0.5F, 1};
  for (auto const* const text : {"[0.25 0.5 1] after", "0.25 0.5 1 after"}) {
    auto in = readerOf(text);
    check(in.color("Color", 3) == expected, std::format("color of {}", text));
    check(wordFollows(in), std::format("color of {}: the word after it", text));
  }

  auto less = readerOf("[1 1]");
  check(refusalOf([&] { less.color("Color", 3); }) ==
            Refusal{RIE_CONSISTENCY, "Color: array length 2 does not match the color sample count 3.", 0},
        "color refuses two samples of three");
  auto more = readerOf("[1 1 1 1]");
  check(refusalOf([&] { more.color("Opacity", 3); }) ==
            Refusal{RIE_CONSISTENCY, "Opacity: array length 4 does not match the color sample count 3.", 0},
        "color refuses four samples of three");
}

void checkPeek() {
  auto in = readerOf("Sides 1");
  const auto peeked = seen(in.peek());
  check(peeked == Seen{GMANToken::WORD, "Sides", 1}, "peek: the first token");
  check(seen(in.peek()) == peeked, "peek leaves the token");
  check(seen(in.next()) == peeked, "next takes the token peek showed");
  check(seen(in.next()) == Seen{GMANToken::LONGINT, 1, 1}, "next then takes the one after it");
}

} // namespace

int main() {
  checkEveryCut();
  checkBytesThatAreNotText();
  checkTypedArrays();
  checkArrayErrors();
  checkValues();
  checkParameterValues();
  checkMatrix();
  checkColor();
  checkPeek();

  return checkSummary("the RIB reader reads the same whatever its blocks");
}
