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
 * leaves a floor under an ambientlight reading Ka * Cs * L.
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
  renderAndCollectResiduals(lights, residuals, expected, measured, dropped);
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

// Renders the floor under one ambientlight into frameBuffer, with the removed
// Option "pathtracer" "string ambient" set when setRemovedOption holds, and
// answers what the render logged.
std::string renderFloorUnderAmbient(bool setRemovedOption, GMANFrameBuffer& frameBuffer, std::size_t& dropped) {
  std::remove(kLogPath.c_str());
  setLogFile(kLogPath.c_str());
  setScreenOutput(false);

  const auto ambient = GMANLight(GMAN_LIGHT_AMBIENT, GMANColor(kAmbientRadiance, kAmbientRadiance, kAmbientRadiance),
                                 GMANPoint(), GMANVector());

  auto options = GMANOptions();
  options.setFormat(kFloorResolution, kFloorResolution, 1.0f);
  options.setPixelSamples(1.0f, 1.0f);
  options.setPixelFilter(RiBoxFilter, 1.0f, 1.0f);
  options.setPathtracerSamples(kSamples);
  if (setRemovedOption) {
    options.setNamedOption("pathtracer", "ambient", std::vector<std::string>{"none"});
  }

  auto viewingSys =
      gman::VSPerspective(kFloorResolution, kFloorResolution, squareScreenWindow(), GMANMatrix4(), 90.0f, 0.5f, 50.0f);

  auto floor = buildFloor();
  auto appearance = gman::Appearance();
  appearance.shader = loadShader("matte", matteParams(1.0f));
  appearance.Cs = GMANColor(kReflectance, kReflectance, kReflectance);
  appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  appearance.lights = {&ambient};
  floor->setAppearance(appearance);
  auto builder = gman::WorldBuilder();
  builder.add(std::move(floor));
  const auto world = std::move(builder).freeze();

  auto renderer = GMANPathtraceRenderer();
  renderer.render(world, &frameBuffer, &viewingSys, options, GMANAttributes());
  dropped = renderer.droppedPathCount();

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

  auto viewingSys =
      gman::VSPerspective(kFloorResolution, kFloorResolution, squareScreenWindow(), GMANMatrix4(), 90.0f, 0.5f, 50.0f);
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

} // namespace

int main() {
  testTwoLights();
  testRemovedAmbientOption();

  return checkSummary(
      "next-event estimation on the floor scene sums two lights' own terms, and the removed ambient option "
      "warns once and changes nothing");
}
