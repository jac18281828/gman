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
 * Each path through partly opaque surfaces carries its closed form. At one path
 * a pixel, a pixel is one path. W is the product of the factors along the one
 * route that carries light, 1 - Os for each pass and Os for each scatter. A
 * pixel is black, or it holds W / mean(W) times the light that arrives, and the
 * share of pixels that are not black is mean(W). The surfaces are squares
 * across the view, one behind the other.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanattributes.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanframebuffer.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanpathtracerenderer.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanshading.h"
#include "gmanvector.h"
#include "gmanvsperspective.h"
#include "gmanworld.h"
#include "pathtracerglassscene.h"
#include "pathtracerlobeshader.h"
#include "pathtracerscene.h"
#include "ri.h"

namespace {

using namespace glasstest;

constexpr int kRes = 64;
constexpr int kPaths = kRes * kRes;
constexpr double kValueTolerance = 1.0e-5;
constexpr double kStandardErrors = 4.0;
constexpr gman::Real kFirstZ = 3.0f;
constexpr gman::Real kHalf = 9.0f;
// Wide enough that no path between facing mirrors leaves them.
constexpr gman::Real kMirrorHalf = 1000.0f;
constexpr gman::Real kReflectance = 0.5f;

const auto kSun = GMANLight(GMAN_LIGHT_DISTANT, gman::kWhite, GMANPoint(), GMANVector(0.0f, 0.0f, 1.0f));

gman::Appearance black(GMANColor const& os) {
  auto appearance = matteAppearance(0.0f);
  appearance.Os = os;
  return appearance;
}

gman::Appearance mirror(GMANColor const& os, GMANColor const& reflectance = gman::kWhite) {
  auto appearance = lobeAppearance([reflectance](gman::BSDFBuilder& builder) { builder.addMirror(reflectance); });
  appearance.Os = os;
  return appearance;
}

gman::Appearance sunlit(GMANColor const& os) {
  auto appearance = matteAppearance(kReflectance);
  appearance.Os = os;
  appearance.lights = {&kSun};
  return appearance;
}

void addAcross(gman::WorldBuilder& builder, gman::Appearance const& appearance, gman::Real z, gman::Real half) {
  addSquare(
      builder, appearance,
      {GMANPoint(-half, -half, z), GMANPoint(-half, half, z), GMANPoint(half, half, z), GMANPoint(half, -half, z)});
}

// Renders the world that populate builds into frame and returns the number of
// paths dropped.
std::size_t render(Build const& populate, GMANColor const& background, GMANFrameBuffer& frame) {
  auto options = GMANOptions();
  options.setFormat(kRes, kRes, 1.0f);
  options.setPixelSamples(1.0f, 1.0f);
  options.setPixelFilter(RiBoxFilter, 1.0f, 1.0f);
  options.setPathtracerSamples(1);
  options.setBackground(background);

  auto viewingSys = gman::VSPerspective(kRes, kRes, squareScreenWindow(), GMANMatrix4(), 20.0f, 0.5f, 50.0f);
  auto builder = gman::WorldBuilder();
  populate(builder);
  const auto world = std::move(builder).freeze();

  auto renderer = GMANPathtraceRenderer();
  renderer.render(world, &frame, &viewingSys, options, GMANAttributes());
  return renderer.droppedPathCount();
}

double mean(GMANColor const& c) { return (channel(c, 0) + channel(c, 1) + channel(c, 2)) / 3.0; }

struct Case {
  std::string name;
  std::vector<gman::Appearance> frontToBack;
  GMANColor weight;
  GMANColor background = gman::kWhite;
  GMANColor arriving = gman::kWhite;
};

void checkCase(Case const& scene) {
  auto frame = GMANFrameBuffer(kRes, kRes, scene.background);
  const auto populate = [&](gman::WorldBuilder& builder) {
    auto z = kFirstZ;
    for (auto const& appearance : scene.frontToBack) {
      addAcross(builder, appearance, z, kHalf);
      z += 1.0f;
    }
  };
  check(render(populate, scene.background, frame) == 0, scene.name + ": no path is dropped");

  const auto share = mean(scene.weight);
  auto expected = std::array<double, 3>{};
  if (share > 0.0) {
    for (auto c = 0; c < 3; ++c) {
      expected[c] = channel(scene.weight, c) / share * channel(scene.arriving, c);
    }
  }

  auto carried = 0;
  auto miss = 0.0;
  for (auto py = 0; py < kRes; ++py) {
    for (auto px = 0; px < kRes; ++px) {
      const auto pixel = frame.getPixel(px, py);
      if (gman::isBlack(pixel)) {
        continue;
      }
      ++carried;
      for (auto c = 0; c < 3; ++c) {
        miss = std::max(miss, std::abs(channel(pixel, c) - expected[c]));
      }
    }
  }
  const auto carriedShare = static_cast<double>(carried) / kPaths;
  const auto bound = kStandardErrors * std::sqrt(share * (1.0 - share) / kPaths);
  std::printf("%s: miss %.2e, share %.5f against %.5f, off by %.5f of %.5f\n", scene.name.c_str(), miss, carriedShare,
              share, std::abs(carriedShare - share), bound);
  check(miss <= kValueTolerance, scene.name + ": each path carries the closed form");
  check(std::abs(carriedShare - share) <= bound, scene.name + ": the share of paths that carry light is mean(W)");
}

// The middle mirror passes half the light, so along a long path the product of
// the factors falls below the least float.
void checkLongPaths() {
  auto frame = GMANFrameBuffer(kRes, kRes, gman::kBlack);
  const auto populate = [](gman::WorldBuilder& builder) {
    addAcross(builder, mirror(gman::kWhite), -1.0f, kMirrorHalf);
    addAcross(builder, mirror(GMANColor(0.5f)), 3.0f, kMirrorHalf);
    addAcross(builder, mirror(gman::kWhite), 4.0f, kMirrorHalf);
  };
  const auto dropped = render(populate, gman::kBlack, frame);
  std::printf("long paths: %zu dropped\n", dropped);
  check(dropped == 0, "long paths: no path is dropped");
}

void checkCases() {
  const auto blue = GMANColor(1.0f, 1.0f, 0.2f);
  const auto a = GMANColor(0.9f, 0.6f, 0.1f);
  const auto b = GMANColor(0.2f, 0.7f, 0.5f);
  const auto grey = GMANColor(0.6f);
  const auto passA = gman::kWhite - a;
  const auto passB = gman::kWhite - b;
  const auto passBlue = gman::kWhite - blue;
  const auto passGrey = gman::kWhite - grey;

  checkCase({"four blue sheets",
             {black(blue), black(blue), black(blue), black(blue)},
             passBlue * passBlue * passBlue * passBlue});
  checkCase({"two unlike sheets", {black(a), black(b)}, passA * passB});
  checkCase({"a clear sheet between", {black(a), black(gman::kBlack), black(b)}, passA * passB});
  checkCase({"two grey sheets", {black(grey), black(grey)}, passGrey * passGrey});
  checkCase({"sheets that pass no channel together",
             {black(GMANColor(0.0f, 1.0f, 1.0f)), black(GMANColor(1.0f, 0.0f, 0.5f))},
             gman::kBlack});
  checkCase({"a mirror behind a sheet", {black(a), mirror(gman::kWhite)}, passA * passA});
  checkCase({"a partly clear mirror behind a sheet", {black(a), mirror(b), black(gman::kWhite)}, passA * b * passA});
  const auto tint = GMANColor(0.2f, 0.5f, 1.0f);
  checkCase(
      {"a tinted mirror behind a sheet", {black(a), mirror(gman::kWhite, tint)}, passA * passA, gman::kWhite, tint});
  checkCase({"a sunlit sheet behind two",
             {black(a), black(b), sunlit(a)},
             passA * passB * a,
             gman::kBlack,
             passA * passB * kReflectance});
}

} // namespace

int main() {
  checkCases();
  checkLongPaths();
  return checkSummary("pathtraceropacity: every path carries its closed form");
}
