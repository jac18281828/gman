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
 * A scene names a coordinate system with CoordinateSystem and a shader reads it
 * with transform under the z-buffer, the ray tracer and the path tracer. The
 * spacecolor plugin paints a point as 0.5 + 0.5 * its coordinate in the space
 * named by its "string space" parameter, under one unit ambient light.
 *
 * A sphere shaded in "marker", a system declared in an attribute block under a
 * transform unlike the camera's, the object's and the shader's, has a centre
 * pixel that is a closed form of the scene's matrices, and the closed form
 * differs from those of the object, shader, world and current spaces. Two
 * spheres under one surface, with "marker" redefined between them, each take the
 * definition current at their request. A sphere placed with CoordSysTransform
 * renders as the same sphere declared directly under the recorded
 * transformation, and differs from the scene with no CoordSysTransform.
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
constexpr double kCameraDistance = 5.0;
constexpr double kShaderShift = 1.0;
constexpr double kObjectTiltDegrees = 60.0;
constexpr double kSphereRadius = 1.0;
constexpr double kSmallRadius = 0.5;
constexpr double kSphereOffset = 0.7;
constexpr int kProbeSeparation = 64;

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

Rows multiply(Rows const& a, Rows const& b) {
  auto product = Rows{};
  for (auto i = std::size_t{0}; i < 4; ++i) {
    for (auto j = std::size_t{0}; j < 4; ++j) {
      for (auto k = std::size_t{0}; k < 4; ++k) {
        product[i][j] += a[i][k] * b[k][j];
      }
    }
  }
  return product;
}

Rows transposed(Rows const& rows) {
  auto result = Rows{};
  for (auto i = std::size_t{0}; i < 4; ++i) {
    for (auto j = std::size_t{0}; j < 4; ++j) {
      result[i][j] = rows[j][i];
    }
  }
  return result;
}

struct Placement {
  Rows forward = identityRows();
  Rows backward = identityRows();
};

Placement translation(double x, double y, double z) {
  auto placement = Placement();
  placement.forward[3] = {x, y, z, 1.0};
  placement.backward[3] = {-x, -y, -z, 1.0};
  return placement;
}

Placement rotationAboutZ(double degrees) {
  auto placement = Placement();
  const auto angle = radians(degrees);
  placement.forward[0][0] = std::cos(angle);
  placement.forward[0][1] = std::sin(angle);
  placement.forward[1][0] = -std::sin(angle);
  placement.forward[1][1] = std::cos(angle);
  placement.backward = transposed(placement.forward);
  return placement;
}

Placement rotationAboutX(double degrees) {
  auto placement = Placement();
  const auto angle = radians(degrees);
  placement.forward[1][1] = std::cos(angle);
  placement.forward[1][2] = std::sin(angle);
  placement.forward[2][1] = -std::sin(angle);
  placement.forward[2][2] = std::cos(angle);
  placement.backward = transposed(placement.forward);
  return placement;
}

Placement scaling(double x, double y, double z) {
  auto placement = Placement();
  placement.forward[0][0] = x;
  placement.forward[1][1] = y;
  placement.forward[2][2] = z;
  placement.backward[0][0] = 1.0 / x;
  placement.backward[1][1] = 1.0 / y;
  placement.backward[2][2] = 1.0 / z;
  return placement;
}

Placement afterStep(Placement const& current, Placement const& step) {
  return {multiply(step.forward, current.forward), multiply(current.backward, step.backward)};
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

struct Pixel {
  std::uint32_t x;
  std::uint32_t y;
};

Triple minus(Triple const& p, Triple const& offset) { return {p[0] - offset[0], p[1] - offset[1], p[2] - offset[2]}; }

Pixel pixelOver(Triple const& centre) {
  const auto reach = std::tan(radians(kFovDegrees / 2.0));
  const auto size = static_cast<double>(kSize);
  const auto x = std::floor((centre[0] / (centre[2] * reach) + 1.0) / 2.0 * size);
  const auto y = std::floor((-centre[1] / (centre[2] * reach) + 1.0) / 2.0 * size);
  return {static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y)};
}

Triple hitAt(Pixel pixel, Triple const& centre, double radius) {
  const auto reach = std::tan(radians(kFovDegrees / 2.0));
  const auto size = static_cast<double>(kSize);
  const auto screenX = 2.0 * (static_cast<double>(pixel.x) + 0.5) / size - 1.0;
  const auto screenY = 2.0 * (static_cast<double>(pixel.y) + 0.5) / size - 1.0;
  const auto direction = Triple{screenX * reach, -screenY * reach, 1.0};
  auto a = 0.0;
  auto b = 0.0;
  auto c = 0.0;
  for (auto i = std::size_t{0}; i < 3; ++i) {
    a += direction[i] * direction[i];
    b += direction[i] * centre[i];
    c += centre[i] * centre[i];
  }
  const auto discriminant = b * b - a * (c - radius * radius);
  const auto along = (b - std::sqrt(discriminant)) / a;
  return {direction[0] * along, direction[1] * along, direction[2] * along};
}

std::string ribOf(std::string const& tif, std::string const& body) {
  return std::format("Display \"{}\" \"file\" \"rgb\"\n"
                     "Format {} {} 1\n"
                     "PixelSamples 1 1\n"
                     "PixelFilter \"box\" 1 1\n"
                     "Projection \"perspective\" \"fov\" [{}]\n"
                     "Clipping 0.5 50\n"
                     "Translate 0 0 {}\n"
                     "WorldBegin\n"
                     "LightSource \"ambientlight\" 1 \"intensity\" [1]\n"
                     "{}"
                     "WorldEnd\n",
                     tif, kSize, kSize, kFovDegrees, kCameraDistance, body);
}

bool render(std::string const& gman, std::string const& renderer, std::string const& stem, std::string const& body) {
  const auto tif = stem + ".tif";
  const auto rib = stem + ".rib";
  std::ofstream(rib) << ribOf(tif, body);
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

Placement atCamera() { return translation(0.0, 0.0, kCameraDistance); }

struct Definition {
  std::string rib;
  Placement placement;
};

Definition firstDefinition() {
  auto placement = atCamera();
  placement = afterStep(placement, translation(0.8, 0.5, -0.6));
  placement = afterStep(placement, rotationAboutZ(40.0));
  placement = afterStep(placement, scaling(1.5, 1.0, 0.8));
  return {"Translate 0.8 0.5 -0.6\nRotate 40 0 0 1\nScale 1.5 1 0.8\n", placement};
}

Definition secondDefinition() {
  auto placement = atCamera();
  placement = afterStep(placement, translation(-0.9, 0.4, 0.5));
  placement = afterStep(placement, rotationAboutZ(-25.0));
  placement = afterStep(placement, scaling(1.0, 1.4, 1.0));
  return {"Translate -0.9 0.4 0.5\nRotate -25 0 0 1\nScale 1 1.4 1\n", placement};
}

std::string declaration(Definition const& definition) {
  return "AttributeBegin\n" + definition.rib + "CoordinateSystem \"marker\"\nAttributeEnd\n";
}

struct Probe {
  Pixel pixel;
  Triple camera;
};

Colour inMarker(Probe const& probe, Definition const& definition) {
  return colourOf(pointThrough(definition.placement.backward, probe.camera));
}

void printProbe(std::string const& renderer, std::string const& label, Pixel pixel, Colour const& expected,
                std::array<int, 3> const& observed) {
  std::printf("%s probe %s at (%u, %u): observed (%d, %d, %d), closed form (%.1f, %.1f, %.1f)\n", renderer.c_str(),
              label.c_str(), pixel.x, pixel.y, observed[0], observed[1], observed[2], expected.channel[0] * 255.0,
              expected.channel[1] * 255.0, expected.channel[2] * 255.0);
}

void checkProbe(std::string const& renderer, std::string const& label, GmanImage const& image, Pixel pixel,
                Colour const& expected) {
  const auto value = image.at(pixel.x, pixel.y);
  const auto observed = std::array<int, 3>{int(TIFFGetR(value)), int(TIFFGetG(value)), int(TIFFGetB(value))};
  auto worst = 0;
  for (auto i = std::size_t{0}; i < 3; ++i) {
    worst = std::max(worst, std::abs(observed[i] - static_cast<int>(std::lround(expected.channel[i] * 255.0))));
  }
  printProbe(renderer, label, pixel, expected, observed);
  check(worst <= GOLDEN_CHANNEL_TOL,
        std::format("{}: the pixel under {} is within {} of its closed form, worst difference {}", renderer, label,
                    GOLDEN_CHANNEL_TOL, worst));
}

GmanImage readRendered(std::string const& stem) {
  const auto image = readGmanTIFF(stem + ".tif");
  check(image.ok && image.width == kSize && image.height == kSize, stem + " is readable at its size");
  return image;
}

void testNamedSpace(std::string const& gman, std::string const& renderer) {
  const auto marker = firstDefinition();
  const auto sphereCentre = Triple{0.0, 0.0, kCameraDistance + kShaderShift};
  const auto pixel = Pixel{kSize / 2, kSize / 2};
  const auto camera = hitAt(pixel, sphereCentre, kSphereRadius);
  const auto probe = Probe{pixel, camera};

  const auto world = colourOf(minus(camera, {0.0, 0.0, kCameraDistance}));
  const auto shader = colourOf(minus(camera, {0.0, 0.0, kCameraDistance + kShaderShift}));
  const auto object = colourOf(pointThrough(rotationAboutX(kObjectTiltDegrees).backward, minus(camera, sphereCentre)));
  const auto current = colourOf(camera);
  const auto expected = inMarker(probe, marker);
  check(separated(expected, world), "plumbing: the marker colour differs from the world colour by at least 64/255");
  check(separated(expected, shader), "plumbing: the marker colour differs from the shader colour by at least 64/255");
  check(separated(expected, current), "plumbing: the marker colour differs from the current colour by at least 64/255");
  check(separated(expected, object), "plumbing: the marker colour differs from the object colour by at least 64/255");

  const auto body = declaration(marker) + std::format("Translate 0 0 {}\n", kShaderShift) +
                    "Surface \"spacecolor\" \"string space\" [\"marker\"]\n" +
                    std::format("Rotate {} 1 0 0\n", kObjectTiltDegrees) +
                    std::format("Sphere {} {} {} 360\n", kSphereRadius, -kSphereRadius, kSphereRadius);
  const auto stem = renderer + "_named_space";
  if (!render(gman, renderer, stem, body)) {
    return;
  }
  const auto image = readRendered(stem);
  if (image.ok && image.width == kSize && image.height == kSize) {
    checkProbe(renderer, "\"marker\"", image, pixel, expected);
  }
}

void testRedefinition(std::string const& gman, std::string const& renderer) {
  const auto first = firstDefinition();
  const auto second = secondDefinition();
  const auto leftCentre = Triple{-kSphereOffset, 0.0, kCameraDistance};
  const auto rightCentre = Triple{kSphereOffset, 0.0, kCameraDistance};
  const auto leftPixel = pixelOver(leftCentre);
  const auto rightPixel = pixelOver(rightCentre);
  const auto left = Probe{leftPixel, hitAt(leftPixel, leftCentre, kSmallRadius)};
  const auto right = Probe{rightPixel, hitAt(rightPixel, rightCentre, kSmallRadius)};
  check(separated(inMarker(left, first), inMarker(left, second)),
        "plumbing: the two definitions give the left sphere colours that differ by at least 64/255");
  check(separated(inMarker(right, first), inMarker(right, second)),
        "plumbing: the two definitions give the right sphere colours that differ by at least 64/255");

  const auto sphere = [](double x) {
    return std::format("TransformBegin\nTranslate {} 0 0\nSphere {} {} {} 360\nTransformEnd\n", x, kSmallRadius,
                       -kSmallRadius, kSmallRadius);
  };
  const auto body = declaration(first) + "Surface \"spacecolor\" \"string space\" [\"marker\"]\n" +
                    sphere(-kSphereOffset) + declaration(second) + sphere(kSphereOffset);
  const auto stem = renderer + "_redefinition";
  if (!render(gman, renderer, stem, body)) {
    return;
  }
  const auto image = readRendered(stem);
  if (image.ok && image.width == kSize && image.height == kSize) {
    checkProbe(renderer, "the first definition of \"marker\"", image, leftPixel, inMarker(left, first));
    checkProbe(renderer, "the second definition of \"marker\"", image, rightPixel, inMarker(right, second));
  }
}

void testPlacement(std::string const& gman, std::string const& renderer) {
  const auto surface = std::string("Surface \"spacecolor\" \"string space\" [\"current\"]\n");
  const auto sphere = std::format("Sphere {} {} {} 360\n", kSphereRadius, -kSphereRadius, kSphereRadius);
  const auto spot = std::string("Translate 0.6 -0.4 1\n");
  const auto placed = std::string("TransformBegin\nTranslate -1 0.5 0\nRotate 30 0 1 0\n");

  const auto viaName = surface + "TransformBegin\n" + spot + "CoordinateSystem \"spot\"\nTransformEnd\n" + placed +
                       "CoordSysTransform \"spot\"\n" + sphere + "TransformEnd\n";
  const auto direct = surface + "TransformBegin\n" + spot + sphere + "TransformEnd\n";
  const auto withoutName = surface + "TransformBegin\n" + spot + "CoordinateSystem \"spot\"\nTransformEnd\n" + placed +
                           sphere + "TransformEnd\n";
  const auto viaStem = renderer + "_placed";
  const auto directStem = renderer + "_direct";
  const auto controlStem = renderer + "_unplaced";
  const auto rendered = render(gman, renderer, viaStem, viaName) && render(gman, renderer, directStem, direct) &&
                        render(gman, renderer, controlStem, withoutName);
  if (!rendered) {
    return;
  }
  checkGoldenImage(viaStem + ".tif", directStem + ".tif", GOLDEN_CHANNEL_TOL, GOLDEN_MAX_FRACTION,
                   renderer + "_placed_diff.tif");
  const auto placedImage = readGmanTIFF(viaStem + ".tif");
  const auto controlImage = readGmanTIFF(controlStem + ".tif");
  const auto comparable = placedImage.ok && controlImage.ok && placedImage.width == controlImage.width &&
                          placedImage.height == controlImage.height;
  check(comparable, renderer + ": the placed and unplaced renders are readable at one size");
  if (!comparable) {
    return;
  }
  const auto fraction = mismatchFraction(placedImage, controlImage);
  check(fraction > GOLDEN_MAX_FRACTION,
        std::format("{}: without CoordSysTransform the sphere differs from the placed one in {} of its pixels",
                    renderer, fraction));
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <renderer>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto renderer = std::string(argv[2]);

  testNamedSpace(gman, renderer);
  testRedefinition(gman, renderer);
  testPlacement(gman, renderer);
  return checkSummary(("named coordinate systems render alike under " + renderer).c_str());
}
