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
 * A texture finer than a pixel, and the shadow of an opacity map finer than
 * one, look in the z-buffer, the ray tracer and the path tracer as they do in
 * the ray tracer at 16 by 16 samples that reads each at a point. One ambient
 * light lights the z-buffer's scenes, so the pictures differ only in how they
 * read textures and cover edges. Errors are RMS differences in counts of 255.
 *
 * usage: textureaveraging <gman-binary>
 */

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <format>
#include <numbers>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <tiffio.h>

#include "check.h"
#include "goldenimage.h"
#include "rendercompare.h"

namespace {

constexpr char const* kZBuffer = "gmanzbuffer";
constexpr char const* kRayTracer = "gmanraytracer";
constexpr char const* kPathTracer = "gmanpathtracer";
constexpr char const* kAmbient = "LightSource \"ambientlight\" 1 \"intensity\" [1]\n";
constexpr uint32_t kSide = 120;
constexpr uint32_t kTexels = 512;
constexpr int kTracedSamples = 16;
constexpr int kShadedSamples = 8;

struct Scene {
  std::string name;
  std::string camera;
  std::string world;
  // For a distant scene, halfway between the error of a read at a point and that of the average.
  double largestError = 0;
  std::string light = kAmbient;
};

std::string width(double value) { return std::format("Option \"texture\" \"float width\" [{}]\n", value); }

std::string rib(Scene const& scene, std::string const& name, int samples, std::string const& settings) {
  return std::format("Display \"{}.tif\" \"file\" \"rgba\"\n"
                     "Format {} {} 1\n"
                     "PixelSamples {} {}\n"
                     "{}{}"
                     "WorldBegin\n"
                     "{}"
                     "{}"
                     "WorldEnd\n",
                     name, kSide, kSide, samples, samples, settings, scene.camera, scene.light, scene.world);
}

GmanImage diced(std::string const& gman, Scene const& scene, std::string const& tag, std::string const& settings = "") {
  const auto name = scene.name + "-" + tag;
  return render(gman, kZBuffer, name, rib(scene, name, 2, settings));
}

GmanImage rayTraced(std::string const& gman, Scene const& scene, std::string const& tag, int samples,
                    std::string const& settings = "") {
  const auto name = scene.name + "-" + tag;
  return render(gman, kRayTracer, name, rib(scene, name, samples, settings));
}

GmanImage pathTraced(std::string const& gman, Scene const& scene, std::string const& tag, int samples, int paths,
                     std::string const& settings = "") {
  const auto name = scene.name + "-" + tag;
  const auto option = std::format("Option \"pathtracer\" \"integer samples\" [{}]\n", paths);
  return render(gman, kPathTracer, name, rib(scene, name, samples, option + settings));
}

// The finely sampled picture that every other is measured against.
GmanImage traced(std::string const& gman, Scene const& scene) {
  return rayTraced(gman, scene, "traced", kTracedSamples, width(0));
}

double error(GmanImage const& a, GmanImage const& b) { return 255.0 * rms(a, b); }

double grey(GmanImage const& image, uint32_t x, uint32_t y) {
  const auto pixel = image.at(x, y);
  return (TIFFGetR(pixel) + TIFFGetG(pixel) + TIFFGetB(pixel)) / 3.0;
}

// The mean step between neighbouring pixels, along rows and down columns.
double contrast(GmanImage const& image) {
  if (!image.ok) {
    return 0.0;
  }
  auto sum = 0.0;
  for (auto y = uint32_t{1}; y < image.height; ++y) {
    for (auto x = uint32_t{1}; x < image.width; ++x) {
      sum +=
          std::fabs(grey(image, x, y) - grey(image, x - 1, y)) + std::fabs(grey(image, x, y) - grey(image, x, y - 1));
    }
  }
  return sum / (static_cast<double>(image.width - 1) * (image.height - 1));
}

// The largest difference of a channel between two pictures, within radius pixels of the middle; 255 where either is
// missing.
int largestDifference(GmanImage const& a, GmanImage const& b, double radius) {
  if (!a.ok || !b.ok || a.raster.size() != b.raster.size()) {
    return 255;
  }
  auto largest = 0;
  for (auto y = uint32_t{0}; y < a.height; ++y) {
    for (auto x = uint32_t{0}; x < a.width; ++x) {
      if (std::hypot(x + 0.5 - a.width / 2.0, y + 0.5 - a.height / 2.0) <= radius) {
        largest = std::max(largest, largestChannelDifference(a.at(x, y), b.at(x, y)));
      }
    }
  }
  return largest;
}

// Rows of black blocks of uneven widths on white, as sharp as text.
void writeTextMap() {
  auto rng = std::mt19937(3);
  auto black = std::vector<bool>(std::size_t{kTexels} * kTexels, false);
  constexpr auto rowHeight = 32u;
  for (auto row = 0u; row < kTexels / rowHeight; ++row) {
    for (auto x = 5u; x < kTexels - 20;) {
      const auto wide = 3 + rng() % 15;
      const auto top = row * rowHeight + 6 + rng() % 7;
      for (auto y = top; y < row * rowHeight + 27; ++y) {
        for (auto i = x; i <= x + wide; ++i) {
          black[std::size_t{kTexels} * y + i] = true;
        }
      }
      x += wide + 3 + rng() % 9;
    }
  }
  writeGrey("text.tif", kTexels, [&](uint32_t x, uint32_t y) { return black[std::size_t{kTexels} * y + x] ? 0 : 255; });
}

void writeMaps() {
  auto rng = std::mt19937(7);
  writeStrandMaps();
  writeTextMap();
  writeGrey("stripe.tif", kTexels, [](uint32_t x, uint32_t) { return x / 2 % 2 * 255; });
  writeGrey("check.tif", kTexels, [](uint32_t x, uint32_t y) { return (x / 16 + y / 16) % 2 * 200 + 30; });
  writeGrey("fine.tif", kTexels, [](uint32_t x, uint32_t y) { return (x + y) % 2 * 255; });
  writeGrey("noise.tif", kTexels, [&](uint32_t, uint32_t) { return rng() % 2 * 255; });
  writeGrey("coarse.tif", 28, [&](uint32_t, uint32_t) { return rng() % 2 * 255; });
  writeGrey("grey.tif", 4, [](uint32_t, uint32_t) { return 128; });
  // One brown under the strands and between them: averaged colour keeps it.
  auto brown = std::vector<unsigned char>();
  for (auto i = std::size_t{0}; i < 4 * 4; ++i) {
    brown.insert(brown.end(), {60, 38, 22});
  }
  check(writeRgb("brown.tif", 4, 4, brown), "brown.tif writes");
}

std::string painted(std::string const& map) {
  return std::format("Surface \"paintedplastic\" \"Ka\" [1] \"Kd\" [0] \"Ks\" [0] \"string texturename\" [\"{}\"]\n",
                     map);
}

// A square of half units a side about the z axis, at depth z, with the whole texture across it.
std::string card(double z = 0, double half = 1, std::string const& st = "0 1 1 1 1 0 0 0") {
  return std::format("Polygon \"P\" [{0} {0} {2}  {1} {0} {2}  {1} {1} {2}  {0} {1} {2}] \"st\" [{3}]\n", -half, half,
                     z, st);
}

std::string perspective(double fov, double distance, std::string const& turn = "") {
  return std::format("Projection \"perspective\" \"fov\" [{}]\nTranslate 0 0 {}\n{}", fov, distance, turn);
}

std::string const kWideAngle = "Projection \"perspective\" \"fov\" [50]\n";

Scene nearText() { return {"text", perspective(40, 3), painted("text.tif") + card()}; }

// Strands of hair, brown, that reflect diffuse of the light on them.
std::string strands(double diffuse) {
  return std::format("Surface \"paintedplastic\" \"Ka\" [1] \"Kd\" [{}] \"Ks\" [0] \"string texturename\""
                     " [\"brown.tif\"] \"string opacityname\" [\"strand-opacity.tif\"]\n",
                     diffuse);
}

// Strands of hair before a grey card, far enough that a pixel covers about 17 texels.
Scene hair() {
  return {"hair", perspective(40, 9),
          "Surface \"matte\" \"Ka\" [1] \"Kd\" [0]\nColor [.5 .5 .5]\n" + card(0.5, 1.5) + "Color [1 1 1]\n" +
              strands(0) + card(),
          3.0};
}

// A checkered floor that runs to the horizon.
Scene checkeredFloor() {
  return {"floor", kWideAngle,
          painted("check.tif") + "Polygon \"P\" [-8 -1 .5  8 -1 .5  8 -1 30  -8 -1 30] \"st\" [0 0 1 0 1 1 0 1]\n",
          8.7};
}

// The strands before a wall that a distant lamp lights, so that the wall takes their shadow.
Scene hairShadow() {
  return {"hairshadow", perspective(40, 11),
          "Surface \"matte\"\n" + card(0.6, 2) + "Translate -.5 .6 0\n" + strands(0.6) + card(-0.4, 0.9), 0,
          "LightSource \"distantlight\" 1 \"intensity\" [1] \"from\" [-1 1.2 -2] \"to\" [0 0 0]\n"};
}

// A card cut out as text just before a point lamp, whose shadow on the wall behind is ten times as large.
Scene slide() {
  return {"slide", perspective(40, 5),
          "Surface \"matte\"\n" + card(2, 2) +
              "Surface \"paintedplastic\" \"Ka\" [1] \"Kd\" [.6] \"Ks\" [0] \"string opacityname\" [\"text.tif\"]\n" +
              card(-0.7, 0.3),
          0, "LightSource \"pointlight\" 1 \"intensity\" [9] \"from\" [0 0 -1]\n"};
}

// The inside of a mirrored hemisphere, which shows the text card before it.
Scene concaveMirror() {
  return {"concave", perspective(40, 1),
          "Surface \"mirror\"\nSphere 4 0 4 360\n" + painted("text.tif") + "Translate .6 0 .2\n" + card(0, 0.5)};
}

std::vector<Scene> distantScenes() {
  return {hair(),
          {"stripe", perspective(40, 3, "Rotate 7 0 0 1\n"), painted("stripe.tif") + card(), 25.7},
          checkeredFloor(),
          {"textfar", perspective(40, 9, "Rotate 5 0 0 1\n"), painted("text.tif") + card(), 8.7},
          {"sphere", perspective(40, 3), painted("stripe.tif") + "Rotate 90 1 0 0\nSphere 1 -1 1 360\n", 22.8},
          {"patch", perspective(40, 3, "Rotate 40 0 1 0\n"),
           painted("stripe.tif") + "Patch \"bilinear\" \"P\" [-1 1 0  1 1 .3  -1 -1 .3  1 -1 0]\n", 25.3},
          // Far off the axis, where the direction to a point is far from the direction of view.
          {"ortho", "ScreenWindow 5 7 -1 1\nProjection \"orthographic\"\nTranslate 6 0 1\nScale .9 .9 .9\n",
           painted("text.tif") + card(), 17.5}};
}

void checkError(std::string const& gman) {
  for (auto const& scene : distantScenes()) {
    const auto reference = traced(gman, scene);
    const auto found = error(diced(gman, scene, "averaged"), reference);
    const auto atAPoint = error(diced(gman, scene, "point", width(0)), reference);
    check(found < scene.largestError, std::format("{}: the error is under {} (got {}, at a point {})", scene.name,
                                                  scene.largestError, found, atAPoint));
    if (scene.name == "hair") {
      check(atAPoint > 2 * found,
            std::format("hair: a width of 0 has over twice the error of 1 ({} against {})", atAPoint, found));
    }
  }
}

void checkSharpness(std::string const& gman) {
  const auto scene = nearText();
  const auto reference = traced(gman, scene);
  const auto averaged = diced(gman, scene, "averaged");
  const auto atAPoint = diced(gman, scene, "point", width(0));
  const auto soft = diced(gman, scene, "soft", width(2));
  check(error(soft, reference) > 1.3 * error(averaged, reference),
        std::format("text: a width of 2 has over 1.3 times the error of 1 ({} against {})", error(soft, reference),
                    error(averaged, reference)));
  check(contrast(averaged) >= 0.85 * contrast(atAPoint),
        std::format("text: the step between pixels keeps 0.85 of its value at a width of 0 ({} of {})",
                    contrast(averaged), contrast(atAPoint)));

  const auto magnified = Scene{"magnified", perspective(40, 3), painted("coarse.tif") + card()};
  const auto same = diced(gman, magnified, "averaged");
  const auto point = diced(gman, magnified, "point", width(0));
  check(same.ok && same.raster == point.raster, "magnified: the picture is that of a width of 0, to the bit");

  const auto quarter = "ShadingRate .25\n";
  const auto fineAveraged = error(diced(gman, scene, "quarter", quarter), reference);
  const auto finePoint = error(diced(gman, scene, "quarterpoint", quarter + width(0)), reference);
  check(fineAveraged < 1.2 * finePoint,
        std::format("text, ShadingRate .25: the error is under 1.2 times that of a width of 0 ({} against {})",
                    fineAveraged, finePoint));
}

// A ShadingRate above 1 still averages over one pixel.
void checkCoarseShading(std::string const& gman) {
  const auto scene = Scene{"coarseshading", perspective(40, 4), painted("noise.tif") + card()};
  const auto coarse = "ShadingRate 4\n";
  const auto averaged = contrast(diced(gman, scene, "averaged", coarse));
  const auto atAPoint = contrast(diced(gman, scene, "point", coarse + width(0)));
  check(averaged > 0.24 * atAPoint,
        std::format("ShadingRate 4: the step between pixels is over 0.24 of its value at a width of 0 ({} of {})",
                    averaged, atAPoint));
}

// A square with a hole, each side with a corner in line with its ends, turned about the view. Ear clipping cuts
// triangles without area from such corners, and rounding gives some a little.
Scene holedSquare(std::string const& map) {
  return {"holed-" + map, perspective(30, 9, "Rotate 31 0 0 1\n"),
          painted(map + ".tif") + "GeneralPolygon [8 8] \"P\" ["
                                  "-1 -1 0  .3 -1 0  1 -1 0  1 .3 0  1 1 0  .3 1 0  -1 1 0  -1 .3 0  "
                                  "-.4 -.4 0  -.4 .12 0  -.4 .4 0  .12 .4 0  .4 .4 0  .4 .12 0  .4 -.4 0  .12 -.4 0] "
                                  "\"st\" ["
                                  "0 1  .65 1  1 1  1 .35  1 0  .65 0  0 0  0 .35  "
                                  ".3 .7  .3 .44  .3 .3  .56 .3  .7 .3  .7 .44  .7 .7  .56 .7]\n"};
}

Scene ball(std::string const& map) {
  return {"ball-" + map, perspective(40, 8), painted(map + ".tif") + "Sphere 1 -1 1 360\n"};
}

// Texels black and white one by one, seen from so far that a pixel covers several, shade as their mean does.
void checkSpecks(std::string const& gman) {
  const auto holed = largestDifference(diced(gman, holedSquare("fine"), "averaged"),
                                       diced(gman, holedSquare("grey"), "averaged"), kSide);
  check(holed <= 4, std::format("square with a hole: within 4 counts of grey (worst {})", holed));
  // The sphere's radius in pixels from 8 units off; its seam and both its poles' neighbourhoods are read inside 0.8 of
  // it.
  const auto radius = kSide / 2.0 / std::tan(20.0 * std::numbers::pi / 180.0) / std::sqrt(63.0);
  const auto worst =
      largestDifference(diced(gman, ball("fine"), "averaged"), diced(gman, ball("grey"), "averaged"), 0.8 * radius);
  check(worst <= 4, std::format("sphere: within 4 counts of grey inside 0.8 of its radius (worst {})", worst));
}

// A square whose st no one affine map gives, so each of its triangles takes its own steps. The ray tracer splits it
// along the other diagonal, so the z-buffer shading each sample is its reference.
void checkOwnSteps(std::string const& gman) {
  const auto scene = Scene{"uneven", perspective(30, 4), painted("noise.tif") + card(0, 1, ".1 0 .1 .1 1 1 0 0")};
  const auto reference = render(gman, kZBuffer, "uneven-reference",
                                rib(scene, "uneven-reference", kShadedSamples, "ShadingRate .02\n" + width(0)));
  const auto found = error(diced(gman, scene, "averaged"), reference);
  check(found < 15.8, std::format("uneven square: the error is under 15.8 (got {})", found));
}

// A floor that passes under the eye.
Scene underFloor(std::string const& map) {
  return {"underfloor-" + map, kWideAngle,
          painted(map + ".tif") +
              "Polygon \"P\" [-40 -1 -40  40 -1 -40  40 -1 40  -40 -1 40] \"st\" [0 0 1 0 1 1 0 1]\n"};
}

void checkUnderFloor(std::string const& gman) {
  const auto scene = underFloor("noise");
  const auto found = error(diced(gman, scene, "averaged"), traced(gman, scene));
  // Halfway between the error of an area ten times too small and that of this one.
  check(found < 9.1, std::format("floor under the eye: the error is under 9.1 (got {})", found));

  const auto flat = underFloor("grey");
  const auto worst = largestDifference(diced(gman, flat, "averaged"), diced(gman, flat, "point", width(0)), kSide);
  check(worst <= 1, std::format("floor under the eye: a constant texture stays constant (worst {})", worst));
}

// The ray tracer at 2 by 2 keeps to the finely sampled picture, hair and its shadow included.
void checkTracedError(std::string const& gman) {
  // Halfway between the error of a read at a point and that of the average.
  const auto scenes = std::vector<std::pair<Scene, double>>{
      {hair(), 1.5}, {checkeredFloor(), 4.9}, {nearText(), 6.8}, {hairShadow(), 4.3}};
  for (auto const& [scene, largest] : scenes) {
    const auto reference = traced(gman, scene);
    const auto found = error(rayTraced(gman, scene, "averaged2", 2), reference);
    const auto atAPoint = error(rayTraced(gman, scene, "point2", 2, width(0)), reference);
    check(found < largest, std::format("ray traced {}: the error is under {} (got {}, at a point {})", scene.name,
                                       largest, found, atAPoint));
  }

  // A shadow magnified from a card at a lamp, and text that a mirror shows, read at a point.
  for (auto const& scene : {slide(), concaveMirror()}) {
    const auto reference = traced(gman, scene);
    const auto found = error(rayTraced(gman, scene, "averaged2", 2), reference);
    const auto atAPoint = error(rayTraced(gman, scene, "point2", 2, width(0)), reference);
    check(found <= 1.02 * atAPoint, std::format("ray traced {}: the error is at most 1.02 times that at a width of 0 "
                                                "({} against {})",
                                                scene.name, found, atAPoint));
  }
}

// A picture of many samples is as sharp as one that reads at a point.
void checkTracedSharpness(std::string const& gman) {
  const auto scene = nearText();
  const auto traced8 = contrast(rayTraced(gman, scene, "many", 8));
  const auto point8 = contrast(rayTraced(gman, scene, "manypoint", 8, width(0)));
  check(
      std::fabs(traced8 - point8) <= 0.01 * point8,
      std::format("ray traced text at 8 by 8: the step between pixels is within 1% of that at a width of 0 ({} of {})",
                  traced8, point8));
  const auto path = contrast(pathTraced(gman, scene, "manypath", 4, 16));
  const auto pathPoint = contrast(pathTraced(gman, scene, "manypathpoint", 4, 16, width(0)));
  check(
      std::fabs(path - pathPoint) <= 0.01 * pathPoint,
      std::format("path traced text at 4 by 4: the step between pixels is within 1% of that at a width of 0 ({} of {})",
                  path, pathPoint));
}

void checkPathError(std::string const& gman) {
  const auto scene = hair();
  const auto reference = traced(gman, scene);
  const auto averaged = error(pathTraced(gman, scene, "path", 2, 4), reference);
  const auto atAPoint = error(pathTraced(gman, scene, "pathpoint", 2, 4, width(0)), reference);
  check(averaged <= atAPoint,
        std::format("path traced hair: a width of 1 has no more error than 0 ({} against {})", averaged, atAPoint));
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <gman-binary>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);

  writeMaps();
  checkError(gman);
  checkSharpness(gman);
  checkCoarseShading(gman);
  checkSpecks(gman);
  checkOwnSteps(gman);
  checkUnderFloor(gman);
  checkTracedError(gman);
  checkTracedSharpness(gman);
  checkPathError(gman);

  return checkSummary("textureaveraging holds");
}
