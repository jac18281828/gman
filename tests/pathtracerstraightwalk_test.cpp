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
 * The straight walk agrees with gman::shadowWalk: along the direction of a
 * light sample both give the same v and p at a lamp and on escape. The light
 * the walk adds takes v - p with the weight that completes the one next-event
 * estimation gives that direction.
 *
 * The receiving point is at the origin, its normal +y, unless a case builds it
 * on a mesh with vertex normals. A square far below carries the receiver's
 * light list, clear of every ray.
 */

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmancomposite.h"
#include "gmanemitter.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmannormal.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpathtracerweights.h"
#include "gmanpoint.h"
#include "gmanray.h"
#include "gmanraybvh.h"
#include "gmanrayoccluder.h"
#include "gmanraypolygon.h"
#include "gmanraypolygonmesh.h"
#include "gmanrayprimitive.h"
#include "gmanraysphere.h"
#include "gmanreal.h"
#include "gmansampling.h"
#include "gmanshading.h"
#include "gmanstraightwalk.h"
#include "gmantransform.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "maketransform.h"
#include "pathtracerlobeshader.h"
#include "ri.h"
#include "taggedmesh.h"

namespace {

using namespace glasstest;

// The walks differ in direction by the offset of the origin over the distance
// to the lamp, and shadowWalk re-aims after each crossing: v, p and the term
// agree within this.
constexpr gman::Real kTolerance = (gman::Real)1.0e-3;
constexpr std::uint32_t kDraws = 64u;
constexpr gman::Real kIndex = (gman::Real)1.5;
constexpr gman::Real kLampRadiance = (gman::Real)4.0;
constexpr gman::Real kSkyRadiance = (gman::Real)2.0;
constexpr gman::Real kOtherSkyRadiance = (gman::Real)7.0;
constexpr gman::Real kAlpha = (gman::Real)0.05;
constexpr auto kThrough = gman::ShadowTransmissionMode::straightThrough;

const auto kCamera = GMANMatrix4();
const auto kLamp =
    GMANLight(GMAN_LIGHT_AREA, GMANColor(kLampRadiance, kLampRadiance, kLampRadiance), GMANPoint(), GMANVector());
const auto kSky =
    GMANLight(GMAN_LIGHT_DOME, GMANColor(kSkyRadiance, kSkyRadiance, kSkyRadiance), GMANPoint(), GMANVector());
const auto kOtherSky = GMANLight(GMAN_LIGHT_DOME, GMANColor(kOtherSkyRadiance, kOtherSkyRadiance, kOtherSkyRadiance),
                                 GMANPoint(), GMANVector());

GMANPoint const kReceiverPoint(0.0f, 0.0f, 0.0f);
GMANPoint const kLampCentre(0.0f, 10.0f, 0.0f);

std::unique_ptr<GMANRayPolygon> quad(std::vector<GMANPoint> const& loop, gman::Appearance const& appearance) {
  auto polygon = std::make_unique<GMANRayPolygon>(loop, GMANParameterList());
  polygon->setAppearance(appearance);
  return polygon;
}

// A square of half extent half in the plane y, about (x, z).
std::vector<GMANPoint> level(gman::Real y, gman::Real half = 5.0f, gman::Real x = 0.0f) {
  return {GMANPoint(x - half, y, -half), GMANPoint(x - half, y, half), GMANPoint(x + half, y, half),
          GMANPoint(x + half, y, -half)};
}

void addSphere(gman::WorldBuilder& builder, GMANPoint const& centre, gman::Real radius,
               gman::Appearance const& appearance) {
  auto place = GMANMatrix4();
  place = place * gman::trans<gman::Real>(centre.getX(), centre.getY(), centre.getZ());
  auto sphere = gman::make<GMANRaySphere>(radius, -radius, radius, 360.0f, GMANParameterList(), makeTransform(place));
  sphere->setAppearance(appearance);
  builder.add(std::move(sphere));
}

gman::Appearance lampAppearance(gman::Real os = 1.0f) {
  auto appearance = gman::Appearance();
  appearance.areaLight = &kLamp;
  appearance.Os = GMANColor(os, os, os);
  return appearance;
}

using Blockers = std::function<void(gman::WorldBuilder&)>;

enum class Lamp { sphere, facingAway, none };

// The blockers, a lamp at kLampCentre, a second lamp off to the side so that
// the choice of either is uncertain, the receiver's own dome light and a
// second dome light that the receiver's light list leaves out.
struct Scene {
  GMANWorld world;
  GMANRayBVH bvh;
  std::vector<gman::Emitter> emitters;
  GMANRayPrimitive const* receiver = nullptr;
  std::vector<bool> scope;
  std::optional<std::size_t> lamp;

  bool skyListed() const {
    return std::ranges::any_of(emitters, [](gman::Emitter const& e) { return e.light == &kSky; }) &&
           std::ranges::any_of(emitters, [](gman::Emitter const& e) { return e.light == &kOtherSky; });
  }

  Scene(Lamp kind, Blockers const& blockers) {
    auto builder = gman::WorldBuilder();

    auto receiverAppearance = matteAppearance(0.5f);
    receiverAppearance.lights = {&kSky};
    auto owned = quad(level(-30.0f, 0.1f), receiverAppearance);
    receiver = owned.get();
    builder.add(std::move(owned));

    auto elsewhere = matteAppearance(0.5f);
    elsewhere.lights = {&kOtherSky};
    builder.add(quad(level(-50.0f, 0.1f, 80.0f), elsewhere));

    addSphere(builder, GMANPoint(40.0f, 5.0f, 0.0f), 1.0f, lampAppearance());

    GMANRayPrimitive const* lampShape = nullptr;
    if (kind == Lamp::sphere) {
      auto place = GMANMatrix4();
      place = place * gman::trans<gman::Real>(kLampCentre.getX(), kLampCentre.getY(), kLampCentre.getZ());
      auto sphere = gman::make<GMANRaySphere>(1.0f, -1.0f, 1.0f, 360.0f, GMANParameterList(), makeTransform(place));
      sphere->setAppearance(lampAppearance());
      lampShape = sphere.get();
      builder.add(std::move(sphere));
    }
    if (kind == Lamp::facingAway) {
      auto mesh =
          taggedmesh::buildTaggedMesh({taggedmesh::solidFace(level(kLampCentre.getY(), 1.0f))}, lampAppearance());
      lampShape = mesh.get();
      builder.add(std::move(mesh));
    }

    blockers(builder);
    world = std::move(builder).freeze();
    bvh.build(world);
    emitters = gman::emitters(world);
    scope = gman::emitterScope(emitters, {&kSky});
    for (auto j = std::size_t{0}; j < emitters.size(); ++j) {
      if (lampShape != nullptr && emitters[j].shape == lampShape) {
        lamp = j;
      }
    }
    check(skyListed() && emitters.size() >= (kind == Lamp::none ? 3u : 4u), "the lamps and domes are emitters");
  }
};

gman::SurfacePoint flatReceiver(Scene const& scene) {
  auto point = gman::SurfacePoint();
  point.P = kReceiverPoint;
  point.N = GMANNormal(0.0f, 1.0f, 0.0f);
  point.Ng = GMANNormal(0.0f, 1.0f, 0.0f);
  point.surfaceMagnitude = scene.receiver->getMagnitude();
  point.primitive = scene.receiver;
  return point;
}

// The draw density of a glossy receiver seen along its normal.
gman::Real bsdfPdf(GMANVector const& wi) {
  const auto up = GMANVector(0.0f, 1.0f, 0.0f);
  auto builder = gman::BSDFBuilder(up);
  builder.addGGX(gman::kWhite, kAlpha);
  return builder.build().toward(up).pdf(wi);
}

gman::ShadowWalkResult shadowToward(Scene const& scene, gman::SurfacePoint const& point, GMANVector const& wi,
                                    std::optional<GMANPoint> const& target) {
  const auto start = gman::shadowStart(point, wi);
  const auto origin = gman::offsetOrigin(start.origin, point.Ng, wi, point.surfaceMagnitude);
  if (!target) {
    return gman::shadowWalk(scene.bvh, origin, wi, RI_INFINITY, true, GMANPoint(), kCamera, start.terminatorOrigin,
                            kThrough);
  }
  auto toTarget = GMANVector(origin, *target);
  const auto distance = gman::magnitude(toTarget);
  toTarget = gman::normalized(toTarget).value_or(toTarget);
  return gman::shadowWalk(scene.bvh, origin, toTarget, distance, false, *target, kCamera, start.terminatorOrigin,
                          kThrough);
}

struct Walked {
  std::optional<gman::ShadowWalkResult> atLamp;
  std::optional<gman::ShadowWalkResult> escape;
};

Walked walk(Scene const& scene, gman::SurfacePoint const& point, GMANVector const& wi, gman::TracedHit const* first) {
  const auto start = gman::straightWalkStart(point, wi);
  auto walked = Walked();
  walked.escape = gman::straightWalk(scene.bvh, scene.emitters, kCamera, start.origin, wi, start.terminatorOrigin,
                                     first, [&](std::size_t j, GMANHit const&, gman::ShadowWalkResult const& crossed) {
                                       if (scene.lamp && j == *scene.lamp) {
                                         walked.atLamp = crossed;
                                       }
                                     });
  return walked;
}

gman::Real gap(GMANColor const& a, GMANColor const& b) {
  return std::max({std::fabs(a.getRed() - b.getRed()), std::fabs(a.getGreen() - b.getGreen()),
                   std::fabs(a.getBlue() - b.getBlue())});
}

// v and p of walked, black where it is empty, are those of the shadow walk.
bool agrees(std::optional<gman::ShadowWalkResult> const& walked, gman::ShadowWalkResult const& shadow) {
  if (!walked) {
    return gman::isBlack(shadow.v);
  }
  return !gman::isBlack(shadow.v) && gap(walked->v, shadow.v) <= kTolerance && gap(walked->p, shadow.p) <= kTolerance;
}

bool sameWalk(std::optional<gman::ShadowWalkResult> const& a, std::optional<gman::ShadowWalkResult> const& b) {
  if (!a || !b) {
    return !a && !b;
  }
  return gap(a->v, b->v) == 0.0f && gap(a->p, b->p) == 0.0f;
}

// The walk given its first hit, traced and shaded by the caller, is the walk
// that traces it, bit for bit.
bool tracedHitAgrees(Scene const& scene, gman::SurfacePoint const& point, GMANVector const& wi) {
  const auto start = gman::straightWalkStart(point, wi);
  const auto ray = GMANRay(start.origin, wi);
  auto hit = GMANHit();
  auto const* primitive = static_cast<GMANRayPrimitive const*>(nullptr);
  if (!scene.bvh.nearestHit(ray, hit, primitive)) {
    return true;
  }
  const auto at = gman::hitSurfacePoint(ray, hit);
  const auto coverage = gman::clampCoverage(gman::opacity(primitive->getAppearance(), at, kCamera));
  const auto bsdf = gman::bsdf(primitive->getAppearance(), at, kCamera);
  const auto first = gman::TracedHit{hit, *primitive, coverage, bsdf};
  const auto traced = walk(scene, point, wi, &first);
  const auto untraced = walk(scene, point, wi, nullptr);
  return sameWalk(traced.atLamp, untraced.atLamp) && sameWalk(traced.escape, untraced.escape);
}

GMANColor term(Scene const& scene, gman::SurfacePoint const& point, GMANVector const& wi) {
  const auto start = gman::straightWalkStart(point, wi);
  auto lightWeight = std::vector<gman::Real>(scene.emitters.size());
  const auto departure = gman::Departure{point.P, scene.receiver, &scene.scope, bsdfPdf(wi)};
  return gman::straightWalkLight(scene.bvh, scene.emitters, kCamera, departure, start.origin, wi,
                                 start.terminatorOrigin, nullptr, lightWeight);
}

// Cl (v - p) times what the weight of next-event estimation leaves of 1, for
// the light j drawn at density samplePdf.
GMANColor complement(Scene const& scene, gman::SurfacePoint const& point, std::size_t j, gman::Real samplePdf,
                     GMANVector const& wi, gman::ShadowWalkResult const& shadow) {
  auto lightWeight = std::vector<gman::Real>(scene.emitters.size());
  const auto choice =
      gman::lightChoiceProbability(scene.emitters, scene.scope, point.P, scene.receiver, j, lightWeight);
  if (gman::isBlack(shadow.v)) {
    return gman::kBlack;
  }
  const auto lightSide = gman::nextEventWeight(false, true, choice * samplePdf, bsdfPdf(wi));
  return scene.emitters[j].light->getCl() * (shadow.v - shadow.p) * (gman::Real{1} - lightSide);
}

enum class Reach { whole, blocked };

struct Tally {
  std::uint32_t drawn = 0;
  std::uint32_t reached = 0;
  bool walks = true;
  bool traced = true;
  bool terms = true;
};

void report(std::string const& name, Reach reach, Tally const& tally) {
  check(tally.drawn >= kDraws / 2, name + ": the lamp is drawn");
  if (reach == Reach::whole) {
    check(tally.reached == tally.drawn, name + ": every draw reaches the lamp");
  } else {
    check(tally.reached == 0, name + ": no draw reaches the lamp");
  }
  check(tally.walks, name + ": the walk's v and p are the shadow walk's");
  check(tally.traced, name + ": a first hit the caller traced changes nothing");
  check(tally.terms, name + ": the walk's light completes the light sample's weight");
}

// Draws toward the lamp of scene as next-event estimation does from point, and
// holds the walk along each draw to the shadow walk. checksTerm is off where a
// second lamp lies on the ray, whose light the term also carries.
void compareToLamp(std::string const& name, Scene const& scene, gman::SurfacePoint const& point, Reach reach,
                   bool checksTerm = true) {
  auto tally = Tally();
  for (auto s = std::uint32_t{0}; s < kDraws && scene.lamp; ++s) {
    const auto uv = gman::sample2D(1u, 0, 0, s, kDraws, 0u);
    const auto es = gman::sample(scene.emitters[*scene.lamp], point.P, uv.u1, uv.u2);
    if (!(es.pdf > 0.0f) || gman::isBlack(es.Cl)) {
      continue;
    }
    ++tally.drawn;
    const auto shadow = shadowToward(scene, point, es.wi, es.shadowTarget);
    const auto walked = walk(scene, point, es.wi, nullptr);
    tally.reached += walked.atLamp ? 1u : 0u;
    tally.walks = tally.walks && agrees(walked.atLamp, shadow);
    tally.traced = tally.traced && tracedHitAgrees(scene, point, es.wi);
    if (checksTerm) {
      const auto expected = complement(scene, point, *scene.lamp, es.pdf, es.wi, shadow);
      tally.terms = tally.terms && gap(term(scene, point, es.wi), expected) <= kTolerance * kLampRadiance;
    }
  }
  report(name, reach, tally);
}

std::optional<std::size_t> skyIndex(Scene const& scene) {
  for (auto j = std::size_t{0}; j < scene.emitters.size(); ++j) {
    if (scene.emitters[j].light == &kSky) {
      return j;
    }
  }
  return std::nullopt;
}

// Directions in a narrow cone about +y, escaping past the blockers of a scene
// with no lamp on them: the walk's escape is the dome light's shadow walk, and
// its light is the receiver's dome alone.
void compareEscape(std::string const& name, Scene const& scene, gman::SurfacePoint const& point) {
  const auto sky = skyIndex(scene);
  check(sky.has_value(), name + ": the receiver's dome is an emitter");
  if (!sky) {
    return;
  }
  auto walks = true;
  auto terms = true;
  for (auto s = std::uint32_t{0}; s < kDraws; ++s) {
    const auto uv = gman::sample2D(2u, 0, 0, s, kDraws, 0u);
    auto wi = GMANVector((uv.u1 - 0.5f) * 0.1f, 1.0f, (uv.u2 - 0.5f) * 0.1f);
    wi = gman::normalized(wi).value_or(wi);
    const auto shadow = shadowToward(scene, point, wi, std::nullopt);
    walks = walks && agrees(walk(scene, point, wi, nullptr).escape, shadow);
    const auto expected = complement(scene, point, *sky, gman::uniformSpherePdf(), wi, shadow);
    terms = terms && gap(term(scene, point, wi), expected) <= kTolerance * kSkyRadiance;
  }
  check(walks, name + ", dome: the walk's escape is the shadow walk's v and p");
  check(terms, name + ", dome: the walk's light is the receiver's dome at the complementary weight");
}

void addPanes(gman::WorldBuilder& builder, int count, gman::Real os = 1.0f) {
  for (auto i = 0; i < count; ++i) {
    builder.add(quad(level(1.0f + 0.45f * static_cast<gman::Real>(i)), dielectricAppearance(kIndex, 1.0f, os)));
  }
}

struct Case {
  std::string name;
  Blockers blockers;
  Reach reach;
};

void testBlockers() {
  const auto cases = std::vector<Case>{
      {"no blocker", [](gman::WorldBuilder&) {}, Reach::whole},
      {"one pane", [](gman::WorldBuilder& b) { addPanes(b, 1); }, Reach::whole},
      {"two panes", [](gman::WorldBuilder& b) { addPanes(b, 2); }, Reach::whole},
      {"a pane of Os 0.5", [](gman::WorldBuilder& b) { addPanes(b, 1, 0.5f); }, Reach::whole},
      {"a curved glass sphere",
       [](gman::WorldBuilder& b) { addSphere(b, GMANPoint(0.0f, 5.0f, 0.0f), 1.5f, dielectricAppearance(kIndex)); },
       Reach::whole},
      {"an opaque plate", [](gman::WorldBuilder& b) { b.add(quad(level(3.0f), matteAppearance(0.5f))); },
       Reach::blocked},
      {"a translucent sheet",
       [](gman::WorldBuilder& b) {
         b.add(quad(level(3.0f), lobeAppearance([](gman::BSDFBuilder& builder) {
                      builder.addDiffuseTransmission(GMANColor(0.5f, 0.5f, 0.5f));
                    })));
       },
       Reach::blocked},
      {"as many panes as the walks cross", [](gman::WorldBuilder& b) { addPanes(b, gman::kMaxCompositeLayers); },
       Reach::whole},
      {"one pane more than the walks cross", [](gman::WorldBuilder& b) { addPanes(b, gman::kMaxCompositeLayers + 1); },
       Reach::blocked},
  };
  for (auto const& c : cases) {
    const auto lit = Scene(Lamp::sphere, c.blockers);
    compareToLamp(c.name, lit, flatReceiver(lit), c.reach);
    const auto open = Scene(Lamp::none, c.blockers);
    compareEscape(c.name, open, flatReceiver(open));
  }
}

void testLampBehindHalfTransparentLamp() {
  const auto scene = Scene(Lamp::sphere, [](gman::WorldBuilder& b) {
    addPanes(b, 1);
    addSphere(b, GMANPoint(0.0f, 6.0f, 0.0f), 1.5f, lampAppearance(0.5f));
  });
  compareToLamp("a lamp behind a half-transparent lamp", scene, flatReceiver(scene), Reach::whole, false);
}

void testLampFacingAway() {
  const auto scene = Scene(Lamp::facingAway, [](gman::WorldBuilder& b) { addPanes(b, 1); });
  const auto point = flatReceiver(scene);
  auto wi = GMANVector(kReceiverPoint, GMANPoint(0.3f, kLampCentre.getY(), 0.2f));
  wi = gman::normalized(wi).value_or(wi);
  auto hit = GMANHit();
  auto const* primitive = static_cast<GMANRayPrimitive const*>(nullptr);
  const auto past = GMANRay(GMANPoint(0.3f * 0.5f, 5.0f, 0.2f * 0.5f), wi);
  check(scene.bvh.nearestHit(past, hit, primitive) && primitive->getAppearance().areaLight == &kLamp,
        "a lamp facing away: the direction meets it");
  check(!walk(scene, point, wi, nullptr).atLamp.has_value(), "a lamp facing away: the walk visits no lamp");
  check(gman::isBlack(term(scene, point, wi)), "a lamp facing away: the walk adds nothing");
}

// From a departure on the lamp's own surface the lamp's choice probability is
// 0, so the walk takes all of v - p and the light sample none.
void testOwnLampDeparture() {
  const auto scene = Scene(Lamp::sphere, [](gman::WorldBuilder& b) { addPanes(b, 1); });
  check(scene.lamp.has_value(), "own lamp: the lamp is an emitter");
  if (!scene.lamp) {
    return;
  }
  auto const* const lampShape = scene.emitters[*scene.lamp].shape;
  auto lightWeight = std::vector<gman::Real>(scene.emitters.size());
  const auto choice =
      gman::lightChoiceProbability(scene.emitters, scene.scope, kReceiverPoint, lampShape, *scene.lamp, lightWeight);
  check(choice == 0.0f, "own lamp: the choice probability is 0");

  const auto wi = GMANVector(0.0f, 1.0f, 0.0f);
  const auto point = flatReceiver(scene);
  const auto departure = gman::Departure{kReceiverPoint, lampShape, &scene.scope, bsdfPdf(wi)};
  const auto start = gman::straightWalkStart(point, wi);
  const auto added = gman::straightWalkLight(scene.bvh, scene.emitters, kCamera, departure, start.origin, wi,
                                             start.terminatorOrigin, nullptr, lightWeight);
  const auto shadow = shadowToward(scene, point, wi, GMANPoint(0.0f, 8.9f, 0.0f));
  check(!gman::isBlack(shadow.v - shadow.p), "own lamp: the pane passes light");
  check(gap(added, kLamp.getCl() * (shadow.v - shadow.p)) <= kTolerance * kLampRadiance,
        "own lamp: the walk's weight is 1");
}

// A receiving face in the plane y = 0, its vertex normals leaning toward +x,
// and, with wall, a second face of its mesh across x = 0.5 whose vertex
// normals face +x. A direction toward +x and below the receiving face leaves
// from behind the wall's normals.
struct Leaning {
  GMANRayPolygonMesh const* mesh = nullptr;

  void add(gman::WorldBuilder& builder, bool wall) {
    const auto lean = GMANVector(0.8f, 0.6f, 0.0f);
    auto specs = std::vector<taggedmesh::FaceSpec>{{level(0.0f, 1.0f), {}, {lean, lean, lean, lean}}};
    if (wall) {
      const auto out = GMANVector(1.0f, 0.0f, 0.0f);
      specs.push_back({{GMANPoint(0.5f, -1.0f, -1.0f), GMANPoint(0.5f, -1.0f, 1.0f), GMANPoint(0.5f, 1.0f, 1.0f),
                        GMANPoint(0.5f, 1.0f, -1.0f)},
                       {},
                       {out, out, out, out}});
    }
    auto owned = taggedmesh::buildTaggedMesh(specs, matteAppearance(0.5f));
    mesh = owned.get();
    builder.add(std::move(owned));
  }
};

gman::SurfacePoint leaningPoint(Leaning const& leaning, GMANPoint const& shadowOrigin) {
  auto point = gman::SurfacePoint();
  point.P = kReceiverPoint;
  point.N = GMANNormal(0.8f, 0.6f, 0.0f);
  point.Ng = GMANNormal(0.0f, 1.0f, 0.0f);
  point.shadowOrigin = shadowOrigin;
  point.primitive = &leaning.mesh->getFace(0);
  point.surfaceMagnitude = leaning.mesh->getFace(0).getMagnitude();
  return point;
}

// The lift of the shadow origin, small beside the lamp's radius.
constexpr gman::Real kLift = (gman::Real)2.0e-3;

// A sphere lamp below and beyond the leaning face, seen through panes across
// x, and the leaning mesh.
struct MeshCase {
  std::string name;
  bool wall;
  bool lifted;
  int panes;
  Reach reach;
};

void testMesh(MeshCase const& c) {
  auto leaning = Leaning();
  const auto centre = GMANPoint(10.0f, -2.0f, 0.0f);
  const auto lampFirst = [&](gman::WorldBuilder& builder) {
    leaning.add(builder, c.wall);
    for (auto i = 0; i < c.panes; ++i) {
      const auto x = 2.0f + 0.3f * static_cast<gman::Real>(i);
      builder.add(quad(
          {GMANPoint(x, -5.0f, -5.0f), GMANPoint(x, -5.0f, 5.0f), GMANPoint(x, 5.0f, 5.0f), GMANPoint(x, 5.0f, -5.0f)},
          dielectricAppearance(kIndex)));
    }
    addSphere(builder, centre, 1.0f, lampAppearance());
  };
  auto scene = Scene(Lamp::none, lampFirst);
  for (auto j = std::size_t{0}; j < scene.emitters.size(); ++j) {
    if (auto const* shape = scene.emitters[j].shape; shape != nullptr && shape->getBBox().getMax().getX() < 20.0f) {
      scene.lamp = j;
    }
  }
  const auto point = leaningPoint(leaning, c.lifted ? GMANPoint(0.0f, kLift, 0.0f) : kReceiverPoint);
  const auto wi = gman::normalized(GMANVector(10.0f, -2.0f, 0.0f)).value_or(GMANVector());
  const auto start = gman::straightWalkStart(point, wi);
  check(start.terminatorOrigin == point.primitive, c.name + ": the ray starts inside the facets");
  check(start.leavesSurfacePoint == !c.lifted, c.name + ": the walk's ray is the path's unless lifted");
  compareToLamp(c.name, scene, point, c.reach, false);
}

void testMeshes() {
  testMesh({"a lifted receiver on a mesh", false, true, 1, Reach::whole});
  testMesh({"a lifted receiver before a wall of its mesh", true, true, 1, Reach::blocked});
  testMesh({"a terminator exit through the mesh", true, false, 1, Reach::whole});
  testMesh({"a terminator exit among the crossings", true, false, gman::kMaxCompositeLayers - 1, Reach::whole});
  testMesh({"a terminator exit past the crossings", true, false, gman::kMaxCompositeLayers, Reach::blocked});
}

} // namespace

int main() {
  testBlockers();
  testLampBehindHalfTransparentLamp();
  testLampFacingAway();
  testOwnLampDeparture();
  testMeshes();

  return checkSummary("the straight walk agrees with the shadow walk and completes its weight");
}
