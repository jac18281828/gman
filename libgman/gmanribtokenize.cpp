/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
 *
 * Author: John Cairns <john@2ad.com>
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

#include <cctype>
#include <charconv>
#include <cstdlib>
#include <istream>
#include <limits>
#include <string>
#include <system_error>
#include <type_traits>

#include "gmanerror.h"
#include "gmanlog.h"
#include "gmanribtokenize.h"
#include "ri.h"

/*
 * RenderMan API gmanribtokenize
 *
 */

// default constructor
GMANRIBTokenize::GMANRIBTokenize() = default;

// default destructor
GMANRIBTokenize::~GMANRIBTokenize() = default;

const GMANToken GMANRIBTokenize::getNext(std::istream& ribFile) {
  consumeWhitespace(ribFile);

  const auto startLine = line;
  auto token = readToken(ribFile);
  token.setLine(startLine);
  return token;
}

bool GMANRIBTokenize::readChar(std::istream& ribFile, char& c) {
  if (!ribFile.get(c)) {
    return false;
  }
  if (c == '\n') {
    ++line;
  }
  return true;
}

void GMANRIBTokenize::unreadChar(std::istream& ribFile, char c) {
  ribFile.putback(c);
  if (c == '\n') {
    --line;
  }
}

const GMANToken GMANRIBTokenize::readToken(std::istream& ribFile) {
  char c;

  if (ribFile.eof()) {
    return GMANToken(GMANToken::END_OF_FILE);
  }

  c = ribFile.peek();

  if (c == '[') {
    ribFile.get(c);
    return GMANToken(GMANToken::LEFT_BRACKET);
  } else if (c == ']') {
    ribFile.get(c);
    return GMANToken(GMANToken::RIGHT_BRACKET);
  } else if (isNumToken(c)) {
    return parseNum(ribFile);
  } else if (isKeyToken(c)) {
    return parseKeyword(ribFile);
  } else if (isStrToken(c)) {
    return parseString(ribFile);
  } else {
    debug("Found character: '{}'", c);
    auto error = GMANError(RIE_BADFILE, RIE_WARNING, "Unknown character in ribfile");
    error.setLocation({std::string(), line});
    throw(error);
  }
  // windows requires a return here, even though the code is unreached
  return GMANToken(GMANToken::UNKNOWN);
}

const GMANToken GMANRIBTokenize::parseKeyword(std::istream& ribFile) {
  char c;

  buffer = "";
  // Loop on get()'s own success, not a prior eof() check: reading the
  // stream's last character does not set eofbit, only the *next* attempt
  // does, and that attempt leaves c untouched on failure. Checking eof()
  // before the read let a failed get() re-test the previous iteration's
  // already-consumed character, duplicating the final character of any
  // token that runs to end of input with no trailing delimiter.
  while (readChar(ribFile, c)) {
    if (!isKeyToken(c)) {
      unreadChar(ribFile, c);
      break;
    }
    buffer += c;
  }

  return GMANToken(GMANToken::WORD, buffer);
};

const GMANToken GMANRIBTokenize::parseString(std::istream& ribFile) {
  char c;

  buffer = "";
  ribFile.get(c); // strip opening quote

  // See parseKeyword: loop on get()'s success, not a prior eof() check, so
  // an unterminated string at end of input can't replay its last character.
  while (readChar(ribFile, c)) {
    if (c == '\"') {
      break;
    }
    if (c == '\\') {
      // A backslash with nothing after it is an unterminated escape, not a
      // literal character: stop exactly as an unterminated string does,
      // rather than read past the end looking for one.
      if (!decodeEscape(ribFile)) {
        break;
      }
      continue;
    }
    buffer += c;
  }

  return GMANToken(buffer);
};

bool GMANRIBTokenize::decodeEscape(std::istream& ribFile) {
  char c;

  if (!readChar(ribFile, c)) {
    return false;
  }

  switch (c) {
  case 'n':
    buffer += '\n';
    break;
  case 'r':
    buffer += '\r';
    break;
  case 't':
    buffer += '\t';
    break;
  case 'b':
    buffer += '\b';
    break;
  case 'f':
    buffer += '\f';
    break;
  case '\\':
    buffer += '\\';
    break;
  case '\"':
    buffer += '\"';
    break;
  case '\n':
    // Line continuation: the backslash and the newline both vanish.
    break;
  case '0':
  case '1':
  case '2':
  case '3':
  case '4':
  case '5':
  case '6':
  case '7': {
    // Up to three octal digits, stopping at the first non-octal character
    // or the third digit, whichever comes first. Running out of input
    // while reading a second or third digit stops the run the same way a
    // non-octal character would; the caller's own end-of-input handling
    // then closes the string.
    auto value = c - '0';
    for (auto digits = 1; digits < 3; ++digits) {
      char next;
      if (!readChar(ribFile, next)) {
        break;
      }
      if (next < '0' || next > '7') {
        unreadChar(ribFile, next);
        break;
      }
      value = value * 8 + (next - '0');
    }
    buffer += static_cast<char>(static_cast<unsigned char>(value));
    break;
  }
  default:
    // An unrecognized escape yields the escaped character itself, with no
    // diagnostic: exporters vary, and this tokenizer's job is to stay in
    // step with the quoting, not to validate content.
    buffer += c;
    break;
  }

  return true;
}

namespace {

RtFloat parseReal(char const* text, char** end) {
  if constexpr (std::is_same_v<RtFloat, float>) {
    return strtof(text, end);
  } else {
    return strtod(text, end);
  }
}

enum class IntegerLiteral { Absent, InRange, OutOfRange };

IntegerLiteral parseInteger(std::string const& text, int& value) {
  auto const* first = text.data();
  auto const* const last = first + text.size();
  if (first != last && *first == '+') {
    ++first;
    // from_chars parses the "-5" in "+-5", which is no integer.
    if (first != last && *first == '-') {
      return IntegerLiteral::Absent;
    }
  }
  const auto [end, status] = std::from_chars(first, last, value);
  if (end != last) {
    return IntegerLiteral::Absent;
  }
  if (status == std::errc::result_out_of_range) {
    return IntegerLiteral::OutOfRange;
  }
  return status == std::errc() ? IntegerLiteral::InRange : IntegerLiteral::Absent;
}

} // namespace

const GMANToken GMANRIBTokenize::parseNum(std::istream& ribFile) {
  char c;

  buffer = "";
  // See parseKeyword: loop on get()'s success, not a prior eof() check, so
  // a number that runs to end of input can't replay its last digit.
  while (readChar(ribFile, c)) {
    if (!isNumToken(c)) {
      unreadChar(ribFile, c);
      break;
    }
    buffer += c;
  }

  auto integerValue = int{0};
  const auto integer = parseInteger(buffer, integerValue);
  if (integer == IntegerLiteral::InRange) {
    return GMANToken(integerValue);
  }
  if (integer == IntegerLiteral::OutOfRange) {
    auto error = GMANError(RIE_RANGE, RIE_ERROR,
                           ("RIB integer literal \"" + buffer + "\" exceeds RtInt's range [" +
                            std::to_string(std::numeric_limits<int>::min()) + ", " +
                            std::to_string(std::numeric_limits<int>::max()) + "]")
                               .c_str());
    error.setLocation({std::string(), line});
    throw(error);
  }

  char* floatEndPtr;
  const auto floatValue = parseReal(buffer.c_str(), &floatEndPtr);
  if (floatEndPtr == buffer.c_str()) {
    auto error = GMANError(RIE_BADFILE, RIE_WARNING, "Unparseable number");
    error.setLocation({std::string(), line});
    throw(error);
  }
  return GMANToken(floatValue);
};

void GMANRIBTokenize::consumeWhitespace(std::istream& ribFile) {
  char c;

  while (readChar(ribFile, c)) {
    // A byte read off the stream may be negative on a signed-char
    // platform; std::isspace takes an unsigned char or EOF, nothing else.
    if (std::isspace(static_cast<unsigned char>(c))) {
      continue;
    } else if (c == '#') {
      while (readChar(ribFile, c) && c != '\n') {
      }
    } else {
      unreadChar(ribFile, c);
      break;
    }
  }
}
