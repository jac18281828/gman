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
 * terms, and Option "pathtracer" "string ambient" ["none"] skips ambientlight,
 * with a warning naming it and the count skipped.
 */

#include <cstdio>
#include <format>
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
constexpr std::size_t kMinMeasuredPixels = 400;

// Two lights: the sum of both terms.
void testTwoLights() {
  const auto lightA =
      GMANLight(GMAN_LIGHT_POINT, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(-1.5f, -2.0f, 7.0f), GMANVector());
  const auto lightB =
      GMANLight(GMAN_LIGHT_POINT, GMANColor(2.0f, 2.0f, 2.0f), GMANPoint(2.0f, -3.0f, 10.0f), GMANVector());
  std::vector<GMANLight const*> const lights = {&lightA, &lightB};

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

std::string skipWarning(std::size_t count) {
  return std::format("gmanpathtracer: skipped {} ambientlight(s): Option \"pathtracer\" \"ambient\" is \"none\".",
                     count);
}

// Option "pathtracer" "string ambient" ["none"] skips ambientlight: one warning
// names it and the count skipped.
void testAmbientLightSkipped() {
  std::string const logPath = "pathtracerdirectsum_ambient.log";
  std::remove(logPath.c_str());
  setLogFile(logPath.c_str());
  setScreenOutput(false);

  const auto ambient = GMANLight(GMAN_LIGHT_AMBIENT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(), GMANVector());
  std::vector<GMANLight const*> const lights = {&ambient};

  auto options = GMANOptions();
  options.setFormat(16, 16, 1.0f);
  options.setPixelSamples(1.0f, 1.0f);
  options.setPixelFilter(RiBoxFilter, 1.0f, 1.0f);
  options.setPathtracerSamples(kSamples);
  options.setNamedOption("pathtracer", "ambient", std::vector<std::string>{"none"});

  const auto identity = GMANMatrix4();
  auto viewingSys = gman::VSPerspective(16, 16, squareScreenWindow(), identity, 90.0f, 0.5f, 50.0f);

  std::shared_ptr<GMANSurfaceShader const> const shader = loadShader("matte", matteParams(1.0f));
  auto renderer = GMANPathtraceRenderer();
  auto builder = gman::WorldBuilder();
  auto floor = buildFloor();
  auto appearance = gman::Appearance();
  appearance.shader = shader;
  appearance.Cs = GMANColor(kReflectance, kReflectance, kReflectance);
  appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  appearance.lights = lights;
  floor->setAppearance(appearance);
  builder.add(std::move(floor));

  auto frameBuffer = GMANFrameBuffer(16, 16, options.getBackground());
  const auto attr = GMANAttributes();
  const auto world = std::move(builder).freeze();
  renderer.render(world, &frameBuffer, &viewingSys, options, attr);

  auto everyPixelBlack = true;
  for (int y = 0; y < 16; ++y) {
    for (int x = 0; x < 16; ++x) {
      GMANColor const p = frameBuffer.getPixel(x, y);
      if (p.getRed() != 0.0f || p.getGreen() != 0.0f || p.getBlue() != 0.0f) {
        everyPixelBlack = false;
      }
    }
  }
  check(everyPixelBlack, "ambientlight: every pixel is exactly black");
  check(renderer.droppedPathCount() == 0, "ambientlight: droppedPathCount() is 0");

  setLogFile("/dev/null");
  setScreenOutput(true);

  auto in1 = std::ifstream(logPath, std::ios::binary);
  auto contents1 = std::ostringstream();
  contents1 << in1.rdbuf();
  std::string const log1 = contents1.str();
  check(countOccurrences(log1, skipWarning(1)) == 1 && countOccurrences(log1, "ambientlight") == 1,
        "ambientlight: exactly one warning logs, naming ambientlight and the count 1");

  // Two ambient lights: one warning naming 2.
  std::remove(logPath.c_str());
  setLogFile(logPath.c_str());
  setScreenOutput(false);

  const auto ambient2 = GMANLight(GMAN_LIGHT_AMBIENT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(), GMANVector());
  std::vector<GMANLight const*> const twoAmbient = {&ambient, &ambient2};
  auto renderer2 = GMANPathtraceRenderer();
  auto builder2 = gman::WorldBuilder();
  auto floor2 = buildFloor();
  auto appearance2 = gman::Appearance();
  appearance2.shader = shader;
  appearance2.Cs = GMANColor(kReflectance, kReflectance, kReflectance);
  appearance2.Os = GMANColor(1.0f, 1.0f, 1.0f);
  appearance2.lights = twoAmbient;
  floor2->setAppearance(appearance2);
  builder2.add(std::move(floor2));

  auto frameBuffer2 = GMANFrameBuffer(16, 16, options.getBackground());
  const auto world2 = std::move(builder2).freeze();
  renderer2.render(world2, &frameBuffer2, &viewingSys, options, attr);

  setLogFile("/dev/null");
  setScreenOutput(true);

  auto in2 = std::ifstream(logPath, std::ios::binary);
  auto contents2 = std::ostringstream();
  contents2 << in2.rdbuf();
  std::string const log2 = contents2.str();
  check(countOccurrences(log2, skipWarning(2)) == 1 && countOccurrences(log2, "ambientlight") == 1,
        "ambientlight: two ambient lights log exactly one warning naming the count 2");
}

} // namespace

int main() {
  testTwoLights();
  testAmbientLightSkipped();

  return checkSummary(
      "next-event estimation on the floor scene sums two lights' own terms, and ambient \"none\" skips ambientlight");
}
