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
 * RIB-dialect coverage: the corpus test, the per-request
 * parameter-consumption tests, and the unknown-request skip test.
 *
 * Each request test follows AGENTS.md's "RIB authoring" section, "The
 * desync convention."
 */

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "check.h"
#include "rungman.h"

namespace {

constexpr char const* kSmallFormatLine = "Format 48 36 1";
constexpr char const* kSmallSamplesLine = "PixelSamples 1 1";
constexpr char const* kFormatPrefix = "Format ";
constexpr char const* kSamplesPrefix = "PixelSamples ";
constexpr char const* kArchivePrefix = "ReadArchive \"";

// Display writes relative to gman's cwd, which is this test's own
// WORKING_DIRECTORY (see tests/CMakeLists.txt) -- so a plain relative open
// finds whatever the run above wrote, without threading the scratch path
// through every call site.
bool nonEmptyFile(const std::string& path) {
  auto in = std::ifstream(path, std::ios::binary | std::ios::ate);
  return in.good() && in.tellg() > 0;
}

bool startsWith(std::string const& line, std::string const& prefix) { return line.rfind(prefix, 0) == 0; }

// Writes outputPath as the RIB at sourcePath at 48 x 36 with one sample per
// pixel, every request kept, so the corpus still parses whole. A relative
// ReadArchive path resolves against the source's directory.
bool writeSmallCopy(std::string const& sourcePath, std::string const& outputPath) {
  auto in = std::ifstream(sourcePath);
  if (!in) {
    return false;
  }
  const auto directory = std::filesystem::path(sourcePath).parent_path().string();
  const auto archive = std::string(kArchivePrefix);
  auto out = std::ofstream(outputPath, std::ios::binary | std::ios::trunc);
  auto line = std::string();
  while (std::getline(in, line)) {
    if (startsWith(line, kSamplesPrefix)) {
      continue;
    }
    if (startsWith(line, kFormatPrefix)) {
      out << kSmallFormatLine << "\n" << kSmallSamplesLine << "\n";
      continue;
    }
    if (startsWith(line, archive) && line[archive.size()] != '/') {
      line.insert(archive.size(), directory + "/");
    }
    out << line << "\n";
  }
  return out.good();
}

GMANRunResult run(std::string const& gman, std::string const& rib, bool debug) {
  return debug ? runGman(gman, {"-d", rib}) : runGman(gman, {rib});
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib dir>\n", argv[0]);
    return 2;
  }

  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);

  // Every RISpec 3.2 request parsed and ignored gets its own fixture
  // here, plus pixelfilter.rib (PixelFilter) and
  // geometricapproximation.rib. ifelse.rib and solid.rib each cover a
  // pair of requests that only mean anything together
  // (IfBegin/ElseIf/Else/IfEnd, SolidBegin/SolidEnd).
  // generalpolygon.rib is the desync fixture: GeneralPolygon has a
  // variable-length nverts array ahead of its parameter list, the same
  // shape a mis-counted parse could desync.
  const auto requestFixtures = std::vector<std::string>{
      "curves.rib",
      "blobby.rib",
      "subdivisionmesh.rib",
      "procedural.rib",
      "solid.rib",
      "detail.rib",
      "detailrange.rib",
      "relativedetail.rib",
      "skew.rib",
      "matte.rib",
      "trimcurve.rib",
      "errorhandler.rib",
      "archiverecord.rib",
      "maketexture.rib",
      "makebump.rib",
      "makelatlongenvironment.rib",
      "makecubefaceenvironment.rib",
      "makeshadow.rib",
      "ifelse.rib",
      "pixelfilter.rib",
      "geometricapproximation.rib",
      "generalpolygon.rib",
      "pointspolygons.rib",
      "pointsgeneralpolygons.rib",
  };

  for (auto const& fixture : requestFixtures) {
    const auto path = ribDir + "/requests/" + fixture;
    auto r = run(gman, path, /*debug=*/true);
    check(r.exitStatus == 0, fixture + ": gman exits 0");
    check(r.output.find("Keyword token: Sphere") != std::string::npos,
          fixture + ": the Sphere after it still parses (no desync)");
    // Exit 0 and a parsed Sphere are also what an *unrecognized* request
    // produces, since the front end warns and skips those by design. Without
    // this line, deleting a keyword from the tokenizer leaves the whole
    // table green.
    check(r.output.find("Unrecognized keyword") == std::string::npos,
          fixture + ": the tokenizer recognizes the request");
  }

  // A token that runs to end of input with no trailing delimiter must
  // not have its last character duplicated (see
  // GMANRIBTokenize::parseKeyword's own comment). Reproduces three
  // ways: a top-level file, a plain ReadArchive target, and a gzip'd
  // one.
  {
    const auto path = ribDir + "/nonewline/top.rib";
    std::remove("nonewline_top.tif");
    auto r = run(gman, path, /*debug=*/true);
    check(r.exitStatus == 0, "no trailing newline: top-level file exits 0");
    check(r.output.find("Unrecognized keyword") == std::string::npos,
          "no trailing newline: WorldEnd does not become WorldEndd");
    check(nonEmptyFile("nonewline_top.tif"), "no trailing newline: top-level file still writes an image");
  }
  {
    const auto path = ribDir + "/nonewline/parent.rib";
    auto r = run(gman, path, /*debug=*/true);
    check(r.exitStatus == 0, "no trailing newline: plain archive target exits 0");
    check(r.output.find("Unrecognized keyword") == std::string::npos,
          "no trailing newline: AttributeEnd does not become AttributeEndd "
          "(plain archive)");
    check(r.output.find("Keyword token: Sphere") != std::string::npos,
          "no trailing newline: the Sphere after the archive still parses");
  }
  {
    const auto path = ribDir + "/nonewline/parent_gz.rib";
    auto r = run(gman, path, /*debug=*/true);
    check(r.exitStatus == 0, "no trailing newline: gzip'd archive target exits 0");
    check(r.output.find("Unrecognized keyword") == std::string::npos,
          "no trailing newline: AttributeEnd does not become AttributeEndd "
          "(gzip'd archive)");
    check(r.output.find("Keyword token: Sphere") != std::string::npos,
          "no trailing newline: the Sphere after the gzip'd archive still "
          "parses");
  }

  // The corpus test. tests/rib/corpus/menger.rib is real third-party RIB
  // (Aqsis's own example set -- see tests/rib/README), not authored for
  // this test. Revert step 4 (Procedural, which it uses) or step 7 (array
  // parameters, the "fov" form Projection here uses) and this fails.
  //
  // It does NOT exercise step 1: every request menger.rib uses is one GMAN
  // already recognizes, so unknown-request recovery stays idle. Step 1
  // is covered by the unknownrequest.rib fixture below.
  //
  // It also doubles as defect 3's proof: menger.rib's second line is
  // `Display "+menger.tif" "framebuffer" "rgb"`. GMAN honors RISpec's
  // '+' prefix (add, don't replace), so the file display survives and
  // menger.tif appears rather than the unsupported framebuffer driver
  // replacing it and nothing being written.
  {
    const auto corpus = std::string("menger_small.rib");
    check(writeSmallCopy(ribDir + "/corpus/menger.rib", corpus), "corpus: menger.rib copies at the small size");
    std::remove("menger.tif");
    auto r = run(gman, corpus, /*debug=*/false);
    check(r.exitStatus == 0, "corpus: menger.rib parses to completion, exit 0");
    check(r.output.find("ERROR") == std::string::npos, "corpus: no error reported");
    check(nonEmptyFile("menger.tif"), "corpus: the file display survives the later framebuffer Display "
                                      "(defect 3)");
  }

  // ReadArchive of a gzip'd child -- steps 5 and 6 composed, which no other
  // fixture covers (readarchive_test.cpp uses plain files, gzip_test.cpp a
  // gzip'd top-level file). This is also defect 1's payoff: bikeData.rib.gz
  // ends TransformEnd with no trailing newline, which the tokenizer's
  // end-of-input handling must not corrupt into TransformEndd -- that
  // would leave the block unclosed and kill the parse on RIE_NESTING
  // partway through the archive's ~5,300 lines. The whole archive parses
  // and gman reaches exit 0.
  //
  // bike.rib reads bikeData.rib.gz. openRibStream decompresses the archive
  // whole before parsing begins, so reaching any token inside it exercises
  // all of step 6; TransformBegin is the archive's first request and appears
  // nowhere in bike.rib itself, which is what makes it evidence rather than
  // coincidence.
  //
  // getRSPatch wires Patch (bilinear and bicubic) to createParametric, so
  // all 5,216 bicubic Patch requests in bikeData.rib.gz reach a working
  // evaluator (the other defect tests/patchnorender_test.cpp pins: Patch
  // rasterized no pixels while a Sphere in the same scene did), and the
  // rendered image reads as a bicycle rather than every pixel the
  // background color.
  {
    const auto bike = std::string("bike_small.rib");
    check(writeSmallCopy(ribDir + "/corpus/bike.rib", bike), "corpus: bike.rib copies at the small size");
    std::remove("bike.tif");
    auto r = run(gman, bike, /*debug=*/true);
    check(r.output.find("Keyword token: ReadArchive") != std::string::npos, "corpus: bike.rib reaches its ReadArchive");
    check(r.output.find("Keyword token: TransformBegin") != std::string::npos,
          "corpus: the gzip'd archive decompresses and its requests reach the "
          "parser");
    check(r.exitStatus == 0, "corpus: bike.rib parses to completion, exit 0");
    check(nonEmptyFile("bike.tif"), "corpus: bike.rib now parses to completion and writes a "
                                    "non-empty image (defect 1)");
  }

  // Step 1: an unrecognized request -- Bxdf, a RIS-era request GMAN
  // deliberately does not implement -- warns once by name and the parse
  // continues past it.
  {
    const auto path = ribDir + "/unknownrequest.rib";
    auto r = run(gman, path, /*debug=*/false);
    check(r.exitStatus == 0, "unknown request: gman exits 0");
    check(r.output.find("skipping unrecognized request") != std::string::npos, "unknown request: warns once");
    check(r.output.find("Bxdf") != std::string::npos, "unknown request: names the request in the warning");
    check(r.output.find("unrecognized requests skipped: Bxdf") != std::string::npos,
          "unknown request: reported once more in the end-of-parse summary");
  }

  // Malformed input, for the error paths. A parameter list that throws
  // part-built must not strand either the strings already copied
  // into the array or the keys/values the list had accumulated: both
  // release as the stack unwinds. This fixture throws from Attribute,
  // after WorldBegin has already returned successfully -- nothing unwinds
  // through RiWorldBegin here, and RiWorldEnd (the only place that
  // deletes the output driver) goes unreached too, so the driver stays
  // allocated on this path. gman's static-local renderMan (gman.cpp) keeps
  // it reachable, and LeakSanitizer ignores memory reachable from static
  // storage, so the check below gates the rest of the error path:
  // toStringVector throws at the non-string element and the std::strings
  // it has copied free as the stack unwinds, so LeakSanitizer reports only
  // what another part of the unwind strands.
  {
    const auto path = ribDir + "/malformed/stringarray.rib";
    auto r = run(gman, path, /*debug=*/false);
    check(r.exitStatus != 0, "malformed: a non-string in a string array fails");
    check(r.output.find("Non-string in array") != std::string::npos, "malformed: the diagnostic names the fault");
    check(r.output.find("LeakSanitizer") == std::string::npos, "malformed: no LeakSanitizer report (stringarray.rib)");
  }

  // Same fault class again: PointsPolygons's nverts array has a string
  // after a valid integer, so TokenVector::toRtIntVector() throws while
  // still building nverts itself. The partly filled vector owns its buffer,
  // so unwinding frees it before anything else has taken ownership.
  {
    const auto path = ribDir + "/malformed/pointspolygons_nonint_nverts.rib";
    auto r = run(gman, path, /*debug=*/false);
    check(r.exitStatus != 0, "malformed: a non-integer in nverts fails");
    check(r.output.find("Non-integer in array") != std::string::npos, "malformed: the diagnostic names the fault");
    check(r.output.find("LeakSanitizer") == std::string::npos,
          "malformed: no LeakSanitizer report (pointspolygons_nonint_nverts.rib)");
  }

  // Same fault class, a different leak shape, and (unlike stringarray.rib
  // above) stopping before WorldBegin -- so the "no LeakSanitizer output"
  // check here is clean of the other known leak and actually gates the
  // copyStringToken() fix. parseDisplay copies "name", then "type", then
  // "mode" before releasing any of them, and no parseParameterList is
  // involved: a bad token where "type" belongs throws out of
  // copyStringToken() itself with "name" already on the heap. The check is
  // a NOP on a build without -fsanitize=address (nothing ever prints that
  // banner, so it trivially holds) and a hard failure under the debug
  // preset or the CI sanitizer leg if this path leaks again.
  {
    const auto path = ribDir + "/malformed/display_badtype.rib";
    auto r = run(gman, path, /*debug=*/false);
    check(r.exitStatus != 0, "malformed: a non-string Display type fails");
    check(r.output.find("Expecting string token") != std::string::npos, "malformed: the diagnostic names the fault");
    check(r.output.find("LeakSanitizer") == std::string::npos,
          "malformed: no LeakSanitizer report (display_badtype.rib)");
  }

  // Not malformed -- the point is the opposite. parseHider must not leak
  // its copied "type" string, on every successful Hider request, not
  // only on an error path. This file is well-formed, contains no
  // WorldBegin, and gman is expected to exit 0.
  {
    const auto path = ribDir + "/hider.rib";
    auto r = run(gman, path, /*debug=*/false);
    check(r.exitStatus == 0, "hider: a well-formed Hider request parses");
    check(r.output.find("LeakSanitizer") == std::string::npos, "hider: no LeakSanitizer report (hider.rib)");
  }

  return checkSummary("RIB dialect coverage holds");
}
