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
 * GMANRIBTokenize::getNext matches a RIB request name without regard to
 * ASCII case. A request spelled in upper, lower or mixed case gives one
 * token type, and a name one letter longer or one letter shorter than a
 * request is no request. No row starts with 'e': a lowercase request that
 * starts with 'e' is tokenized as a number.
 */

#include <cctype>
#include <sstream>
#include <string>
#include <vector>

#include "check.h"
#include "gmanribtokenize.h"

namespace {

struct RequestRow {
  std::string name;
  GMANToken::TokenType type;
};

GMANToken::TokenType tokenTypeOf(std::string const& text) {
  auto stream = std::istringstream(text);
  auto tokenizer = GMANRIBTokenize();
  return tokenizer.getNext(stream).getType();
}

std::string withCase(std::string const& text, bool upperFirst) {
  auto spelled = text;
  auto upper = upperFirst;
  for (auto& letter : spelled) {
    const auto asUnsigned = static_cast<unsigned char>(letter);
    letter = static_cast<char>(upper ? std::toupper(asUnsigned) : std::tolower(asUnsigned));
    upper = !upper;
  }
  return spelled;
}

std::string folded(std::string const& text, int (*fold)(int)) {
  auto spelled = text;
  for (auto& letter : spelled) {
    letter = static_cast<char>(fold(static_cast<unsigned char>(letter)));
  }
  return spelled;
}

} // namespace

int main() {
  const auto rows = std::vector<RequestRow>{
      {"sphere", GMANToken::RI_SPHERE},
      {"worldBegin", GMANToken::RI_WORLD_BEGIN},
      {"attributeBegin", GMANToken::RI_ATTRIBUTE_BEGIN},
      {"pointsGeneralPolygons", GMANToken::RI_POINTS_GENERAL_POLYGONS},
  };
  for (auto const& row : rows) {
    const auto spellings = std::vector<std::string>{row.name, folded(row.name, [](int c) { return std::toupper(c); }),
                                                    folded(row.name, [](int c) { return std::tolower(c); }),
                                                    withCase(row.name, true), withCase(row.name, false)};
    for (auto const& spelling : spellings) {
      check(tokenTypeOf(spelling) == row.type, spelling + ": the token type of " + row.name);
    }

    const auto longer = row.name + "s";
    check(tokenTypeOf(longer) == GMANToken::RI_UNKNOWN_REQUEST, longer + ": no request");
    const auto longerUpper = folded(longer, [](int c) { return std::toupper(c); });
    check(tokenTypeOf(longerUpper) == GMANToken::RI_UNKNOWN_REQUEST, longerUpper + ": no request");

    const auto shorter = row.name.substr(0, row.name.size() - 1);
    check(tokenTypeOf(shorter) == GMANToken::RI_UNKNOWN_REQUEST, shorter + ": no request");
    const auto shorterUpper = folded(shorter, [](int c) { return std::toupper(c); });
    check(tokenTypeOf(shorterUpper) == GMANToken::RI_UNKNOWN_REQUEST, shorterUpper + ": no request");
  }

  return checkSummary("RIB request names match without regard to ASCII case");
}
