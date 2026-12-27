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
 * What a render without a warning prints. By default it prints nothing. Under -v one line on
 * stdout names the image and the renderer, and stderr stays empty. Under -vv the primitive count
 * of the frozen world, the settings held by core, the renderer, for the ray tracer whether the
 * radiosity pass is on, and the sampling options that only the renderer uses follow, each with the
 * value that the render uses, all on stderr.
 */

#include <array>
#include <cstddef>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "check.h"
#include "imageline.h"

namespace {

const std::string kRib = "renderlog.rib";
const std::string kImage = "renderlog.tif";
const std::string kRadiosity = "radiosity";
const std::string kRayTracer = "gmanraytracer";

constexpr char const* kScene = R"(Display "renderlog.tif" "file" "rgba"
Format 32 24 1
PixelSamples 3 3
PixelFilter "box" 3 3
PixelVariance 0.5
Option "raytracer" "integer lightsamples" [9]
Option "pathtracer" "integer samples" [7]
Option "pathtracer" "integer minsamples" [5]
Option "pathtracer" "string denoise" ["atrous"]
Projection "perspective" "fov" [40]
Clipping 0.5 50
Translate 0 0 5
WorldBegin
LightSource "distantlight" 1 "intensity" [2.0] "from" [1 2 -3] "to" [0 0 0]
Surface "matte"
Sphere 1 -1 1 360
TransformBegin
Translate 2 0 0
Sphere 1 -1 1 360
TransformEnd
TransformBegin
Translate -2 0 0
Sphere 1 -1 1 360
TransformEnd
Polygon "P" [-3 -3 3  3 -3 3  3 -3 -3  -3 -3 -3]
WorldEnd
)";

constexpr char const* kWorldLine = "World end: 4 primitives";
constexpr char const* kSettingsLine =
    "Settings: Format 32x24 aspect 1, PixelSamples 3x3, PixelVariance 0.5, PixelFilter box 3x3";

constexpr char const* kZBuffer = "gmanzbuffer";
constexpr std::array<char const*, 5> kFilters = {"gaussian", "box", "triangle", "catmull-rom", "sinc"};

constexpr char const* kFilterScenePrefix = R"(Display "renderlog_filter.tif" "file" "rgba"
Format 4 4 1
)";
constexpr char const* kFilterSceneSuffix = R"(Projection "perspective" "fov" [40]
Translate 0 0 5
WorldBegin
Surface "matte"
Sphere 1 -1 1 360
WorldEnd
)";

struct Sampling {
  char const* renderer;
  std::string renderLine;
  std::string samplingLine;
};

std::ptrdiff_t indexOf(std::vector<std::string> const& lines, std::string const& line) {
  for (auto i = std::size_t{0}; i < lines.size(); ++i) {
    if (lines[i] == line) {
      return static_cast<std::ptrdiff_t>(i);
    }
  }
  return -1;
}

bool mentions(std::vector<std::string> const& lines, std::string const& text) {
  for (auto const& line : lines) {
    if (line.find(text) != std::string::npos) {
      return true;
    }
  }
  return false;
}

GMANStreams render(std::string const& gman, std::string const& renderer, std::vector<std::string> const& flags,
                   std::string const& rib = kRib) {
  auto arguments = std::vector<std::string>{"-r", renderer};
  arguments.insert(arguments.end(), flags.begin(), flags.end());
  arguments.push_back(rib);
  const auto streams = runApart(gman, arguments);
  check(streams.exitStatus == 0, renderer + ": renders and exits 0");
  return streams;
}

void checkRenderer(std::string const& gman, Sampling const& sampling) {
  const auto name = std::string{sampling.renderer};

  const auto byDefault = render(gman, name, {});
  check(byDefault.out.empty() && byDefault.err.empty(), name + ": by default the render prints nothing");

  const auto named = render(gman, name, {"-v"});
  check(isImageLineAlone(named.out, kImage, name), name + ": -v prints one line on stdout, naming the renderer");
  check(named.err.empty(), name + ": -v prints nothing on stderr");

  const auto verbose = render(gman, name, {"-vv"}).err;
  const auto world = indexOf(verbose, kWorldLine);
  const auto settings = indexOf(verbose, kSettingsLine);
  const auto renderLine = indexOf(verbose, sampling.renderLine);
  check(world >= 0, name + ": -vv logs a world line with four primitives");
  check(settings >= 0, name + ": -vv logs the settings the RIB sets");
  check(renderLine >= 0, name + ": -vv logs the renderer line");
  check(world < settings && settings < renderLine, name + ": -vv logs the world, the settings, then the renderer");
  if (sampling.samplingLine.empty()) {
    check(!mentions(verbose, "samples "), name + ": -vv logs no sampling line");
    return;
  }
  const auto samplingLine = indexOf(verbose, sampling.samplingLine);
  check(samplingLine > renderLine, name + ": -vv logs the sampling values the RIB sets after the renderer line");
}

void checkRadiosity(std::string const& gman) {
  const auto named = render(gman, kRayTracer, {"--radiosity", "-v"});
  check(isImageLineAlone(named.out, kImage, kRayTracer),
        "--radiosity -v prints one line on stdout, naming gmanraytracer");
  check(named.err.empty(), "--radiosity -v prints nothing on stderr");
}

void checkFilterNames(std::string const& gman) {
  for (auto const* name : kFilters) {
    const auto rib = std::string{"renderlog_"} + name + ".rib";
    std::ofstream(rib) << kFilterScenePrefix << "PixelFilter \"" << name << "\" 2 2\n" << kFilterSceneSuffix;
    const auto verbose = render(gman, kZBuffer, {"-vv"}, rib).err;
    const auto line =
        std::string{"Settings: Format 4x4 aspect 1, PixelSamples 2x2, PixelVariance 0, PixelFilter "} + name + " 2x2";
    check(indexOf(verbose, line) >= 0, std::string{"-vv names the "} + name + " filter in the settings line");
  }
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <renderer>...\n", argv[0]);
    return 2;
  }
  const auto gman = std::string{argv[1]};
  std::ofstream(kRib) << kScene;

  const auto known = std::vector<Sampling>{
      {"gmanzbuffer", "Rendering with gmanzbuffer", ""},
      {"gmanraytracer", "Rendering with gmanraytracer, radiosity off", "gmanraytracer: lightsamples area 9, dome 9"},
      {"gmanpathtracer", "Rendering with gmanpathtracer", "gmanpathtracer: samples 7, minsamples 5, denoise atrous"},
  };
  for (auto i = 2; i < argc; ++i) {
    if (argv[i] == kRadiosity) {
      checkRadiosity(gman);
      continue;
    }
    for (auto const& sampling : known) {
      if (std::string(sampling.renderer) == argv[i]) {
        checkRenderer(gman, sampling);
      }
    }
  }

  checkFilterNames(gman);

  return checkSummary("a render names its image under -v and its world, settings and renderer under -vv");
}
