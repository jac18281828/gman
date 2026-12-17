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
 * The ray tracer renders its rows through gman::parallelFor, and the worker
 * count does not change any pixel. A scene with shadows, a partly transparent
 * sphere and a mirror renders byte-identically, colour, alpha and depth, from
 * one, three and eight workers. So does a closed box lit through the radiosity
 * pass. The renderer reports which worker rendered each row. A wall lit by one
 * disk emitter and shadowed by a sphere renders byte-identically from one,
 * three and eight workers, with every area-light draw a function of its camera
 * sample alone. A disk emitter whose radiance holds a NaN adds nothing to a
 * scene that a point light lights, not even on the pixels of the disk, and
 * every pixel stays finite. A quad that carries a texture renders
 * byte-identically from one and from eight workers, and every render samples
 * through gman::textureCache(): a render of a texture that no file carried at
 * the first lookup is as black as the first until the process cache forgets
 * the name.
 */

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "checkertexture.h"
#include "gmanattributes.h"
#include "gmancolor.h"
#include "gmandictionary.h"
#include "gmanframebuffer.h"
#include "gmanlightsourcemgr.h"
#include "gmanmath.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanpolygon.h"
#include "gmanraydisk.h"
#include "gmanraypolygon.h"
#include "gmanraysphere.h"
#include "gmanraytracerenderer.h"
#include "gmanshading.h"
#include "gmansurfaceshader.h"
#include "gmantexture.h"
#include "gmantransform.h"
#include "gmanvector.h"
#include "gmanvsperspective.h"
#include "gmanworld.h"
#include "maketransform.h"
#include "ri.h"

namespace {

struct FrameSize {
  RtInt width;
  RtInt height;
};

constexpr FrameSize kDirectSize{32, 24};
constexpr FrameSize kBoxSize{24, 24};

constexpr RtFloat kDirectPixelSamples = 2.0f;
constexpr RtFloat kSinglePixelSample = 1.0f;

constexpr RtInt kSerialWorkers = 1;
constexpr RtInt kThreeWorkers = 3;
constexpr RtInt kParallelWorkers = 8;

GMANColor const kBackground(0.2f, 0.4f, 0.6f);
constexpr RtFloat kHalfOpacity = 0.5f;

constexpr RtFloat kDirectFov = 40.0f;
constexpr RtFloat kDirectNear = 0.5f;
constexpr RtFloat kDirectFar = 50.0f;
constexpr RtFloat kDirectIntensity = 60.0f;
GMANPoint const kDirectLight(-3.0f, 4.0f, 4.0f);

GMANColor const kFloorColor(0.5f, 0.5f, 0.5f);
GMANColor const kWallColor(0.7f, 0.6f, 0.4f);
GMANColor const kBlockerColor(0.8f, 0.3f, 0.3f);
GMANColor const kGlassColor(0.3f, 0.8f, 0.3f);
GMANColor const kMirrorColor(0.9f, 0.9f, 0.9f);
std::array<GMANPoint, 4> const kFloor = {GMANPoint(-8.0f, -2.0f, 2.0f), GMANPoint(-8.0f, -2.0f, 14.0f),
                                         GMANPoint(8.0f, -2.0f, 14.0f), GMANPoint(8.0f, -2.0f, 2.0f)};
std::array<GMANPoint, 4> const kWall = {GMANPoint(-8.0f, -2.0f, 14.0f), GMANPoint(-8.0f, 8.0f, 14.0f),
                                        GMANPoint(8.0f, 8.0f, 14.0f), GMANPoint(8.0f, -2.0f, 14.0f)};
GMANPoint const kBlockerCentre(-1.5f, -1.0f, 6.0f);
constexpr RtFloat kBlockerRadius = 1.0f;
GMANPoint const kGlassCentre(2.5f, -0.5f, 7.0f);
constexpr RtFloat kGlassRadius = 1.0f;
GMANPoint const kMirrorCentre(0.0f, 0.5f, 9.0f);
constexpr RtFloat kMirrorRadius = 1.2f;

constexpr RtFloat kBoxFov = 45.0f;
constexpr RtFloat kBoxNear = 0.5f;
constexpr RtFloat kBoxFar = 50.0f;
constexpr RtFloat kBoxIntensity = 4.0f;
GMANPoint const kBoxLight(0.0f, 2.5f, 4.0f);
constexpr RtFloat kBoxKa = 1.0f;
constexpr RtFloat kBoxKd = 1.0f;
constexpr RtFloat kRadiosityElementSize = 2.8f;
char const* const kRadiosityPass = "radiosity";
GMANColor const kRedWall(0.75f, 0.1f, 0.1f);
GMANColor const kGreenWall(0.1f, 0.75f, 0.1f);
GMANColor const kGreyWall(0.75f, 0.75f, 0.75f);
std::array<GMANPoint, 4> const kBoxLeft = {GMANPoint(-3.0f, -3.0f, -1.0f), GMANPoint(-3.0f, -3.0f, 9.0f),
                                           GMANPoint(-3.0f, 3.0f, 9.0f), GMANPoint(-3.0f, 3.0f, -1.0f)};
std::array<GMANPoint, 4> const kBoxRight = {GMANPoint(3.0f, -3.0f, -1.0f), GMANPoint(3.0f, 3.0f, -1.0f),
                                            GMANPoint(3.0f, 3.0f, 9.0f), GMANPoint(3.0f, -3.0f, 9.0f)};
std::array<std::array<GMANPoint, 4>, 4> const kBoxGrey = {{
    {GMANPoint(-3.0f, -3.0f, -1.0f), GMANPoint(3.0f, -3.0f, -1.0f), GMANPoint(3.0f, 3.0f, -1.0f),
     GMANPoint(-3.0f, 3.0f, -1.0f)},
    {GMANPoint(-3.0f, -3.0f, 9.0f), GMANPoint(-3.0f, 3.0f, 9.0f), GMANPoint(3.0f, 3.0f, 9.0f),
     GMANPoint(3.0f, -3.0f, 9.0f)},
    {GMANPoint(-3.0f, -3.0f, -1.0f), GMANPoint(3.0f, -3.0f, -1.0f), GMANPoint(3.0f, -3.0f, 9.0f),
     GMANPoint(-3.0f, -3.0f, 9.0f)},
    {GMANPoint(-3.0f, 3.0f, -1.0f), GMANPoint(-3.0f, 3.0f, 9.0f), GMANPoint(3.0f, 3.0f, 9.0f),
     GMANPoint(3.0f, 3.0f, -1.0f)},
}};

constexpr FrameSize kEmitterSize{32, 24};
constexpr RtInt kEmitterSamples = 4;
constexpr RtFloat kEmitterRadianceValue = 40.0f;
constexpr RtFloat kEmitterDark = 0.0f;
constexpr RtFloat kEmitterFacesWall = 180.0f;
constexpr RtFloat kEmitterFacesCamera = 0.0f;
GMANPoint const kWallEmitterCentre(0.0f, 3.0f, 10.0f);
GMANPoint const kViewedEmitterCentre(0.0f, 2.0f, 9.0f);
constexpr RtFloat kEmitterRadius = 1.0f;
GMANPoint const kEmitterBlockerCentre(0.0f, 3.0f, 12.0f);
constexpr RtFloat kEmitterBlockerRadius = 0.8f;
GMANColor const kEmitterBlack(0.0f, 0.0f, 0.0f);
GMANColor const kNaNRadiance(std::numeric_limits<RtFloat>::quiet_NaN(), kEmitterRadianceValue, kEmitterRadianceValue);

constexpr FrameSize kQuadSize{16, 16};
constexpr RtFloat kQuadKa = 1.0f;
constexpr RtFloat kQuadKd = 0.0f;
constexpr RtFloat kQuadKs = 0.0f;
char const* const kCheckerTexture = "raytracerthreads_checker.tif";
char const* const kProcessCacheTexture = "raytracerthreads_process_cache.tif";
GMANColor const kQuadColor(1.0f, 1.0f, 1.0f);
GMANLight const kAmbientLight(GMAN_LIGHT_AMBIENT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(), GMANVector());
std::array<GMANPoint, 4> const kTexturedQuad = {GMANPoint(-3.0f, -3.0f, 8.0f), GMANPoint(-3.0f, 3.0f, 8.0f),
                                                GMANPoint(3.0f, 3.0f, 8.0f), GMANPoint(3.0f, -3.0f, 8.0f)};

GMANOptions::ScreenWindowStruct squareScreenWindow() {
  auto sw = GMANOptions::ScreenWindowStruct();
  sw.left = -1.0f;
  sw.right = 1.0f;
  sw.bottom = -1.0f;
  sw.top = 1.0f;
  return sw;
}

GMANParameterList floatParams(std::vector<RtToken> const& tokens, std::vector<RtFloat> values) {
  static GMANDictionary dictionary;
  auto names = tokens;
  auto parms = std::vector<RtPointer>();
  for (auto& value : values) {
    parms.push_back(&value);
  }
  return GMANParameterList(dictionary, static_cast<RtInt>(names.size()), names.data(), parms.data());
}

GMANParameterList matteParams(RtFloat ka, RtFloat kd) { return floatParams({RI_KA, RI_KD}, {ka, kd}); }

// "P" and "st" for a quad whose texture coordinates span the unit square, the
// parameter list RiPolygonV builds, so a hit samples the texture at its place on
// the quad.
GMANParameterList quadWithTextureCoordinates(std::vector<GMANPoint> const& corners) {
  RtFloat p[12];
  for (auto i = std::size_t{0}; i < corners.size(); ++i) {
    p[3 * i + 0] = corners[i].getX();
    p[3 * i + 1] = corners[i].getY();
    p[3 * i + 2] = corners[i].getZ();
  }
  RtFloat st[8] = {0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f};
  RtToken tokens[2] = {RI_P, RI_ST};
  RtPointer parms[2] = {p, st};
  return GMANParameterList(gman::standardDictionary(), 2, tokens, parms, 4, 4, 1, 1);
}

GMANParameterList paintedPlasticParams(std::string const& textureName) {
  static auto dictionary = GMANDictionary();
  auto ka = kQuadKa;
  auto kd = kQuadKd;
  auto ks = kQuadKs;
  RtToken tokens[4] = {RI_KA, RI_KD, RI_KS, RI_TEXTURENAME};
  char* strs[1] = {const_cast<char*>(textureName.c_str())};
  RtPointer parms[4] = {&ka, &kd, &ks, strs};
  return GMANParameterList(dictionary, 4, tokens, parms);
}

std::shared_ptr<GMANSurfaceShader const> loadShader(std::string const& name, GMANParameterList const& params) {
  auto attributes = GMANAttributes();
  attributes.setSurface(name, params);
  return attributes.getSurface(0.0);
}

// A scene in camera space, lit by one point light, rendered by the
// GMANRaytraceRenderer it holds at the worker count that its caller gives. It
// holds the light that the appearances of the primitives point at.
struct TracedScene {
  GMANLight const light;
  GMANOptions options;
  GMANMatrix4 const identity;
  gman::VSPerspective viewingSys;
  GMANFrameBuffer frameBuffer;
  GMANRaytraceRenderer renderer;
  gman::WorldBuilder builder;
  std::optional<GMANWorld> world;

  TracedScene(FrameSize const& size, RtFloat pixelSamples, RtFloat fov, RtFloat nearClip, RtFloat farClip,
              GMANPoint const& lightPosition, RtFloat intensity)
      : light(GMAN_LIGHT_POINT, GMANColor(intensity, intensity, intensity), lightPosition, GMANVector()),
        viewingSys(size.width, size.height, squareScreenWindow(), identity, fov, nearClip, farClip),
        frameBuffer(size.width, size.height, kBackground) {
    options.setFormat(size.width, size.height, 1.0f);
    options.setPixelSamples(pixelSamples, pixelSamples);
  }

  gman::Appearance appearance(std::shared_ptr<GMANSurfaceShader const> shader, GMANColor const& color,
                              RtFloat opacity) const {
    auto result = gman::Appearance();
    result.shader = std::move(shader);
    result.Cs = color;
    result.Os = GMANColor(opacity, opacity, opacity);
    result.lights = {&light};
    return result;
  }

  void addPolygon(std::array<GMANPoint, 4> const& corners, gman::Appearance const& look,
                  GMANParameterList const& parameters = GMANParameterList()) {
    auto polygon = gman::make<GMANRayPolygon>(std::vector<GMANPoint>(corners.begin(), corners.end()), parameters);
    polygon->setAppearance(look);
    builder.add(std::move(polygon));
  }

  void addSphere(GMANPoint const& centre, RtFloat radius, gman::Appearance const& look) {
    auto place = GMANMatrix4();
    place = place * gman::trans<RtFloat>(centre.getX(), centre.getY(), centre.getZ());
    const auto transform = makeTransform(place);
    auto sphere = gman::make<GMANRaySphere>(radius, -radius, radius, 360.0f, GMANParameterList(), transform);
    sphere->setAppearance(look);
    builder.add(std::move(sphere));
  }

  void render(RtInt workers) {
    renderer.setWorkers(workers);
    const auto attributes = GMANAttributes();
    if (!world) {
      world = std::move(builder).freeze();
    }
    renderer.render(*world, &frameBuffer, &viewingSys, options, attributes);
  }
};

struct DirectVariant {
  bool blocker = true;
  bool translucent = true;
  bool mirror = true;
};

// A matte floor and back wall, an opaque sphere shadowing the floor, a sphere
// at half opacity compositing over the wall and a mirror sphere reflecting
// the floor. A variant omits the blocker or the translucent sphere, or makes
// the mirror sphere matte.
std::unique_ptr<TracedScene> directScene(FrameSize const& size, RtFloat pixelSamples, DirectVariant const& variant) {
  auto scene = std::make_unique<TracedScene>(size, pixelSamples, kDirectFov, kDirectNear, kDirectFar, kDirectLight,
                                             kDirectIntensity);
  auto const matte = loadShader("matte", matteParams(1.0f, 1.0f));
  auto const mirror = loadShader("mirror", GMANParameterList());

  scene->addPolygon(kFloor, scene->appearance(matte, kFloorColor, 1.0f));
  scene->addPolygon(kWall, scene->appearance(matte, kWallColor, 1.0f));
  if (variant.blocker) {
    scene->addSphere(kBlockerCentre, kBlockerRadius, scene->appearance(matte, kBlockerColor, 1.0f));
  }
  if (variant.translucent) {
    scene->addSphere(kGlassCentre, kGlassRadius, scene->appearance(matte, kGlassColor, kHalfOpacity));
  }
  scene->addSphere(kMirrorCentre, kMirrorRadius,
                   scene->appearance(variant.mirror ? mirror : matte, kMirrorColor, 1.0f));
  return scene;
}

// A quad filling the frame, painted plastic naming textureName under one
// white ambient light: the colour of each pixel is the texture sample at it.
std::unique_ptr<TracedScene> texturedQuadScene(std::string const& textureName) {
  auto scene = std::make_unique<TracedScene>(kQuadSize, kSinglePixelSample, kDirectFov, kDirectNear, kDirectFar,
                                             kDirectLight, kDirectIntensity);
  auto const shader = loadShader("paintedplastic", paintedPlasticParams(textureName));
  auto look = scene->appearance(shader, kQuadColor, 1.0f);
  look.lights = {&kAmbientLight};
  scene->addPolygon(kTexturedQuad, look,
                    quadWithTextureCoordinates(std::vector<GMANPoint>(kTexturedQuad.begin(), kTexturedQuad.end())));
  return scene;
}

// The six polygons of tests/rib/cornellbox.rib, in camera space, lit by its
// point light; indirect true names the radiosity pass and false names no pass.
std::unique_ptr<TracedScene> boxScene(bool indirect) {
  auto scene =
      std::make_unique<TracedScene>(kBoxSize, kSinglePixelSample, kBoxFov, kBoxNear, kBoxFar, kBoxLight, kBoxIntensity);
  if (indirect) {
    scene->options.setIndirectPass(kRadiosityPass);
    scene->options.setRadiosityElementSize(kRadiosityElementSize);
  }
  auto const matte = loadShader("matte", matteParams(kBoxKa, kBoxKd));

  scene->addPolygon(kBoxLeft, scene->appearance(matte, kRedWall, 1.0f));
  scene->addPolygon(kBoxRight, scene->appearance(matte, kGreenWall, 1.0f));
  for (auto const& wall : kBoxGrey) {
    scene->addPolygon(wall, scene->appearance(matte, kGreyWall, 1.0f));
  }
  return scene;
}

// A TracedScene with one disk emitter: radiance is its area light's colour, and
// pointLit is true when the point light also lights the surfaces of the scene.
// The scene has kEmitterSamples draws per shading point.
struct EmitterScene : TracedScene {
  GMANLight const emitted;
  bool const pointLit;

  EmitterScene(GMANColor const& radiance, bool pointLit, RtFloat pointIntensity)
      : TracedScene(kEmitterSize, kDirectPixelSamples, kDirectFov, kDirectNear, kDirectFar, kDirectLight,
                    pointIntensity),
        emitted(GMAN_LIGHT_AREA, radiance, GMANPoint(), GMANVector()), pointLit(pointLit) {
    options.setNamedOption("raytracer", "lightsamples", std::vector<RtInt>{kEmitterSamples});
  }

  gman::Appearance surface(std::shared_ptr<GMANSurfaceShader const> shader, GMANColor const& color) const {
    auto look = appearance(std::move(shader), color, 1.0f);
    if (!pointLit) {
      look.lights.clear();
    }
    return look;
  }

  void addDisk(GMANPoint const& centre, RtFloat yawDegrees, bool emitting) {
    auto place = GMANMatrix4();
    place = place * gman::rot<RtFloat>(GMANRadians(yawDegrees), 0.0f, 1.0f, 0.0f);
    place = place * gman::trans<RtFloat>(centre.getX(), centre.getY(), centre.getZ());
    const auto transform = makeTransform(place);
    auto disk = gman::make<GMANRayDisk>(0.0f, kEmitterRadius, 360.0f, GMANParameterList(), transform);
    auto look = surface(loadShader("matte", matteParams(1.0f, 1.0f)), kEmitterBlack);
    if (emitting) {
      look.areaLight = &emitted;
    }
    disk->setAppearance(look);
    builder.add(std::move(disk));
  }
};

// A matte wall lit by a disk emitter that faces it, shadowed by a sphere
// between them; emitting false omits the area light of the disk and blocker
// false omits the sphere. Nothing else lights the wall.
std::unique_ptr<EmitterScene> shadowedWallScene(bool emitting, bool blocker) {
  auto scene = std::make_unique<EmitterScene>(GMANColor(kEmitterRadianceValue), false, kEmitterDark);
  auto const matte = loadShader("matte", matteParams(1.0f, 1.0f));
  scene->addPolygon(kWall, scene->surface(matte, kWallColor));
  scene->addDisk(kWallEmitterCentre, kEmitterFacesWall, emitting);
  if (blocker) {
    scene->addSphere(kEmitterBlockerCentre, kEmitterBlockerRadius, scene->surface(matte, kBlockerColor));
  }
  return scene;
}

// The direct scene's floor and wall under its point light, with a disk
// facing the camera in view whose area light has the given radiance; emitting
// false omits the area light and disk false omits the disk.
std::unique_ptr<EmitterScene> viewedEmitterScene(GMANColor const& radiance, bool emitting, bool disk) {
  auto scene = std::make_unique<EmitterScene>(radiance, true, kDirectIntensity);
  auto const matte = loadShader("matte", matteParams(1.0f, 1.0f));
  scene->addPolygon(kFloor, scene->surface(matte, kFloorColor));
  scene->addPolygon(kWall, scene->surface(matte, kWallColor));
  if (disk) {
    scene->addDisk(kViewedEmitterCentre, kEmitterFacesCamera, emitting);
  }
  return scene;
}

struct Snapshot {
  static constexpr std::size_t kChannels = 7;
  std::vector<std::array<RtFloat, kChannels>> pixels;
  std::vector<RtInt> workers;
};

Snapshot snapshotOf(TracedScene const& scene, FrameSize const& size) {
  auto snapshot = Snapshot();
  for (auto y = 0; y < size.height; ++y) {
    for (auto x = 0; x < size.width; ++x) {
      const auto color = scene.frameBuffer.getPixel(x, y);
      const auto alpha = scene.frameBuffer.getAlpha(x, y);
      snapshot.pixels.push_back({color.getRed(), color.getGreen(), color.getBlue(), alpha.getRed(), alpha.getGreen(),
                                 alpha.getBlue(), scene.renderer.getDepth(x, y)});
    }
  }
  snapshot.workers = scene.renderer.rowWorkers();
  return snapshot;
}

Snapshot renderAt(TracedScene& scene, FrameSize const& size, RtInt workers) {
  scene.render(workers);
  return snapshotOf(scene, size);
}

constexpr std::size_t kDepthChannel = 6;

std::size_t differingPixels(Snapshot const& a, Snapshot const& b) {
  auto differing = std::size_t{0};
  for (auto i = std::size_t{0}; i < a.pixels.size(); ++i) {
    if (a.pixels[i] != b.pixels[i]) {
      ++differing;
    }
  }
  return differing;
}

// Pixels whose nearest surface is the same in both snapshots and whose
// colour differs: what a change to the light reaching that surface did.
std::size_t relitPixels(Snapshot const& a, Snapshot const& b) {
  auto relit = std::size_t{0};
  for (auto i = std::size_t{0}; i < a.pixels.size(); ++i) {
    if (a.pixels[i][kDepthChannel] == b.pixels[i][kDepthChannel] && a.pixels[i] != b.pixels[i]) {
      ++relit;
    }
  }
  return relit;
}

std::size_t distinctColours(Snapshot const& snapshot) {
  auto colours = std::set<std::array<RtFloat, 3>>();
  for (auto const& pixel : snapshot.pixels) {
    colours.insert({pixel[0], pixel[1], pixel[2]});
  }
  return colours.size();
}

bool everyWorkerIdIs(std::vector<RtInt> const& workers, RtInt expected) {
  for (auto worker : workers) {
    if (worker != expected) {
      return false;
    }
  }
  return true;
}

bool workerIdsInRange(std::vector<RtInt> const& workers, RtInt count) {
  for (auto worker : workers) {
    if (worker < 0 || worker >= count) {
      return false;
    }
  }
  return true;
}

std::set<RtInt> distinctWorkerIds(std::vector<RtInt> const& workers) {
  return std::set<RtInt>(workers.begin(), workers.end());
}

std::string idList(std::set<RtInt> const& ids) {
  auto list = std::string();
  for (auto id : ids) {
    list += (list.empty() ? "" : ",") + std::to_string(id);
  }
  return "{" + list + "}";
}

void checkWorkerIds(Snapshot const& snapshot, FrameSize const& size, RtInt workers, std::string const& scene) {
  const auto label = "B: the " + scene + " scene at " + std::to_string(workers) + " workers";
  check(snapshot.workers.size() == static_cast<std::size_t>(size.height), label + " reports one worker id per row");
  if (workers == kSerialWorkers) {
    check(everyWorkerIdIs(snapshot.workers, 0), label + " runs every row as worker 0");
    return;
  }
  check(workerIdsInRange(snapshot.workers, workers), label + " runs every row as a worker id in [0, n)");
  std::printf("note: %s ran rows on workers %s\n", label.c_str(), idList(distinctWorkerIds(snapshot.workers)).c_str());
}

void checkMatchesSerial(Snapshot const& serial, Snapshot const& other, RtInt workers, std::string const& scene) {
  const auto differing = differingPixels(serial, other);
  check(differing == 0, "A: colour, alpha and depth of the " + scene + " scene match between 1 and " +
                            std::to_string(workers) + " workers (" + std::to_string(differing) + " of " +
                            std::to_string(serial.pixels.size()) + " pixels differ)");
}

void checkDirectScene() {
  const auto serial = renderAt(*directScene(kDirectSize, kDirectPixelSamples, {}), kDirectSize, kSerialWorkers);
  const auto noBlocker =
      renderAt(*directScene(kDirectSize, kDirectPixelSamples, {false, true, true}), kDirectSize, kSerialWorkers);
  const auto noGlass =
      renderAt(*directScene(kDirectSize, kDirectPixelSamples, {true, false, true}), kDirectSize, kSerialWorkers);
  const auto matteMirror =
      renderAt(*directScene(kDirectSize, kDirectPixelSamples, {true, true, false}), kDirectSize, kSerialWorkers);
  check(relitPixels(serial, noBlocker) > 0, "A setup: the direct scene holds shadowed pixels");
  check(differingPixels(serial, noGlass) > 0, "A setup: the direct scene holds composited pixels");
  check(differingPixels(serial, matteMirror) > 0, "A setup: the direct scene holds reflected pixels");

  checkWorkerIds(serial, kDirectSize, kSerialWorkers, "direct");
  for (const auto workers : {kThreeWorkers, kParallelWorkers}) {
    const auto other = renderAt(*directScene(kDirectSize, kDirectPixelSamples, {}), kDirectSize, workers);
    checkMatchesSerial(serial, other, workers, "direct");
    checkWorkerIds(other, kDirectSize, workers, "direct");
  }
}

void checkIndirectScene() {
  const auto serial = renderAt(*boxScene(true), kBoxSize, kSerialWorkers);
  const auto direct = renderAt(*boxScene(false), kBoxSize, kSerialWorkers);
  check(differingPixels(serial, direct) > 0, "A setup: the radiosity pass loaded and changed the box's image");

  checkWorkerIds(serial, kBoxSize, kSerialWorkers, "indirect");
  for (const auto workers : {kThreeWorkers, kParallelWorkers}) {
    const auto other = renderAt(*boxScene(true), kBoxSize, workers);
    checkMatchesSerial(serial, other, workers, "indirect");
    checkWorkerIds(other, kBoxSize, workers, "indirect");
  }
}

void checkAreaLightWorkers() {
  const auto serial = renderAt(*shadowedWallScene(true, true), kEmitterSize, kSerialWorkers);
  const auto dark = renderAt(*shadowedWallScene(false, true), kEmitterSize, kSerialWorkers);
  const auto unshadowed = renderAt(*shadowedWallScene(true, false), kEmitterSize, kSerialWorkers);
  check(differingPixels(serial, dark) > 0, "F setup: the disk's area light lights the wall");
  check(relitPixels(serial, unshadowed) > 0, "F setup: the sphere shadows the wall from the disk");

  for (const auto workers : {kThreeWorkers, kParallelWorkers}) {
    const auto other = renderAt(*shadowedWallScene(true, true), kEmitterSize, workers);
    const auto differing = differingPixels(serial, other);
    check(differing == 0, "F: colour, alpha and depth of the area-lit wall match between 1 and " +
                              std::to_string(workers) + " workers (" + std::to_string(differing) + " of " +
                              std::to_string(serial.pixels.size()) + " pixels differ)");
  }
}

bool everyChannelFinite(Snapshot const& snapshot) {
  for (auto const& pixel : snapshot.pixels) {
    for (auto channel = std::size_t{0}; channel < kDepthChannel; ++channel) {
      if (!std::isfinite(pixel[channel])) {
        return false;
      }
    }
  }
  return true;
}

void checkNonFiniteEmitter() {
  const auto withNaN = renderAt(*viewedEmitterScene(kNaNRadiance, true, true), kEmitterSize, kSerialWorkers);
  const auto removed = renderAt(*viewedEmitterScene(kNaNRadiance, false, true), kEmitterSize, kSerialWorkers);
  const auto noDisk = renderAt(*viewedEmitterScene(kNaNRadiance, false, false), kEmitterSize, kSerialWorkers);
  check(differingPixels(removed, noDisk) > 0, "G setup: the disk is in view");

  const auto differing = differingPixels(withNaN, removed);
  check(differing == 0, "G: colour, alpha and depth match the scene without the disk's area light (" +
                            std::to_string(differing) + " of " + std::to_string(withNaN.pixels.size()) +
                            " pixels differ)");
  check(everyChannelFinite(withNaN), "G: every channel of every pixel is finite");
}

void checkTexturedWorkers() {
  std::remove(kCheckerTexture);
  check(writeCheckerTexture(kCheckerTexture), std::string(kCheckerTexture) + " writes");
  gman::textureCache().forget(kCheckerTexture);

  const auto serial = renderAt(*texturedQuadScene(kCheckerTexture), kQuadSize, kSerialWorkers);
  const auto parallel = renderAt(*texturedQuadScene(kCheckerTexture), kQuadSize, kParallelWorkers);
  check(distinctColours(serial) >= 2, "R1 setup: the textured quad shows at least two distinct checker colours");

  const auto differing = differingPixels(serial, parallel);
  check(differing == 0, "R1: colour, alpha and depth of the textured quad match between 1 and 8 workers (" +
                            std::to_string(differing) + " of " + std::to_string(serial.pixels.size()) +
                            " pixels differ)");
}

void checkProcessCache() {
  std::remove(kProcessCacheTexture);
  gman::textureCache().forget(kProcessCacheTexture);

  const auto missing = renderAt(*texturedQuadScene(kProcessCacheTexture), kQuadSize, kParallelWorkers);
  check(distinctColours(missing) == 1, "R2 setup: a quad naming a missing texture renders one colour");

  check(writeCheckerTexture(kProcessCacheTexture), std::string(kProcessCacheTexture) + " writes");
  const auto again = renderAt(*texturedQuadScene(kProcessCacheTexture), kQuadSize, kParallelWorkers);
  check(differingPixels(missing, again) == 0, "R2: a second render matches the first although the file exists");

  gman::textureCache().forget(kProcessCacheTexture);
  const auto forgotten = renderAt(*texturedQuadScene(kProcessCacheTexture), kQuadSize, kParallelWorkers);
  check(differingPixels(missing, forgotten) > 0 && distinctColours(forgotten) >= 2,
        "R2: after the process cache forgets the texture, a render shows the checker");
}

int runChecks() {
  checkDirectScene();
  checkIndirectScene();
  checkAreaLightWorkers();
  checkNonFiniteEmitter();
  checkTexturedWorkers();
  checkProcessCache();

  return checkSummary("the ray tracer's rows render through gman::parallelFor: the image and its worker ids hold at "
                      "every worker count, area-light draws hold at every worker count, a non-finite emitter adds "
                      "nothing and every render samples the process texture cache");
}

} // namespace

int main() { return runChecks(); }
