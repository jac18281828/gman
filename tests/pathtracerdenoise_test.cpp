/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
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
 * The path tracer's denoise stage, rendered in process over a matte floor of
 * Kd 1 and Cs 0.5. Option "pathtracer" "string denoise" is off by default:
 * absent or "none" leaves guidedImage() empty and the image as it was, and
 * any other value warns once and renders without the filter. With "atrous"
 * the first hit of every camera ray writes the guides: the floor's albedo,
 * 0.5, and its normal, camera facing whichever way its vertices wind, and
 * zero where no path hit anything, also under a positive PixelVariance,
 * whose pilot paths contribute nothing to the guides. Under an emitting
 * disk at four paths the frame holds exactly atrousDenoise of the guided
 * image.
 * One verbose line reports the filter's parameters, the colour sigma included;
 * a bad parameter warns once and takes its default; a black frame returns
 * unchanged. A shader whose albedo throws shows that the guide is computed
 * only when the option asks. The denoised image is bitwise identical at one worker and at
 * three, leaves alpha as the sampling resolved it and holds, in
 * guidedImage(), the colour as it resolved before the filter. Under a distant
 * light and a coloured background every denoised pixel is the floor's colour
 * at its coverage over the background, and the coverage equals alpha on an
 * opaque floor and is 1 on a half-opaque one.
 */

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <format>
#include <fstream>
#include <limits>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "check.h"
#include "gmanattributes.h"
#include "gmancolor.h"
#include "gmandenoise.h"
#include "gmanframebuffer.h"
#include "gmanlightsourcemgr.h"
#include "gmanlog.h"
#include "gmanmath.h"
#include "gmanmatrix4.h"
#include "gmannormal.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpathtracerenderer.h"
#include "gmanpoint.h"
#include "gmanraydisk.h"
#include "gmanraypolygon.h"
#include "gmansurfaceshader.h"
#include "gmantransform.h"
#include "gmanvector.h"
#include "gmanvsperspective.h"
#include "gmanworld.h"
#include "maketransform.h"
#include "pathtracerarealightscene.h"
#include "pathtracerscene.h"
#include "ri.h"

namespace {

constexpr int kWidth = 32;
constexpr int kHeight = 32;
constexpr int kQuickPaths = 4;
constexpr int kPilotPaths = 16;
constexpr int kWorkersFew = 1;
constexpr int kWorkersMany = 3;
constexpr RtFloat kPositiveVariance = 0.01f;
constexpr double kGuideTolerance = 1.0e-4;
constexpr RtFloat kFloorReflectance = 0.5f;
constexpr RtFloat kDistantIntensity = 1.0f;
constexpr RtFloat kDistantDirectionX = 0.3f;
constexpr RtFloat kDistantDirectionY = -1.0f;
constexpr RtFloat kDistantDirectionZ = 0.2f;
constexpr RtFloat kDiskRadius = 2.0f;
constexpr RtFloat kDiskCentreX = 10.0f;
constexpr RtFloat kDiskCentreY = -0.5f;
constexpr RtFloat kDiskCentreZ = 6.0f;
constexpr RtFloat kDiskTiltDegrees = -90.0f;
constexpr RtFloat kSceneNear = 0.5f;
constexpr RtFloat kSceneFar = 50.0f;
constexpr RtFloat kViewFov = 90.0f;
constexpr RtFloat kFilterWidth = 1.0f;
constexpr RtFloat kDefaultSigmaNormal = 0.5f;
constexpr RtFloat kDefaultSigmaAlbedo = 0.2f;
constexpr int kDefaultIterations = 5;
constexpr gman::Real kHalfOpacity = 0.5f;
constexpr gman::Real kSkyRed = 0.2f;
constexpr gman::Real kSkyGreen = 0.3f;
constexpr gman::Real kSkyBlue = 0.8f;

char const* const kRenderLog = "pathtracerdenoise_render.log";

std::string const kSwitchWarning =
    "gmanpathtracer: Option \"pathtracer\" \"denoise\" must be \"atrous\" or \"none\"; rendering without denoising.";
std::string const kIterationsWarning =
    "gmanpathtracer: Option \"pathtracer\" \"denoiseiterations\" must be an integer of at least 1; using 5.";
std::string const kColorWarning =
    "gmanpathtracer: Option \"pathtracer\" \"denoisecolor\" must be a finite positive float; using the median color "
    "norm in the image.";
std::string const kNormalWarning =
    "gmanpathtracer: Option \"pathtracer\" \"denoisenormal\" must be a finite positive float; using 0.5.";
std::string const kAlbedoWarning =
    "gmanpathtracer: Option \"pathtracer\" \"denoisealbedo\" must be a finite positive float; using 0.2.";
std::string const kDenoisedPrefix = "gmanpathtracer: denoised with the a-trous filter: ";

using NamedOptions = std::vector<std::pair<std::string, GMANOptions::NamedOptionValue>>;

GMANOptions::NamedOptionValue text(std::string const& value) { return std::vector<std::string>{value}; }
GMANOptions::NamedOptionValue integer(int value) { return std::vector<int>{value}; }
GMANOptions::NamedOptionValue real(RtFloat value) { return std::vector<RtFloat>{value}; }

NamedOptions atrous() { return {{"denoise", text("atrous")}}; }

NamedOptions atrousWith(std::string const& name, GMANOptions::NamedOptionValue value) {
  auto options = atrous();
  options.emplace_back(name, std::move(value));
  return options;
}

std::string readFile(std::string const& path) {
  auto in = std::ifstream(path, std::ios::binary);
  auto contents = std::ostringstream();
  contents << in.rdbuf();
  return contents.str();
}

int countOccurrences(std::string const& haystack, std::string const& needle) {
  auto count = 0;
  auto pos = std::string::size_type{0};
  while ((pos = haystack.find(needle, pos)) != std::string::npos) {
    ++count;
    pos += needle.size();
  }
  return count;
}

void beginLogCapture(std::string const& path) {
  std::remove(path.c_str());
  setLogFile(path.c_str());
  setScreenOutput(false);
  setLogLevel(LOGLVL_VERBOSE);
}

std::string endLogCapture(std::string const& path) {
  setLogLevel(LOGLVL_WARNING);
  setLogFile("/dev/null");
  setScreenOutput(true);
  return readFile(path);
}

enum class Lighting { none, distant, emittingDisk };
enum class Winding { forward, reversed };

struct Frame {
  std::string log;
  std::vector<GMANColor> pixels;
  std::vector<GMANAlpha> alphas;
  gman::GuidedImage guided;
};

struct Settings {
  int paths = kQuickPaths;
  RtFloat variance = 0.0f;
  int workers = kWorkersMany;
  NamedOptions named;
  GMANColor background = GMANColor(0.0f, 0.0f, 0.0f);
};

class ThrowingAlbedoShader : public GMANSurfaceShader {
public:
  GMANColor computeCi(GMANSurfaceEnv const& se) const override { return se.Cs; }
  GMANColor computeOi(GMANSurfaceEnv const& se) const override { return se.Os; }
  GMANColor albedo(GMANSurfaceEnv const&) const override { throw std::logic_error("albedo reached"); }
};

class FloorScene {
public:
  GMANLight const distantLight;
  GMANLight const areaLight;
  GMANMatrix4 const identity;
  gman::VSPerspective viewingSys;
  GMANPathtraceRenderer renderer;
  GMANWorld world;

  explicit FloorScene(Lighting lighting, Winding winding = Winding::forward,
                      std::shared_ptr<GMANSurfaceShader const> shader = nullptr, gman::Real opacity = 1.0f)
      : distantLight(GMAN_LIGHT_DISTANT, GMANColor(kDistantIntensity, kDistantIntensity, kDistantIntensity),
                     GMANPoint(), GMANVector(kDistantDirectionX, kDistantDirectionY, kDistantDirectionZ)),
        areaLight(GMAN_LIGHT_AREA, GMANColor(kAreaLe, kAreaLe, kAreaLe), GMANPoint(), GMANVector()),
        viewingSys(kWidth, kHeight, squareScreenWindow(), identity, kViewFov, kSceneNear, kSceneFar) {
    auto builder = gman::WorldBuilder();
    auto floor = gman::Owned<GMANRayPolygon>();
    if (winding == Winding::reversed) {
      floor = buildReversedFloor();
    } else {
      floor = buildFloor();
    }
    auto appearance = gman::Appearance();
    appearance.shader = loadShader("matte", matteParams(1.0f));
    if (shader != nullptr) {
      appearance.shader = std::move(shader);
    }
    appearance.Cs = GMANColor(kFloorReflectance, kFloorReflectance, kFloorReflectance);
    appearance.Os = GMANColor(opacity, opacity, opacity);
    if (lighting == Lighting::distant) {
      appearance.lights = {&distantLight};
    }
    floor->setAppearance(appearance);
    builder.add(std::move(floor));
    if (lighting == Lighting::emittingDisk) {
      addEmittingDisk(builder);
    }
    world = std::move(builder).freeze();
  }

  Frame render(Settings const& settings) {
    auto options = GMANOptions();
    options.setFormat(kWidth, kHeight, 1.0f);
    options.setPathtracerSamples(settings.paths);
    options.setBackground(settings.background);
    options.setPixelFilter(RiBoxFilter, kFilterWidth, kFilterWidth);
    options.setPixelSamples(1.0f, 1.0f);
    options.setPixelVariance(settings.variance);
    for (auto const& [name, value] : settings.named) {
      options.setNamedOption("pathtracer", name, value);
    }
    renderer.setWorkers(settings.workers);

    auto frameBuffer = GMANFrameBuffer(kWidth, kHeight, GMANColor(0.0f, 0.0f, 0.0f));
    const auto attributes = GMANAttributes();
    beginLogCapture(kRenderLog);
    renderer.render(world, &frameBuffer, &viewingSys, options, attributes);
    auto frame = Frame();
    frame.log = endLogCapture(kRenderLog);
    frame.guided = renderer.guidedImage();
    for (auto y = 0; y < kHeight; ++y) {
      for (auto x = 0; x < kWidth; ++x) {
        frame.pixels.push_back(frameBuffer.getPixel(x, y));
        frame.alphas.push_back(frameBuffer.getAlpha(x, y));
      }
    }
    return frame;
  }

  bool measured(int x, int y) { return pixelMeasured(viewingSys, x, y); }

private:
  static gman::Owned<GMANRayPolygon> buildReversedFloor() {
    const auto verts =
        std::vector<GMANPoint>{GMANPoint(kFloorXMin, kFloorY, kFloorZMin), GMANPoint(kFloorXMax, kFloorY, kFloorZMin),
                               GMANPoint(kFloorXMax, kFloorY, kFloorZMax), GMANPoint(kFloorXMin, kFloorY, kFloorZMax)};
    return gman::make<GMANRayPolygon>(verts, GMANParameterList());
  }

  void addEmittingDisk(gman::WorldBuilder& builder) {
    auto place = GMANMatrix4();
    place = place * gman::rot<RtFloat>(GMANRadians(180.0f), 1.0f, 0.0f, 0.0f);
    place = place * gman::rot<RtFloat>(GMANRadians(kDiskTiltDegrees), 1.0f, 0.0f, 0.0f);
    place = place * gman::trans<RtFloat>(kDiskCentreX, kDiskCentreY, kDiskCentreZ);
    const auto transform = makeTransform(place);
    auto disk = gman::make<GMANRayDisk>(0.0f, kDiskRadius, 360.0f, GMANParameterList(), transform);
    auto appearance = gman::Appearance();
    appearance.areaLight = &areaLight;
    appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
    disk->setAppearance(appearance);
    builder.add(std::move(disk));
  }
};

std::size_t pixelIndex(int x, int y) { return static_cast<std::size_t>(y) * static_cast<std::size_t>(kWidth) + x; }

template <class T> bool bitwiseEqual(std::vector<T> const& a, std::vector<T> const& b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (auto i = std::size_t{0}; i < a.size(); ++i) {
    for (auto c = 0; c < 3; ++c) {
      if (channel(a[i], c) != channel(b[i], c)) {
        return false;
      }
    }
  }
  return true;
}

bool guideEmpty(gman::GuidedImage const& guided) {
  return guided.width == 0 && guided.height == 0 && guided.color.empty() && guided.albedo.empty() &&
         guided.normal.empty() && guided.coverage.empty();
}

int occurrences(Frame const& frame, std::string const& needle) { return countOccurrences(frame.log, needle); }

bool guidesMatchFloor(FloorScene& scene, Frame const& frame, bool& sawMeasured, bool& sawSky) {
  auto ok = true;
  for (auto y = 0; y < kHeight; ++y) {
    for (auto x = 0; x < kWidth; ++x) {
      const auto i = pixelIndex(x, y);
      const auto albedo = frame.guided.albedo[i];
      const auto normal = frame.guided.normal[i];
      if (scene.measured(x, y)) {
        sawMeasured = true;
        for (auto c = 0; c < 3; ++c) {
          ok = ok && std::fabs(channel(albedo, c) - kFloorReflectance) <= kGuideTolerance;
        }
        ok = ok && std::fabs(normal.getX()) <= kGuideTolerance && std::fabs(normal.getY() - 1.0f) <= kGuideTolerance &&
             std::fabs(normal.getZ()) <= kGuideTolerance;
      } else if (scene.renderer.getDepth(x, y) == RI_INFINITY) {
        sawSky = true;
        for (auto c = 0; c < 3; ++c) {
          ok = ok && channel(albedo, c) == 0.0;
        }
        ok = ok && normal.getX() == 0.0f && normal.getY() == 0.0f && normal.getZ() == 0.0f;
      }
    }
  }
  return ok;
}

RtFloat lowerMedianNorm(gman::GuidedImage const& guided) {
  auto norms = std::vector<double>();
  for (auto i = std::size_t{0}; i < guided.color.size(); ++i) {
    const auto coverage = static_cast<double>(guided.coverage[i]);
    if (!(coverage > 0.0)) {
      continue;
    }
    auto sumSquares = 0.0;
    for (auto c = 0; c < 3; ++c) {
      const auto surface = (channel(guided.color[i], c) - (1.0 - coverage) * channel(guided.background, c)) / coverage;
      sumSquares += surface * surface;
    }
    const auto norm = std::sqrt(sumSquares);
    if (std::isfinite(norm) && norm > 0.0) {
      norms.push_back(norm);
    }
  }
  if (norms.empty()) {
    return 0.0f;
  }
  std::sort(norms.begin(), norms.end());
  return static_cast<RtFloat>(norms[(norms.size() - 1) / 2]);
}

std::string denoisedLine(RtFloat sigmaColor, int iterations = kDefaultIterations,
                         RtFloat sigmaNormal = kDefaultSigmaNormal, RtFloat sigmaAlbedo = kDefaultSigmaAlbedo) {
  return std::format("{}{} iterations, sigma color {}, normal {}, albedo {}.", kDenoisedPrefix, iterations, sigmaColor,
                     sigmaNormal, sigmaAlbedo);
}

void checkOff() {
  auto scene = FloorScene(Lighting::emittingDisk);
  auto absent = Settings();
  const auto none = [&] {
    auto settings = Settings();
    settings.named = {{"denoise", text("none")}};
    return scene.render(settings);
  }();
  const auto missing = scene.render(absent);
  check(guideEmpty(missing.guided), "without the option guidedImage() is empty");
  check(guideEmpty(none.guided), "with \"none\" guidedImage() is empty");
  check(bitwiseEqual(missing.pixels, none.pixels), "\"none\" renders the image an absent option renders");
  check(occurrences(missing, kDenoisedPrefix) == 0 && occurrences(none, kDenoisedPrefix) == 0 &&
            occurrences(missing, "must be") == 0 && occurrences(none, "must be") == 0,
        "absent and \"none\" log nothing about denoising");

  auto bogus = Settings();
  bogus.named = {{"denoise", text("bogus")}};
  const auto bogusFrame = scene.render(bogus);
  check(occurrences(bogusFrame, kSwitchWarning) == 1, "an unknown filter name warns once");
  check(guideEmpty(bogusFrame.guided), "an unknown filter name renders without the stage");
  check(bitwiseEqual(bogusFrame.pixels, missing.pixels), "an unknown filter name renders the undenoised image");

  auto number = Settings();
  number.named = {{"denoise", integer(1)}};
  const auto numberFrame = scene.render(number);
  check(occurrences(numberFrame, kSwitchWarning) == 1, "an integer for the filter name warns once");
  check(guideEmpty(numberFrame.guided), "an integer for the filter name renders without the stage");
}

bool rendersReachAlbedo(NamedOptions const& named) {
  auto scene = FloorScene(Lighting::distant, Winding::forward, std::make_shared<ThrowingAlbedoShader>());
  auto settings = Settings();
  settings.workers = kWorkersFew;
  settings.named = named;
  try {
    scene.render(settings);
  } catch (std::logic_error const&) {
    endLogCapture(kRenderLog);
    return true;
  }
  return false;
}

void checkAlbedoOnlyWhenOn() {
  const auto none = NamedOptions{{"denoise", text("none")}};
  check(!rendersReachAlbedo(NamedOptions()), "a render without the option computes no albedo");
  check(!rendersReachAlbedo(none), "a render with \"none\" computes no albedo");
  check(rendersReachAlbedo(atrous()), "a denoised render computes the albedo guide");
}

void checkGuides() {
  auto scene = FloorScene(Lighting::distant);
  auto settings = Settings();
  settings.named = atrous();
  const auto frame = scene.render(settings);
  auto sawMeasured = false;
  auto sawSky = false;
  check(frame.guided.width == kWidth && frame.guided.height == kHeight, "guidedImage() takes the frame's size");
  check(guidesMatchFloor(scene, frame, sawMeasured, sawSky), "the floor's guides read albedo 0.5 and normal +y");
  check(sawMeasured && sawSky, "the frame holds floor pixels and sky pixels");

  auto reversed = FloorScene(Lighting::distant, Winding::reversed);
  const auto reversedFrame = reversed.render(settings);
  auto reversedMeasured = false;
  auto reversedSky = false;
  check(guidesMatchFloor(reversed, reversedFrame, reversedMeasured, reversedSky),
        "a floor wound the other way reads the same camera-facing normal");

  auto adaptive = Settings();
  adaptive.paths = kPilotPaths;
  adaptive.variance = kPositiveVariance;
  adaptive.named = atrous();
  const auto adaptiveFrame = scene.render(adaptive);
  auto adaptiveMeasured = false;
  auto adaptiveSky = false;
  check(guidesMatchFloor(scene, adaptiveFrame, adaptiveMeasured, adaptiveSky),
        "a pilot's paths add nothing to the guides under a positive PixelVariance");
}

void checkWiring() {
  auto scene = FloorScene(Lighting::emittingDisk);
  auto noisy = Settings();
  const auto noisyFrame = scene.render(noisy);
  auto denoised = Settings();
  denoised.named = atrous();
  const auto denoisedFrame = scene.render(denoised);

  const auto defaults = gman::AtrousParameters{};
  const auto filtered = gman::atrousDenoise(denoisedFrame.guided, defaults, kWorkersFew);
  check(bitwiseEqual(denoisedFrame.pixels, filtered), "the frame holds atrousDenoise of guidedImage()");
  check(bitwiseEqual(denoisedFrame.guided.color, noisyFrame.pixels),
        "guidedImage() holds the colour as it resolved before the filter");
  check(bitwiseEqual(denoisedFrame.alphas, noisyFrame.alphas), "the filter leaves alpha as sampling resolved it");

  auto changed = false;
  for (auto y = 0; y < kHeight; ++y) {
    for (auto x = 0; x < kWidth; ++x) {
      if (scene.measured(x, y)) {
        for (auto c = 0; c < 3; ++c) {
          changed = changed || channel(denoisedFrame.pixels[pixelIndex(x, y)], c) !=
                                   channel(denoisedFrame.guided.color[pixelIndex(x, y)], c);
        }
      }
    }
  }
  check(changed, "the filter changes a measured floor pixel");
}

void checkDenoisedLine() {
  auto scene = FloorScene(Lighting::emittingDisk);
  auto settings = Settings();
  settings.named = atrous();
  const auto frame = scene.render(settings);
  const auto sigmaColor = lowerMedianNorm(frame.guided);
  check(sigmaColor > 0.0f, "the emitting-disk frame is not black");
  check(occurrences(frame, kDenoisedPrefix) == 1, "a denoised render logs one verbose line");
  check(occurrences(frame, denoisedLine(sigmaColor)) == 1,
        "the verbose line reports the lower median of the positive colour norms and the default parameters");

  auto given = Settings();
  given.named = atrous();
  given.named.emplace_back("denoiseiterations", integer(3));
  given.named.emplace_back("denoisecolor", real(2.5f));
  given.named.emplace_back("denoisenormal", real(0.25f));
  given.named.emplace_back("denoisealbedo", real(0.125f));
  const auto givenFrame = scene.render(given);
  check(occurrences(givenFrame, denoisedLine(2.5f, 3, 0.25f, 0.125f)) == 1,
        "the verbose line reports the given parameters");
  check(occurrences(givenFrame, "must be") == 0, "valid parameters log no warning");
}

void checkParameters() {
  auto scene = FloorScene(Lighting::emittingDisk);
  auto probe = Settings();
  probe.named = atrous();
  const auto sigmaColor = lowerMedianNorm(scene.render(probe).guided);

  struct Case {
    NamedOptions named;
    std::string warning;
    std::string name;
  };
  const auto cases = std::vector<Case>{
      {atrousWith("denoiseiterations", integer(0)), kIterationsWarning, "denoiseiterations 0"},
      {atrousWith("denoiseiterations", real(3.0f)), kIterationsWarning, "a float denoiseiterations"},
      {atrousWith("denoisecolor", real(-1.0f)), kColorWarning, "denoisecolor -1"},
      {atrousWith("denoisenormal", real(0.0f)), kNormalWarning, "denoisenormal 0"},
      {atrousWith("denoisealbedo", real(std::numeric_limits<RtFloat>::quiet_NaN())), kAlbedoWarning,
       "denoisealbedo NaN"},
  };
  for (auto const& bad : cases) {
    auto settings = Settings();
    settings.named = bad.named;
    const auto frame = scene.render(settings);
    check(occurrences(frame, bad.warning) == 1, "a bad value warns once: " + bad.name);
    check(occurrences(frame, "must be") == 1, "a bad value logs no other warning: " + bad.name);
    check(occurrences(frame, denoisedLine(sigmaColor)) == 1, "a bad value takes the defaults: " + bad.name);
  }
}

void checkBlackFrame() {
  auto scene = FloorScene(Lighting::none);
  auto off = Settings();
  const auto plain = scene.render(off);
  auto on = Settings();
  on.named = atrous();
  const auto frame = scene.render(on);
  check(bitwiseEqual(frame.pixels, plain.pixels), "a black frame denoises to the same black frame");
  check(occurrences(frame, denoisedLine(0.0f)) == 1, "a black frame reports a colour sigma of 0");
}

// The radiance of the floor under the distant light and a background of
// radiance sky: its direct light, and the sky that its bounce escapes to.
double floorRadiance(double sky) {
  const auto x = static_cast<double>(kDistantDirectionX);
  const auto y = static_cast<double>(kDistantDirectionY);
  const auto z = static_cast<double>(kDistantDirectionZ);
  const auto cosine = std::fabs(y) / std::sqrt(x * x + y * y + z * z);
  return kFloorReflectance * (kDistantIntensity * cosine + sky);
}

void checkHorizon() {
  auto scene = FloorScene(Lighting::distant);
  auto settings = Settings();
  settings.named = atrous();
  settings.background = GMANColor(kSkyRed, kSkyGreen, kSkyBlue);
  const auto frame = scene.render(settings);

  auto floorHolds = true;
  auto skyHolds = true;
  auto sawPartial = false;
  auto sawSky = false;
  for (auto i = std::size_t{0}; i < frame.pixels.size(); ++i) {
    const auto coverage = channel(frame.alphas[i], 0);
    sawPartial = sawPartial || (coverage > 0.0 && coverage < 1.0);
    sawSky = sawSky || coverage == 0.0;
    for (auto c = 0; c < 3; ++c) {
      const auto sky = channel(settings.background, c);
      if (coverage == 0.0) {
        skyHolds = skyHolds && channel(frame.pixels[i], c) == sky;
      } else {
        const auto expected = coverage * floorRadiance(sky) + (1.0 - coverage) * sky;
        floorHolds = floorHolds && std::fabs(channel(frame.pixels[i], c) - expected) <= kGuideTolerance;
      }
    }
  }
  check(sawPartial && sawSky, "the horizon frame holds partly covered pixels and sky pixels");
  check(floorHolds, "every denoised floor pixel is the floor's colour at its coverage over the background");
  check(skyHolds, "every denoised sky pixel is the background bit for bit");
}

bool coverageEqualsAlpha(Frame const& frame) {
  auto equal = true;
  for (auto i = std::size_t{0}; i < frame.guided.coverage.size(); ++i) {
    equal = equal && std::fabs(frame.guided.coverage[i] - channel(frame.alphas[i], 0)) <= kGuideTolerance;
  }
  return equal;
}

void checkCoverage() {
  auto settings = Settings();
  settings.named = atrous();
  auto adaptive = settings;
  adaptive.paths = kPilotPaths;
  adaptive.variance = kPositiveVariance;
  auto opaque = FloorScene(Lighting::distant);
  const auto solid = opaque.render(settings);
  const auto piloted = opaque.render(adaptive);
  auto halfOpaque = FloorScene(Lighting::distant, Winding::forward, nullptr, kHalfOpacity);
  const auto sheer = halfOpaque.render(settings);
  const auto pixels = static_cast<std::size_t>(kWidth) * static_cast<std::size_t>(kHeight);
  if (solid.guided.coverage.size() != pixels || piloted.guided.coverage.size() != pixels ||
      sheer.guided.coverage.size() != pixels) {
    check(false, "guidedImage() holds one coverage per pixel");
    return;
  }

  check(coverageEqualsAlpha(solid), "the coverage of an opaque floor equals its alpha");
  check(coverageEqualsAlpha(piloted), "a pilot's paths add nothing to the coverage of an opaque floor");

  auto covered = true;
  auto translucent = false;
  for (auto y = 0; y < kHeight; ++y) {
    for (auto x = 0; x < kWidth; ++x) {
      if (halfOpaque.measured(x, y)) {
        const auto i = pixelIndex(x, y);
        covered = covered && std::fabs(sheer.guided.coverage[i] - 1.0) <= kGuideTolerance;
        translucent = translucent || channel(sheer.alphas[i], 0) < 1.0;
      }
    }
  }
  check(translucent, "a half-opaque floor has alpha below 1");
  check(covered, "a half-opaque floor covers its pixels fully");
}

void checkWorkers() {
  auto scene = FloorScene(Lighting::emittingDisk);
  auto few = Settings();
  few.named = atrous();
  few.workers = kWorkersFew;
  auto many = Settings();
  many.named = atrous();
  many.workers = kWorkersMany;
  const auto a = scene.render(few);
  const auto b = scene.render(many);
  check(bitwiseEqual(a.pixels, b.pixels), "a denoised render is bitwise identical at one worker and at three");
}

} // namespace

int main() {
  checkOff();
  checkAlbedoOnlyWhenOn();
  checkGuides();
  checkWiring();
  checkDenoisedLine();
  checkParameters();
  checkBlackFrame();
  checkHorizon();
  checkCoverage();
  checkWorkers();
  return checkSummary("pathtracerdenoise ok");
}
