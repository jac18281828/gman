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
 * texture() under a published area answers the mean over that area, computed
 * here from the texels written; the scene option and the width of a sample that
 * the areas come from.
 */

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <numbers>
#include <random>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

#include "check.h"
#include "gmancolor.h"
#include "gmanlog.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanparallel.h"
#include "gmanpoint.h"
#include "gmanpolygon.h"
#include "gmanray.h"
#include "gmanreal.h"
#include "gmanshaderenvironment.h"
#include "gmantexture.h"
#include "gmantexturearea.h"
#include "gmanvector.h"
#include "gmanviewingsystem.h"
#include "gmanviewingsysteminputs.h"
#include "rendercompare.h"

namespace {

using gman::Real;

constexpr double kTolerance = 1e-4;
constexpr double kSqrt3 = std::numbers::sqrt3;

// A grey texture and the values its texels hold, from 0 to 1.
struct Map {
  int width;
  int height;
  std::vector<double> values;
  std::shared_ptr<gman::Texture> texture;

  double value(int x, int y) const { return values[static_cast<std::size_t>(y) * width + x]; }
};

// Writes and reads back a map of byteAt(x, y) values.
template <typename Byte> Map mapOf(std::string const& name, int width, int height, Byte const& byteAt) {
  auto map = Map{width, height, {}, nullptr};
  auto pixels = std::vector<unsigned char>();
  for (auto y = 0; y < height; ++y) {
    for (auto x = 0; x < width; ++x) {
      const auto byte = static_cast<unsigned char>(byteAt(x, y));
      pixels.insert(pixels.end(), 3, byte);
      map.values.push_back(byte / 255.0);
    }
  }
  check(writeRgb(name, width, height, pixels), name + " writes");
  map.texture = std::make_shared<gman::Texture>(name);
  return map;
}

Map randomMap(std::string const& name, int width, int height) {
  auto rng = std::mt19937(width * 31 + height);
  return mapOf(name, width, height, [&](int, int) { return rng() % 256; });
}

// The mean of the texels of map in the block at (x, y) of wide by high.
double meanOf(Map const& map, int x, int y, int wide, int high) {
  auto sum = 0.0;
  for (auto j = y; j < y + high; ++j) {
    for (auto i = x; i < x + wide; ++i) {
      sum += map.value(i, j);
    }
  }
  return sum / (wide * high);
}

double meanOf(Map const& map) { return meanOf(map, 0, 0, map.width, map.height); }

// The bilinear read at (s, t) of a grid of wide by high values, its edges clamped.
double bilinear(std::vector<double> const& values, int wide, int high, double s, double t) {
  const auto x = s * wide - 0.5;
  const auto y = t * high - 0.5;
  const auto value = [&](double i, double j) {
    const auto column = std::clamp(static_cast<int>(i), 0, wide - 1);
    const auto row = std::clamp(static_cast<int>(j), 0, high - 1);
    return values[static_cast<std::size_t>(row) * wide + column];
  };
  const auto fx = x - std::floor(x);
  const auto fy = y - std::floor(y);
  const auto above = value(std::floor(x), std::floor(y)) * (1 - fx) + value(std::floor(x) + 1, std::floor(y)) * fx;
  const auto below =
      value(std::floor(x), std::floor(y) + 1) * (1 - fx) + value(std::floor(x) + 1, std::floor(y) + 1) * fx;
  return above * (1 - fy) + below * fy;
}

// An area of map seen head on: length texels long at degrees from the s axis
// toward the t axis, and breadth texels across. Its steps are a unit each.
gman::TextureArea oriented(Map const& map, double degrees, double length, double breadth) {
  const auto angle = degrees * std::numbers::pi / 180.0;
  const auto along = std::cos(angle);
  const auto down = std::sin(angle);
  return {{GMANVector(1, 0, 0), static_cast<Real>(along * length / map.width),
           static_cast<Real>(down * length / map.height)},
          {GMANVector(0, 1, 0), static_cast<Real>(-down * breadth / map.width),
           static_cast<Real>(along * breadth / map.height)},
          GMANVector(0, 0, 1),
          1};
}

gman::TextureArea square(Map const& map, double side) { return oriented(map, 0, side, side); }

GMANColor lookup(Map const& map, double s, double t, gman::TextureArea const* area) {
  const auto scope = gman::TextureAreaScope(area);
  return GMANSurfaceEnv().texture(*map.texture, static_cast<Real>(s), static_cast<Real>(t));
}

bool isFinite(GMANColor const& color) {
  return std::isfinite(color.getRed()) && std::isfinite(color.getGreen()) && std::isfinite(color.getBlue());
}

bool same(GMANColor const& a, GMANColor const& b) {
  return a.getRed() == b.getRed() && a.getGreen() == b.getGreen() && a.getBlue() == b.getBlue();
}

void checkGrey(GMANColor const& got, double expected, std::string const& what, double tolerance = kTolerance) {
  const auto near = [&](double channel) { return std::fabs(channel - expected) <= tolerance; };
  check(near(got.getRed()) && near(got.getGreen()) && near(got.getBlue()),
        std::format("{}: {} (got {} {} {})", what, expected, got.getRed(), got.getGreen(), got.getBlue()));
}

// A square of side sqrt(3) * 2^k texels answers the copy halved k times.
void checkCopies() {
  const auto map = randomMap("block16.tif", 16, 16);
  for (auto k = 0; k <= 4; ++k) {
    const auto block = 1 << k;
    const auto at = 16 / block / 2;
    const auto middle = (at + 0.5) * block / 16.0;
    const auto area = square(map, kSqrt3 * block);
    checkGrey(lookup(map, middle, middle, &area), meanOf(map, at * block, at * block, block, block),
              std::format("copy {}: a square of sqrt(3) of its texels answers its texel", k));
  }

  for (auto const& [width, height] : {std::pair{5, 3}, {12, 5}, {1, 7}, {7, 1}, {1, 1}}) {
    const auto odd = randomMap(std::format("odd{}x{}.tif", width, height), width, height);
    const auto area = square(odd, kSqrt3 * std::max(width, height));
    checkGrey(lookup(odd, 0.5, 0.5, &area), meanOf(odd),
              std::format("{} by {}: a square sqrt(3) times the longer side answers the mean", width, height));
  }

  // The area is long in t, one row high, so every read along it answers the same.
  const auto row = mapOf("row5.tif", 5, 1, [](int x, int) { return 50 * x; });
  const auto halves = oriented(row, 90, 4 * kSqrt3 * 2, kSqrt3 * 2);
  checkGrey(lookup(row, 0.25, 0.5, &halves), 40 / 255.0, "a row 0 1 2 3 4: its first half holds 0.8");
  checkGrey(lookup(row, 0.75, 0.5, &halves), 160 / 255.0, "a row 0 1 2 3 4: its second half holds 3.2");
}

// A square of side sqrt(7.5) texels answers the even mix of the first two copies.
void checkBetweenCopies() {
  const auto map = randomMap("between16.tif", 16, 16);
  auto halved = std::vector<double>();
  for (auto y = 0; y < 16; y += 2) {
    for (auto x = 0; x < 16; x += 2) {
      halved.push_back(meanOf(map, x, y, 2, 2));
    }
  }
  const auto s = 4.5 / 16.0;
  const auto t = 9.5 / 16.0;
  const auto area = square(map, std::sqrt(7.5));
  const auto expected = 0.5 * map.value(4, 9) + 0.5 * bilinear(halved, 8, 8, s, t);
  checkGrey(lookup(map, s, t, &area), expected, "sqrt(7.5) texels: the even mix of the first two copies");
}

// An area 64 long and sqrt(3) wide over bands 8 texels wide keeps the band's own
// value along it and answers the mean of the two across it, head on and seen 80
// degrees off the normal.
void checkLongSide() {
  struct Bands {
    std::string name;
    Map map;
    double s;
    double t;
    double along;
    double across;
  };
  auto upright = mapOf("bands.tif", 64, 64, [](int x, int) { return x / 8 % 2 * 255; });
  auto diagonal = mapOf("diagonal.tif", 64, 64, [](int x, int y) { return (x + y) / 8 % 2 * 255; });
  for (auto const* map : {&upright, &diagonal}) {
    map->texture->swrap = gman::TEXTURE_PERIODIC;
    map->texture->twrap = gman::TEXTURE_PERIODIC;
  }
  const auto tilt = 80.0 * std::numbers::pi / 180.0;
  // Each point is the middle of a band that holds 1.
  for (auto const& bands : {Bands{"upright bands", upright, 12 / 64.0, 0.5, 90, 0},
                            Bands{"bands turned 45 degrees", diagonal, 32.5 / 64.0, 43.5 / 64.0, 135, 45}}) {
    for (const auto seenAslant : {false, true}) {
      const auto area = [&](double degrees) {
        auto turned = oriented(bands.map, degrees, 64, kSqrt3);
        if (seenAslant) {
          // The step along x foreshortens by cos(tilt), so it carries that much less of s and t.
          turned.u.s *= static_cast<Real>(std::cos(tilt));
          turned.u.t *= static_cast<Real>(std::cos(tilt));
          turned.ray = GMANVector(static_cast<Real>(5 * std::sin(tilt)), 0, static_cast<Real>(5 * std::cos(tilt)));
        }
        return turned;
      };
      const auto what = bands.name + (seenAslant ? " seen aslant" : "");
      const auto along = area(bands.along);
      const auto across = area(bands.across);
      checkGrey(lookup(bands.map, bands.s, bands.t, &along), 1.0, what + ": along them, their own value");
      checkGrey(lookup(bands.map, bands.s, bands.t, &across), 0.5, what + ": across them, their mean", 0.1);
    }
  }
}

void checkWraps() {
  const auto constant = mapOf("constant16.tif", 16, 16, [](int, int) { return 200; });
  const auto seam = mapOf("seam16.tif", 16, 16, [](int x, int) { return x < 8 ? 0 : 255; });
  seam.texture->swrap = gman::TEXTURE_PERIODIC;
  for (auto const& [shape, area] :
       {std::pair{"a square", square(constant, 8)}, std::pair{"a long side", oriented(constant, 0, 12, kSqrt3)}}) {
    const auto at = [&](gman::TextureWrap wrap) {
      constant.texture->swrap = wrap;
      constant.texture->twrap = wrap;
      return lookup(constant, 0, 0.5, &area);
    };
    checkGrey(at(gman::TEXTURE_BLACK), 100 / 255.0, std::format("black, {} on the edge: half", shape));
    checkGrey(at(gman::TEXTURE_CLAMP), 200 / 255.0, std::format("clamp, {} on the edge: all", shape));
    checkGrey(at(gman::TEXTURE_PERIODIC), 200 / 255.0, std::format("periodic, {} on the edge: all", shape));
    checkGrey(lookup(seam, 0, 0.5, &area), 0.5, std::format("periodic, {} on the seam: the mean", shape));
  }
}

void checkUnknownAreas() {
  const auto map = randomMap("unknown16.tif", 16, 16);
  const auto expected = map.texture->sample(0.3f, 0.7f, map.texture->swrap);
  const auto wide = square(map, 16 * kSqrt3);
  check(!same(lookup(map, 0.3, 0.7, &wide), expected), "unknown areas: a known area changes the answer");

  const auto checkPoint = [&](std::string const& what, gman::TextureArea const* area) {
    const auto got = lookup(map, 0.3, 0.7, area);
    check(isFinite(got) && same(got, expected), what + " reads at the point");
  };
  checkPoint("no area", nullptr);
  auto area = wide;
  area.width = 0;
  checkPoint("a width of 0", &area);
  area = wide;
  area.v.P = GMANVector(2, 0, 0);
  checkPoint("parallel steps", &area);
  area = wide;
  area.v.P = GMANVector(0, 0, 0);
  checkPoint("a step without length", &area);
  area = wide;
  area.ray = GMANVector(1, 1, 0);
  checkPoint("a direction in the plane of the steps", &area);
  area = wide;
  area.width = 1e30f;
  checkPoint("an area that overflows", &area);
}

void checkScopes() {
  const auto map = randomMap("scope16.tif", 16, 16);
  const auto wide = square(map, 16 * kSqrt3);
  const auto point = map.texture->sample(0.3f, 0.7f, map.texture->swrap);
  const auto mean = lookup(map, 0.3, 0.7, &wide);
  checkGrey(mean, meanOf(map), "a wide area answers the mean");
  const auto read = [&] { return GMANSurfaceEnv().texture(*map.texture, 0.3f, 0.7f); };
  {
    const auto outer = gman::TextureAreaScope(&wide);
    {
      const auto inner = gman::TextureAreaScope(nullptr);
      check(same(read(), point), "an inner scope hides the outer one");
    }
    check(same(read(), mean), "an inner scope gives the outer one back");
    try {
      const auto inner = gman::TextureAreaScope(nullptr);
      throw std::runtime_error("leaves the scope");
    } catch (std::runtime_error const&) {
    }
    check(same(read(), mean), "a scope left by an exception gives the outer one back");

    const auto direction = GMANVector(0.3f, 0.4f, 0.5f);
    const auto environment = GMANSurfaceEnv().environment(*map.texture, direction);
    check(same(read(), mean), "after environment(), texture() still averages");
    const auto none = gman::TextureAreaScope(nullptr);
    check(same(GMANSurfaceEnv().environment(*map.texture, direction), environment),
          "environment() answers the same under an area as without one");
  }
  check(same(read(), point), "no scope reads at the point");
}

void checkThreads() {
  const auto map = randomMap("threads64.tif", 64, 64);
  constexpr auto kLookups = 4000;
  const auto lookupOf = [&](int i) {
    const auto area = oriented(map, i % 180, 1 + i % 61, 1 + i % 7);
    return lookup(map, (i % 101) / 101.0, (i % 103) / 103.0, &area);
  };
  auto serial = std::vector<GMANColor>(kLookups);
  for (auto i = 0; i < kLookups; ++i) {
    serial[i] = lookupOf(i);
  }
  auto parallel = std::vector<GMANColor>(kLookups);
  gman::parallelFor(kLookups, [&](int i, int) { parallel[i] = lookupOf(i); }, 8);
  auto differing = 0;
  for (auto i = 0; i < kLookups; ++i) {
    differing += same(serial[i], parallel[i]) ? 0 : 1;
  }
  check(differing == 0, std::format("threads: each answers under its own area ({} of {} differ)", differing, kLookups));
}

std::size_t optionWarnings() {
  auto file = std::ifstream("texturearea.log", std::ios::binary);
  const auto log = std::string(std::istreambuf_iterator<char>(file), {});
  const auto needle = std::string("Option \"texture\" \"width\"");
  auto count = std::size_t{0};
  for (auto at = log.find(needle); at != std::string::npos; at = log.find(needle, at + needle.size())) {
    ++count;
  }
  return count;
}

void checkOption() {
  std::remove("texturearea.log");
  setLogFile("texturearea.log");
  setScreenOutput(false);

  const auto read = [](std::string const& what, GMANOptions const& options, Real expected, std::size_t warnings) {
    forgetWarningsOnce();
    const auto before = optionWarnings();
    const auto first = gman::textureWidth(options);
    const auto second = gman::textureWidth(options);
    const auto logged = optionWarnings() - before;
    check(first == expected && second == expected && logged == warnings,
          std::format("option {}: {} with {} warning(s) (got {} with {})", what, expected, warnings, first, logged));
  };
  const auto set = [](GMANOptions::NamedOptionValue const& value) {
    auto options = std::make_unique<GMANOptions>();
    options->setNamedOption("texture", "width", value);
    return options;
  };
  read("unset", GMANOptions(), 1, 0);
  read("0", *set(std::vector<Real>{0}), 0, 0);
  read("0.5", *set(std::vector<Real>{0.5f}), 0.5f, 0);
  read("3", *set(std::vector<Real>{3}), 3, 0);
  read("-1", *set(std::vector<Real>{-1}), 1, 1);
  read("an integer", *set(std::vector<int>{2}), 1, 1);
  read("a string", *set(std::vector<std::string>{"2"}), 1, 1);
  read("an empty list", *set(std::vector<Real>{}), 1, 1);
  setLogFile("/dev/null");
}

// The side of the pixel at (0, 0) of camera that is measured along (x, y), at depth z.
double pixelSide(GMANViewingSystem const& camera, Real x, Real y, double z) {
  const auto at = [&](GMANRay const& ray) {
    auto const& origin = ray.getOrigin();
    auto const& direction = ray.getDirection();
    const auto reach = (z - origin.getZ()) / direction.getZ();
    return std::pair{origin.getX() + reach * direction.getX(), origin.getY() + reach * direction.getY()};
  };
  const auto from = at(camera.cameraRay(0, 0));
  const auto to = at(camera.cameraRay(x, y));
  return std::hypot(to.first - from.first, to.second - from.second);
}

void checkSampleWidth() {
  struct Frame {
    std::string name;
    std::string projection;
    int width;
    int height;
  };
  for (auto const& frame : {Frame{"perspective", "perspective", 64, 64}, Frame{"orthographic", "orthographic", 64, 64},
                            Frame{"wide pixels", "perspective", 32, 64}, Frame{"tall pixels", "perspective", 64, 32},
                            Frame{"orthographic wide pixels", "orthographic", 32, 64}}) {
    auto options = GMANOptions();
    options.setFormat(frame.width, frame.height, 1);
    options.setScreenWindow(-1, 1, -1, 1);
    auto inputs = gman::resolveViewingSystemInputs(options, gman::standardDictionary());
    inputs.projectionName = frame.projection;
    inputs.fov = 40;
    const auto camera = gman::makeViewingSystem(inputs, GMANMatrix4());
    for (const auto samples : {1, 4}) {
      const auto width = gman::sampleWidth(*camera, options, static_cast<Real>(samples));
      for (const auto depth : {1, 10}) {
        const auto expected =
            std::min(pixelSide(*camera, 1, 0, depth), pixelSide(*camera, 0, 1, depth)) / std::sqrt(samples);
        const auto got = width.at(static_cast<Real>(depth));
        check(std::fabs(got - expected) <= 1e-4 * expected,
              std::format("{}, {} samples, depth {}: a sample is {} wide (got {})", frame.name, samples, depth,
                          expected, got));
      }
    }
    options.setNamedOption("texture", "width", std::vector<Real>{2});
    const auto doubled = gman::sampleWidth(*camera, options, 1).at(10);
    const auto expected = 2 * std::min(pixelSide(*camera, 1, 0, 10), pixelSide(*camera, 0, 1, 10));
    check(std::fabs(doubled - expected) <= 1e-4 * expected,
          std::format("{}: the option scales the width (got {}, expected {})", frame.name, doubled, expected));
  }
}

} // namespace

int main() {
  checkCopies();
  checkBetweenCopies();
  checkLongSide();
  checkWraps();
  checkUnknownAreas();
  checkScopes();
  checkThreads();
  checkOption();
  checkSampleWidth();

  return checkSummary("texturearea holds");
}
