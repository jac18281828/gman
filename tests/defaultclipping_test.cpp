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
 * A scene with no Clipping request renders under the z-buffer as it does
 * under "Clipping 0.5 50", a range that encloses it: every visible surface
 * is kept and the nearer of two is in front. Each scene renders at 128 by
 * 128, one sample a pixel, under Translate 0 0 5, once with each range and
 * under both projections. A pixel counts as covered when either render
 * covers it. At least 1,000 are, and at most 1% of them differ between the
 * two by more than 8 of 255 in any channel.
 *
 * The scenes are an ambient-lit sphere; a flat quad facing the camera; a
 * red sphere in front of a blue one, drawn in each order; two quads that
 * cross; and a sphere under a distantlight turned by Rotate 180 1 0 0, so
 * that its back is drawn first. The quads cross at x = 0.0703125, 68.5
 * pixels from the orthographic frame's left edge and midway between the
 * samples at 68 and 69, so no sample ties the two depths.
 *
 * Revert check: make gman::prjPersp ignore the unbounded far distance and
 * the perspective agreement assertions go red; make gman::prjOrtho ignore it
 * and the orthographic ones do.
 */

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <fstream>
#include <string>
#include <vector>

#include <tiffio.h>

#include "check.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr int frameSize = 128;
constexpr int channelTolerance = 8;
constexpr int minimumCovered = 1000;
constexpr int percentAllowed = 1;
constexpr char const* finiteRange = "Clipping 0.5 50\n";
constexpr char const* ambient =
    "LightSource \"ambientlight\" 1 \"intensity\" [1]\nSurface \"matte\" \"Ka\" [1] \"Kd\" [0]\n";
constexpr char const* distant = "LightSource \"distantlight\" 1\nSurface \"matte\"\n";

struct Scene {
  std::string name;
  std::string body;
};

struct Projection {
  std::string name;
  std::string request;
};

std::string ball(char const* colour, char const* translation, char const* radius) {
  return std::format("AttributeBegin\nColor [{}]\nTranslate {}\nSphere {} -{} {} 360\nAttributeEnd\n", colour,
                     translation, radius, radius, radius);
}

std::vector<Scene> scenes() {
  const auto red = ball("1 0 0", "-0.3 0 -1", "0.6");
  const auto blue = ball("0 0 1", "0.3 0 1", "0.8");
  return {
      {"sphere", std::string(ambient) + "Color [0.9 0.6 0.2]\nSphere 1 -1 1 360\n"},
      {"flat_quad", std::string(ambient) + "Polygon \"P\" [-0.8 -0.8 0  0.8 -0.8 0  0.8 0.8 0  -0.8 0.8 0]\n"},
      {"near_drawn_first", std::string(ambient) + red + blue},
      {"far_drawn_first", std::string(ambient) + blue + red},
      {"crossing_quads",
       std::string(ambient) +
           "Color [0 1 0]\nPolygon \"P\" [-1 -1 -1  1 -1 1  1 1 1  -1 1 -1]\n"
           "Color [1 0 1]\nPolygon \"P\" [-1 -1 1.140625  1 -1 -0.859375  1 1 -0.859375  -1 1 1.140625]\n"},
      {"lit_sphere_turned", std::string(distant) + "Rotate 180 1 0 0\nSphere 1 -1 1 360\n"},
  };
}

std::string render(std::string const& gman, Projection const& projection, Scene const& scene, bool finite) {
  const auto stem = std::format("{}_{}_{}", scene.name, projection.name, finite ? "finite" : "default");
  const auto rib = std::format("Display \"{}.tif\" \"file\" \"rgba\"\n"
                               "Format {} {} 1\n"
                               "PixelSamples 1 1\n"
                               "{}\n"
                               "{}"
                               "Translate 0 0 5\n"
                               "WorldBegin\n"
                               "{}"
                               "WorldEnd\n",
                               stem, frameSize, frameSize, projection.request, finite ? finiteRange : "", scene.body);
  auto out = std::ofstream(stem + ".rib");
  out << rib;
  out.close();
  const auto run = runGman(gman, {"-r", "gmanzbuffer", stem + ".rib"});
  check(run.exitStatus == 0, stem + " renders");
  return stem + ".tif";
}

int channelDifference(std::uint32_t a, std::uint32_t b) {
  const auto red = std::abs(int(TIFFGetR(a)) - int(TIFFGetR(b)));
  const auto green = std::abs(int(TIFFGetG(a)) - int(TIFFGetG(b)));
  const auto blue = std::abs(int(TIFFGetB(a)) - int(TIFFGetB(b)));
  const auto alpha = std::abs(int(TIFFGetA(a)) - int(TIFFGetA(b)));
  return std::max(std::max(red, green), std::max(blue, alpha));
}

void compare(std::string const& gman, Projection const& projection, Scene const& scene) {
  const auto label = std::format("{}, {}", scene.name, projection.name);
  const auto finiteImage = readGmanTIFF(render(gman, projection, scene, true));
  const auto defaultImage = readGmanTIFF(render(gman, projection, scene, false));
  const auto bothRead = finiteImage.ok && defaultImage.ok;
  check(bothRead, label + ": both renders read back");
  if (!bothRead) {
    return;
  }

  auto covered = 0;
  auto differing = 0;
  for (auto y = std::uint32_t{0}; y < finiteImage.height; ++y) {
    for (auto x = std::uint32_t{0}; x < finiteImage.width; ++x) {
      const auto finitePixel = finiteImage.at(x, y);
      const auto defaultPixel = defaultImage.at(x, y);
      if (TIFFGetA(finitePixel) == 0 && TIFFGetA(defaultPixel) == 0) {
        continue;
      }
      ++covered;
      if (channelDifference(finitePixel, defaultPixel) > channelTolerance) {
        ++differing;
      }
    }
  }
  check(covered >= minimumCovered,
        std::format("{}: the two renders cover at least {} pixels ({})", label, minimumCovered, covered));
  check(differing * 100 <= covered * percentAllowed,
        std::format("{}: the default render agrees with the finite one in all but {} of {} covered pixels", label,
                    differing, covered));
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <gman-binary>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto projections = std::vector<Projection>{{"perspective", "Projection \"perspective\" \"fov\" [30]"},
                                                   {"orthographic", "Projection \"orthographic\""}};
  for (auto const& projection : projections) {
    for (auto const& scene : scenes()) {
      compare(gman, projection, scene);
    }
  }

  return checkSummary("default clipping holds");
}
