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
 * The ray tracer keeps the light that reaches the camera through clear glass.
 * tests/rib/tracedepth_glass and tracedepth_slab stand glass inside a box of
 * radiance 0.8, so every pixel reads that radiance whatever its rays cross.
 * tracedepth_panes stands three panes before a wall of radiance 1, which pass
 * 0.8 of it, under the ray tracer and under the path tracer. Option "raytracer"
 * "float cutoff" brings the panes nearer their closed form, and a cutoff of 0
 * is refused.
 */

#include <cstddef>
#include <cstdio>
#include <format>
#include <fstream>
#include <string>

#include "check.h"
#include "floattiff.h"
#include "rungman.h"

namespace {

constexpr double kWall = 0.8;
constexpr double kLeastShare = 0.94;
constexpr double kMostShare = 1.001;
constexpr double kRayPanesTolerance = 0.03;
constexpr double kPathPanesTolerance = 0.01;
constexpr double kFineCutoffTolerance = 0.005;

constexpr int kColourChannels = 3;
constexpr int kMiddle = 8;

char const* const kRayTracer = "gmanraytracer";
char const* const kPathTracer = "gmanpathtracer";

struct Render {
  FloatImage image;
  std::string output;
};

// rib rendered by renderer, and the image scene.tif that it displays, in the
// working directory.
Render renderFile(std::string const& gman, std::string const& renderer, std::string const& rib,
                  std::string const& scene) {
  const auto tif = scene + ".tif";
  std::remove(tif.c_str());
  const auto run = runGman(gman, {"-r", renderer, rib});
  check(run.exitStatus == 0, std::format("{} renders {} (exit {})", renderer, scene, run.exitStatus));
  auto image = readTIFFFloat(tif);
  check(image.ok && image.samplesPerPixel >= kColourChannels, tif + " reads back as a float image");
  return {image, run.output};
}

FloatImage render(std::string const& gman, std::string const& ribDir, std::string const& renderer,
                  std::string const& scene) {
  return renderFile(gman, renderer, ribDir + "/" + scene + ".rib", scene).image;
}

// tracedepth_panes of ribDir with a cutoff of cutoff, written to the working
// directory as name.rib and rendered by the ray tracer to name.tif.
Render renderPanesAt(std::string const& gman, std::string const& ribDir, std::string const& name,
                     std::string const& cutoff) {
  auto in = std::ifstream(ribDir + "/tracedepth_panes.rib");
  auto out = std::ofstream(name + ".rib");
  auto replaced = false;
  for (auto line = std::string(); std::getline(in, line);) {
    if (line.starts_with("Display ")) {
      replaced = true;
      out << "Display \"" << name << ".tif\" \"file\" \"rgba\"\n";
      out << "Option \"raytracer\" \"float cutoff\" [" << cutoff << "]\n";
    } else {
      out << line << '\n';
    }
  }
  out.close();
  check(replaced, name + ": the fixture names its Display");
  return renderFile(gman, kRayTracer, name + ".rib", name);
}

std::size_t cutoffWarnings(std::string const& output) {
  const auto needle = std::string("\"cutoff\" must be a float above 0 and at most 1; using 0.005.");
  auto count = std::size_t{0};
  for (auto at = output.find(needle); at != std::string::npos; at = output.find(needle, at + 1)) {
    ++count;
  }
  return count;
}

void checkEveryPixel(std::string const& gman, std::string const& ribDir, std::string const& scene) {
  const auto image = render(gman, ribDir, kRayTracer, scene);
  if (!image.ok) {
    return;
  }
  auto least = image.at(0, 0, 0);
  auto most = least;
  auto outside = std::size_t{0};
  for (auto y = 0; y < image.height; ++y) {
    for (auto x = 0; x < image.width; ++x) {
      for (auto channel = 0; channel < kColourChannels; ++channel) {
        const auto value = image.at(x, y, channel);
        least = value < least ? value : least;
        most = value > most ? value : most;
        const auto inside = value >= kLeastShare * kWall && value <= kMostShare * kWall;
        outside += inside ? 0 : 1;
      }
    }
  }
  std::printf("%s: least %.4f of the wall, most %.4f\n", scene.c_str(), least / kWall, most / kWall);
  check(outside == 0, std::format("{}: every channel of every pixel lies in [{}, {}] times {} ({} outside)", scene,
                                  kLeastShare, kMostShare, kWall, outside));
}

// The mean of the middle kMiddle by kMiddle pixels of image.
double middleMean(FloatImage const& image) {
  const auto left = (image.width - kMiddle) / 2;
  const auto top = (image.height - kMiddle) / 2;
  auto sum = 0.0;
  for (auto y = top; y < top + kMiddle; ++y) {
    for (auto x = left; x < left + kMiddle; ++x) {
      for (auto channel = 0; channel < kColourChannels; ++channel) {
        sum += image.at(x, y, channel);
      }
    }
  }
  return sum / (kMiddle * kMiddle * kColourChannels);
}

void checkMean(std::string const& what, FloatImage const& image, double tolerance) {
  if (!image.ok) {
    return;
  }
  const auto mean = middleMean(image);
  std::printf("%s: mean %.4f\n", what.c_str(), mean);
  check(mean >= kWall * (1.0 - tolerance) && mean <= kWall * (1.0 + tolerance),
        std::format("{}: the mean {} is within {}% of {}", what, mean, 100.0 * tolerance, kWall));
}

void checkCutoffOption(std::string const& gman, std::string const& ribDir) {
  checkMean("tracedepth_panes, a cutoff of 0.001", renderPanesAt(gman, ribDir, "tracedepth_panes_fine", "0.001").image,
            kFineCutoffTolerance);

  const auto own = render(gman, ribDir, kRayTracer, "tracedepth_panes");
  const auto zero = renderPanesAt(gman, ribDir, "tracedepth_panes_zero", "0");
  check(cutoffWarnings(zero.output) == 1, "a cutoff of 0 logs one warning");
  if (own.ok && zero.image.ok) {
    check(zero.image.data == own.data, "a cutoff of 0 renders as the fixture does");
  }
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc != 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);

  checkEveryPixel(gman, ribDir, "tracedepth_glass");
  checkEveryPixel(gman, ribDir, "tracedepth_slab");
  checkMean("tracedepth_panes, ray traced", render(gman, ribDir, kRayTracer, "tracedepth_panes"), kRayPanesTolerance);
  checkMean("tracedepth_panes, path traced", render(gman, ribDir, kPathTracer, "tracedepth_panes"),
            kPathPanesTolerance);
  checkCutoffOption(gman, ribDir);

  return checkSummary("tracedepth: clear glass keeps the light of what lies behind it");
}
