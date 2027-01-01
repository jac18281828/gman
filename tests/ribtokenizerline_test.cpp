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
 * GMANRIBTokenize::getNext stamps each token with the 1-based line of its
 * first character. Every newline the stream yields counts once: the one
 * after a keyword or number, the ones inside a comment or a string, and
 * the one a backslash continuation swallows.
 */

#include <sstream>
#include <string>
#include <vector>

#include "check.h"
#include "gmanribtokenize.h"

namespace {

std::vector<int> linesOf(std::string const& text) {
  auto stream = std::istringstream(text);
  auto tokenizer = GMANRIBTokenize();
  auto lines = std::vector<int>();
  while (true) {
    const auto token = tokenizer.getNext(*stream.rdbuf());
    if (token.getType() == GMANToken::END_OF_FILE) {
      break;
    }
    lines.push_back(token.getLine());
  }
  return lines;
}

} // namespace

int main() {
  {
    const auto text = std::string("Sphere\n"
                                  "# a comment\n"
                                  "\"two\n"
                                  "lines\"\n"
                                  "\"joined \\\n"
                                  "by continuation\"\n"
                                  "Disk\n");
    const auto expected = std::vector<int>{1, 3, 5, 7};
    check(linesOf(text) == expected, "a comment, a string holding a newline and a continuation keep the count");
  }

  {
    const auto expected = std::vector<int>{1, 2, 3, 4};
    check(linesOf("Sphere\n1\n\"a\"\n[") == expected, "a keyword, number and string put their newline back uncounted");
  }

  {
    const auto expected = std::vector<int>{1, 1, 1};
    check(linesOf("Sphere 1.5 \"a\"") == expected, "tokens on one line share it");
  }

  {
    const auto expected = std::vector<int>{3, 3};
    check(linesOf("\n\n[ ]") == expected, "leading blank lines count");
  }

  {
    const auto expected = std::vector<int>{2};
    check(linesOf("# no newline at the end of this comment\nSphere") == expected, "a comment ends at its newline");
  }

  {
    auto stream = std::istringstream("Sphere\n");
    auto tokenizer = GMANRIBTokenize();
    const auto first = tokenizer.getNext(*stream.rdbuf());
    check(first.getLine() == 1, "the first token is on line 1");
    const auto end = tokenizer.getNext(*stream.rdbuf());
    check(end.getType() == GMANToken::END_OF_FILE && end.getLine() == 2, "end of file is on the line after the last");
  }

  {
    auto outer = std::istringstream("Sphere\nCone\n");
    auto inner = std::istringstream("Disk\n");
    auto tokenizer = GMANRIBTokenize();
    tokenizer.getNext(*outer.rdbuf());
    const auto resumeAt = tokenizer.getLine();
    tokenizer.resumeAtLine(1);
    const auto disk = tokenizer.getNext(*inner.rdbuf());
    tokenizer.resumeAtLine(resumeAt);
    const auto cone = tokenizer.getNext(*outer.rdbuf());
    check(disk.getLine() == 1, "a resumed stream counts from line 1");
    check(cone.getLine() == 2, "the suspended stream resumes at the line it left");
  }

  return checkSummary("every token carries the line of its first character");
}
