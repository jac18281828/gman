/* SPDX-License-Identifier: LGPL-2.1-or-later */

/*--------------------------------------------------------------------
  Copyright (C) Lionel Joseph Lacour 2000, 2001
  2000/07/21  First release
  --------------------------------------------------------------------
  A class to parse RiDeclare and inline parameter list definitions.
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
#include <cstddef>
#include <limits>
#include <string>
#include <system_error>

#include "gmandictionary.h"
#include "gmanerror.h"
#include "gmaninlineparse.h"
#include "ri.h"

namespace gman {

RtVoid InlineParse::check_syntax() {
  // number_of_words =0 ---> ERROR
  // number_of_words =1 ---> not an inline def
  // number_of_words =2 ---> type id
  // number_of_words =3 ---> class type id
  // number_of_words =4 ---> ERROR
  // number_of_words =5 ---> type [ size ] id
  // number_of_words =6 ---> class type [ size ] id
  // number_of_words =7 ---> ERROR
  auto error = GMANError(RIE_SYNTAX, RIE_ERROR, "BAD_SYNTAX");

  switch (number_of_words) {
  case 0:
    error.setMessage("RTVOID_STRING");
    throw error;
  case 4:
  case 7:
    throw error;
  case 1:
    inline_def = false;
    break;
  case 2:
    lc(word[0]);
    if (is_type(word[0]) == false) {
      throw error;
    }
    inline_def = true;
    tc = GMANTokenEntry::UNIFORM;
    tt = get_type(word[0]);
    size = 1;
    identifier = word[1];
    break;
  case 3:
    lc(word[0]);
    lc(word[1]);
    if ((is_class(word[0]) == false) || (is_type(word[1]) == false)) {
      throw error;
    }
    inline_def = true;
    tc = get_class(word[0]);
    tt = get_type(word[1]);
    size = 1;
    identifier = word[2];
    break;
  case 5:
    lc(word[0]);
    if ((is_type(word[0]) == false) || (word[1] != "[") || (word[3] != "]")) {
      throw error;
    }
    inline_def = true;
    tc = GMANTokenEntry::UNIFORM;
    tt = get_type(word[0]);
    size = parseSize(word[2]);
    identifier = word[4];
    break;
  case 6:
    lc(word[0]);
    lc(word[1]);
    if ((is_class(word[0]) == false) || (is_type(word[1]) == false) || (word[2] != "[") || (word[4] != "]")) {
      throw error;
    }
    inline_def = true;
    tc = get_class(word[0]);
    tt = get_type(word[1]);
    size = parseSize(word[3]);
    identifier = word[5];
    break;
  }
}

RtVoid InlineParse::parse(std::string str) {
  auto error = GMANError(RIE_SYNTAX, RIE_ERROR, "BAD_SYNTAX");
  auto j = RtInt{0};
  auto sp = std::size_t{0};
  auto sz = std::size_t{1};
  auto start_found = false;

  for (auto i = std::size_t{0}; (i < str.length()) && (j < kWordCount); i++) {
    switch (str[i]) {
    case ' ':
    case '\t':
    case '\n':
      if (start_found == true) {
        word[j] = str.substr(sp, sz);
        j++;
        sz = 1;
      }
      start_found = false;
      break;
    case '#':
      error.setMessage("'#' character not allowed in strings");
      throw error;
    case '\"':
      error.setMessage("'\"' character not allowed in strings");
      throw error;
    case '[':
    case ']':
      if (start_found == true) {
        word[j] = str.substr(sp, sz);
        j++;
        start_found = false;
      }
      // The word closed above may have just taken the array's last slot;
      // the bracket itself still needs one of its own.
      if (j >= kWordCount) {
        throw error;
      }
      sp = i;
      sz = 1;
      word[j] = str.substr(sp, sz);
      j++;
      break;
    default:
      if (start_found == true) {
        sz += 1;
        break;
      }
      start_found = true;
      sp = i;
      sz = 1;
    }
  }
  // if there is no space at the end of the string,
  // the previous loop will not notice the end of the word,
  // and so will 'forget' to store it.
  if ((start_found == true) && (j < kWordCount)) {
    word[j] = str.substr(sp, sz);
    j++;
  }
  number_of_words = j;
  check_syntax();
}

bool InlineParse::is_class(std::string str) {
  if ((str == "constant") || (str == "uniform") || (str == "varying") || (str == "vertex") || (str == "facevarying"))
    return true;
  return false;
}

bool InlineParse::is_type(std::string str) {
  if ((str == "float") || (str == "point") || (str == "vector") || (str == "normal") || (str == "color") ||
      (str == "string") || (str == "matrix") || (str == "hpoint") || (str == "integer"))
    return true;
  return false;
}

GMANTokenEntry::TokenClass InlineParse::get_class(std::string str) {
  if (str == "constant")
    return GMANTokenEntry::CONSTANT;
  if (str == "uniform")
    return GMANTokenEntry::UNIFORM;
  if (str == "varying")
    return GMANTokenEntry::VARYING;
  if (str == "facevarying")
    return GMANTokenEntry::FACEVARYING;

  return GMANTokenEntry::VERTEX;
}

GMANTokenEntry::TokenType InlineParse::get_type(std::string str) {
  if (str == "float")
    return GMANTokenEntry::FLOAT;
  if (str == "point")
    return GMANTokenEntry::POINT;
  if (str == "vector")
    return GMANTokenEntry::VECTOR;
  if (str == "normal")
    return GMANTokenEntry::NORMAL;
  if (str == "color")
    return GMANTokenEntry::COLOR;
  if (str == "string")
    return GMANTokenEntry::STRING;
  if (str == "matrix")
    return GMANTokenEntry::MATRIX;
  if (str == "hpoint")
    return GMANTokenEntry::HPOINT;
  return GMANTokenEntry::INTEGER;
}

// A declared size is a plain run of digits that is positive and fits RtInt:
// RIE_SYNTAX for any other text, RIE_RANGE for a run beyond RtInt.
RtInt InlineParse::parseSize(std::string const& text) {
  auto syntaxError = GMANError(RIE_SYNTAX, RIE_ERROR, "BAD_SYNTAX");
  if (text.empty() || !std::isdigit(static_cast<unsigned char>(text.front()))) {
    throw syntaxError;
  }
  auto parsed = RtInt{0};
  auto const* const last = text.data() + text.size();
  const auto [end, status] = std::from_chars(text.data(), last, parsed);
  if (end != last) {
    throw syntaxError;
  }
  if (status == std::errc::result_out_of_range) {
    auto rangeError = GMANError(RIE_RANGE, RIE_ERROR,
                                ("InlineParse: declared array size " + text + " exceeds RtInt's limit of " +
                                 std::to_string(std::numeric_limits<RtInt>::max()))
                                    .c_str());
    throw rangeError;
  }
  if (parsed <= 0) {
    throw syntaxError;
  }
  return parsed;
}

RtVoid InlineParse::lc(std::string& str) {
  for (auto i = std::size_t{0}; i < str.length(); i++) {
    str[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(str[i])));
  }
}

} // namespace gman
