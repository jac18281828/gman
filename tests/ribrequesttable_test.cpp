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
 * Each row of GMANRIBParse::requests() runs its own function. Each request is
 * parsed from a file of its own, followed by a Sphere, into the RIB writer,
 * which writes a line for each Ri call that arrives. A function that reads too
 * few arguments leaves a value to be reported, and one that reads too many
 * takes the Sphere. Requests that read the same arguments and make no call,
 * such as SolidBegin and IfBegin, cannot be told apart here. The log names each
 * request as the table spells it, and each word that no row names.
 */

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "check.h"
#include "gmanascii.h"
#include "gmanasciicase.h"
#include "gmanerror.h"
#include "gmanlog.h"
#include "gmanribparse.h"
#include "ri.h"

namespace {

// A request, the arguments it is given and whether it makes an Ri call.
struct Row {
  std::string_view name;
  std::string_view arguments{};
  bool calls{true};
};

constexpr auto Following = std::string_view{"Sphere 1 -1 1 360\n"};
constexpr auto UnitMatrix = std::string_view{"[1 0 0 0 0 1 0 0 0 0 1 0 0 0 0 1]"};

// A request that makes a call takes no parameter list, because the writer
// refuses an undeclared name. A request that makes none takes arguments that
// another function would read differently.
auto const Rows = std::vector<Row>{
    {"Version", "1.5", false},
    {"Option", R"("limits")"},
    {"Display", R"("x.tif" "file" "rgba")"},
    {"Format", "640 480 1"},
    {"Projection", R"("perspective")"},
    {"GeometricApproximation", R"("flatness" 0.5)"},
    {"ShadingInterpolation", R"("smooth")"},
    {"ShadingRate", "1"},
    {"Orientation", R"("outside")"},
    {"ReverseOrientation"},
    {"PixelSamples", "2 2"},
    {"PixelVariance", "0.5"},
    {"Exposure", "1 1"},
    {"Quantize", R"("rgba" 255 0 255 0.5)"},
    {"DepthOfField", "8 0.05 5"},
    {"Shutter", "0 1"},
    {"Hider", R"("hidden")"},
    {"ColorSamples", "[0.3 0.3 0.4] [1 1 1]"},
    {"CropWindow", "0 1 0 1"},
    {"ScreenWindow", "-1 1 -1 1"},
    {"Clipping", "0.5 50"},
    {"Declare", R"("a" "float")"},
    {"Attribute", R"("identifier")"},
    {"WorldBegin"},
    {"WorldEnd"},
    {"AttributeBegin"},
    {"AttributeEnd"},
    {"TransformBegin"},
    {"TransformEnd"},
    {"FrameBegin", "1"},
    {"FrameEnd"},
    {"MotionBegin", "[0 1]"},
    {"MotionEnd"},
    {"ObjectBegin", "1"},
    {"ObjectEnd"},
    {"Color", "[1 1 1]"},
    {"Opacity", "1 1 1"},
    {"LightSource", R"("ambientlight" 1)"},
    {"AreaLightSource", R"("arealight" 1)"},
    {"Surface", R"("matte")"},
    {"CoordinateSystem", R"("a")"},
    {"CoordSysTransform", R"("a")"},
    {"Identity"},
    {"Transform", UnitMatrix},
    {"ConcatTransform", UnitMatrix},
    {"Translate", "1 2 3"},
    {"Rotate", "90 0 0 1"},
    {"Scale", "1 1 1"},
    {"Sphere", "1 -1 1 360"},
    {"Cone", "1 1 360"},
    {"Cylinder", "1 -1 1 360"},
    {"Sides", "1"},
    {"Hyperboloid", "1 0 0 1 0 1 360"},
    {"Paraboloid", "1 0 1 360"},
    {"Torus", "1 0.5 0 360 360"},
    {"Disk", "0 1 360"},
    {"Polygon"},
    {"GeneralPolygon", "[3]"},
    {"Points"},
    {"PointsPolygons", "[3] [0 1 2]"},
    {"PointsGeneralPolygons", "[1] [3] [0 1 2]"},
    {"Patch", R"("bilinear")"},
    {"NuPatch", "2 2 [0 0 1 1] 0 1 2 2 [0 0 1 1] 0 1"},
    {"PatchMesh", R"("bilinear" 2 "nonperiodic" 2 "nonperiodic")"},
    {"TextureCoordinates", "0 0 1 0 0 1 1 1"},
    {"ReadArchive", R"("ribrequesttable_archive.rib")"},
    {"ObjectInstance", "1"},
    {"Basis", R"("bezier" 3 "bezier" 3)"},
    {"Atmosphere", R"("fog")"},
    {"Displacement", R"("a")"},
    {"Imager", R"("a")"},
    {"Illuminate", "1 1"},
    {"Curves", R"("linear" [2] "nonperiodic" "width" 1)", false},
    {"Blobby", R"(0 [] [] [] "width" 1)", false},
    {"SubdivisionMesh", R"("catmull-clark" [3] [0 1 2] [] [] [] [])"},
    {"Procedural", R"("DelayedReadArchive" ["a.rib"] [-1 1 -1 1 -1 1])", false},
    {"SolidBegin", R"("primitive")", false},
    {"SolidEnd", "", false},
    {"Detail", "[-1 1 -1 1 -1 1]", false},
    {"DetailRange", "0 1 5 10", false},
    {"RelativeDetail", "1.5", false},
    {"Skew", "30 1 0 0 0 1 0", false},
    {"Matte", "1", false},
    {"TrimCurve", "1 [1] [2] [0 0 1 1] [0] [1] [2] [0 1] [0 1] [1 1]", false},
    {"ErrorHandler", R"("ignore")", false},
    {"ArchiveRecord", R"("comment" "a comment")", false},
    {"MakeTexture", R"("in.tif" "out.tex" "periodic" "periodic" "box" 1 1)"},
    {"MakeBump", R"("in.tif" "out.tex" "periodic" "periodic" "box" 1 1 "width" 1)", false},
    {"MakeLatLongEnvironment", R"("in.tif" "out.env" "box" 1 1)"},
    {"MakeCubeFaceEnvironment",
     R"("px.tif" "nx.tif" "py.tif" "ny.tif" "pz.tif" "nz.tif" "out.env" 90 "box" 1 1 "width" 1)", false},
    {"MakeShadow", R"("in.tif" "out.shd" "width" 1)", false},
    {"IfBegin", R"("1 == 1")", false},
    {"ElseIf", R"("1 == 2")", false},
    {"Else", "", false},
    {"IfEnd", "", false},
    {"PixelFilter", R"("gaussian" 2 2)"},
};

int reports = 0;

void countReport(int, int, char const*) { ++reports; }

// The writer refuses a parsed patch, whose type it compares by address, so
// these two record their names alone.
class Recorder : public GMANASCII {
public:
  RtVoid RiPatchV(RtToken, RtInt, RtToken[], RtPointer[]) override { out << "Patch" << std::endl; }
  RtVoid RiPatchMeshV(RtToken, RtInt, RtToken, RtInt, RtToken, RtInt, RtToken[], RtPointer[]) override {
    out << "PatchMesh" << std::endl;
  }
};

void writeFile(std::string const& name, std::string_view text) {
  auto out = std::ofstream(name);
  out << text;
}

std::vector<std::string> linesOf(std::string const& name) {
  auto in = std::ifstream(name);
  auto lines = std::vector<std::string>();
  for (auto line = std::string(); std::getline(in, line);) {
    lines.push_back(line);
  }
  return lines;
}

std::string firstWord(std::string const& line) {
  auto word = std::string();
  std::istringstream(line) >> word;
  return word;
}

// Parses text as stem.rib and returns the first word of each line written.
std::vector<std::string> writtenBy(std::string const& stem, std::string_view text) {
  const auto rib = stem + ".rib";
  auto output = stem + ".out";
  writeFile(rib, text);
  std::remove(output.c_str());
  try {
    auto renderMan = Recorder();
    auto parser = GMANRIBParse(renderMan, rib.c_str(), output.data());
    parser.parse();
  } catch (GMANError const& error) {
    check(false, stem + ": " + error.getMessage());
  }
  auto words = std::vector<std::string>();
  for (auto const& line : linesOf(output)) {
    words.push_back(firstWord(line));
  }
  return words;
}

std::vector<std::string> expectedFrom(Row const& row) {
  if (row.name == "ReadArchive") {
    return {"Translate", "Sphere"};
  }
  if (row.name == "WorldBegin") {
    return {"WorldBegin", "Sphere", "WorldEnd"};
  }
  if (!row.calls) {
    return {"Sphere"};
  }
  return {std::string(row.name), "Sphere"};
}

std::string sceneOf(Row const& row) {
  auto scene = std::string(row.name) + " " + std::string(row.arguments) + "\n" + std::string(Following);
  if (row.name == "WorldBegin") {
    scene += "WorldEnd\n";
  }
  return scene;
}

void checkRow(Row const& row) {
  const auto name = std::string(row.name);
  const auto before = reports;
  const auto written = writtenBy("ribrequesttable_" + name, sceneOf(row));
  check(std::ranges::equal(written, expectedFrom(row), gman::equalsIgnoreCase), name + ": the Ri calls that arrive");
  check(reports == before, name + ": nothing is reported");
}

void checkEveryRequestHasARow() {
  auto tested = std::vector<std::string_view>();
  for (auto const& row : Rows) {
    tested.push_back(row.name);
  }
  auto named = std::vector<std::string_view>();
  for (auto const& request : GMANRIBParse::requests()) {
    named.push_back(request.name);
  }
  std::ranges::sort(tested);
  std::ranges::sort(named);
  check(tested == named, "the rows here and the request table hold the same names");
}

// Parses text and returns the lines of the debug log it writes.
std::vector<std::string> logOf(std::string const& stem, std::string_view text, std::vector<std::string>& written) {
  const auto log = stem + ".log";
  std::remove(log.c_str());
  setLogFile(log.c_str());
  setLogLevel(LOGLVL_DEBUG);
  written = writtenBy(stem, text);
  setLogLevel(LOGLVL_WARNING);
  return linesOf(log);
}

void checkCount(std::vector<std::string> const& log, std::string const& line, std::ptrdiff_t count) {
  check(std::ranges::count(log, line) == count, std::to_string(count) + " of the log line: " + line);
}

void checkUnknownRequests() {
  auto written = std::vector<std::string>();
  const auto before = reports;
  const auto log = logOf("ribrequesttable_unknown",
                         "Bxdf \"a\" \"b\" [1 [2] 3]\nIntegrator \"c\" 1\nBxdf 2\n" + std::string(Following), written);
  check(written == std::vector<std::string>{"Sphere"}, "unknown requests: the Sphere alone arrives");
  check(reports == before, "unknown requests: nothing is reported");
  checkCount(log, "GMAN DEBUG: Unrecognized keyword: 'Bxdf'", 2);
  checkCount(log, "GMAN DEBUG: Unrecognized keyword: 'Integrator'", 1);
  checkCount(log, "GMAN WARNING: RIB: skipping unrecognized request \"Bxdf\"", 1);
  checkCount(log, "GMAN WARNING: RIB: skipping unrecognized request \"Integrator\"", 1);
  checkCount(log, "GMAN WARNING: RIB: unrecognized requests skipped: Bxdf, Integrator", 1);
}

void checkDebugSpelling() {
  auto written = std::vector<std::string>();
  const auto log = logOf("ribrequesttable_spelling", "WORLDBEGIN\nworldend\nSOLIDEND\n", written);
  check(written == std::vector<std::string>{"WorldBegin", "WorldEnd"}, "any spelling makes the request's call");
  checkCount(log, "GMAN DEBUG: Keyword token: WorldBegin", 1);
  checkCount(log, "GMAN DEBUG: Keyword token: WorldEnd", 1);
  checkCount(log, "GMAN DEBUG: Keyword token: SolidEnd", 1);
}

} // namespace

int main() {
  const auto prior = GMANErrorHandler;
  GMANErrorHandler = countReport;

  writeFile("ribrequesttable_archive.rib", "Translate 1 2 3\n");
  checkEveryRequestHasARow();
  for (auto const& row : Rows) {
    checkRow(row);
  }
  checkUnknownRequests();
  checkDebugSpelling();

  GMANErrorHandler = prior;

  return checkSummary("each request runs its own function");
}
