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
 * The path tracer lights every scattered, escaping path with the scene's
 * ambientlights as a uniform dome: a floor under two ambient lights reads
 * its reflectance times their summed radiance and no more, a clear card
 * and a closed shell read zero, and Option "pathtracer" "string ambient"
 * switches the dome off or warns on a value it does not know.
 */

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanattributes.h"
#include "gmancolor.h"
#include "gmanframebuffer.h"
#include "gmanlightsourcemgr.h"
#include "gmanlog.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpathtracerenderer.h"
#include "gmanpoint.h"
#include "gmanraypolygon.h"
#include "gmanraysphere.h"
#include "gmanvector.h"
#include "gmanvsperspective.h"
#include "gmanworld.h"
#include "pathtracerscene.h"
#include "ri.h"

namespace {

constexpr RtInt kFloorResolution = 41;
constexpr RtInt kSmallResolution = 16;
constexpr RtInt kPathSamples = 8;
constexpr std::size_t kMinMeasuredPixels = 400;
constexpr double kRelativeTolerance = 1e-4;
constexpr RtFloat kShellRadius = 10.0;
constexpr RtFloat kCardDepth = 3.0;
constexpr RtFloat kCardHalfWidth = 10.0;

char const* const kLogPath = "pathtracerambientdome.log";

std::string const kOffWarning =
    "gmanpathtracer: skipped 2 ambientlight(s): Option \"pathtracer\" \"ambient\" is \"none\".";
std::string const kInvalidWarning =
    "gmanpathtracer: Option \"pathtracer\" \"ambient\" must be \"dome\" or \"none\"; rendering the dome.";

using NamedOptions = std::vector<std::pair<std::string, GMANOptions::NamedOptionValue>>;

GMANOptions::NamedOptionValue text(std::string const& value) { return std::vector<std::string>{value}; }
GMANOptions::NamedOptionValue integer(RtInt value) { return std::vector<RtInt>{value}; }

struct AmbientPair {
  GMANLight first;
  GMANLight second;

  std::vector<GMANLight const*> listed() const { return {&first, &second, &first}; }
};

AmbientPair makePair() {
  return {
      GMANLight(GMAN_LIGHT_AMBIENT, GMANColor(RtFloat{0.6}, RtFloat{0.2}, RtFloat{0.1}), GMANPoint(), GMANVector()),
      GMANLight(GMAN_LIGHT_AMBIENT, GMANColor(RtFloat{0.1}, RtFloat{0.4}, RtFloat{0.7}), GMANPoint(), GMANVector())};
}

GMANColor const kFloorReflectance(RtFloat{0.8}, RtFloat{0.5}, RtFloat{0.3});
GMANColor const kOpaque(RtFloat{1.0}, RtFloat{1.0}, RtFloat{1.0});
GMANColor const kClear(RtFloat{0.0}, RtFloat{0.0}, RtFloat{0.0});

double expectedChannel(AmbientPair const& pair, int c) {
  return channel(kFloorReflectance, c) * (channel(pair.first.getCl(), c) + channel(pair.second.getCl(), c));
}

template <class Primitive>
void addSurface(gman::WorldBuilder& builder, gman::Owned<Primitive> primitive, GMANColor const& reflectance,
                GMANColor const& coverage, std::vector<GMANLight const*> const& lights) {
  auto appearance = gman::Appearance();
  appearance.shader = loadShader("matte", matteParams(RtFloat{1.0}));
  appearance.Cs = reflectance;
  appearance.Os = coverage;
  appearance.lights = lights;
  primitive->setAppearance(appearance);
  builder.add(std::move(primitive));
}

void addFloor(gman::WorldBuilder& builder, std::vector<GMANLight const*> const& lights) {
  addSurface(builder, buildFloor(), kFloorReflectance, kOpaque, lights);
}

void addCard(gman::WorldBuilder& builder, std::vector<GMANLight const*> const& lights) {
  auto const corners = std::vector<GMANPoint>{
      GMANPoint(-kCardHalfWidth, -kCardHalfWidth, kCardDepth), GMANPoint(-kCardHalfWidth, kCardHalfWidth, kCardDepth),
      GMANPoint(kCardHalfWidth, kCardHalfWidth, kCardDepth), GMANPoint(kCardHalfWidth, -kCardHalfWidth, kCardDepth)};
  addSurface(builder, gman::make<GMANRayPolygon>(corners, GMANParameterList()), kFloorReflectance, kClear, lights);
}

void addShell(gman::WorldBuilder& builder, std::vector<GMANLight const*> const& lights) {
  auto shell =
      gman::make<GMANRaySphere>(kShellRadius, -kShellRadius, kShellRadius, RtFloat{360.0}, GMANParameterList());
  addSurface(builder, std::move(shell), kFloorReflectance, kOpaque, lights);
}

gman::VSPerspective makeView(RtInt resolution) {
  auto const identity = GMANMatrix4();
  return gman::VSPerspective(resolution, resolution, squareScreenWindow(), identity, RtFloat{90.0}, RtFloat{0.5},
                             RtFloat{50.0});
}

std::string readFile(std::string const& path) {
  auto in = std::ifstream(path, std::ios::binary);
  auto contents = std::ostringstream();
  contents << in.rdbuf();
  return contents.str();
}

std::size_t countOccurrences(std::string const& haystack, std::string const& needle) {
  auto count = std::size_t{0};
  auto pos = std::string::size_type{0};
  while ((pos = haystack.find(needle, pos)) != std::string::npos) {
    ++count;
    pos += needle.size();
  }
  return count;
}

struct Frame {
  RtInt resolution;
  std::vector<GMANColor> pixels;
  std::string log;

  GMANColor const& at(int x, int y) const {
    return pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(resolution) + static_cast<std::size_t>(x)];
  }
};

Frame renderWorld(GMANWorld const& world, RtInt resolution, NamedOptions const& named) {
  auto options = GMANOptions();
  options.setFormat(resolution, resolution, RtFloat{1.0});
  options.setPixelSamples(RtFloat{1.0}, RtFloat{1.0});
  options.setPixelFilter(RiBoxFilter, RtFloat{1.0}, RtFloat{1.0});
  options.setPathtracerSamples(kPathSamples);
  for (auto const& [parameter, value] : named) {
    options.setNamedOption("pathtracer", parameter, value);
  }

  auto view = makeView(resolution);
  auto renderer = GMANPathtraceRenderer();
  auto frameBuffer = GMANFrameBuffer(resolution, resolution, options.getBackground());
  auto const attributes = GMANAttributes();

  std::remove(kLogPath);
  setLogFile(kLogPath);
  setScreenOutput(false);
  renderer.render(world, &frameBuffer, &view, options, attributes);
  setLogFile("/dev/null");
  setScreenOutput(true);

  auto frame = Frame{resolution, {}, readFile(kLogPath)};
  for (int y = 0; y < resolution; ++y) {
    for (int x = 0; x < resolution; ++x) {
      frame.pixels.push_back(frameBuffer.getPixel(x, y));
    }
  }
  return frame;
}

Frame renderFloor(AmbientPair const& pair, NamedOptions const& named) {
  auto builder = gman::WorldBuilder();
  addFloor(builder, pair.listed());
  const auto world = std::move(builder).freeze();
  return renderWorld(world, kFloorResolution, named);
}

bool isBlack(GMANColor const& color) {
  return color.getRed() == 0.0 && color.getGreen() == 0.0 && color.getBlue() == 0.0;
}

bool everyPixelBlack(Frame const& frame) {
  for (auto const& pixel : frame.pixels) {
    if (!isBlack(pixel)) {
      return false;
    }
  }
  return true;
}

bool samePixels(Frame const& a, Frame const& b) {
  if (a.pixels.size() != b.pixels.size()) {
    return false;
  }
  for (std::size_t i = 0; i < a.pixels.size(); ++i) {
    for (int c = 0; c < 3; ++c) {
      if (channel(a.pixels[i], c) != channel(b.pixels[i], c)) {
        return false;
      }
    }
  }
  return true;
}

void testOpenDome(AmbientPair const& pair, Frame const& frame) {
  auto view = makeView(kFloorResolution);
  auto measured = std::size_t{0};
  auto worstRelative = 0.0;
  for (int y = 0; y < kFloorResolution; ++y) {
    for (int x = 0; x < kFloorResolution; ++x) {
      if (!pixelMeasured(view, x, y)) {
        continue;
      }
      ++measured;
      for (int c = 0; c < 3; ++c) {
        const auto expected = expectedChannel(pair, c);
        worstRelative = std::fmax(worstRelative, std::fabs(channel(frame.at(x, y), c) - expected) / expected);
      }
    }
  }
  std::printf("open dome: %zu pixels measured, worst relative error %.3g\n", measured, worstRelative);
  check(measured >= kMinMeasuredPixels, "open dome: at least 400 pixels measured");
  check(worstRelative <= kRelativeTolerance,
        "open dome: every measured pixel reads reflectance times the summed ambient radiance, per channel");
  check(frame.log.find("ambientlight") == std::string::npos, "open dome: no log line names ambientlight");
}

void testBounded(AmbientPair const& pair, Frame const& frame) {
  auto worstExcess = 0.0;
  for (int y = 0; y < kFloorResolution; ++y) {
    for (int x = 0; x < kFloorResolution; ++x) {
      for (int c = 0; c < 3; ++c) {
        const auto expected = expectedChannel(pair, c);
        worstExcess = std::fmax(worstExcess, (channel(frame.at(x, y), c) - expected) / expected);
      }
    }
  }
  std::printf("bounded: worst relative excess over the dome's radiance %.3g\n", worstExcess);
  check(worstExcess <= kRelativeTolerance,
        "bounded: no pixel, the floor's far edge included, exceeds reflectance times the ambient radiance");
}

void testClearCard(AmbientPair const& pair) {
  auto builder = gman::WorldBuilder();
  addCard(builder, {&pair.first});
  const auto world = std::move(builder).freeze();
  auto const frame = renderWorld(world, kSmallResolution, {});
  check(everyPixelBlack(frame), "clear card: every pixel the card covers reads exactly 0");
}

void testEnclosed(AmbientPair const& pair) {
  auto builder = gman::WorldBuilder();
  addShell(builder, {&pair.first});
  const auto world = std::move(builder).freeze();
  auto const frame = renderWorld(world, kSmallResolution, {});
  check(everyPixelBlack(frame), "enclosed: every pixel inside the closed shell reads exactly 0");
}

void testOff(AmbientPair const& pair) {
  auto const frame = renderFloor(pair, {{"ambient", text("none")}});
  check(everyPixelBlack(frame), "off: every pixel reads exactly 0 under \"none\"");
  check(countOccurrences(frame.log, kOffWarning) == 1 && countOccurrences(frame.log, "ambientlight") == 1,
        "off: one warning names the two skipped ambientlights and the option");
}

void testInvalid(AmbientPair const& pair, Frame const& defaulted) {
  auto const bogus = renderFloor(pair, {{"ambient", text("bogus")}});
  check(countOccurrences(bogus.log, kInvalidWarning) == 1 &&
            countOccurrences(bogus.log, "Option \"pathtracer\" \"ambient\"") == 1,
        "invalid: a string other than \"dome\" or \"none\" warns once, naming the option");
  check(samePixels(bogus, defaulted), "invalid: a string other than \"dome\" or \"none\" renders the dome");

  auto const typed = renderFloor(pair, {{"ambient", integer(1)}});
  check(countOccurrences(typed.log, kInvalidWarning) == 1,
        "invalid: a value of another type warns once, naming the option");
  check(samePixels(typed, defaulted), "invalid: a value of another type renders the dome");
}

} // namespace

int main() {
  auto const pair = makePair();
  auto const defaulted = renderFloor(pair, {});

  testOpenDome(pair, defaulted);
  testBounded(pair, defaulted);
  testClearCard(pair);
  testEnclosed(pair);
  testOff(pair);
  testInvalid(pair, defaulted);

  return checkSummary(
      "ambientlight lights escaping scattered paths as a uniform dome and Option \"ambient\" governs it");
}
