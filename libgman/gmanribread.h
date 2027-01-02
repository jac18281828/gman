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

#pragma once

#include <memory>
#include <streambuf>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "gmanerror.h"
#include "gmanribtokenize.h"
#include "ri.h"

namespace gman::rib {

// One parameter's value or array; a value is an array of one.
using Values = std::variant<std::vector<int>, std::vector<RtFloat>, std::vector<std::string>>;

// A transform or a basis, as RiTransform and RiBasis take it.
struct Matrix {
  RtMatrix rows;
};

// An error at a line of the file being read; the parser adds the file.
GMANError errorAtLine(int line, int code, int severity, char const* message);

/*
 * Reads the tokens of one RIB file, and the values its requests ask for. Every
 * read that names a type takes the tokens it returns and throws GMANError for
 * any other. An array is read to its ']' before a wrong element is reported,
 * at the line of the first; an array that the file ends inside is reported at
 * the line of its first token. That first token is taken whatever it is.
 */
class Reader {
public:
  explicit Reader(std::unique_ptr<std::streambuf> characters);

  // The next token, left in place.
  GMANToken const& peek();
  // The next token, taken. It lasts until the reader reads another.
  GMANToken const& next();

  // An integer is also a real.
  RtFloat real();
  int integer();
  std::string string();

  std::vector<int> integers();
  std::vector<RtFloat> reals();
  std::vector<std::string> strings();
  // An array of any tokens.
  void skipArray();

  // A value or an array: strings when the first is a string, else integers
  // when integer is true, else reals.
  Values parameterValue(bool integer);

  // 16 reals in brackets, in row order. owner names the matrix in the error.
  Matrix matrix(std::string_view owner);

  // count reals, with or without brackets. request names the caller in the
  // error.
  std::vector<RtFloat> color(std::string_view request, int count);

private:
  std::unique_ptr<std::streambuf> source;
  GMANRIBTokenize tokenizer;
  GMANToken token;
  // token is read and not yet taken
  bool ahead{false};
};

} // namespace gman::rib
