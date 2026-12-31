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
 * The sample buffer's own frame-level invariants: an empty scene escapes to
 * the background at every pixel; the floor scene under no light reads its
 * reflectance times the background exactly, a zero-variance case for a
 * Lambert lobe under a constant environment; coverage weights color and
 * alpha by Os; a camera path capped by pass-throughs alone reads opaque;
 * depth and antialiasing read the geometric hit each pixel's cell carries; a
 * repeat and a crop reproduce a render bit for bit; an unresolvable indirect
 * pass changes nothing but the log; a non-finite escape drops its own
 * path without darkening the image by more than its own share; and one
 * renderer over several frames gives the depths of the last frame it built
 * samples for.
 */

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanattributes.h"
#include "gmanerror.h"
#include "gmanframebuffer.h"
#include "gmanlightsourcemgr.h"
#include "gmanlog.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpathtracerenderer.h"
#include "gmanpoint.h"
#include "gmanprimitivefactory.h"
#include "gmanrayoccluder.h"
#include "gmanraypolygon.h"
#include "gmanraysphere.h"
#include "gmanvector.h"
#include "gmanvsperspective.h"
#include "gmanworld.h"
#include "maketransform.h"
#include "pathtracerscene.h"
#include "ri.h"
#include "samplingstats.h"

namespace {

static_assert(!std::is_copy_constructible_v<GMANPathtraceRenderer> && !std::is_copy_assignable_v<GMANPathtraceRenderer>,
              "a file that includes the renderer's header must not need its code");

constexpr int kDefaultSamples = 16;
GMANColor const kDefaultBackground(0.2f, 0.4f, 0.6f);

constexpr int kFloorRes = 81;
constexpr std::size_t kMinMeasuredPixels = 400;
// The samples are jittered within their pixel, so the nearest hit of the
// centre pixel lies a little behind the near point of a sphere.
constexpr RtFloat kCentreTolerance = 0.1f;

bool colorExactly(GMANColor const& a, GMANColor const& b) {
  return a.getRed() == b.getRed() && a.getGreen() == b.getGreen() && a.getBlue() == b.getBlue();
}

// A pixel whose cell's four corner rays all point away from the floor
// plane (a positive y direction), so no ray through it ever meets the
// floor at all.
bool pixelClearsAbove(gman::VSPerspective& viewingSys, int px, int py) {
  for (int dy = 0; dy <= 1; ++dy) {
    for (int dx = 0; dx <= 1; ++dx) {
      const auto corner = viewingSys.cameraRay((RtFloat)(px + dx), (RtFloat)(py + dy));
      if (!(corner.getDirection().getY() > 0.0f)) {
        return false;
      }
    }
  }
  return true;
}

GMANWorld buildFloorWorld(GMANColor const& cs, GMANColor const& os, std::vector<GMANLight const*> const& lights) {
  auto builder = gman::WorldBuilder();
  auto floor = buildFloor();
  auto appearance = gman::Appearance();
  appearance.shader = loadShader("matte", matteParams(1.0f));
  appearance.Cs = cs;
  appearance.Os = os;
  appearance.lights = lights;
  floor->setAppearance(appearance);
  builder.add(std::move(floor));
  const auto world = std::move(builder).freeze();
  return world;
}

std::string readFile(std::string const& path) {
  auto in = std::ifstream(path, std::ios::binary);
  auto contents = std::ostringstream();
  contents << in.rdbuf();
  return contents.str();
}

// Escape: an empty scene.
void checkEscape() {
  constexpr int kRes = 16;
  auto options = GMANOptions();
  options.setFormat(kRes, kRes, 1.0f);
  options.setPixelSamples(1.0f, 1.0f);
  options.setPixelFilter(RiBoxFilter, 1.0f, 1.0f);
  options.setPathtracerSamples(kDefaultSamples);
  options.setBackground(kDefaultBackground);

  const auto identity = GMANMatrix4();
  auto viewingSys = gman::VSPerspective(kRes, kRes, squareScreenWindow(), identity, 90.0f, 0.5f, 50.0f);

  auto renderer = GMANPathtraceRenderer();
  auto builder = gman::WorldBuilder();
  auto frameBuffer = GMANFrameBuffer(kRes, kRes, options.getBackground());
  const auto attr = GMANAttributes();
  const auto world = std::move(builder).freeze();
  renderer.render(world, &frameBuffer, &viewingSys, options, attr);

  auto everyPixelBackground = true;
  auto everyAlphaZero = true;
  auto everyDepthInfinite = true;
  for (int y = 0; y < kRes; ++y) {
    for (int x = 0; x < kRes; ++x) {
      if (!colorExactly(frameBuffer.getPixel(x, y), kDefaultBackground)) {
        everyPixelBackground = false;
      }
      const auto a = frameBuffer.getAlpha(x, y);
      if (a.getRed() != 0.0f || a.getGreen() != 0.0f || a.getBlue() != 0.0f) {
        everyAlphaZero = false;
      }
      if (renderer.getDepth(x, y) != RI_INFINITY) {
        everyDepthInfinite = false;
      }
    }
  }
  check(everyPixelBackground, "escape: every pixel equals B exactly");
  check(everyAlphaZero, "escape: every alpha is 0");
  check(everyDepthInfinite, "escape: every depth is RI_INFINITY");
}

// The environment: the floor scene under no light.
void checkEnvironment() {
  const auto reflectance = RtFloat{0.5f};
  const auto noLights = std::vector<GMANLight const*>();
  auto renderer = GMANPathtraceRenderer();
  const auto world =
      buildFloorWorld(GMANColor(reflectance, reflectance, reflectance), GMANColor(1.0f, 1.0f, 1.0f), noLights);

  auto options = GMANOptions();
  options.setFormat(kFloorRes, kFloorRes, 1.0f);
  options.setPixelSamples(1.0f, 1.0f);
  options.setPixelFilter(RiBoxFilter, 1.0f, 1.0f);
  options.setPathtracerSamples(kDefaultSamples);
  options.setBackground(kDefaultBackground);

  const auto identity = GMANMatrix4();
  auto viewingSys = gman::VSPerspective(kFloorRes, kFloorRes, squareScreenWindow(), identity, 90.0f, 0.5f, 50.0f);

  auto frameBuffer = GMANFrameBuffer(kFloorRes, kFloorRes, options.getBackground());
  const auto attr = GMANAttributes();
  renderer.render(world, &frameBuffer, &viewingSys, options, attr);

  const auto expected =
      GMANColor(reflectance * kDefaultBackground.getRed(), reflectance * kDefaultBackground.getGreen(),
                reflectance * kDefaultBackground.getBlue());

  std::vector<double> residuals[3];
  auto measured = std::size_t{0};
  for (int py = 0; py < kFloorRes; ++py) {
    for (int px = 0; px < kFloorRes; ++px) {
      if (!pixelMeasured(viewingSys, px, py)) {
        continue;
      }
      ++measured;
      const auto p = frameBuffer.getPixel(px, py);
      for (int c = 0; c < 3; ++c) {
        residuals[c].push_back(channel(p, c) - channel(expected, c));
      }
    }
  }
  check(measured >= kMinMeasuredPixels, "environment: at least 400 pixels measured");

  char const* const channelName[3] = {"red", "green", "blue"};
  for (int c = 0; c < 3; ++c) {
    const auto stat = meanStderr(residuals[c]);
    checkNear(stat.mean, 0.0, stat.stderrOfMean, 1e-5,
              std::string("environment: the ") + channelName[c] + " channel's residual mean is within 5 sigma of 0");
  }

  auto foundClearPixel = false;
  for (int py = 0; py < kFloorRes && !foundClearPixel; ++py) {
    for (int px = 0; px < kFloorRes && !foundClearPixel; ++px) {
      if (!pixelClearsAbove(viewingSys, px, py)) {
        continue;
      }
      foundClearPixel = true;
      check(colorExactly(frameBuffer.getPixel(px, py), kDefaultBackground),
            "environment: a pixel whose cell misses the floor equals B exactly");
      const auto a = frameBuffer.getAlpha(px, py);
      check(a.getRed() == 0.0f && a.getGreen() == 0.0f && a.getBlue() == 0.0f, "environment: that pixel's alpha is 0");
    }
  }
  check(foundClearPixel, "environment setup: a pixel clearing the floor entirely exists");
}

// Shared coverage-case renderer and residual check.
void renderAndCheckCoverage(GMANColor const& cs, GMANColor const& os, std::vector<GMANLight const*> const& lights,
                            GMANColor const& background, GMANColor const& expectedColor, GMANColor const& expectedAlpha,
                            double colorFloor, std::string const& label) {
  auto renderer = GMANPathtraceRenderer();
  const auto world = buildFloorWorld(cs, os, lights);

  auto options = GMANOptions();
  options.setFormat(kFloorRes, kFloorRes, 1.0f);
  options.setPixelSamples(1.0f, 1.0f);
  options.setPixelFilter(RiBoxFilter, 1.0f, 1.0f);
  options.setPathtracerSamples(kDefaultSamples);
  options.setBackground(background);

  const auto identity = GMANMatrix4();
  auto viewingSys = gman::VSPerspective(kFloorRes, kFloorRes, squareScreenWindow(), identity, 90.0f, 0.5f, 50.0f);

  auto frameBuffer = GMANFrameBuffer(kFloorRes, kFloorRes, options.getBackground());
  const auto attr = GMANAttributes();
  renderer.render(world, &frameBuffer, &viewingSys, options, attr);

  std::vector<double> colorResiduals[3];
  std::vector<double> alphaResiduals[3];
  auto measured = std::size_t{0};
  for (int py = 0; py < kFloorRes; ++py) {
    for (int px = 0; px < kFloorRes; ++px) {
      if (!pixelMeasured(viewingSys, px, py)) {
        continue;
      }
      ++measured;
      const auto p = frameBuffer.getPixel(px, py);
      const auto a = frameBuffer.getAlpha(px, py);
      for (int c = 0; c < 3; ++c) {
        colorResiduals[c].push_back(channel(p, c) - channel(expectedColor, c));
        alphaResiduals[c].push_back(channel(a, c) - channel(expectedAlpha, c));
      }
    }
  }
  check(measured >= kMinMeasuredPixels, label + ": at least 400 pixels measured");
  check(renderer.droppedPathCount() == 0, label + ": droppedPathCount() is 0");

  char const* const channelName[3] = {"red", "green", "blue"};
  for (int c = 0; c < 3; ++c) {
    const auto colorStat = meanStderr(colorResiduals[c]);
    checkNear(colorStat.mean, 0.0, colorStat.stderrOfMean, colorFloor,
              label + ": the " + channelName[c] + " channel's colour residual is within 5 sigma of 0");
    const auto alphaStat = meanStderr(alphaResiduals[c]);
    checkNear(alphaStat.mean, 0.0, alphaStat.stderrOfMean, colorFloor,
              label + ": the " + channelName[c] + " channel's alpha residual is within 5 sigma of 0");
  }
}

// Coverage: unlit, then lit and coloured.
void checkCoverageUnlit() {
  const auto noLights = std::vector<GMANLight const*>();
  const auto os = GMANColor(0.25f, 0.25f, 0.25f);
  const auto expectedColor = GMANColor(0.75f * kDefaultBackground.getRed(), 0.75f * kDefaultBackground.getGreen(),
                                       0.75f * kDefaultBackground.getBlue());
  renderAndCheckCoverage(GMANColor(0.0f, 0.0f, 0.0f), os, noLights, kDefaultBackground, expectedColor, os, 1e-4,
                         "coverage unlit");
}

void checkCoverageLitAndColoured() {
  const auto distant =
      GMANLight(GMAN_LIGHT_DISTANT, GMANColor(0.8f, 0.8f, 0.8f), GMANPoint(), GMANVector(0.0f, -1.0f, 0.0f));
  const auto lights = std::vector<GMANLight const*>{&distant};
  const auto os = GMANColor(0.1f, 0.25f, 0.5f);
  const auto black = GMANColor(0.0f, 0.0f, 0.0f);
  const auto expectedColor = GMANColor(0.4f * os.getRed(), 0.4f * os.getGreen(), 0.4f * os.getBlue());
  renderAndCheckCoverage(GMANColor(0.5f, 0.5f, 0.5f), os, lights, black, expectedColor, os, 1e-4,
                         "coverage lit and coloured");
}

// A camera path stacking more Os-0 layers than the pass-through cap allows
// ends without ever scattering or escaping to the background; its coverage
// estimate reads fully opaque, as every non-escaping ending does.
void checkCappedCameraPath() {
  constexpr int kRes = 8;
  constexpr int kLayers = gman::kMaxCompositeLayers + 1;

  auto renderer = GMANPathtraceRenderer();
  auto builder = gman::WorldBuilder();
  for (int layer = 0; layer < kLayers; ++layer) {
    const auto z = (RtFloat)(layer + 1);
    const auto verts = std::vector<GMANPoint>{GMANPoint(-100.0f, -100.0f, z), GMANPoint(-100.0f, 100.0f, z),
                                              GMANPoint(100.0f, 100.0f, z), GMANPoint(100.0f, -100.0f, z)};
    auto wall = gman::make<GMANRayPolygon>(verts, GMANParameterList());
    auto appearance = gman::Appearance();
    appearance.shader = loadShader("matte", matteParams(1.0f));
    appearance.Cs = GMANColor(0.5f, 0.5f, 0.5f);
    appearance.Os = GMANColor(0.0f, 0.0f, 0.0f);
    wall->setAppearance(appearance);
    builder.add(std::move(wall));
  }

  auto options = GMANOptions();
  options.setFormat(kRes, kRes, 1.0f);
  options.setPixelSamples(1.0f, 1.0f);
  options.setPixelFilter(RiBoxFilter, 1.0f, 1.0f);
  options.setPathtracerSamples(kDefaultSamples);

  const auto identity = GMANMatrix4();
  auto viewingSys = gman::VSPerspective(kRes, kRes, squareScreenWindow(), identity, 90.0f, 0.5f, 50.0f);

  auto frameBuffer = GMANFrameBuffer(kRes, kRes, options.getBackground());
  const auto attr = GMANAttributes();
  const auto world = std::move(builder).freeze();
  renderer.render(world, &frameBuffer, &viewingSys, options, attr);

  const auto black = GMANColor(0.0f, 0.0f, 0.0f);
  auto everyAlphaOne = true;
  auto everyPixelBlack = true;
  for (int y = 0; y < kRes; ++y) {
    for (int x = 0; x < kRes; ++x) {
      const auto a = frameBuffer.getAlpha(x, y);
      if (a.getRed() != 1.0f || a.getGreen() != 1.0f || a.getBlue() != 1.0f) {
        everyAlphaOne = false;
      }
      if (!colorExactly(frameBuffer.getPixel(x, y), black)) {
        everyPixelBlack = false;
      }
    }
  }
  check(everyAlphaOne, "capped camera path: every alpha is 1");
  check(everyPixelBlack, "capped camera path: every pixel is black");
}

// Depth: a wall filling the frame.
void checkDepth() {
  constexpr int kRes = 16;
  constexpr RtFloat kZ = 5.0f;
  const auto verts = std::vector<GMANPoint>{GMANPoint(-10.0f, -10.0f, kZ), GMANPoint(-10.0f, 10.0f, kZ),
                                            GMANPoint(10.0f, 10.0f, kZ), GMANPoint(10.0f, -10.0f, kZ)};
  auto wall = gman::make<GMANRayPolygon>(verts, GMANParameterList());
  auto appearance = gman::Appearance();
  appearance.shader = loadShader("matte", matteParams(1.0f));
  appearance.Cs = GMANColor(0.5f, 0.5f, 0.5f);
  appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  wall->setAppearance(appearance);

  auto renderer = GMANPathtraceRenderer();
  auto builder = gman::WorldBuilder();
  builder.add(std::move(wall));

  auto options = GMANOptions();
  options.setFormat(kRes, kRes, 1.0f);
  options.setPixelSamples(1.0f, 1.0f);
  options.setPixelFilter(RiBoxFilter, 1.0f, 1.0f);
  options.setPathtracerSamples(kDefaultSamples);

  const auto identity = GMANMatrix4();
  auto viewingSys = gman::VSPerspective(kRes, kRes, squareScreenWindow(), identity, 90.0f, 0.5f, 50.0f);

  auto frameBuffer = GMANFrameBuffer(kRes, kRes, options.getBackground());
  const auto attr = GMANAttributes();
  const auto world = std::move(builder).freeze();
  renderer.render(world, &frameBuffer, &viewingSys, options, attr);

  auto everyDepthNear = true;
  auto everyAlphaOne = true;
  for (int y = 0; y < kRes; ++y) {
    for (int x = 0; x < kRes; ++x) {
      if (std::fabs(renderer.getDepth(x, y) - kZ) > 1e-4f) {
        everyDepthNear = false;
      }
      const auto a = frameBuffer.getAlpha(x, y);
      if (a.getRed() != 1.0f || a.getGreen() != 1.0f || a.getBlue() != 1.0f) {
        everyAlphaOne = false;
      }
    }
  }
  check(everyDepthNear, "depth: every getDepth is 5 within 1e-4");
  check(everyAlphaOne, "depth: every alpha is 1");
}

// Antialiasing: a slanted edge's own column.
void checkAntialiasing() {
  constexpr int kRes = 41;
  static_assert(kRes >= 16, "the edge column must measure over at least 16 pixels");
  constexpr int kX0 = kRes / 2;
  constexpr RtFloat kZ0 = 10.0f;
  const auto ndcEdge = -1.0f + 2.0f * ((RtFloat)kX0 + 0.3f) / (RtFloat)kRes;
  const auto xEdge = ndcEdge * kZ0;

  const auto verts =
      std::vector<GMANPoint>{GMANPoint(xEdge, -100.0f, kZ0), GMANPoint(xEdge, 100.0f, kZ0),
                             GMANPoint(xEdge + 100.0f, 100.0f, kZ0), GMANPoint(xEdge + 100.0f, -100.0f, kZ0)};
  auto wall = gman::make<GMANRayPolygon>(verts, GMANParameterList());
  auto appearance = gman::Appearance();
  appearance.shader = loadShader("matte", matteParams(1.0f));
  appearance.Cs = GMANColor(0.5f, 0.5f, 0.5f);
  appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  wall->setAppearance(appearance);

  auto renderer = GMANPathtraceRenderer();
  auto builder = gman::WorldBuilder();
  builder.add(std::move(wall));

  auto options = GMANOptions();
  options.setFormat(kRes, kRes, 1.0f);
  options.setPixelSamples(1.0f, 1.0f);
  options.setPixelFilter(RiBoxFilter, 1.0f, 1.0f);
  options.setPathtracerSamples(kDefaultSamples);

  const auto identity = GMANMatrix4();
  auto viewingSys = gman::VSPerspective(kRes, kRes, squareScreenWindow(), identity, 90.0f, 0.5f, 50.0f);

  auto frameBuffer = GMANFrameBuffer(kRes, kRes, options.getBackground());
  const auto attr = GMANAttributes();
  const auto world = std::move(builder).freeze();
  renderer.render(world, &frameBuffer, &viewingSys, options, attr);

  auto alphaValues = std::vector<double>();
  for (int y = 0; y < kRes; ++y) {
    const auto a = frameBuffer.getAlpha(kX0, y);
    alphaValues.push_back((double)a.getRed());
  }

  const auto stat = meanStderr(alphaValues);
  checkNear(stat.mean, 0.7, stat.stderrOfMean, 1.0 / (double)kDefaultSamples,
            "antialiasing: the edge column's mean alpha is within 5 sigma of 0.7");
}

// The two-point-light floor scene several checks below share, at a smaller
// format so they fit within the debug gate's own time bound; they compare
// renders with each other.
void buildTwoLightScene(gman::WorldBuilder& builder, std::vector<GMANLight const*>& lightsOut,
                        GMANLight const*& firstLight, GMANLight const*& secondLight) {
  static GMANLight const light1(GMAN_LIGHT_POINT, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(-1.5f, -2.0f, 7.0f),
                                GMANVector());
  static GMANLight const light2(GMAN_LIGHT_POINT, GMANColor(2.0f, 2.0f, 2.0f), GMANPoint(2.0f, -3.0f, 10.0f),
                                GMANVector());
  static std::shared_ptr<GMANSurfaceShader const> const shader = loadShader("matte", matteParams(1.0f));
  firstLight = &light1;
  secondLight = &light2;
  lightsOut = {&light1, &light2};
  auto floor = buildFloor();
  auto appearance = gman::Appearance();
  appearance.shader = shader;
  appearance.Cs = GMANColor(0.5f, 0.5f, 0.5f);
  appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  appearance.lights = lightsOut;
  floor->setAppearance(appearance);
  builder.add(std::move(floor));
}

constexpr int kRepeatRes = 41;
constexpr int kRepeatSamples = 16;

GMANOptions twoLightOptions() {
  auto options = GMANOptions();
  options.setFormat(kRepeatRes, kRepeatRes, 1.0f);
  options.setPixelSamples(1.0f, 1.0f);
  options.setPixelFilter(RiBoxFilter, 1.0f, 1.0f);
  options.setPathtracerSamples(kRepeatSamples);
  return options;
}

bool framesMatch(GMANFrameBuffer const& a, GMANFrameBuffer const& b, int width, int height) {
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      if (!colorExactly(a.getPixel(x, y), b.getPixel(x, y))) {
        return false;
      }
      const auto aa = a.getAlpha(x, y);
      const auto ba = b.getAlpha(x, y);
      if (aa.getRed() != ba.getRed() || aa.getGreen() != ba.getGreen() || aa.getBlue() != ba.getBlue()) {
        return false;
      }
    }
  }
  return true;
}

// Repeat: the same scene rendered twice.
void checkRepeat() {
  const auto identity = GMANMatrix4();
  auto viewingSysA = gman::VSPerspective(kRepeatRes, kRepeatRes, squareScreenWindow(), identity, 90.0f, 0.5f, 50.0f);
  auto viewingSysB = gman::VSPerspective(kRepeatRes, kRepeatRes, squareScreenWindow(), identity, 90.0f, 0.5f, 50.0f);

  auto rendererA = GMANPathtraceRenderer();
  auto builderA = gman::WorldBuilder();
  auto lightsA = std::vector<GMANLight const*>();
  GMANLight const *l1a, *l2a;
  buildTwoLightScene(builderA, lightsA, l1a, l2a);

  auto rendererB = GMANPathtraceRenderer();
  auto builderB = gman::WorldBuilder();
  auto lightsB = std::vector<GMANLight const*>();
  GMANLight const *l1b, *l2b;
  buildTwoLightScene(builderB, lightsB, l1b, l2b);

  const auto options = twoLightOptions();
  auto frameA = GMANFrameBuffer(kRepeatRes, kRepeatRes, options.getBackground());
  auto frameB = GMANFrameBuffer(kRepeatRes, kRepeatRes, options.getBackground());
  const auto attr = GMANAttributes();
  const auto worldA = std::move(builderA).freeze();
  rendererA.render(worldA, &frameA, &viewingSysA, options, attr);
  const auto worldB = std::move(builderB).freeze();
  rendererB.render(worldB, &frameB, &viewingSysB, options, attr);

  check(framesMatch(frameA, frameB, kRepeatRes, kRepeatRes),
        "repeat: two renders of the same scene match bit for bit, colour and alpha");
}

// Crop: a cropped render matches the full one at the same raster positions.
void checkCrop() {
  const auto identity = GMANMatrix4();
  auto viewingSysFull = gman::VSPerspective(kRepeatRes, kRepeatRes, squareScreenWindow(), identity, 90.0f, 0.5f, 50.0f);
  auto viewingSysCrop = gman::VSPerspective(kRepeatRes, kRepeatRes, squareScreenWindow(), identity, 90.0f, 0.5f, 50.0f);

  auto rendererFull = GMANPathtraceRenderer();
  auto builderFull = gman::WorldBuilder();
  auto lightsFull = std::vector<GMANLight const*>();
  GMANLight const *l1f, *l2f;
  buildTwoLightScene(builderFull, lightsFull, l1f, l2f);

  auto rendererCrop = GMANPathtraceRenderer();
  auto builderCrop = gman::WorldBuilder();
  auto lightsCrop = std::vector<GMANLight const*>();
  GMANLight const *l1c, *l2c;
  buildTwoLightScene(builderCrop, lightsCrop, l1c, l2c);

  const auto fullOptions = twoLightOptions();
  auto frameFull = GMANFrameBuffer(kRepeatRes, kRepeatRes, fullOptions.getBackground());
  const auto attr = GMANAttributes();
  const auto worldFull = std::move(builderFull).freeze();
  rendererFull.render(worldFull, &frameFull, &viewingSysFull, fullOptions, attr);

  auto cropOptions = twoLightOptions();
  cropOptions.setCropWindow(0.25f, 0.75f, 0.25f, 0.75f);
  const auto raster = cropOptions.getRasterInfo();
  const auto cropWidth = raster.rxmax - raster.rxmin + 1;
  const auto cropHeight = raster.rymax - raster.rymin + 1;
  check(cropWidth > 0 && cropHeight > 0, "crop setup: the crop rectangle has a positive size");

  auto frameCrop = GMANFrameBuffer(cropWidth, cropHeight, cropOptions.getBackground());
  const auto worldCrop = std::move(builderCrop).freeze();
  rendererCrop.render(worldCrop, &frameCrop, &viewingSysCrop, cropOptions, attr);

  auto everyCroppedPixelMatches = true;
  for (int y = 0; y < cropHeight; ++y) {
    for (int x = 0; x < cropWidth; ++x) {
      const auto fx = raster.rxmin + x;
      const auto fy = raster.rymin + y;
      if (!colorExactly(frameCrop.getPixel(x, y), frameFull.getPixel(fx, fy))) {
        everyCroppedPixelMatches = false;
      }
      const auto ca = frameCrop.getAlpha(x, y);
      const auto fa = frameFull.getAlpha(fx, fy);
      if (ca.getRed() != fa.getRed() || ca.getGreen() != fa.getGreen() || ca.getBlue() != fa.getBlue()) {
        everyCroppedPixelMatches = false;
      }
    }
  }
  check(everyCroppedPixelMatches,
        "crop: every cropped pixel equals the full render's pixel at the same raster position bit for bit");
}

// No indirect pass: an unresolvable pass name changes nothing but the log.
void checkNoIndirectPass() {
  const auto logPath = std::string("pathtracerframe_indirect.log");
  std::remove(logPath.c_str());

  const auto point =
      GMANLight(GMAN_LIGHT_POINT, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(0.0f, -2.0f, 8.0f), GMANVector());
  const auto lights = std::vector<GMANLight const*>{&point};
  const auto shader = loadShader("matte", matteParams(1.0f));

  const auto identity = GMANMatrix4();
  auto viewingSysA = gman::VSPerspective(kRepeatRes, kRepeatRes, squareScreenWindow(), identity, 90.0f, 0.5f, 50.0f);
  auto viewingSysB = gman::VSPerspective(kRepeatRes, kRepeatRes, squareScreenWindow(), identity, 90.0f, 0.5f, 50.0f);

  auto rendererA = GMANPathtraceRenderer();
  auto builderA = gman::WorldBuilder();
  auto floorA = buildFloor();
  auto appearanceA = gman::Appearance();
  appearanceA.shader = shader;
  appearanceA.Cs = GMANColor(0.5f, 0.5f, 0.5f);
  appearanceA.Os = GMANColor(1.0f, 1.0f, 1.0f);
  appearanceA.lights = lights;
  floorA->setAppearance(appearanceA);
  builderA.add(std::move(floorA));

  auto rendererB = GMANPathtraceRenderer();
  auto builderB = gman::WorldBuilder();
  auto floorB = buildFloor();
  auto appearanceB = appearanceA;
  floorB->setAppearance(appearanceB);
  builderB.add(std::move(floorB));

  const auto withoutPass = twoLightOptions();
  auto withPass = twoLightOptions();
  withPass.setIndirectPass("nosuchpass");

  auto frameA = GMANFrameBuffer(kRepeatRes, kRepeatRes, withoutPass.getBackground());
  const auto attr = GMANAttributes();
  const auto worldA = std::move(builderA).freeze();
  rendererA.render(worldA, &frameA, &viewingSysA, withoutPass, attr);

  setLogFile(logPath.c_str());
  setScreenOutput(false);
  auto frameB = GMANFrameBuffer(kRepeatRes, kRepeatRes, withPass.getBackground());
  const auto worldB = std::move(builderB).freeze();
  rendererB.render(worldB, &frameB, &viewingSysB, withPass, attr);
  setLogFile("/dev/null");
  setScreenOutput(true);

  check(framesMatch(frameA, frameB, kRepeatRes, kRepeatRes),
        "no indirect pass: rendering with an unresolvable indirect pass matches without it, bit for bit");

  const auto log = readFile(logPath);
  const auto firstHit = log.find("nosuchpass");
  check(firstHit != std::string::npos, "no indirect pass: the log names nosuchpass");
  check(firstHit == std::string::npos || log.find("nosuchpass", firstHit + 1) == std::string::npos,
        "no indirect pass: the log holds exactly one warning naming nosuchpass");
}

// Drops: a non-finite background drops its own paths without spreading.
void checkDrops() {
  constexpr int kRes = 16;
  constexpr RtFloat kSphereRadius = 10.0f;
  constexpr RtFloat kReflectance = 0.75f;
  constexpr RtFloat kIntensity = 100.0f;
  const auto nan = std::numeric_limits<RtFloat>::quiet_NaN();

  auto options = GMANOptions();
  options.setFormat(kRes, kRes, 1.0f);
  options.setPixelSamples(1.0f, 1.0f);
  options.setPixelFilter(RiBoxFilter, 1.0f, 1.0f);
  options.setPathtracerSamples(kDefaultSamples);
  options.setBackground(GMANColor(nan, nan, nan));

  const auto identity = GMANMatrix4();
  auto viewingSys = gman::VSPerspective(kRes, kRes, squareScreenWindow(), identity, 90.0f, 0.5f, 50.0f);

  auto renderer = GMANPathtraceRenderer();
  auto builder = gman::WorldBuilder();
  // zmin above -radius: the sphere's own missing cap opens behind the eye,
  // at negative z, where no camera ray ever looks.
  auto sphere = gman::make<GMANRaySphere>(kSphereRadius, -8.0f, kSphereRadius, 360.0f, GMANParameterList());
  const auto light = GMANLight(GMAN_LIGHT_POINT, GMANColor(kIntensity, kIntensity, kIntensity),
                               GMANPoint(0.0f, 0.0f, 0.0f), GMANVector());
  auto appearance = gman::Appearance();
  appearance.shader = loadShader("matte", matteParams(1.0f));
  appearance.Cs = GMANColor(kReflectance, kReflectance, kReflectance);
  appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  appearance.lights = {&light};
  sphere->setAppearance(appearance);
  builder.add(std::move(sphere));

  const auto logPath = std::string("pathtracerframe_drops.log");
  std::remove(logPath.c_str());
  setLogFile(logPath.c_str());
  setScreenOutput(false);

  auto frameBuffer = GMANFrameBuffer(kRes, kRes, options.getBackground());
  const auto attr = GMANAttributes();
  const auto world = std::move(builder).freeze();
  renderer.render(world, &frameBuffer, &viewingSys, options, attr);

  setLogFile("/dev/null");
  setScreenOutput(true);

  const auto dropped = renderer.droppedPathCount();
  const auto totalPaths = (std::size_t)kRes * (std::size_t)kRes * (std::size_t)kDefaultSamples;
  check(dropped > 0, "drops: droppedPathCount() is above 0");
  check(dropped < totalPaths, "drops: droppedPathCount() is below the frame's path count");

  auto everyPixelFinite = true;
  auto alphaSum = 0.0;
  for (int y = 0; y < kRes; ++y) {
    for (int x = 0; x < kRes; ++x) {
      const auto p = frameBuffer.getPixel(x, y);
      if (!std::isfinite(p.getRed()) || !std::isfinite(p.getGreen()) || !std::isfinite(p.getBlue())) {
        everyPixelFinite = false;
      }
      const auto a = frameBuffer.getAlpha(x, y);
      alphaSum += (double)a.getRed();
    }
  }
  check(everyPixelFinite, "drops: every pixel is finite");

  const auto dropSumFromAlpha = (double)kDefaultSamples * ((double)(kRes * kRes) - alphaSum);
  check(std::fabs(dropSumFromAlpha - (double)dropped) <= 0.5,
        "drops: the sum over pixels of N*(1 - alpha) equals droppedPathCount() within 0.5");

  const auto log = readFile(logPath);
  check(log.find(std::to_string(dropped)) != std::string::npos,
        "drops: the log holds one warning naming the dropped count");
}

// Depth over several frames of one renderer: every frame shows a unit sphere
// on the view axis, and the frames differ in size, so a depth read by the
// width of another frame is wrong.
RtFloat failingFilter(RtFloat /*x*/, RtFloat /*y*/, RtFloat /*xwidth*/, RtFloat /*ywidth*/) {
  throw GMANError(RIE_BUG, RIE_SEVERE, "the pixel filter of the test fails");
}

void renderSphere(GMANPathtraceRenderer& renderer, GMANOptions& options, int width, int height, RtFloat centreZ) {
  options.setFormat(width, height, 1.0f);
  const auto identity = GMANMatrix4();
  auto viewingSys = gman::VSPerspective(width, height, squareScreenWindow(), identity, 90.0f, 0.5f, 50.0f);
  auto place = GMANMatrix4();
  place = place * gman::trans<RtFloat>(0.0f, 0.0f, centreZ);
  auto attr = GMANAttributes();
  auto builder = gman::WorldBuilder();
  builder.add(renderer.getPrimitiveFactory()->getRSSphere(1.0f, -1.0f, 1.0f, 360.0f, GMANParameterList(), options, attr,
                                                          makeTransform(place)));
  auto frameBuffer = GMANFrameBuffer(width, height, options.getBackground());
  const auto world = std::move(builder).freeze();
  renderer.render(world, &frameBuffer, &viewingSys, options, attr);
}

bool frameThrows(GMANPathtraceRenderer& renderer, GMANOptions& options, int width, int height, RtFloat centreZ) {
  try {
    renderSphere(renderer, options, width, height, centreZ);
  } catch (GMANError const&) {
    return true;
  }
  return false;
}

void checkDepthOverFrames() {
  auto renderer = GMANPathtraceRenderer();
  check(renderer.getDepth(0, 0) == RI_INFINITY, "frames: before the first frame getDepth is RI_INFINITY");

  auto options = GMANOptions();
  options.setPixelSamples(1.0f, 1.0f);
  options.setPathtracerSamples(kDefaultSamples);

  renderSphere(renderer, options, 41, 41, 5.0f);
  check(std::fabs(renderer.getDepth(20, 20) - 4.0f) <= kCentreTolerance, "frames: 41 by 41 pins the centre to 4");

  renderSphere(renderer, options, 21, 11, 6.0f);
  check(std::fabs(renderer.getDepth(10, 5) - 5.0f) <= kCentreTolerance, "frames: 21 by 11 pins the centre to 5");
  check(renderer.getDepth(20, 10) == RI_INFINITY, "frames: 21 by 11 pins the last corner to RI_INFINITY");

  renderSphere(renderer, options, 61, 81, 7.0f);
  check(std::fabs(renderer.getDepth(30, 40) - 6.0f) <= kCentreTolerance, "frames: 61 by 81 pins the centre to 6");

  options.setPixelSamples(16.0f, 16.0f);
  check(frameThrows(renderer, options, 1100, 1000, 5.0f), "frames: a frame over the sample limit throws");
  check(std::fabs(renderer.getDepth(30, 40) - 6.0f) <= kCentreTolerance,
        "frames: a refused frame leaves the depths of the frame before it");

  options.setPixelSamples(1.0f, 1.0f);
  options.setPixelFilter(failingFilter, 1.0f, 1.0f);
  check(frameThrows(renderer, options, 61, 81, 7.0f), "frames: a failing pixel filter fails the frame");
  check(renderer.getDepth(30, 40) == RI_INFINITY, "frames: a frame that fails in the resolve leaves RI_INFINITY");
}

} // namespace

int main() {
  checkEscape();
  checkEnvironment();
  checkCoverageUnlit();
  checkCoverageLitAndColoured();
  checkCappedCameraPath();
  checkDepth();
  checkAntialiasing();
  checkRepeat();
  checkCrop();
  checkNoIndirectPass();
  checkDrops();
  checkDepthOverFrames();

  return checkSummary("the path tracer's own frame: escape, environment, coverage, a capped camera path, depth, "
                      "antialiasing, repeat, crop, an unresolvable indirect pass, non-finite drops and depth over "
                      "several frames each hold their own invariant");
}
