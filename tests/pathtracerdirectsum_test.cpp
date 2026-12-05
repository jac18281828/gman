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
 * Next-event estimation on the floor scene: two point lights sum their own
 * terms, and the removed Option "pathtracer" "string ambient" warns once and
 * leaves a floor under an ambientlight reading Ka * Cs * L, and a floor under
 * no ambient light renders as under a dark ambientlight while a lit one adds
 * Ka * Cs * L.
 */

#include <cmath>
#include <cstdio>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanattributes.h"
#include "gmanframebuffer.h"
#include "gmanlightsourcemgr.h"
#include "gmanlog.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanpathtracerenderer.h"
#include "gmanpoint.h"
#include "gmanraypolygon.h"
#include "gmanvector.h"
#include "gmanvsperspective.h"
#include "gmanworld.h"
#include "pathtracerscene.h"
#include "ri.h"

namespace {

constexpr RtFloat kReflectance = 0.5f; // Kd = 1, Cs = 0.5
constexpr RtInt kSamples = 64;
constexpr RtInt kFloorResolution = 41;
constexpr RtFloat kAmbientRadiance = 1.0f;
constexpr double kExpectedFloor = static_cast<double>(kReflectance * kAmbientRadiance);
constexpr double kRelativeTolerance = 1e-5;
constexpr std::size_t kMinMeasuredPixels = 400;

// Two lights: the sum of both terms.
void testTwoLights() {
  const auto lightA =
      GMANLight(GMAN_LIGHT_POINT, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(-1.5f, -2.0f, 7.0f), GMANVector());
  const auto lightB =
      GMANLight(GMAN_LIGHT_POINT, GMANColor(2.0f, 2.0f, 2.0f), GMANPoint(2.0f, -3.0f, 10.0f), GMANVector());
  const auto lights = std::vector<GMANLight const*>{&lightA, &lightB};

  std::vector<double> residuals[3];
  std::vector<double> expected[3];
  auto measured = std::size_t{0};
  auto dropped = std::size_t{0};
  renderAndCollectResiduals(lights, kDirectResolution, residuals, expected, measured, dropped);
  check(dropped == 0, "two lights: droppedPathCount() is 0");

  check(measured >= kMinMeasuredPixels, "two lights: at least 400 pixels measured");
  checkResiduals(residuals, expected, 1e-4, "two lights");
}

// Counts non-overlapping occurrences of needle in haystack.
std::size_t countOccurrences(std::string const& haystack, std::string const& needle) {
  auto count = std::size_t{0};
  auto pos = std::size_t{0};
  while ((pos = haystack.find(needle, pos)) != std::string::npos) {
    ++count;
    pos += needle.size();
  }
  return count;
}

std::string const kRemovedWarning = "gmanpathtracer: Option \"pathtracer\" \"ambient\" is removed; an ambientlight "
                                    "renders as the shader's ambient term.";
std::string const kLogPath = "pathtracerdirectsum_ambient.log";

gman::VSPerspective floorView() {
  return gman::VSPerspective(kFloorResolution, kFloorResolution, squareScreenWindow(), GMANMatrix4(), 90.0f, 0.5f,
                             50.0f);
}

GMANOptions floorOptions() {
  auto options = GMANOptions();
  options.setFormat(kFloorResolution, kFloorResolution, 1.0f);
  options.setPixelSamples(1.0f, 1.0f);
  options.setPixelFilter(RiBoxFilter, 1.0f, 1.0f);
  options.setPathtracerSamples(kSamples);
  return options;
}

GMANLight ambientLight(RtFloat radiance) {
  return GMANLight(GMAN_LIGHT_AMBIENT, GMANColor(radiance, radiance, radiance), GMANPoint(), GMANVector());
}

// Renders the floor lit by lights into frameBuffer and answers the paths the
// render dropped.
std::size_t renderFloorUnder(std::vector<GMANLight const*> const& lights, GMANOptions const& options,
                             GMANFrameBuffer& frameBuffer) {
  auto viewingSys = floorView();

  auto floor = buildFloor();
  auto appearance = gman::Appearance();
  appearance.shader = loadShader("matte", matteParams(1.0f));
  appearance.Cs = GMANColor(kReflectance, kReflectance, kReflectance);
  appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  appearance.lights = lights;
  floor->setAppearance(appearance);
  auto builder = gman::WorldBuilder();
  builder.add(std::move(floor));
  const auto world = std::move(builder).freeze();

  auto renderer = GMANPathtraceRenderer();
  renderer.render(world, &frameBuffer, &viewingSys, options, GMANAttributes());
  return renderer.droppedPathCount();
}

// Renders the floor under one ambientlight into frameBuffer, with the removed
// Option "pathtracer" "string ambient" set when setRemovedOption holds, and
// answers what the render logged.
std::string renderFloorUnderAmbient(bool setRemovedOption, GMANFrameBuffer& frameBuffer, std::size_t& dropped) {
  std::remove(kLogPath.c_str());
  setLogFile(kLogPath.c_str());
  setScreenOutput(false);

  const auto ambient = ambientLight(kAmbientRadiance);
  auto options = floorOptions();
  if (setRemovedOption) {
    options.setNamedOption("pathtracer", "ambient", std::vector<std::string>{"none"});
  }
  dropped = renderFloorUnder({&ambient}, options, frameBuffer);

  setLogFile("/dev/null");
  setScreenOutput(true);

  auto in = std::ifstream(kLogPath, std::ios::binary);
  auto contents = std::ostringstream();
  contents << in.rdbuf();
  return contents.str();
}

// The removed Option "pathtracer" "string ambient" logs one warning naming it
// and changes no pixel; a floor under an ambientlight reads Ka * Cs * L either
// way.
void testRemovedAmbientOption() {
  auto without = GMANFrameBuffer(kFloorResolution, kFloorResolution, GMANColor(0.0f, 0.0f, 0.0f));
  auto with = GMANFrameBuffer(kFloorResolution, kFloorResolution, GMANColor(0.0f, 0.0f, 0.0f));
  auto droppedWithout = std::size_t{0};
  auto droppedWith = std::size_t{0};
  const auto logWithout = renderFloorUnderAmbient(false, without, droppedWithout);
  const auto logWith = renderFloorUnderAmbient(true, with, droppedWith);
  check(droppedWithout == 0 && droppedWith == 0, "ambientlight: droppedPathCount() is 0");
  check(logWithout.find("\"ambient\"") == std::string::npos, "ambientlight: no warning logs without the option");
  check(countOccurrences(logWith, kRemovedWarning) == 1 && countOccurrences(logWith, "ambientlight") == 1,
        "ambientlight: the removed option logs exactly one warning, naming it");

  auto viewingSys = floorView();
  auto measured = std::size_t{0};
  auto identical = true;
  auto worstError = 0.0;
  for (auto y = 0; y < kFloorResolution; ++y) {
    for (auto x = 0; x < kFloorResolution; ++x) {
      if (!pixelMeasured(viewingSys, x, y)) {
        continue;
      }
      ++measured;
      for (auto c = 0; c < 3; ++c) {
        identical = identical && channel(with.getPixel(x, y), c) == channel(without.getPixel(x, y), c);
        const auto error = std::fabs(channel(with.getPixel(x, y), c) - kExpectedFloor) / kExpectedFloor;
        worstError = std::fmax(worstError, error);
      }
    }
  }
  std::printf("removed option: %zu pixels measured, worst relative error %.3g\n", measured, worstError);
  check(measured >= kMinMeasuredPixels, "ambientlight: at least 400 pixels measured");
  check(identical, "ambientlight: the removed option changes no pixel");
  check(worstError <= kRelativeTolerance, "ambientlight: every measured pixel reads Ka * Cs * L");
}

// A scene holding no ambient light skips the ambient walk and renders the
// pixels it renders under an ambientlight of radiance 0, whose walk adds
// nothing; a scene holding one reads the shader's ambient term on top of the
// same direct light.
void testSceneWithoutAmbientLight() {
  const auto point =
      GMANLight(GMAN_LIGHT_POINT, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(-1.5f, -2.0f, 7.0f), GMANVector());
  const auto dark = ambientLight(0.0f);
  const auto lit = ambientLight(kAmbientRadiance);
  const auto options = floorOptions();
  auto direct = GMANFrameBuffer(kFloorResolution, kFloorResolution, GMANColor(0.0f, 0.0f, 0.0f));
  auto darkAmbient = GMANFrameBuffer(kFloorResolution, kFloorResolution, GMANColor(0.0f, 0.0f, 0.0f));
  auto litAmbient = GMANFrameBuffer(kFloorResolution, kFloorResolution, GMANColor(0.0f, 0.0f, 0.0f));
  const auto dropped = renderFloorUnder({&point}, options, direct) +
                       renderFloorUnder({&point, &dark}, options, darkAmbient) +
                       renderFloorUnder({&point, &lit}, options, litAmbient);
  check(dropped == 0, "no ambient light: droppedPathCount() is 0");

  auto viewingSys = floorView();
  auto measured = std::size_t{0};
  auto identical = true;
  auto worstError = 0.0;
  for (auto y = 0; y < kFloorResolution; ++y) {
    for (auto x = 0; x < kFloorResolution; ++x) {
      for (auto c = 0; c < 3; ++c) {
        identical = identical && channel(direct.getPixel(x, y), c) == channel(darkAmbient.getPixel(x, y), c);
      }
      if (!pixelMeasured(viewingSys, x, y)) {
        continue;
      }
      ++measured;
      for (auto c = 0; c < 3; ++c) {
        const auto added = channel(litAmbient.getPixel(x, y), c) - channel(direct.getPixel(x, y), c);
        worstError = std::fmax(worstError, std::fabs(added - kExpectedFloor) / kExpectedFloor);
      }
    }
  }
  std::printf("no ambient light: %zu pixels measured, worst relative error of the ambient term %.3g\n", measured,
              worstError);
  check(measured >= kMinMeasuredPixels, "no ambient light: at least 400 pixels measured");
  check(identical, "no ambient light: the skipped walk changes no pixel");
  check(worstError <= kRelativeTolerance, "no ambient light: an ambientlight still adds Ka * Cs * L");
}

} // namespace

int main() {
  testTwoLights();
  testRemovedAmbientOption();
  testSceneWithoutAmbientLight();

  return checkSummary(
      "next-event estimation on the floor scene sums two lights' own terms, the removed ambient option warns "
      "once and changes nothing, and a scene without an ambient light renders as one with a dark one");
}
