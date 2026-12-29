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
 * Which ray of the ray tracer and the path tracer carries which width. Each
 * ray meets black and white stripes, or a card whose opacity they are: a read
 * averaged over a width of many stripes answers their mean, one at a point
 * answers 0 or 1. A square of the scene holds its map once, so with s from 0 to
 * 1 across 2 units a texel of the 64 texel map is 1/32 of a unit. s is 6/64
 * in the middle of a white stripe and 2/64 in the middle of a black one.
 */

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <memory>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanattributes.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanemitter.h"
#include "gmanframebuffer.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpathtracerenderer.h"
#include "gmanpoint.h"
#include "gmanray.h"
#include "gmanraybvh.h"
#include "gmanraydisk.h"
#include "gmanrayoccluder.h"
#include "gmanraypolygon.h"
#include "gmanraytracerenderer.h"
#include "gmanreal.h"
#include "gmanshaderenvironment.h"
#include "gmanshading.h"
#include "gmanstraightwalk.h"
#include "gmansurfaceshader.h"
#include "gmantexture.h"
#include "gmantexturearea.h"
#include "gmanvector.h"
#include "gmanvsperspective.h"
#include "gmanworld.h"
#include "maketransform.h"
#include "rendercompare.h"
#include "ri.h"
#include "shadingtesthelpers.h"

namespace {

using namespace shadingtest;

using Map = std::shared_ptr<gman::Texture const>;
using Shader = std::shared_ptr<GMANSurfaceShader const>;
using Lights = std::vector<GMANLight const*>;

constexpr double kTolerance = 1.0e-3;
constexpr uint32_t kTexels = 64;
constexpr uint32_t kFineTexels = 1024;
// The x of the centre of a square of 2 units at which a ray along the z axis reads s = 6/64, and s = 2/64.
constexpr double kWhiteStripe = 1.0 - 12.0 / 64.0;
constexpr double kBlackStripe = 1.0 - 4.0 / 64.0;
// Wide enough to hold several stripes of 8 texels, 48 texels of a square of 2 units.
constexpr double kWideWidth = 1.5;
// The texels of a card's map that a unit of the scene spans.
constexpr double kTexelsAUnit = kTexels / 2.0;
constexpr double kTexel = 1.0 / kTexelsAUnit;
constexpr double kReceiverZ = 20.0;
constexpr double kLampDistance = 10.0;
constexpr double kFarDistance = 1000.0;
constexpr double kJustBefore = 0.01;
constexpr int kDraws = 64;
// Radians off the normal at which a ray covers 29 times as much across a card as along it.
constexpr double kSteep = 88.0 * std::numbers::pi / 180.0;

struct Maps {
  Map stripes;
  Map wideStripes;
  Map fineStripes;
  Map white;
  Map black;
};

Maps writeMaps() {
  writeGrey("stripes.tif", kTexels, [](uint32_t x, uint32_t) { return x / 4 % 2 * 255; });
  writeGrey("widestripes.tif", kTexels, [](uint32_t x, uint32_t) { return x / 16 % 2 * 255; });
  writeGrey("finestripes.tif", kFineTexels, [](uint32_t x, uint32_t) { return x / 4 % 2 * 255; });
  writeGrey("white.tif", 4, [](uint32_t, uint32_t) { return 255; });
  writeGrey("black.tif", 4, [](uint32_t, uint32_t) { return 0; });
  const auto read = [](std::string const& name) { return std::make_shared<gman::Texture>(name); };
  const auto wideStripes = read("widestripes.tif");
  wideStripes->swrap = gman::TEXTURE_PERIODIC;
  wideStripes->twrap = gman::TEXTURE_PERIODIC;
  return {read("stripes.tif"), wideStripes, read("finestripes.tif"), read("white.tif"), read("black.tif")};
}

gman::Real grey(Map const& map, GMANSurfaceEnv const& se) { return se.texture(*map, se.s, se.t).getRed(); }

// What a sample width wide covers of a square of 2 units facing the z axis.
gman::TextureArea squareArea(double width) {
  return {{vec(2, 0, 0), 1, 0}, {vec(0, 2, 0), 0, 1}, vec(0, 0, 1), real(width)};
}

// A unit direction 45 degrees off the z axis, in the x z plane, on the sides x and z.
GMANVector aslant(double x, double z) { return vec(x * std::numbers::sqrt2 / 2, 0, z * std::numbers::sqrt2 / 2); }

GMANLight lampToward(GMANVector const& toward) {
  return GMANLight(GMAN_LIGHT_DISTANT, gman::kWhite, GMANPoint(), -toward);
}

// What a shader of the tests answers at a point: its colour, black where there is none; its coverage, scaled by its
// map where it has one; and, where it adds lobes, a BSDF of them.
struct Look {
  std::function<GMANColor(GMANSurfaceEnv const&)> colour{};
  Map coverage{};
  std::function<void(gman::BSDFBuilder&, GMANSurfaceEnv const&)> lobes{};
};

class Looking : public GMANSurfaceShader {
public:
  explicit Looking(Look look) : look(std::move(look)) {}

  GMANColor computeCi(GMANSurfaceEnv const& se) const override { return look.colour ? look.colour(se) : gman::kBlack; }

  GMANColor computeOi(GMANSurfaceEnv const& se) const override {
    return look.coverage ? se.Os * grey(look.coverage, se) : se.Os;
  }

  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override {
    if (!look.lobes) {
      return GMANSurfaceShader::bsdf(se);
    }
    auto builder = gman::BSDFBuilder(se.N);
    look.lobes(builder, se);
    return builder.build();
  }

  bool definesBSDF() const override { return static_cast<bool>(look.lobes); }

private:
  Look look;
};

Shader shader(Look look) { return std::make_shared<Looking>(std::move(look)); }

// Its map, scaled by the ambient lights where lit.
Shader painted(Map map, bool lit = false) {
  return shader({.colour = [map = std::move(map), lit](GMANSurfaceEnv const& se) {
    const auto read = se.texture(*map, se.s, se.t);
    return lit ? se.ambient() * read : read;
  }});
}

// Black, its coverage its map.
Shader cutout(Map map) { return shader({.coverage = std::move(map)}); }

// What a ray cast along direction meets, or, with a map, that map after the ray has returned.
Shader tracing(GMANVector const& direction, Map map = nullptr) {
  return shader({.colour = [direction, map = std::move(map)](GMANSurfaceEnv const& se) {
    const auto seen = se.trace(direction, gman::kWhite);
    return map ? se.texture(*map, se.s, se.t) : seen;
  }});
}

// A Lambert surface whose reflectance is 1, or its map, or, fromGrey, how far that is from grey: 0 of a mean and 1 of a
// stripe.
Shader matte(Map map = nullptr, bool fromGrey = false) {
  return shader({.lobes = [map = std::move(map), fromGrey](gman::BSDFBuilder& builder, GMANSurfaceEnv const& se) {
    auto value = map ? grey(map, se) : gman::Real{1};
    if (fromGrey) {
      value = std::fabs(2 * value - 1);
    }
    builder.addLambert(colour(value, value, value));
  }});
}

Shader mirror() {
  return shader({.lobes = [](gman::BSDFBuilder& builder, GMANSurfaceEnv const&) { builder.addMirror(gman::kWhite); }});
}

// A square of half a side half about centre, its s along u and its t along v, facing the camera. s and t run from 0 to
// repeat.
struct Card {
  Shader shader{};
  GMANPoint centre{};
  double half = 1.0;
  Lights lights{};
  double opacity = 1.0;
  double tint = 1.0;
  double repeat = 1.0;
};

gman::Appearance appearanceOf(Card const& card) {
  auto appearance = gman::Appearance();
  appearance.shader = card.shader;
  appearance.Cs = colour(card.tint, card.tint, card.tint);
  appearance.Os = colour(card.opacity, card.opacity, card.opacity);
  appearance.lights = card.lights;
  return appearance;
}

gman::Owned<GMANRayPolygon> squareOf(Card const& card) {
  const auto corner = [&](double right, double down) {
    return pt(card.centre.getX() + right * card.half, card.centre.getY() + down * card.half, card.centre.getZ());
  };
  const auto corners = std::vector<GMANPoint>{corner(-1, -1), corner(-1, 1), corner(1, 1), corner(1, -1)};
  const auto to = real(card.repeat);
  const auto st = std::vector<std::pair<gman::Real, gman::Real>>{{0, 0}, {0, to}, {to, to}, {to, 0}};
  auto polygon = gman::make<GMANRayPolygon>(corners, std::vector<std::vector<GMANPoint>>(), st);
  polygon->setAppearance(appearanceOf(card));
  return polygon;
}

// A matte square about (0, 0, z) that the camera ray meets.
Card receiver(Lights lights, double z = kReceiverZ) { return {matte(), pt(0, 0, z), 3.0, std::move(lights)}; }

// Black, striped in coverage. A shadow ray aslant from (0, 0, z - 7) or (0, 0, z + 7) crosses it at x = 7, where s is
// 6/64.
Card stripedCard(Maps const& maps, double z) {
  return {cutout(maps.stripes), pt(7.0 + kWhiteStripe, 0, z), 1.0, {}, 1.0, 0.0};
}

// Half clear, black, and so large that a sample covers less than a texel of its map.
Card halfClear(Maps const& maps) { return {cutout(maps.white), pt(0, 0, 9.9), 100.0, {}, 0.5, 0.0}; }

gman::WorldBuilder builderOf(std::vector<Card> const& cards) {
  auto builder = gman::WorldBuilder();
  for (auto const& card : cards) {
    builder.add(squareOf(card));
  }
  return builder;
}

// The disk of an area lamp about centre, facing back along a direction aslant.
gman::Owned<GMANRayDisk> lampDisk(GMANPoint const& centre, GMANLight const& light) {
  auto place = GMANMatrix4();
  place = place * gman::rot<gman::Real>(real(-std::numbers::pi / 4), real(0), real(1), real(0)) *
          gman::trans<gman::Real>(centre.getX(), centre.getY(), centre.getZ());
  auto disk =
      gman::make<GMANRayDisk>(real(0), real(10), real(360), GMANParameterList(), makeTransform(std::move(place)));
  auto appearance = gman::Appearance();
  appearance.areaLight = &light;
  disk->setAppearance(appearance);
  return disk;
}

class Scene {
public:
  explicit Scene(std::vector<Card> const& cards, GMANLight const* lamp = nullptr,
                 GMANPoint const& lampAt = GMANPoint()) {
    auto builder = builderOf(cards);
    if (lamp != nullptr) {
      builder.add(lampDisk(lampAt, *lamp));
    }
    world = std::move(builder).freeze();
    bvh.build(world);
    areaLights.emitters = gman::emitters(world);
    std::erase_if(areaLights.emitters, [](gman::Emitter const& e) { return e.shape == nullptr; });
    areaLights.drawsPerEmitter = kDraws;
    areaLights.diffuseTransmitters = false;
  }

  // The composite along ray of a tracer at depth, under a sample width.
  gman::Real along(GMANRay const& ray, int depth, gman::SampleWidth const& width,
                   std::uint32_t gatherSamples = gman::kDefaultGatherSamples, int gridX = 0) const {
    auto hit = GMANHit();
    auto const* primitive = static_cast<GMANRayPrimitive const*>(nullptr);
    if (!bvh.nearestHit(ray, hit, primitive)) {
      check(false, "setup: the ray meets a surface");
      return 0;
    }
    auto bound = areaLights;
    bound.gatherSamples = gatherSamples;
    auto sample = GMANAreaLightSample(bound, gridX, 0);
    const auto tracer = GMANRayTracer(bvh, occluder, identity, gman::kBlack, depth, nullptr, &sample,
                                      gman::kDefaultWeightCutoff, gman::kWhite, width);
    return tracer.compositeLayers(ray, hit, *primitive).colour.getRed();
  }

  // The same along the z axis from the origin.
  gman::Real seen(int depth, gman::SampleWidth const& width) const {
    return along(GMANRay(pt(0, 0, 0), vec(0, 0, 1), RI_EPSILON, RI_INFINITY), depth, width);
  }

  GMANWorld world;
  GMANRayBVH bvh;
  GMANMatrix4 identity;
  GMANRayOccluder occluder{bvh, identity};
  GMANAreaLights areaLights;
};

gman::SampleWidth constant(double width) { return {real(width), real(0)}; }

void checkRead(double got, double expected, std::string const& what) {
  check(std::fabs(got - expected) <= kTolerance, std::format("{}: {} (got {})", what, expected, got));
}

GMANOptions::ScreenWindowStruct squareWindow() {
  auto screen = GMANOptions::ScreenWindowStruct();
  screen.left = -1;
  screen.right = 1;
  screen.bottom = -1;
  screen.top = 1;
  return screen;
}

// The samples of a picture: along each side of a pixel, and the paths of each in the path tracer.
struct Samples {
  int side = 1;
  int paths = 16;
};

// The one pixel of a picture that Renderer makes of cards, where a sample at depth covers width. The pixel is a texel
// of a card at depth 10 wide, so that the jitter of a sample stays within a stripe.
template <typename Renderer>
double onePixel(std::vector<Card> const& cards, double width = kWideWidth, double depth = 10.0, Samples samples = {}) {
  auto options = GMANOptions();
  options.setFormat(1, 1, 1.0f);
  options.setPixelSamples(real(samples.side), real(samples.side));
  options.setPixelFilter(RiBoxFilter, 1.0f, 1.0f);
  options.setPathtracerSamples(samples.paths);
  const auto share =
      kTexel * depth / 10.0 / std::sqrt(static_cast<double>(samples.side * samples.side * samples.paths));
  options.setNamedOption("texture", "width", std::vector<gman::Real>{real(width / share)});

  const auto degrees = 2.0 * std::atan(kTexel / 20.0) * 180.0 / std::numbers::pi;
  auto view = gman::VSPerspective(1, 1, squareWindow(), GMANMatrix4(), real(degrees), real(0.01), real(2000));
  auto picture = GMANFrameBuffer(1, 1, options.getBackground());
  auto renderer = Renderer();
  renderer.render(builderOf(cards).freeze(), &picture, &view, options, GMANAttributes());
  return picture.getPixel(0, 0).getRed();
}

void checkCameraRays(Maps const& maps) {
  const auto striped = painted(maps.stripes);
  const auto card = Scene({{striped, pt(kWhiteStripe, 0, 10)}});
  checkRead(card.seen(0, constant(kWideWidth)), 0.5, "a camera ray reads the mean of the stripes");
  checkRead(card.seen(1, constant(kWideWidth)), 1.0, "a tracer at depth 1 reads a stripe's own value");

  // Steep across the stripes, a narrow sample covers 48 texels across them and under 2 along them. s is 38/64 where the
  // ray meets the card, at x = 1.
  const auto steep = vec(std::sin(kSteep), 0, std::cos(kSteep));
  const auto from = pt(1.0 - 5 * std::sin(kSteep), 0, 10 - 5 * std::cos(kSteep));
  checkRead(card.along(GMANRay(from, steep, RI_EPSILON, RI_INFINITY), 0, constant(kWideWidth * std::cos(kSteep))), 0.5,
            "a steep ray reads along the stripes' own steps, as seen along the ray");

  auto behind = Card{striped, pt(kWhiteStripe, 0, 10)};
  checkRead(Scene({halfClear(maps), behind}).seen(0, {real(0), real(kWideWidth / 10.0)}), 0.25,
            "a second layer reads its own mean behind a half-clear one");
}

void checkThroughTrace(Maps const& maps) {
  const auto back = vec(0, 0, -1);
  const auto striped = Card{painted(maps.stripes), pt(kWhiteStripe, 0, -5)};
  const auto mirrored = Scene({{tracing(back), pt(0, 0, 10)}, striped});
  checkRead(mirrored.seen(0, constant(kWideWidth)), 1.0, "a stripe seen in a mirror shows its own value");

  const auto after = Scene({{tracing(back, maps.stripes), pt(kWhiteStripe, 0, 10)}, striped});
  checkRead(after.seen(0, constant(kWideWidth)), 0.5, "a texture read after trace() returns reads the mean");

  // The receiver behind the camera is met in the mirror alone, and the card on its way to the lamp covers it at a
  // point.
  const auto lamp = lampToward(aslant(1, 1));
  const auto glass = Card{tracing(back), pt(0, 0, 10)};
  const auto open = Scene({glass, receiver({&lamp}, -5)}).seen(0, constant(kWideWidth));
  check(open > real(0.01), std::format("setup: the lamp lights the mirrored receiver ({})", open));
  checkRead(Scene({glass, receiver({&lamp}, -5), stripedCard(maps, 2)}).seen(0, constant(kWideWidth)), 0.0,
            "a shadow ray from a point seen in a mirror reads at a point");

  // At the last depth trace() reads each surface for whether it passes light, under no area of the caller's.
  const auto white = [](GMANSurfaceEnv const&) { return gman::kWhite; };
  const auto glassWhereWhite = [map = maps.stripes](gman::BSDFBuilder& builder, GMANSurfaceEnv const& se) {
    if (grey(map, se) > real(0.25)) {
      builder.addDielectric(gman::kWhite, real(1.5));
    }
  };
  const auto seeping = Scene({{shader({.colour = white, .lobes = glassWhereWhite}), pt(kBlackStripe, 0, 10)}});
  const auto tracer =
      GMANRayTracer(seeping.bvh, seeping.occluder, seeping.identity, gman::kBlack, GMANRayTracer::kMaxTraceDepth);
  const auto area = squareArea(kWideWidth);
  const auto published = gman::TextureAreaScope(&area);
  checkRead(tracer.trace(pt(0, 0, 0), vec(0, 0, 1), vec(0, 0, -1), gman::Real{0}, gman::kWhite).getRed(), 1.0,
            "trace() reads a surface at a point under a caller's area");
}

// A walk from a receiver at (0, 0, kReceiverZ) toward the camera's side, distance long, with a sample receiverWidth
// wide published there; 0 publishes none.
struct Walk {
  GMANRayBVH const& bvh;
  double receiverWidth = 0;

  template <typename Cast> gman::Real from(Cast const& cast) const {
    const auto area = squareArea(receiverWidth);
    const auto scope = gman::TextureAreaScope(receiverWidth > 0 ? &area : nullptr);
    return cast().getRed();
  }

  gman::Real occluderWalk(double distance) const {
    const auto identity = GMANMatrix4();
    const auto occluder = GMANRayOccluder(bvh, identity);
    return from([&] {
      return occluder
          .walk(pt(0, 0, kReceiverZ), vec(0, 0, -1), vec(0, 0, -1), real(distance), gman::Real{0}, nullptr,
                gman::ShadowTransmissionMode::straightThrough)
          .v;
    });
  }

  // The walk of an area lamp, aimed at the point distance away.
  gman::Real reaimedWalk(double distance) const {
    const auto toward = vec(0, 0, -1);
    const auto origin = gman::offsetOrigin(pt(0, 0, kReceiverZ), toward, toward, gman::Real{0});
    const auto target = pt(0, 0, kReceiverZ - distance);
    const auto length = gman::magnitude(GMANVector(origin, target));
    return from([&] { return gman::shadowWalk(bvh, origin, toward, length, false, target, GMANMatrix4(), nullptr).v; });
  }
};

// The coverage that a card's map gives where a walk crosses it, read over a width on the card.
double coverage(Map const& map, double width) {
  const auto area = squareArea(width);
  const auto scope = gman::TextureAreaScope(&area);
  return GMANSurfaceEnv().texture(*map, real(6.0 / 64.0), real(0.5)).getRed();
}

void checkWalks(Maps const& maps) {
  const auto cut = cutout(maps.stripes);
  const auto at = [](double fromReceiver, double stripe) { return pt(stripe, 0, kReceiverZ - fromReceiver); };
  const auto card = Scene({{cut, at(10, kWhiteStripe)}});
  const auto lit = Walk{card.bvh, kWideWidth};
  checkRead(lit.occluderWalk(RI_INFINITY), 0.5, "a distant lamp's occluder walk passes the mean");
  checkRead(lit.reaimedWalk(kFarDistance), 0.5, "a far area lamp's walk passes the mean");
  const auto unpublished = Walk{card.bvh, 0};
  checkRead(unpublished.occluderWalk(RI_INFINITY), 0.0, "an occluder walk with no area published reads at a point");
  checkRead(unpublished.reaimedWalk(kFarDistance), 0.0, "an area walk with no area published reads at a point");

  for (auto const& [stripe, passed] : {std::pair{kWhiteStripe, 0.0}, {kBlackStripe, 1.0}}) {
    const auto before = Scene({{cut, at(kLampDistance - kJustBefore, stripe)}});
    const auto lamp = Walk{before.bvh, kWideWidth};
    checkRead(lamp.occluderWalk(kLampDistance), passed, "just before a lamp an occluder walk passes all or none");
    checkRead(lamp.reaimedWalk(kLampDistance), passed, "just before a lamp an area walk passes all or none");
  }

  // Each card narrows by the share of the whole walk left: 0.6 and 0.2 of a sample of 40 texels.
  const auto wide = 40.0 / kTexelsAUnit;
  const auto two = Scene({{cut, at(4, kWhiteStripe)}, {cut, at(8, kWhiteStripe)}});
  const auto both = Walk{two.bvh, wide};
  const auto first = coverage(maps.stripes, 0.6 * wide);
  const auto second = coverage(maps.stripes, 0.2 * wide);
  check(second - first > 0.3, std::format("setup: the two cards read unlike coverages ({} {})", first, second));
  const auto passed = (1 - first) * (1 - second);
  checkRead(both.occluderWalk(kLampDistance), passed, "two cards narrow by the whole occluder walk");
  checkRead(both.reaimedWalk(kLampDistance), passed, "two cards narrow by the whole area walk");
}

// A striped card halves what a lamp aslant gives a receiver: a distant lamp and an area lamp far away through the two
// walks of the ray tracer, and a distant lamp in the path tracer.
void checkShadows(Maps const& maps) {
  const auto toward = aslant(1, -1);
  const auto distant = lampToward(toward);
  const auto radiance = GMANLight(GMAN_LIGHT_AREA, colour(2000, 2000, 2000), GMANPoint(), GMANVector());
  const auto far = pt(kFarDistance * toward.getX(), 0, kReceiverZ + kFarDistance * toward.getZ());
  const auto cut = stripedCard(maps, kReceiverZ - 7);
  const auto halves = [](std::string const& what, double open, double shaded) {
    check(open > 0.01, std::format("setup: {} lights the receiver ({})", what, open));
    checkRead(shaded / open, 0.5, "a striped card halves the light of " + what);
  };

  halves("a ray traced distant lamp", Scene({receiver({&distant})}).seen(0, constant(kWideWidth)),
         Scene({receiver({&distant}), cut}).seen(0, constant(kWideWidth)));
  halves("a ray traced area lamp", Scene({receiver({})}, &radiance, far).seen(0, constant(kWideWidth)),
         Scene({receiver({}), cut}, &radiance, far).seen(0, constant(kWideWidth)));
  halves("a path traced distant lamp", onePixel<GMANPathtraceRenderer>({receiver({&distant})}, kWideWidth, kReceiverZ),
         onePixel<GMANPathtraceRenderer>({receiver({&distant}), cut}, kWideWidth, kReceiverZ));
}

// The glow a sheet between a receiver and a lamp passes is gathered at a point, whatever the area of the hit: each
// gather reads it as clear or covered.
void checkGather(Maps const& maps) {
  const auto lamp = lampToward(vec(0, 0, -1));
  const auto met = Card{matte(), pt(0, 0, kReceiverZ), 1.0, {&lamp}};
  // Passes light diffusely through the coverage of its map.
  const auto sheetOf = [&](Map const& map) {
    const auto lobes = [](gman::BSDFBuilder& builder, GMANSurfaceEnv const&) {
      builder.addDiffuseTransmission(gman::kWhite);
    };
    const auto sheet = shader({.coverage = map, .lobes = lobes});
    return Card{sheet, pt(0, 0, 10), 1000.0, {&lamp}, 1.0, 1.0, 1000.0};
  };
  const auto ray = GMANRay(pt(0, 0, 15), vec(0, 0, 1), RI_EPSILON, RI_INFINITY);

  const auto wide = constant(128.0 / kTexelsAUnit);
  const auto clear = Scene({met, sheetOf(maps.black)});
  const auto covered = Scene({met, sheetOf(maps.white)});
  const auto striped = Scene({met, sheetOf(maps.wideStripes)});
  for (auto gridX = 0; gridX < 8; ++gridX) {
    const auto open = clear.along(ray, 0, wide, 1, gridX);
    const auto glow = covered.along(ray, 0, wide, 1, gridX);
    const auto shaded = striped.along(ray, 0, wide, 1, gridX);
    const auto share = (shaded - open / 2) / glow;
    check(std::fabs(share - real(0.5)) > real(0.25),
          std::format("a gather reads a sheet at a point: {} of its glow, column {}", share, gridX));
  }
}

void checkPathBounces(Maps const& maps) {
  const auto behind = lampToward(aslant(1, 1));
  const auto front = lampToward(aslant(1, -1));
  const auto card = [](Map const& map, double z, GMANLight const& lamp, double half = 1.0, bool fromGrey = false) {
    return Card{matte(map, fromGrey), pt(half * kWhiteStripe, 0, z), half, {&lamp}};
  };

  const auto direct = onePixel<GMANPathtraceRenderer>({card(maps.stripes, 10, front)});
  const auto directWhite = onePixel<GMANPathtraceRenderer>({card(maps.white, 10, front)});
  check(directWhite > 0.01, std::format("setup: the lamp lights the card a camera path meets ({})", directWhite));
  checkRead(direct / directWhite, 0.5, "a camera path reads the mean of the stripes");

  const auto passed = [&](Map const& map) {
    return onePixel<GMANPathtraceRenderer>({halfClear(maps), card(map, 10, front)});
  };
  const auto passedWhite = passed(maps.white);
  check(passedWhite > 0.01, std::format("setup: the lamp lights the card ({})", passedWhite));
  checkRead(passed(maps.stripes) / passedWhite, 0.5, "a path behind a half-clear card reads the mean of the stripes");

  // The lamp is aslant, so the shadow ray of the wall misses the striped card before it.
  const auto wall = Card{matte(), pt(0, 0, 12), 1.0, {&front}};
  const auto striped = Card{cutout(maps.stripes), pt(kWhiteStripe, 0, 10), 1.0, {}, 1.0, 0.0};
  const auto bare = onePixel<GMANPathtraceRenderer>({wall}, kWideWidth, 10.0, {1, 256});
  const auto covered = onePixel<GMANPathtraceRenderer>({striped, wall}, kWideWidth, 10.0, {1, 256});
  check(bare > 0.01 && std::fabs(covered / bare - 0.5) <= 0.05,
        std::format("a path passes a striped card by its mean coverage (got {} of {})", covered, bare));

  const auto mirrored = [&](Map const& map) {
    return onePixel<GMANPathtraceRenderer>({{mirror(), pt(0, 0, 10)}, card(map, -5, behind)});
  };
  const auto mirroredWhite = mirrored(maps.white);
  check(mirroredWhite > 0.01, std::format("setup: the lamp lights the mirrored card ({})", mirroredWhite));
  checkRead(mirrored(maps.stripes) / mirroredWhite, 1.0, "a path reads a stripe in a mirror at its own value");

  // Bounces from a wall meet a wide card of fine stripes behind the camera. Each read is as far from grey as a
  // stripe is, or 0 of their mean.
  const auto bounced = [&](Map const& map) {
    return onePixel<GMANPathtraceRenderer>({{matte(), pt(0, 0, 10)}, card(map, -5, behind, 20.0, true)}, 6.0, 10.0,
                                           {1, 256});
  };
  const auto bouncedWhite = bounced(maps.white);
  const auto bouncedShare = bounced(maps.fineStripes) / bouncedWhite;
  check(bouncedWhite > 0.01 && bouncedShare > 0.6,
        std::format("after a diffuse bounce a stripe shows its own value (got {} of {})", bouncedShare, bouncedWhite));
}

// The straight walk that follows a draw reads at a point, whatever area the departure has.
void checkStraightWalk(Maps const& maps) {
  const auto card = Scene({{cutout(maps.stripes), pt(kBlackStripe, 0, 16)}});
  auto point = gman::SurfacePoint();
  point.P = pt(0, 0, kReceiverZ);
  point.N = nrm(0, 0, -1);
  point.Ng = point.N;
  const auto area = squareArea(kWideWidth);
  const auto published = gman::TextureAreaScope(&area);
  const auto escape = gman::straightWalk(card.bvh, {}, card.identity, point, vec(0, 0, -1),
                                         [](std::size_t, GMANHit const&, gman::ShadowWalkResult const&) {});
  checkRead(escape ? escape->p.getRed() : 0.0, 1.0, "the straight walk reads at a point");
}

// An ambient light reaches the layers along a camera path, each reading over its own area.
void checkPathAmbientLayers(Maps const& maps) {
  const auto ambient = GMANLight(GMAN_LIGHT_AMBIENT, gman::kWhite, GMANPoint(), GMANVector());
  const auto striped = Card{painted(maps.stripes, true), pt(kWhiteStripe, 0, 10), 1.0, {&ambient}};
  checkRead(onePixel<GMANPathtraceRenderer>({halfClear(maps), striped}), 0.25, "each ambient layer reads its own mean");
}

// Each sample covers its share of the pixel: the pixel over the square root of the samples that share it, so a share
// of 3 texels reads a stripe's own value where a whole pixel would read toward the mean.
void checkShares(Maps const& maps) {
  const auto lamp = lampToward(aslant(1, -1));
  const auto width = 3.0 / kTexelsAUnit;
  const auto traced = [&](Map const& map) {
    return onePixel<GMANPathtraceRenderer>({{matte(map), pt(kWhiteStripe, 0, 10), 1.0, {&lamp}}}, width, 10.0, {2, 4});
  };
  // The paths jitter over the pixel, so a few reach the edge of the stripe.
  const auto share = traced(maps.stripes) / traced(maps.white);
  check(share > 0.97, std::format("a path's share of a pixel is over its paths too (got {})", share));

  const auto card = Card{painted(maps.stripes), pt(kWhiteStripe, 0, 10)};
  checkRead(onePixel<GMANRaytraceRenderer>({card}, width, 10.0, {2, 1}), 1.0,
            "a camera ray's share of a pixel is over its samples");
}

// The same picture from one worker and from eight.
void checkThreads(Maps const& maps) {
  const auto lamp = lampToward(aslant(1, -1));
  const auto world = builderOf({{matte(maps.stripes), pt(0, 0, kReceiverZ), 8.0, {&lamp}},
                                {cutout(maps.stripes), pt(4, 0, 16), 2.0, {}, 1.0, 0.0}})
                         .freeze();

  auto options = GMANOptions();
  options.setFormat(32, 32, 1.0f);
  options.setPixelSamples(2.0f, 2.0f);
  options.setPathtracerSamples(2);
  const auto picture = [&](auto&& renderer, int workers) {
    auto view = gman::VSPerspective(32, 32, squareWindow(), GMANMatrix4(), real(60), real(0.01), real(2000));
    auto frame = GMANFrameBuffer(32, 32, options.getBackground());
    renderer.setWorkers(workers);
    renderer.render(world, &frame, &view, options, GMANAttributes());
    auto pixels = std::vector<gman::Real>();
    for (auto y = 0; y < 32; ++y) {
      for (auto x = 0; x < 32; ++x) {
        pixels.push_back(frame.getPixel(x, y).getRed());
      }
    }
    return pixels;
  };
  check(picture(GMANRaytraceRenderer(), 1) == picture(GMANRaytraceRenderer(), 8),
        "the ray tracer's picture is the same from one worker and from eight");
  check(picture(GMANPathtraceRenderer(), 1) == picture(GMANPathtraceRenderer(), 8),
        "the path tracer's picture is the same from one worker and from eight");
}

} // namespace

int main() {
  const auto maps = writeMaps();

  checkCameraRays(maps);
  checkThroughTrace(maps);
  checkWalks(maps);
  checkShadows(maps);
  checkGather(maps);
  checkStraightWalk(maps);
  checkPathBounces(maps);
  checkPathAmbientLayers(maps);
  checkShares(maps);
  checkThreads(maps);

  return checkSummary("tracertexturearea holds");
}
