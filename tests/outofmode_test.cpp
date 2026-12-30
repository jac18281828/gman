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
 * A request issued outside the blocks it is legal in reports RIE_ILLSTATE at
 * RIE_WARNING through the error handler, changes no state and is ignored, so
 * the file renders on: an Imager or an Exposure after WorldBegin writes the
 * control scene's exact image under one warning. A block request out of
 * place, an AttributeBegin inside ObjectBegin, still stops the file: exit 1,
 * no image. Each message names the request and says where it belongs. Through
 * GMANRenderManImpl directly, an Imager after RiWorldBegin throws nothing,
 * reaches the handler once with the same report and leaves the options
 * without an imager, and a table of requests, each in its blocks, holds every
 * wording. gman ends a file that has no WorldBegin and asks for no map with one
 * closing line naming it as given, and exits 0; -q hides the line, and a file
 * that fails gets none.
 */

#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#include "check.h"
#include "gmanerror.h"
#include "gmanrendermanimpl.h"
#include "goldenimage.h"
#include "ri.h"
#include "rungman.h"

namespace {

std::string const warningLine = "WARNING: RIE_ILLSTATE";
std::string const errorLine = "ERROR: RIE_ILLSTATE";
std::string const ignoredSuffix = "; the request is ignored.";
std::string const imagerMessage = "Imager belongs before WorldBegin" + ignoredSuffix;
std::string const exposureMessage = "Exposure belongs before WorldBegin" + ignoredSuffix;
std::string const blockMessage = "AttributeBegin belongs outside ObjectBegin and ObjectEnd.";

struct Rendered {
  GMANRunResult result;
  GmanImage image;
};

Rendered renderFixture(std::string const& gman, std::string const& renderer, std::string const& ribDir,
                       std::string const& stem) {
  const std::string tifName = stem + ".tif";
  std::remove(tifName.c_str());
  Rendered rendered;
  rendered.result = runGman(gman, {"-r", renderer, ribDir + "/" + stem + ".rib"});
  rendered.image = readGmanTIFF(tifName);
  return rendered;
}

int countOccurrences(std::string const& haystack, std::string const& needle) {
  int count = 0;
  std::size_t pos = 0;
  while ((pos = haystack.find(needle, pos)) != std::string::npos) {
    ++count;
    pos += needle.size();
  }
  return count;
}

void checkRendersOn(std::string const& gman, std::string const& renderer, std::string const& ribDir,
                    std::string const& stem, std::string const& message, GmanImage const& control) {
  Rendered const rendered = renderFixture(gman, renderer, ribDir, stem);
  std::string const& output = rendered.result.output;

  check(rendered.result.exitStatus == 0, stem + ": exits 0");
  check(rendered.image.ok, stem + ": writes its TIFF");
  check(countOccurrences(output, warningLine) == 1, stem + ": reports WARNING: RIE_ILLSTATE exactly once");
  check(output.find(message) != std::string::npos, stem + ": names the request and says it is ignored");
  check(output.find("ERROR:") == std::string::npos, stem + ": reports no ERROR");
  check(output.find("SEVERE:") == std::string::npos, stem + ": reports no SEVERE");
  check(rendered.image.ok && control.ok && rendered.image.width == control.width &&
            rendered.image.height == control.height && rendered.image.raster == control.raster,
        stem + ": renders the control scene's pixels");
}

void checkBlockStops(std::string const& gman, std::string const& renderer, std::string const& ribDir) {
  Rendered const rendered = renderFixture(gman, renderer, ribDir, "outofmode_block");
  std::string const& output = rendered.result.output;

  check(rendered.result.exitStatus == 1, "outofmode_block: exits 1");
  check(!rendered.image.ok, "outofmode_block: writes no TIFF");
  check(countOccurrences(output, errorLine) == 1, "outofmode_block: reports ERROR: RIE_ILLSTATE exactly once");
  check(output.find(blockMessage) != std::string::npos, "outofmode_block: names the request and where it belongs");
  check(output.find(ignoredSuffix) == std::string::npos, "outofmode_block: does not call the request ignored");
}

struct RecordedError {
  int code;
  int severity;
  std::string message;
};

std::vector<RecordedError> recorded;

void recordingErrorHandler(int code, int severity, char const* message) {
  recorded.push_back({code, severity, message});
}

class OptionReadingRenderMan : public GMANRenderManImpl {
public:
  GMANOptions& options() { return getOptions(); }
};

void checkRenderManIgnoresImager() {
  OptionReadingRenderMan impl;
  impl.RiWorldBegin();

  recorded.clear();
  impl.RiErrorHandler(recordingErrorHandler);

  RtColor background = {1.0f, 1.0f, 1.0f};
  RtToken tokens[1] = {"color background"};
  RtPointer parms[1] = {background};
  bool threw = false;
  try {
    impl.RiImagerV("background", 1, tokens, parms);
  } catch (...) {
    threw = true;
  }
  impl.RiErrorHandler(RiErrorPrint);

  check(!threw, "render manager: an Imager after RiWorldBegin throws nothing");
  check(recorded.size() == 1, "render manager: the handler sees exactly one report");
  check(!recorded.empty() && recorded.front().code == RIE_ILLSTATE && recorded.front().severity == RIE_WARNING,
        "render manager: the report is RIE_ILLSTATE at RIE_WARNING");
  check(!recorded.empty() && recorded.front().message == imagerMessage,
        "render manager: the report names the Imager and says it is ignored");
  check(impl.options().getImager() == nullptr, "render manager: the ignored Imager leaves no imager");
}

struct OutOfPlace {
  char const* blocks; // the blocks open, for the check's label
  void (*open)(GMANRenderManImpl&);
  void (*request)(GMANRenderManImpl&);
  bool stops; // a block request throws; any other reports and returns
  std::string message;
};

std::vector<OutOfPlace> outOfPlaceCases() {
  auto const none = [](GMANRenderManImpl&) {};
  auto const world = [](GMANRenderManImpl& impl) { impl.RiWorldBegin(); };
  auto const attribute = [](GMANRenderManImpl& impl) { impl.RiAttributeBegin(); };
  auto const format = [](GMANRenderManImpl& impl) { impl.RiFormat(8, 8, 1.0f); };
  auto const frameBegin = [](GMANRenderManImpl& impl) { impl.RiFrameBegin(1); };
  return {
      {"none", none, [](GMANRenderManImpl& impl) { impl.RiPointsPolygonsV(0, nullptr, nullptr, 0, nullptr, nullptr); },
       false, "PointsPolygons is outside WorldBegin and WorldEnd; the request is ignored."},
      {"Attribute", attribute,
       [](GMANRenderManImpl& impl) { impl.RiSphereV(1.0f, -1.0f, 1.0f, 360.0f, 0, nullptr, nullptr); }, false,
       "Sphere is outside WorldBegin and WorldEnd; the request is ignored."},
      {"Frame", frameBegin, [](GMANRenderManImpl& impl) { impl.RiObjectInstance(nullptr); }, false,
       "ObjectInstance is outside WorldBegin and WorldEnd; the request is ignored."},
      {"World", world,
       [](GMANRenderManImpl& impl) {
         impl.RiMakeTextureV(nullptr, nullptr, RI_PERIODIC, RI_PERIODIC, RiBoxFilter, 1.0f, 1.0f, 0, nullptr, nullptr);
       },
       false, "MakeTexture belongs before WorldBegin; the request is ignored."},
      {"World, Attribute",
       [](GMANRenderManImpl& impl) {
         impl.RiWorldBegin();
         impl.RiAttributeBegin();
       },
       format, false, "Format belongs before WorldBegin; the request is ignored."},
      {"Attribute", attribute, format, false,
       "Format belongs outside AttributeBegin and AttributeEnd; the request is ignored."},
      {"Transform", [](GMANRenderManImpl& impl) { impl.RiTransformBegin(); },
       [](GMANRenderManImpl& impl) {
         auto name = std::string("outofmode_table.tif");
         impl.RiDisplayV(name.data(), RI_FILE, RI_RGBA, 0, nullptr, nullptr);
       },
       false, "Display belongs outside TransformBegin and TransformEnd; the request is ignored."},
      {"Object", [](GMANRenderManImpl& impl) { impl.RiObjectBegin(); },
       [](GMANRenderManImpl& impl) {
         RtColor red = {1.0f, 0.0f, 0.0f};
         impl.RiColor(red);
       },
       false, "Color belongs outside ObjectBegin and ObjectEnd; the request is ignored."},
      {"World, Motion",
       [](GMANRenderManImpl& impl) {
         impl.RiWorldBegin();
         RtFloat times[2] = {0.0f, 1.0f};
         impl.RiMotionBeginV(2, times);
       },
       [](GMANRenderManImpl& impl) {
         RtBound bound = {-1.0f, 1.0f, -1.0f, 1.0f, -1.0f, 1.0f};
         impl.RiProcedural(nullptr, bound, nullptr, nullptr);
       },
       false, "Procedural belongs outside MotionBegin and MotionEnd; the request is ignored."},
      {"none", none, [](GMANRenderManImpl& impl) { impl.RiSolidBegin(RI_UNION); }, true,
       "SolidBegin is outside WorldBegin and WorldEnd."},
      {"Frame", frameBegin, frameBegin, true, "FrameBegin belongs outside FrameBegin and FrameEnd."},
      {"World", world, world, true, "WorldBegin belongs outside WorldBegin and WorldEnd."},
      {"World, Solid, Object",
       [](GMANRenderManImpl& impl) {
         impl.RiWorldBegin();
         impl.RiSolidBegin(RI_UNION);
         impl.RiObjectBegin();
       },
       attribute, true, "AttributeBegin belongs outside ObjectBegin and ObjectEnd."},
      {"World, Solid",
       [](GMANRenderManImpl& impl) {
         impl.RiWorldBegin();
         impl.RiSolidBegin(RI_UNION);
       },
       frameBegin, true, "FrameBegin belongs outside SolidBegin and SolidEnd."},
  };
}

void checkOutOfPlace(OutOfPlace const& outOfPlace) {
  GMANRenderManImpl impl;
  outOfPlace.open(impl);

  recorded.clear();
  impl.RiErrorHandler(recordingErrorHandler);
  bool threw = false;
  try {
    outOfPlace.request(impl);
  } catch (GMANError const& error) {
    threw = true;
    recorded.push_back({error.getCode(), error.getSeverity(), error.getMessage()});
  }
  impl.RiErrorHandler(RiErrorPrint);

  std::string const label = std::string("blocks open: ") + outOfPlace.blocks + ": " + outOfPlace.message;
  check(threw == outOfPlace.stops, label + " (stops the file or returns)");
  check(recorded.size() == 1 && recorded.front().code == RIE_ILLSTATE && recorded.front().severity == RIE_WARNING &&
            recorded.front().message == outOfPlace.message,
        label);
}

std::string const noPicture = " has no WorldBegin, so it makes no picture. ";

std::string closingLine(std::string const& file) {
  return file + noPicture + "Render a scene that reads it with ReadArchive.\n";
}

void writeFile(std::string const& name, std::string const& text) { std::ofstream(name) << text; }

void checkRun(std::string const& gman, std::string const& renderer, std::string const& file, int exitStatus,
              int closingLines) {
  auto const result = runGman(gman, {"-r", renderer, file});
  check(result.exitStatus == exitStatus, file + ": exits " + std::to_string(exitStatus));
  check(countOccurrences(result.output, noPicture) == closingLines,
        file + ": prints " + std::to_string(closingLines) + " closing line(s)");
}

void checkMapRun(std::string const& gman, std::string const& renderer, std::string const& file, std::string const& map,
                 std::string const& request) {
  writeFile(file, request);
  std::remove(map.c_str());
  checkRun(gman, renderer, file, 0, 0);
  check(std::ifstream(map).good(), file + ": writes " + map);
}

void checkClosingLines(std::string const& gman, std::string const& renderer, std::string const& ribDir) {
  std::string const asset = ribDir + "/archive/child.rib";
  std::string const scene = ribDir + "/outofmode_control.rib";
  std::string const options = ribDir + "/hider.rib";

  std::remove("outofmode_control.tif");
  auto const several = runGman(gman, {"-r", renderer, asset, scene, options});
  check(several.exitStatus == 0, "several files: exits 0");
  check(countOccurrences(several.output, noPicture) == 2, "several files: prints two closing lines");
  check(several.output.find(closingLine(asset)) != std::string::npos &&
            several.output.find(closingLine(options)) != std::string::npos,
        "several files: names the first and the third as given");
  check(readGmanTIFF("outofmode_control.tif").ok, "several files: writes the scene's picture");

  auto const quiet = runGman(gman, {"-r", renderer, "-q", asset});
  check(quiet.exitStatus == 0, "-q: exits 0");
  check(quiet.output.empty(), "-q: prints nothing");

  writeFile("outofmode_empty.rib", "");
  checkRun(gman, renderer, "outofmode_empty.rib", 0, 1);

  checkMapRun(gman, renderer, "outofmode_texture.rib", "outofmode_made.tex",
              "MakeTexture \"outofmode_control.tif\" \"outofmode_made.tex\" \"periodic\" \"periodic\" \"box\" 1 1\n");
  checkMapRun(gman, renderer, "outofmode_latlong.rib", "outofmode_made.env",
              "MakeLatLongEnvironment \"outofmode_control.tif\" \"outofmode_made.env\" \"box\" 1 1\n");

  writeFile("outofmode_readarchive.rib", "ReadArchive \"" + scene + "\"\n");
  checkRun(gman, renderer, "outofmode_readarchive.rib", 0, 0);

  checkRun(gman, renderer, ribDir + "/malformed/display_badtype.rib", 1, 0);
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 4) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib-dir> <renderer>\n", argv[0]);
    return 2;
  }
  const std::string gman = argv[1];
  const std::string ribDir = argv[2];
  const std::string renderer = argv[3];

  Rendered const control = renderFixture(gman, renderer, ribDir, "outofmode_control");
  check(control.result.exitStatus == 0, "control: outofmode_control exits 0");
  check(control.image.ok, "control: writes its TIFF");
  check(control.result.output.find(warningLine) == std::string::npos, "control: reports no WARNING: RIE_ILLSTATE");

  checkRendersOn(gman, renderer, ribDir, "outofmode_imager", imagerMessage, control.image);
  checkRendersOn(gman, renderer, ribDir, "outofmode_option", exposureMessage, control.image);
  checkBlockStops(gman, renderer, ribDir);
  checkRenderManIgnoresImager();
  for (auto const& outOfPlace : outOfPlaceCases()) {
    checkOutOfPlace(outOfPlace);
  }
  checkClosingLines(gman, renderer, ribDir);

  return checkSummary("a request out of place is named, and a file that makes no picture says so");
}
