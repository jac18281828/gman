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
 * A surface shader converts its point to object and shader space through
 * transform, and the z-buffer, the ray tracer and the path tracer render the
 * same colour. The spacecolor plugin paints a point as 0.5 + 0.5 * its
 * coordinate in the space named by its "string space" parameter, under one
 * unit ambient light.
 *
 * A pattern in object space is fixed to the object: a unit sphere rendered
 * once at Rotate 0 and once at Rotate 90, the camera orbited 90 degrees to
 * match, renders as one image under "object" and as two under "world". The
 * same pair renders as one image when object space is the identity, so one
 * fixed-camera scene, with Surface declared after one transform and the sphere
 * after a second, is rendered under "object", "shader", "world" and "current".
 * The colour at its centre pixel is a closed form of the scene's matrices, and
 * the four closed forms differ pairwise.
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <fstream>
#include <numbers>
#include <string>

#include <tiffio.h>

#include "check.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr std::uint32_t kSize = 64;
constexpr double kFovDegrees = 30.0;
constexpr double kOrbitDegrees = 90.0;
constexpr double kObjectTiltDegrees = 60.0;
constexpr double kShaderShift = 1.0;
constexpr double kCameraDistance = 5.0;
constexpr double kSphereRadius = 1.0;
constexpr int kProbeSeparation = 64;
constexpr double kControlMismatchFloor = 0.05;
constexpr std::array<char const*, 4> kProbeSpaces = {"object", "shader", "world", "current"};

using Rows = std::array<std::array<double, 4>, 4>;
using Triple = std::array<double, 3>;

double radians(double degrees) { return degrees * std::numbers::pi / 180.0; }

Rows identityRows() {
  auto rows = Rows{};
  for (auto i = std::size_t{0}; i < 4; ++i) {
    rows[i][i] = 1.0;
  }
  return rows;
}

Rows transposedRotation(Rows const& rotation) {
  auto result = identityRows();
  for (auto i = std::size_t{0}; i < 3; ++i) {
    for (auto j = std::size_t{0}; j < 3; ++j) {
      result[i][j] = rotation[j][i];
    }
  }
  return result;
}

Rows rotationAboutX(double degrees) {
  auto rows = identityRows();
  const auto angle = radians(degrees);
  rows[1][1] = std::cos(angle);
  rows[1][2] = std::sin(angle);
  rows[2][1] = -std::sin(angle);
  rows[2][2] = std::cos(angle);
  return rows;
}

Triple pointThrough(Rows const& m, Triple const& p) {
  auto result = Triple{};
  for (auto j = std::size_t{0}; j < 3; ++j) {
    result[j] = p[0] * m[0][j] + p[1] * m[1][j] + p[2] * m[2][j] + m[3][j];
  }
  return result;
}

double clampedColour(double coordinate) { return std::clamp(0.5 + 0.5 * coordinate, 0.0, 1.0); }

struct Colour {
  std::array<double, 3> channel;
};

Colour colourOf(Triple const& coordinates) {
  return {{clampedColour(coordinates[0]), clampedColour(coordinates[1]), clampedColour(coordinates[2])}};
}

bool separated(Colour const& a, Colour const& b) {
  for (auto i = std::size_t{0}; i < 3; ++i) {
    if (std::abs(a.channel[i] - b.channel[i]) * 255.0 >= kProbeSeparation) {
      return true;
    }
  }
  return false;
}

struct SceneText {
  std::string camera;
  std::string beforeSurface;
  std::string afterSurface;
  std::string space;
};

std::string ribOf(std::string const& tif, SceneText const& scene) {
  return std::format("Display \"{}\" \"file\" \"rgb\"\n"
                     "Format {} {} 1\n"
                     "PixelSamples 1 1\n"
                     "PixelFilter \"box\" 1 1\n"
                     "Projection \"perspective\" \"fov\" [{}]\n"
                     "Clipping 0.5 50\n"
                     "{}"
                     "WorldBegin\n"
                     "LightSource \"ambientlight\" 1 \"intensity\" [1]\n"
                     "{}"
                     "Surface \"spacecolor\" \"string space\" [\"{}\"]\n"
                     "{}"
                     "Sphere {} {} {} 360\n"
                     "WorldEnd\n",
                     tif, kSize, kSize, kFovDegrees, scene.camera, scene.beforeSurface, scene.space, scene.afterSurface,
                     kSphereRadius, -kSphereRadius, kSphereRadius);
}

bool render(std::string const& gman, std::string const& renderer, std::string const& stem, SceneText const& scene) {
  const auto tif = stem + ".tif";
  const auto rib = stem + ".rib";
  std::ofstream(rib) << ribOf(tif, scene);
  const auto result = runGman(gman, {"-r", renderer, rib});
  check(result.exitStatus == 0, std::format("{} renders {}", renderer, stem));
  return result.exitStatus == 0;
}

double mismatchFraction(GmanImage const& a, GmanImage const& b) {
  auto mismatched = std::size_t{0};
  for (auto y = std::uint32_t{0}; y < a.height; ++y) {
    for (auto x = std::uint32_t{0}; x < a.width; ++x) {
      const auto p = a.at(x, y);
      const auto q = b.at(x, y);
      if (std::abs(int(TIFFGetR(p)) - int(TIFFGetR(q))) > GOLDEN_CHANNEL_TOL ||
          std::abs(int(TIFFGetG(p)) - int(TIFFGetG(q))) > GOLDEN_CHANNEL_TOL ||
          std::abs(int(TIFFGetB(p)) - int(TIFFGetB(q))) > GOLDEN_CHANNEL_TOL) {
        ++mismatched;
      }
    }
  }
  return static_cast<double>(mismatched) / static_cast<double>(a.width * a.height);
}

SceneText orbitScene(double rotation, std::string const& space) {
  return {std::format("Translate 0 0 {}\nRotate {} 0 1 0\n", kCameraDistance, -rotation), "",
          std::format("Rotate {} 0 1 0\n", rotation), space};
}

struct OrbitPair {
  std::string stillPath;
  std::string turnedPath;
  bool rendered = false;
};

OrbitPair renderOrbitPair(std::string const& gman, std::string const& renderer, std::string const& space) {
  const auto still = renderer + "_orbit_" + space + "_still";
  const auto turned = renderer + "_orbit_" + space + "_turned";
  const auto rendered = render(gman, renderer, still, orbitScene(0.0, space)) &&
                        render(gman, renderer, turned, orbitScene(kOrbitDegrees, space));
  return {still + ".tif", turned + ".tif", rendered};
}

void testObjectSpaceFollowsTheObject(std::string const& gman, std::string const& renderer) {
  const auto pair = renderOrbitPair(gman, renderer, "object");
  if (pair.rendered) {
    checkGoldenImage(pair.turnedPath, pair.stillPath, GOLDEN_CHANNEL_TOL, GOLDEN_MAX_FRACTION,
                     renderer + "_orbit_object_diff.tif");
  }
}

void testWorldSpaceStaysPut(std::string const& gman, std::string const& renderer) {
  const auto pair = renderOrbitPair(gman, renderer, "world");
  if (!pair.rendered) {
    return;
  }
  const auto still = readGmanTIFF(pair.stillPath);
  const auto turned = readGmanTIFF(pair.turnedPath);
  const auto comparable = still.ok && turned.ok && still.width == turned.width && still.height == turned.height;
  check(comparable, renderer + ": both world-space renders are readable at one size");
  if (!comparable) {
    return;
  }
  const auto fraction = mismatchFraction(still, turned);
  check(fraction > GOLDEN_MAX_FRACTION && fraction > kControlMismatchFloor,
        std::format("{}: under world space the turned sphere differs from the still one in {} of its pixels", renderer,
                    fraction));
}

struct Probe {
  Triple camera;
  Triple world;
  Triple shader;
  Triple object;
};

Triple hitAtCentre() {
  const auto reach = std::tan(radians(kFovDegrees / 2.0));
  const auto offset = (static_cast<double>(kSize / 2) + 0.5) / static_cast<double>(kSize);
  const auto screen = 2.0 * offset - 1.0;
  const auto direction = Triple{screen * reach, -screen * reach, 1.0};
  const auto centre = Triple{0.0, 0.0, kCameraDistance + kShaderShift};
  auto a = 0.0;
  auto b = 0.0;
  auto c = 0.0;
  for (auto i = std::size_t{0}; i < 3; ++i) {
    a += direction[i] * direction[i];
    b += direction[i] * centre[i];
    c += centre[i] * centre[i];
  }
  const auto discriminant = b * b - a * (c - kSphereRadius * kSphereRadius);
  const auto along = (b - std::sqrt(discriminant)) / a;
  return {direction[0] * along, direction[1] * along, direction[2] * along};
}

Triple minus(Triple const& p, Triple const& offset) { return {p[0] - offset[0], p[1] - offset[1], p[2] - offset[2]}; }

Probe closedForms() {
  const auto hit = hitAtCentre();
  const auto world = minus(hit, {0.0, 0.0, kCameraDistance});
  const auto shader = minus(hit, {0.0, 0.0, kCameraDistance + kShaderShift});
  const auto object = pointThrough(transposedRotation(rotationAboutX(kObjectTiltDegrees)), shader);
  return {hit, world, shader, object};
}

Colour probeColour(Probe const& probe, std::string const& space) {
  if (space == "object") {
    return colourOf(probe.object);
  }
  if (space == "shader") {
    return colourOf(probe.shader);
  }
  if (space == "world") {
    return colourOf(probe.world);
  }
  return colourOf(probe.camera);
}

void testProbeSeparatesTheFourSpaces(Probe const& probe) {
  for (auto const* first : kProbeSpaces) {
    for (auto const* second : kProbeSpaces) {
      if (std::string(first) < std::string(second)) {
        check(separated(probeColour(probe, first), probeColour(probe, second)),
              std::format("plumbing: the probe colours of \"{}\" and \"{}\" differ by at least {}/255", first, second,
                          kProbeSeparation));
      }
    }
  }
}

void testProbeColours(std::string const& gman, std::string const& renderer, Probe const& probe) {
  const auto shaderShift = std::format("Translate 0 0 {}\n", kShaderShift);
  const auto objectTilt = std::format("Rotate {} 1 0 0\n", kObjectTiltDegrees);
  const auto camera = std::format("Translate 0 0 {}\n", kCameraDistance);
  for (auto const* space : kProbeSpaces) {
    const auto stem = renderer + "_probe_" + space;
    if (!render(gman, renderer, stem, {camera, shaderShift, objectTilt, space})) {
      continue;
    }
    const auto image = readGmanTIFF(stem + ".tif");
    check(image.ok && image.width == kSize && image.height == kSize, stem + " is readable at its size");
    if (!image.ok || image.width != kSize || image.height != kSize) {
      continue;
    }
    const auto pixel = image.at(kSize / 2, kSize / 2);
    const auto expected = probeColour(probe, space);
    const auto observed = std::array<int, 3>{int(TIFFGetR(pixel)), int(TIFFGetG(pixel)), int(TIFFGetB(pixel))};
    auto worst = 0;
    for (auto i = std::size_t{0}; i < 3; ++i) {
      worst = std::max(worst, std::abs(observed[i] - static_cast<int>(std::lround(expected.channel[i] * 255.0))));
    }
    std::printf("%s probe %s: observed (%d, %d, %d), closed form (%.1f, %.1f, %.1f)\n", renderer.c_str(), space,
                observed[0], observed[1], observed[2], expected.channel[0] * 255.0, expected.channel[1] * 255.0,
                expected.channel[2] * 255.0);
    check(worst <= GOLDEN_CHANNEL_TOL,
          std::format("{}: the centre pixel under \"{}\" is within {} of its closed form, worst difference {}",
                      renderer, space, GOLDEN_CHANNEL_TOL, worst));
  }
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <renderer>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto renderer = std::string(argv[2]);

  testObjectSpaceFollowsTheObject(gman, renderer);
  testWorldSpaceStaysPut(gman, renderer);
  const auto probe = closedForms();
  testProbeSeparatesTheFourSpaces(probe);
  testProbeColours(gman, renderer, probe);
  return checkSummary(("shading spaces render alike under " + renderer).c_str());
}
