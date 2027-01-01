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
 * GMANRIBParse::findRequest matches a RIB request name without regard to ASCII
 * case. Every name of GMANRIBParse::requests() is found in its own spelling, in
 * upper case, in lower case and in both alternating cases, a name one letter
 * longer or one letter shorter finds nothing, and no two rows share a name when
 * case is ignored. GMANRIBTokenize::getNext returns a request as a WORD in the
 * author's spelling.
 */

#include <algorithm>
#include <cctype>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "check.h"
#include "gmanasciicase.h"
#include "gmanribparse.h"
#include "gmanribtokenize.h"

namespace {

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

void checkRow(GMANRIBParse::Request const& row) {
  const auto name = std::string(row.name);
  const auto spellings = std::vector<std::string>{name, folded(name, [](int c) { return std::toupper(c); }),
                                                  folded(name, [](int c) { return std::tolower(c); }),
                                                  withCase(name, true), withCase(name, false)};
  for (auto const& spelling : spellings) {
    check(GMANRIBParse::findRequest(spelling) == &row, spelling + ": the row of " + name);
  }

  const auto longer = name + "s";
  check(GMANRIBParse::findRequest(longer) == nullptr, longer + ": no request");
  const auto shorter = name.substr(0, name.size() - 1);
  check(GMANRIBParse::findRequest(shorter) == nullptr, shorter + ": no request");

  const auto sameName = std::ranges::count_if(
      GMANRIBParse::requests(), [&row](auto const& other) { return gman::equalsIgnoreCase(other.name, row.name); });
  check(sameName == 1, name + ": one row has this name");
}

void checkTokenizerKeepsTheSpelling() {
  auto stream = std::istringstream("wOrLdBeGiN");
  auto tokenizer = GMANRIBTokenize();
  const auto token = tokenizer.getNext(*stream.rdbuf());
  check(token.getType() == GMANToken::WORD, "a request is tokenized as a WORD");
  check(token.getString() == "wOrLdBeGiN", "the WORD holds the author's spelling");
}

} // namespace

int main() {
  for (auto const& row : GMANRIBParse::requests()) {
    checkRow(row);
  }
  checkTokenizerKeepsTheSpelling();

  return checkSummary("RIB request names match without regard to ASCII case");
}
