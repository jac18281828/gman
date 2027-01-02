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
 * GMANRIBTokenize::parseString treats a backslash as an escape
 * introducer, not an ordinary character, so an escaped quote inside a
 * string does not close it early. tests/rib/string_escape.rib is the
 * desync a wrong reading would produce: an escaped quote inside a
 * bracketed array would close the string early, the array would miss
 * its ']', and the parse would run on against the wrong quoting
 * from there.
 *
 * Check 1 drives that fixture two ways: out of process, capturing its
 * stderr under -vv and a timeout (tests/rungman.h), to confirm the file
 * parses to completion with no "unterminated array" anywhere in its
 * output; and in process, through a GMANRenderManImpl subclass overriding
 * RiAttributeV, to read the decoded parameter value itself back out during
 * the call -- parseParameterList's buffer is freed once the Attribute
 * request's own parseStream iteration ends, so the pointer is read before
 * the override returns, not after.
 *
 * Check 4 drives tests/rib/string_escape_unknown.rib, which has one
 * unknown escape, out of process the same way. gman prints a banner, the
 * file name and the settings under -vv, so the output is never empty; it
 * must equal check 1's with the fixture's name swapped in, which a
 * diagnostic of any wording breaks. stdout stays out: it names images, each
 * with a time that varies from run to run.
 *
 * Checks 2 through 4b drive GMANRIBTokenize::getNext directly on a
 * std::istringstream, reading each result with getString(). parseString
 * itself is private and stays private; getNext is the tokenizer's public
 * entry point and the test reaches libgman/gmanribtokenize.h through
 * gman_internal_headers, so it needs no test-only access widening.
 * A getRtToken() read would return a pointer that ends at the first NUL,
 * hiding exactly the byte-level decoding bugs these checks exist to catch.
 */

#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>

#include "check.h"
#include "gmanrendermanimpl.h"
#include "gmanribparse.h"
#include "gmanribtokenize.h"
#include "ri.h"
#include "rungman.h"

namespace {

GMANRunResult runCapturingOutput(std::string const& gman, std::string const& rib, int timeoutSeconds) {
  auto options = GMANRunOptions();
  options.timeoutSeconds = timeoutSeconds;
  options.capture = GMANRunOptions::Capture::stderrOnly;
  return runGman(gman, {"-vv", rib}, options);
}

// Records what RiAttributeV actually received for "note", without keeping
// the pointer itself: parseParameterList's buffer is freed once the
// Attribute request's own parseStream iteration ends, so the value is read
// out during the call, not after it returns.
class CapturingRenderMan : public GMANRenderManImpl {
public:
  bool found = false;
  std::string capturedNote;

  RtVoid RiAttributeV(RtToken name, RtInt n, RtToken tokens[], RtPointer parms[]) override {
    for (auto i = RtInt{0}; i < n; ++i) {
      if (std::string(tokens[i]) == "note") {
        found = true;
        auto* values = (RtToken*)parms[i];
        capturedNote = std::string(values[0]);
      }
    }
    GMANRenderManImpl::RiAttributeV(name, n, tokens, parms);
  }
};

// Decodes one RIB string token through the tokenizer's public entry point.
std::string decode(GMANRIBTokenize& tokenizer, std::string const& ribText) {
  auto stream = std::istringstream(ribText);
  return tokenizer.getNext(*stream.rdbuf()).getString();
}

// text with every occurrence of from replaced by to.
std::string swapped(std::string text, std::string const& from, std::string const& to) {
  for (auto at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
    text.replace(at, from.size(), to);
  }
  return text;
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto dir = std::string(argv[2]);

  // 1. An escaped quote inside a bracketed array does not close the
  // string early.
  auto knownEscapeOutput = std::string();
  {
    auto r = runCapturingOutput(gman, dir + "/string_escape.rib", 10);
    check(!r.timedOut, "string_escape: does not hang (10s bound)");
    check(!r.crashed, "string_escape: does not crash");
    check(r.exitStatus == EXIT_SUCCESS, "string_escape: exits cleanly");
    check(r.output.find("unterminated array") == std::string::npos,
          "string_escape: no \"unterminated array\" anywhere in the output");
    check(r.output.find("string_escape.rib") != std::string::npos,
          "string_escape: the output names the file it parses");
    knownEscapeOutput = r.output;
  }
  {
    auto renderMan = CapturingRenderMan();
    const auto rib = dir + "/string_escape.rib";
    {
      auto parser = GMANRIBParse(renderMan, rib.c_str());
      parser.parse();
    }
    check(renderMan.found, "string_escape: \"note\" reaches RiAttributeV");
    check(renderMan.capturedNote == "a \" b", "string_escape: decodes to `a \" b`, a literal quote and all");
  }

  // 2. Each row of the escape table decodes to its stated byte(s).
  {
    auto tokenizer = GMANRIBTokenize();
    check(decode(tokenizer, "\"\\n\"") == "\n", "table: \\n decodes to newline");
    check(decode(tokenizer, "\"\\r\"") == "\r", "table: \\r decodes to carriage return");
    check(decode(tokenizer, "\"\\t\"") == "\t", "table: \\t decodes to tab");
    check(decode(tokenizer, "\"\\b\"") == "\b", "table: \\b decodes to backspace");
    check(decode(tokenizer, "\"\\f\"") == "\f", "table: \\f decodes to form feed");
    check(decode(tokenizer, "\"\\\\\"") == "\\", "table: \\\\ decodes to one backslash");
    check(decode(tokenizer, "\"\\\"\"") == "\"", "table: \\\" decodes to one double quote");
    check(decode(tokenizer, "\"\\101\"") == "A", "table: \\101 decodes to 'A'");
    check(decode(tokenizer, "\"line\\\ncont\"") == "linecont",
          "table: a backslash before a literal newline continues the string");
  }

  // 3. The octal grammar stops where the table says: one to three digits,
  // ending at the first non-octal character or the third digit, whichever
  // comes first.
  {
    auto tokenizer = GMANRIBTokenize();
    check(decode(tokenizer, "\"\\101\"") == "A", "octal: \\101 is 'A'");
    check(decode(tokenizer, "\"\\1013\"") == "A3", "octal: \\1013 is 'A' then a literal '3'");
    check(decode(tokenizer, "\"\\129\"") == "\n9", "octal: \\12 ends at the non-octal '9' that follows it");
    check(decode(tokenizer, "\"\\8\"") == "8", "octal: \\8 is an unknown escape, not an octal one, and yields '8'");
  }

  // 4. An unknown escape drops the backslash silently: the decoded
  // character, and no diagnostic on the way.
  {
    const auto unknown = runCapturingOutput(gman, dir + "/string_escape_unknown.rib", 10);
    check(!unknown.timedOut, "string_escape_unknown: does not hang (10s bound)");
    check(!unknown.crashed, "string_escape_unknown: does not crash");
    check(unknown.exitStatus == EXIT_SUCCESS, "string_escape_unknown: exits cleanly");
    check(unknown.output == swapped(knownEscapeOutput, "string_escape.rib", "string_escape_unknown.rib"),
          "unknown escape: \\q adds nothing to the output of a file with no unknown escape");
    auto tokenizer = GMANRIBTokenize();
    check(decode(tokenizer, "\"\\q\"") == "q", "unknown escape: \\q decodes to 'q'");
  }

  // 4b. A truncated octal escape at end of input is clean: no throw, no
  // hang, no read past the end -- exactly like a bare trailing backslash.
  {
    auto tokenizer = GMANRIBTokenize();
    auto threw = false;
    try {
      auto stream = std::istringstream("\"\\1");
      tokenizer.getNext(*stream.rdbuf());
    } catch (...) {
      threw = true;
    }
    check(!threw, "truncated octal: \"\\1 at end of input does not throw");

    threw = false;
    try {
      auto stream = std::istringstream("\"\\10");
      tokenizer.getNext(*stream.rdbuf());
    } catch (...) {
      threw = true;
    }
    check(!threw, "truncated octal: \"\\10 at end of input does not throw");
  }

  return checkSummary("RIB strings decode their escape sequences");
}
