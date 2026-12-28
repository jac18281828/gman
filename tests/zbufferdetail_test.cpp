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
 * A textured polygon or curved shape of any size, before the camera, under it or
 * around it, looks in the z-buffer as it does in the ray tracer. Each scene
 * carries samples/floor16.tif once across each polygon or shape under one
 * ambient light, so the ray tracer adds no shadow and the two renderers differ
 * only where the z-buffer shades too few points. Floors far larger than the picture cover the
 * pixels the ray tracer covers.
 *
 * usage: zbufferdetail <gman-binary> <samples-dir>
 */

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <fstream>
#include <numbers>
#include <random>
#include <string>
#include <vector>

#include <tiffio.h>

#include "check.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr char const* kZBuffer = "gmanzbuffer";
constexpr char const* kRayTracer = "gmanraytracer";
constexpr double kLargestRms = 0.05;
constexpr uint32_t kWidth = 160;
constexpr uint32_t kHeight = 100;
constexpr uint32_t kStrandTexels = 512;
constexpr int kStrandCount = 46;

// One view of a polygon far larger than the picture, turned by a tilt about x
// and a yaw about y, whose cuts to the picture are sensitive to rounding.
struct HugeFloor {
  std::string name;
  uint32_t width;
  uint32_t height;
  double tilt;
  double yaw;
  std::string points;
};

struct Scene {
  std::string name;
  std::string camera;
  std::string world;
};

void writeText(std::string const& path, std::string const& contents) {
  auto file = std::ofstream(path, std::ios::binary | std::ios::trunc);
  file << contents;
}

GmanImage render(std::string const& gman, std::string const& renderer, std::string const& name,
                 std::string const& rib) {
  writeText(name + ".rib", rib);
  const auto run = runGman(gman, {"-r", renderer, name + ".rib"});
  check(run.exitStatus == 0, name + " renders under " + renderer);
  return readGmanTIFF(name + ".tif");
}

std::string sceneRib(Scene const& scene, std::string const& samples) {
  return std::format(
      "Display \"{}.tif\" \"file\" \"rgba\"\n"
      "Format {} {} 1\n"
      "{}"
      "WorldBegin\n"
      "LightSource \"ambientlight\" 1 \"intensity\" [1]\n"
      "Surface \"paintedplastic\" \"Ka\" [1] \"Kd\" [0] \"Ks\" [0] \"texturename\" [\"{}/floor16.tif\"]\n"
      "{}"
      "WorldEnd\n",
      scene.name, kWidth, kHeight, scene.camera, samples, scene.world);
}

// A polygon over four points with the whole texture across it.
std::string textured(std::string const& points) {
  return std::format("Polygon \"P\" [{}] \"st\" [0 0 1 0 1 1 0 1]\n", points);
}

std::string const kPerspective = "Projection \"perspective\" \"fov\" [60]\nClipping .05 1000\n";

// A box around the camera without its back wall.
std::string room() {
  return textured("-4 -1.6 -6  4 -1.6 -6  4 -1.6 10  -4 -1.6 10") +
         textured("-4 1.4 -6  4 1.4 -6  4 1.4 10  -4 1.4 10") +
         textured("-4 -1.6 -6  -4 1.4 -6  -4 1.4 10  -4 -1.6 10") +
         textured("4 -1.6 -6  4 1.4 -6  4 1.4 10  4 -1.6 10") + textured("-4 -1.6 10  4 -1.6 10  4 1.4 10  -4 1.4 10");
}

std::vector<Scene> scenes() {
  return {{"room", kPerspective + "Rotate 12 0 1 0\n", room()},
          {"floor", kPerspective, textured("-4000 -1.6 -6000  4000 -1.6 -6000  4000 -1.6 10000  -4000 -1.6 10000")},
          {"wall", kPerspective + "Translate 0 0 5\n", textured("-4 -3 0  4 -3 0  4 3 0  -4 3 0")},
          {"orthowall", "Projection \"orthographic\"\nClipping .05 100\nTranslate 0 0 5\nRotate 30 0 1 0\n",
           textured("-2 -1.5 0  2 -1.5 0  2 1.5 0  -2 1.5 0")},
          {"sphere", kPerspective + "Translate 0 0 3\n", "Sphere 1 -1 1 360\n"},
          {"torus", kPerspective + "Translate 0 0 3\nRotate 60 1 0 0\n", "Torus .8 .35 0 360 360\n"},
          {"pipe", kPerspective, "Translate 0 .3 0\nCylinder 1 -20 80 360\n"},
          {"ball", kPerspective, "Sphere 100 -100 100 360\n"}};
}

double difference(uint32_t a, uint32_t b) {
  const auto channel = [](int x, int y) { return (x - y) / 255.0; };
  const auto red = channel(TIFFGetR(a), TIFFGetR(b));
  const auto green = channel(TIFFGetG(a), TIFFGetG(b));
  const auto blue = channel(TIFFGetB(a), TIFFGetB(b));
  const auto alpha = channel(TIFFGetA(a), TIFFGetA(b));
  return red * red + green * green + blue * blue + alpha * alpha;
}

double rms(GmanImage const& a, GmanImage const& b) {
  if (!a.ok || !b.ok || a.raster.size() != b.raster.size()) {
    return 1.0;
  }
  auto sum = 0.0;
  for (auto i = std::size_t{0}; i < a.raster.size(); ++i) {
    sum += difference(a.raster[i], b.raster[i]);
  }
  return std::sqrt(sum / (4.0 * static_cast<double>(a.raster.size())));
}

void checkAgainstRayTracer(std::string const& gman, std::string const& samples) {
  for (auto const& scene : scenes()) {
    const auto rib = sceneRib(scene, samples);
    const auto traced = render(gman, kRayTracer, scene.name, rib);
    const auto diced = render(gman, kZBuffer, scene.name, rib);
    const auto error = rms(diced, traced);
    check(error < kLargestRms,
          std::format("{}: the z-buffer is within {} of the ray tracer (RMS {})", scene.name, kLargestRms, error));
  }
}

// A crop of the room shows the pixels of the full picture. A box filter one
// pixel wide keeps each pixel to its own samples, since the samples past a
// crop's edge are not taken.
void checkCrop(std::string const& gman, std::string const& samples) {
  auto scene = scenes().front();
  scene.camera = "PixelFilter \"box\" 1 1\n" + scene.camera;
  scene.name = "uncropped";
  const auto full = render(gman, kZBuffer, scene.name, sceneRib(scene, samples));
  scene.name = "cropped";
  scene.camera = "CropWindow 0.25 0.75 0.25 0.75\n" + scene.camera;
  const auto cropped = render(gman, kZBuffer, scene.name, sceneRib(scene, samples));
  const auto sized = full.ok && cropped.ok && cropped.width == kWidth / 2 && cropped.height == kHeight / 2;
  check(sized, "crop: the picture holds the cropped half of each side");
  if (!sized) {
    return;
  }
  auto largest = 0;
  for (auto y = uint32_t{0}; y < cropped.height; ++y) {
    for (auto x = uint32_t{0}; x < cropped.width; ++x) {
      largest = std::max(largest, largestChannelDifference(cropped.at(x, y), full.at(x + kWidth / 4, y + kHeight / 4)));
    }
  }
  check(largest <= 1, std::format("crop: every pixel matches the full picture within 1 count (worst {})", largest));
}

// The pixels whose alpha is at least least.
std::size_t pixelsWithAlpha(GmanImage const& image, int least) {
  return static_cast<std::size_t>(
      std::ranges::count_if(image.raster, [least](uint32_t p) { return static_cast<int>(TIFFGetA(p)) >= least; }));
}

// A floor of 100 units a millionth below the eye, without a Clipping request,
// fills the lower half of the picture.
void checkEyeAtFloor(std::string const& gman, std::string const& samples) {
  const auto scene = Scene{"eyefloor", "Projection \"perspective\" \"fov\" [60]\n",
                           textured("-50 -0.000001 -50  50 -0.000001 -50  50 -0.000001 50  -50 -0.000001 50")};
  const auto covered = pixelsWithAlpha(render(gman, kZBuffer, scene.name, sceneRib(scene, samples)), 1);
  check(covered >= 8000, std::format("eye at a floor: the floor covers at least 8000 pixels (got {})", covered));
}

// A wall wider than the picture fills it after the scene redeclares "fov".
void checkRedeclaredFov(std::string const& gman, std::string const& samples) {
  for (const auto fov : {120, 140}) {
    const auto scene = Scene{std::format("fov{}", fov),
                             std::format("Declare \"fov\" \"float\"\nProjection \"perspective\" \"fov\" [{}]\n"
                                         "Translate 0 0 5\n",
                                         fov),
                             textured("-100 -100 0  100 -100 0  100 100 0  -100 100 0")};
    const auto covered = pixelsWithAlpha(render(gman, kZBuffer, scene.name, sceneRib(scene, samples)), 255);
    check(covered == std::size_t{kWidth} * kHeight,
          std::format("redeclared fov {}: the wall fills the picture (covered {})", fov, covered));
  }
}

std::vector<HugeFloor> hugeFloors() {
  return {{"floor200000", 1280, 800, 3.173, 72.868,
           "-69049.84 -1.6 -173299.15  130950.16 -1.6 -173299.15  130950.16 -1.6 26700.85  -69049.84 -1.6 26700.85"},
          {"floor200000b", 640, 400, -6.303, 265.340,
           "-118257 -1.6 -62692.01  81743 -1.6 -62692.01  81743 -1.6 137307.99  -118257 -1.6 137307.99"},
          {"floor600000", 640, 400, 5.794, 96.675,
           "-532680.16 -1.6 -565031.99  67319.84 -1.6 -565031.99  67319.84 -1.6 34968.01  -532680.16 -1.6 34968.01"},
          {"floor2000000", 640, 400, -6.201, 101.422,
           "-934987.59 -1.6 -848311.02  1065012.41 -1.6 -848311.02  1065012.41 -1.6 1151688.98  "
           "-934987.59 -1.6 1151688.98"},
          {"floor2000000b", 640, 400, -0.762, 201.518,
           "-236420.95 -1.6 -1061829.87  1763579.05 -1.6 -1061829.87  1763579.05 -1.6 938170.13  "
           "-236420.95 -1.6 938170.13"},
          {"quad4000000", 160, 100, 0.0, 0.0,
           "5444943.5 5951076 3009364  1097148.12 1547047.5 -1582200.25  "
           "-2866645.75 -3072906.75 -1963101.62  1481149.75 1331121.88 2628462.75"}};
}

std::string hugeFloorRib(HugeFloor const& floor) {
  return std::format("Display \"{}.tif\" \"file\" \"rgba\"\n"
                     "Format {} {} 1\n"
                     "Projection \"perspective\" \"fov\" [60]\n"
                     "Rotate {} 1 0 0\n"
                     "Rotate {} 0 1 0\n"
                     "WorldBegin\n"
                     "LightSource \"ambientlight\" 1 \"intensity\" [1]\n"
                     "Polygon \"P\" [{}]\n"
                     "WorldEnd\n",
                     floor.name, floor.width, floor.height, floor.tilt, floor.yaw, floor.points);
}

// The pixels whose alpha differs by more than 32 of 255.
std::size_t pixelsOffInAlpha(GmanImage const& a, GmanImage const& b) {
  if (!a.ok || !b.ok || a.raster.size() != b.raster.size()) {
    return a.raster.size() + 1;
  }
  auto off = std::size_t{0};
  for (auto i = std::size_t{0}; i < a.raster.size(); ++i) {
    off += std::abs(static_cast<int>(TIFFGetA(a.raster[i])) - static_cast<int>(TIFFGetA(b.raster[i]))) > 32 ? 1 : 0;
  }
  return off;
}

// A very large floor cut to the picture covers it to the edge, as the ray tracer
// does.
void checkHugeFloors(std::string const& gman) {
  for (auto const& floor : hugeFloors()) {
    const auto rib = hugeFloorRib(floor);
    const auto traced = render(gman, kRayTracer, floor.name, rib);
    const auto off = pixelsOffInAlpha(render(gman, kZBuffer, floor.name, rib), traced);
    check(off <= 8,
          std::format("{}: all but 8 pixels are covered as the ray tracer covers them ({} off)", floor.name, off));
  }
}

bool writeRgb(std::string const& path, std::vector<unsigned char>& pixels) {
  auto* tif = TIFFOpen(path.c_str(), "w");
  if (tif == nullptr) {
    return false;
  }
  TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, kStrandTexels);
  TIFFSetField(tif, TIFFTAG_IMAGELENGTH, kStrandTexels);
  TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 8);
  TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, 3);
  TIFFSetField(tif, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
  TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB);
  TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, 1);
  auto ok = true;
  for (auto y = uint32_t{0}; y < kStrandTexels && ok; ++y) {
    ok = TIFFWriteScanline(tif, pixels.data() + std::size_t{3} * kStrandTexels * y, y, 0) >= 0;
  }
  TIFFClose(tif);
  return ok;
}

// An opacity map of wavy vertical strands, 3 to 9 texels wide, over
// kStrandTexels a side, and the colour of the strand on top at each texel.
void writeStrandMaps() {
  auto rng = std::mt19937(3);
  const auto uniform = [&rng](double lo, double hi) { return lo + (hi - lo) * (rng() / 4294967296.0); };
  const auto size = static_cast<double>(kStrandTexels);
  auto opacity = std::vector<double>(std::size_t{kStrandTexels} * kStrandTexels, 0.0);
  auto tone = opacity;
  for (auto strand = 0; strand < kStrandCount; ++strand) {
    const auto middle = uniform(0.0, size);
    const auto sway = uniform(2.0, 8.0);
    const auto waves = uniform(0.5, 2.0);
    const auto phase = uniform(0.0, 1.0);
    const auto half = uniform(1.5, 4.5);
    const auto shade = uniform(0.25, 1.0);
    for (auto y = uint32_t{0}; y < kStrandTexels; ++y) {
      const auto centre = middle + sway * std::sin(2.0 * std::numbers::pi * (y / size * waves + phase));
      for (auto x = uint32_t{0}; x < kStrandTexels; ++x) {
        const auto across = std::fabs(std::remainder(x - centre, size));
        const auto cover = std::clamp(half - across + 0.5, 0.0, 1.0);
        const auto at = std::size_t{kStrandTexels} * y + x;
        if (cover > opacity[at]) {
          tone[at] = shade;
          opacity[at] = cover;
        }
      }
    }
  }
  auto colour = std::vector<unsigned char>();
  auto alpha = std::vector<unsigned char>();
  for (auto i = std::size_t{0}; i < opacity.size(); ++i) {
    for (const auto tint : {0.75, 0.5, 0.6}) {
      colour.push_back(static_cast<unsigned char>(255.0 * tint * tone[i]));
      alpha.push_back(static_cast<unsigned char>(255.0 * opacity[i]));
    }
  }
  check(writeRgb("strand-colour.tif", colour) && writeRgb("strand-opacity.tif", alpha), "strands: the maps write");
}

// Cards of 3 by 12 pixels, slightly tilted, over a region 120 pixels square of a
// 128 pixel orthographic frame, each carrying its own part of the strand maps at
// 1.4 texels a pixel.
std::string cardsRib(std::string const& name, int samples, double rate) {
  constexpr auto width = 3;
  constexpr auto height = 12;
  constexpr auto region = 120;
  constexpr auto columns = region / width;
  constexpr auto rows = region / height;
  constexpr auto pixel = 2.0 / 128.0;
  auto points = std::string();
  auto st = std::string();
  for (auto j = 0; j <= rows; ++j) {
    for (auto i = 0; i <= columns; ++i) {
      points += std::format("{} {} {} ", pixel * (i * width - region / 2 + 0.07 * j), pixel * (j * height - region / 2),
                            5.0 + 0.02 * std::sin(i * 0.7 + j * 0.4));
      st += std::format("{} {} ", i * width / 360.0, j * height / 360.0);
    }
  }
  auto nverts = std::string();
  auto verts = std::string();
  for (auto j = 0; j < rows; ++j) {
    for (auto i = 0; i < columns; ++i) {
      const auto first = j * (columns + 1) + i;
      nverts += "4 ";
      verts += std::format("{} {} {} {} ", first, first + 1, first + columns + 2, first + columns + 1);
    }
  }
  return std::format("Display \"{}.tif\" \"file\" \"rgba\"\n"
                     "Format 128 128 1\n"
                     "PixelSamples {} {}\n"
                     "Projection \"orthographic\"\n"
                     "Clipping 1 20\n"
                     "WorldBegin\n"
                     "ShadingRate {}\n"
                     "LightSource \"ambientlight\" 1 \"intensity\" [1]\n"
                     "Surface \"paintedplastic\" \"Ka\" [1] \"Kd\" [0] \"Ks\" [0] \"texturename\" "
                     "[\"strand-colour.tif\"] \"string opacityname\" [\"strand-opacity.tif\"]\n"
                     "PointsPolygons [{}] [{}] \"P\" [{}] \"st\" [{}]\n"
                     "WorldEnd\n",
                     name, samples, samples, rate, nverts, verts, points, st);
}

double alphaRms(GmanImage const& a, GmanImage const& b) {
  if (!a.ok || !b.ok || a.raster.size() != b.raster.size()) {
    return 1.0;
  }
  auto sum = 0.0;
  for (auto i = std::size_t{0}; i < a.raster.size(); ++i) {
    const auto off = (static_cast<int>(TIFFGetA(a.raster[i])) - static_cast<int>(TIFFGetA(b.raster[i]))) / 255.0;
    sum += off * off;
  }
  return std::sqrt(sum / static_cast<double>(a.raster.size()));
}

// A finer ShadingRate brings cards smaller than a texture pattern nearer the ray
// tracer.
void checkStrands(std::string const& gman) {
  writeStrandMaps();
  const auto traced = render(gman, kRayTracer, "strands-traced", cardsRib("strands-traced", 8, 1));
  const auto whole = alphaRms(render(gman, kZBuffer, "strands-1", cardsRib("strands-1", 2, 1)), traced);
  const auto quarter =
      alphaRms(render(gman, kZBuffer, "strands-quarter", cardsRib("strands-quarter", 2, 0.25)), traced);
  check(quarter < 0.7 * whole,
        std::format("strands: ShadingRate .25 has under 0.7 of the alpha error of rate 1 ({} against {})", quarter,
                    whole));
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <samples-dir>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto samples = std::string(argv[2]);

  checkAgainstRayTracer(gman, samples);
  checkHugeFloors(gman);
  checkCrop(gman, samples);
  checkEyeAtFloor(gman, samples);
  checkRedeclaredFov(gman, samples);
  checkStrands(gman);

  return checkSummary("zbufferdetail holds");
}
