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
 * gman::emitters enumerates a world's own delta and area lights alike;
 * gman::sample and gman::samplePoint answer both kinds through one
 * interface, a delta forwarding to GMANLight::sample unchanged and an area
 * emitter sampling its own shape and placing it by its object-to-camera
 * transform. An area emitter on a shape whose placement is singular, built by
 * hand since gman::emitters skips it, answers weight 0, pdf 0 and zeroed
 * fields from every query. A disk under a mirrored placement lights the side
 * its placed normal faces. A polygon mesh is one area emitter: enumerated
 * beside a world's other emitters, with the power its area gives, drawn by
 * face in proportion to area, answering a solid-angle density that integrates
 * to 1, agreeing between sample and lightSolidAnglePdf, emitting on one side
 * only and weighting the light choice finitely. gman::emitterIndex names the
 * emitter a hit primitive belongs to, a mesh's face as the mesh itself. Also
 * proves appearanceOf excludes an illuminated area light from
 * Appearance::lights.
 */

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <memory>
#include <numbers>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanattributes.h"
#include "gmanemitter.h"
#include "gmaninvertiblematrix.h"
#include "gmanlightsourcemgr.h"
#include "gmanlog.h"
#include "gmanmath.h"
#include "gmanmatrix4.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanray.h"
#include "gmanraydisk.h"
#include "gmanraypolygon.h"
#include "gmanraypolygonmesh.h"
#include "gmanraysphere.h"
#include "gmansampling.h"
#include "gmanshading.h"
#include "gmantransform.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "maketransform.h"
#include "ri.h"
#include "samplingstats.h"
#include "taggedmesh.h"

namespace {

using namespace taggedmesh;

constexpr std::uint32_t kSeed = 0x8d1c8e21u;
constexpr std::uint32_t kPanelDraws = 1u << 16;
const GMANColor kPanelRadiance(2.0f, 4.0f, 6.0f);

std::string readFile(std::string const& path) {
  auto in = std::ifstream(path, std::ios::binary);
  auto contents = std::ostringstream();
  contents << in.rdbuf();
  return contents.str();
}

// Builds a world: an eligible sphere emitter, an ineligible (wrong
// shape) polygon and a degenerate (zero-radius) sphere, each tagged as an
// area light, and two ordinary spheres sharing one hand-built point light
// -- the second exercises emitters' own deduplication by pointer, since a
// single primitive cannot tell a missing dedup from a correct one.
// Returns the world and every hand-built object it owns, all outliving it
// for the caller's own inspection.
struct EmitterWorld {
  GMANWorld world;
  GMANRaySphere* sphere;
  GMANLight sphereLight{GMAN_LIGHT_AREA, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(), GMANVector()};
  GMANRayPolygon* polygon;
  GMANLight polygonLight{GMAN_LIGHT_AREA, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(), GMANVector()};
  GMANRaySphere* degenerate;
  GMANLight degenerateLight{GMAN_LIGHT_AREA, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(), GMANVector()};
  GMANRaySphere* ordinary;
  GMANRaySphere* secondOrdinary;
  GMANLight pointLight{GMAN_LIGHT_POINT, GMANColor(5.0f, 5.0f, 5.0f), GMANPoint(0.0f, 0.0f, -5.0f), GMANVector()};
};

std::unique_ptr<EmitterWorld> buildEmitterWorld(gman::Owned<GMANPrimitive> extra = nullptr) {
  auto w = std::make_unique<EmitterWorld>();
  auto builder = gman::WorldBuilder();

  auto sphere = gman::make<GMANRaySphere>(2.0f, -2.0f, 2.0f, 360.0f, GMANParameterList());
  w->sphere = sphere.get();
  auto sphereAppearance = gman::Appearance();
  sphereAppearance.areaLight = &w->sphereLight;
  w->sphere->setAppearance(sphereAppearance);
  builder.add(std::move(sphere));

  const auto polyVerts = std::vector<GMANPoint>{GMANPoint(-1.0f, -1.0f, 10.0f), GMANPoint(1.0f, -1.0f, 10.0f),
                                                GMANPoint(1.0f, 1.0f, 10.0f), GMANPoint(-1.0f, 1.0f, 10.0f)};
  auto polygon = gman::make<GMANRayPolygon>(polyVerts, GMANParameterList());
  w->polygon = polygon.get();
  auto polygonAppearance = gman::Appearance();
  polygonAppearance.areaLight = &w->polygonLight;
  w->polygon->setAppearance(polygonAppearance);
  builder.add(std::move(polygon));

  auto degenerate = gman::make<GMANRaySphere>(0.0f, -1.0f, 1.0f, 360.0f, GMANParameterList());
  w->degenerate = degenerate.get();
  auto degenerateAppearance = gman::Appearance();
  degenerateAppearance.areaLight = &w->degenerateLight;
  w->degenerate->setAppearance(degenerateAppearance);
  builder.add(std::move(degenerate));

  auto ordinary = gman::make<GMANRaySphere>(1.0f, -1.0f, 1.0f, 360.0f, GMANParameterList());
  w->ordinary = ordinary.get();
  auto ordinaryAppearance = gman::Appearance();
  ordinaryAppearance.lights = {&w->pointLight};
  w->ordinary->setAppearance(ordinaryAppearance);
  builder.add(std::move(ordinary));

  auto secondOrdinary = gman::make<GMANRaySphere>(1.0f, -1.0f, 1.0f, 360.0f, GMANParameterList());
  w->secondOrdinary = secondOrdinary.get();
  w->secondOrdinary->setAppearance(ordinaryAppearance);
  builder.add(std::move(secondOrdinary));
  builder.add(std::move(extra));
  w->world = std::move(builder).freeze();

  return w;
}

// Enumeration, and the one warning naming both ineligible primitives.
void testEnumeration() {
  const auto logPath = std::string("emitter_enumeration.log");
  std::remove(logPath.c_str());
  setLogFile(logPath.c_str());
  setScreenOutput(false);

  const auto w = buildEmitterWorld();
  const auto list = gman::emitters(w->world);

  setLogFile("/dev/null");
  setScreenOutput(true);

  check(list.size() == 2, "enumeration: exactly two emitters, the ineligible polygon and degenerate sphere excluded "
                          "and the shared point light deduplicated");

  auto foundDelta = false;
  auto foundArea = false;
  for (auto const& e : list) {
    if (e.shape == nullptr && e.light == &w->pointLight) {
      foundDelta = true;
    }
    if (e.shape == w->sphere && e.light == &w->sphereLight) {
      foundArea = true;
    }
  }
  check(foundDelta, "enumeration: the point light is one delta emitter");
  check(foundArea, "enumeration: the sphere is one area emitter naming its own light");

  const auto needle = std::string("2 area-light primitive(s)");
  const auto log = readFile(logPath);
  auto occurrences = std::size_t{0};
  for (auto pos = log.find(needle); pos != std::string::npos; pos = log.find(needle, pos + 1)) {
    ++occurrences;
  }
  check(occurrences == 1, "enumeration: the warning names the count, 2 area-light primitive(s), exactly once");
}

// gman::emitters reports a world's distinct ambient lights in first-seen
// order, replacing what the caller's vector held and keeping them out of the
// emitters themselves.
void testAmbientLightsFirstSeen() {
  const auto first = GMANLight(GMAN_LIGHT_AMBIENT, GMANColor(0.6f, 0.2f, 0.1f), GMANPoint(), GMANVector());
  const auto second = GMANLight(GMAN_LIGHT_AMBIENT, GMANColor(0.1f, 0.4f, 0.7f), GMANPoint(), GMANVector());
  const auto stale = GMANLight(GMAN_LIGHT_AMBIENT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(), GMANVector());
  const auto point =
      GMANLight(GMAN_LIGHT_POINT, GMANColor(5.0f, 5.0f, 5.0f), GMANPoint(0.0f, 0.0f, -5.0f), GMANVector());

  auto sphere = gman::make<GMANRaySphere>(1.0f, -1.0f, 1.0f, 360.0f, GMANParameterList());
  auto sphereAppearance = gman::Appearance();
  sphereAppearance.lights = {&first, &point, &second, &first};
  sphere->setAppearance(sphereAppearance);

  auto otherSphere = gman::make<GMANRaySphere>(1.0f, -1.0f, 1.0f, 360.0f, GMANParameterList());
  auto otherAppearance = gman::Appearance();
  otherAppearance.lights = {&second, &first};
  otherSphere->setAppearance(otherAppearance);

  auto builder = gman::WorldBuilder();
  builder.add(std::move(sphere));
  builder.add(std::move(otherSphere));

  auto ambientLights = std::vector<GMANLight const*>{&stale};
  check(ambientLights.size() == 1, "ambient lights: the vector holds an entry before the call");
  const auto world = std::move(builder).freeze();
  auto const list = gman::emitters(world, &ambientLights);

  check(ambientLights == std::vector<GMANLight const*>{&first, &second},
        "ambient lights: the two distinct lights arrive in first-seen order, the stale entry replaced");
  check(list.size() == 1 && list[0].light == &point, "ambient lights: only the point light is an emitter");
}

std::size_t countOccurrences(std::string const& text, std::string const& needle) {
  auto occurrences = std::size_t{0};
  for (auto pos = text.find(needle); pos != std::string::npos; pos = text.find(needle, pos + 1)) {
    ++occurrences;
  }
  return occurrences;
}

// gman::emitters skips an area-light sphere or disk whose placement is
// singular, counting each in its one warning.
void testSingularEnumeration() {
  const auto logPath = std::string("emitter_singular_enumeration.log");
  std::remove(logPath.c_str());
  setLogFile(logPath.c_str());
  setScreenOutput(false);

  auto flat = GMANMatrix4();
  flat = flat * gman::scale<RtFloat>(1.0f, 1.0f, 0.0f);
  const auto singular = makeTransform(flat);

  const auto regularLight = GMANLight(GMAN_LIGHT_AREA, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(), GMANVector());
  const auto flatSphereLight = GMANLight(GMAN_LIGHT_AREA, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(), GMANVector());
  const auto flatDiskLight = GMANLight(GMAN_LIGHT_AREA, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(), GMANVector());
  auto regularAppearance = gman::Appearance();
  regularAppearance.areaLight = &regularLight;
  auto flatSphereAppearance = gman::Appearance();
  flatSphereAppearance.areaLight = &flatSphereLight;
  auto flatDiskAppearance = gman::Appearance();
  flatDiskAppearance.areaLight = &flatDiskLight;

  auto builder = gman::WorldBuilder();
  auto regularOwner = gman::make<GMANRaySphere>(2.0f, -2.0f, 2.0f, 360.0f, GMANParameterList());
  auto* const regular = regularOwner.get();
  regular->setAppearance(regularAppearance);
  builder.add(std::move(regularOwner));
  auto flatSphere = gman::make<GMANRaySphere>(2.0f, -2.0f, 2.0f, 360.0f, GMANParameterList(), singular);
  flatSphere->setAppearance(flatSphereAppearance);
  builder.add(std::move(flatSphere));
  auto flatDisk = gman::make<GMANRayDisk>(0.0f, 1.0f, 360.0f, GMANParameterList(), singular);
  flatDisk->setAppearance(flatDiskAppearance);
  builder.add(std::move(flatDisk));

  const auto world = std::move(builder).freeze();
  const auto list = gman::emitters(world);

  setLogFile("/dev/null");
  setScreenOutput(true);

  check(list.size() == 1 && list[0].shape == regular && list[0].light == &regularLight,
        "singular enumeration: exactly one emitter, the sphere under the identity placement");
  check(countOccurrences(readFile(logPath), "2 area-light primitive(s)") == 1,
        "singular enumeration: the warning names the singular sphere and disk, 2 area-light primitive(s), once");
}

bool isZero(GMANVector const& v) { return v.getX() == 0.0f && v.getY() == 0.0f && v.getZ() == 0.0f; }

bool isZero(GMANPoint const& p) { return p.getX() == 0.0f && p.getY() == 0.0f && p.getZ() == 0.0f; }

bool isBlack(GMANColor const& c) { return c.getRed() == 0.0f && c.getGreen() == 0.0f && c.getBlue() == 0.0f; }

// An area emitter whose shape's placement is singular answers weight 0, pdf
// 0 and zeroed fields, whatever the receiving point.
void checkSingularEmitter(gman::Emitter const& emitter, std::string const& label, std::uint32_t dim) {
  const auto closeBy = GMANPoint(0.0f, 0.0f, -3.0f);
  const auto distant = GMANPoint(40.0f, -25.0f, -900.0f);

  check(gman::lightChoiceWeight(emitter, closeBy) == 0.0f, label + ": lightChoiceWeight near the shape is exactly 0");
  check(gman::lightChoiceWeight(emitter, distant) == 0.0f,
        label + ": lightChoiceWeight distant from the shape is exactly 0");

  constexpr std::uint32_t kDraws = 1u << 4;
  auto sampleZeroed = true;
  auto pointZeroed = true;
  for (GMANPoint const& receiver : {closeBy, distant}) {
    for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
      const auto uv = gman::sample2D(kSeed, dim, 0, i, kDraws, 0u);
      const auto s = gman::sample(emitter, receiver, uv.u1, uv.u2);
      if (!isZero(s.wi) || s.distance != 0.0f || !isZero(s.shadowTarget) || !isBlack(s.Cl) || s.pdf != 0.0f ||
          s.isDelta) {
        sampleZeroed = false;
      }
      const auto ep = gman::samplePoint(emitter, uv.u1, uv.u2);
      if (!isZero(ep.point) || !isZero(ep.normal) || !isBlack(ep.Le) || ep.pdf != 0.0f || ep.isDelta) {
        pointZeroed = false;
      }
    }
  }
  check(sampleZeroed, label + ": sample returns a zero wi, distance and shadowTarget, black Cl, pdf 0, not delta");
  check(pointZeroed, label + ": samplePoint returns a zero point and normal, black Le, pdf 0, not delta");

  const auto hitPoint = GMANPoint(0.0f, 0.0f, -2.0f);
  const auto facing = GMANNormal(0.0f, 0.0f, -1.0f);
  check(gman::lightSolidAnglePdf(emitter, closeBy, hitPoint, facing) == 0.0f,
        label + ": lightSolidAnglePdf toward a front-facing hit is exactly 0");
}

void testSingularEmitters() {
  auto flat = GMANMatrix4();
  flat = flat * gman::scale<RtFloat>(1.0f, 1.0f, 0.0f);
  const auto singular = makeTransform(flat);

  const auto sphereLight = GMANLight(GMAN_LIGHT_AREA, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(), GMANVector());
  auto sphere = GMANRaySphere(2.0f, -2.0f, 2.0f, 360.0f, GMANParameterList(), singular);
  check(!sphere.getObjectToCamera().has_value(), "singular emitters: the sphere's placement is empty");
  checkSingularEmitter({&sphereLight, &sphere, 1.0f}, "singular sphere", 13u);

  const auto diskLight = GMANLight(GMAN_LIGHT_AREA, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(), GMANVector());
  auto disk = GMANRayDisk(0.0f, 1.0f, 360.0f, GMANParameterList(), singular);
  check(!disk.getObjectToCamera().has_value(), "singular emitters: the disk's placement is empty");
  checkSingularEmitter({&diskLight, &disk, 1.0f}, "singular disk", 14u);
}

// power().
void testPower() {
  // GMANWorld owns and deletes what it is given, so the
  // sphere here is heap-allocated.
  auto fullSphere = gman::make<GMANRaySphere>(2.0f, -2.0f, 2.0f, 360.0f, GMANParameterList());
  const auto light = GMANLight(GMAN_LIGHT_AREA, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(), GMANVector());
  auto appearance = gman::Appearance();
  appearance.areaLight = &light;
  fullSphere->setAppearance(appearance);

  auto builder = gman::WorldBuilder();
  builder.add(std::move(fullSphere));
  const auto world = std::move(builder).freeze();
  const auto list = gman::emitters(world);
  check(list.size() == 1, "power: one area emitter enumerated");

  const auto area = 4.0 * std::numbers::pi * 2.0 * 2.0;
  const auto expectedPower = 4.0 * area * std::numbers::pi;
  const auto actualPower = (double)list[0].power;
  const auto relPower = std::fabs(actualPower - expectedPower) / expectedPower;
  std::printf("power: closed form %.6f, mean(Le)*area()*pi %.6f (%.2e relative)\n", actualPower, expectedPower,
              relPower);
  check(relPower < 1e-4, "power: the area emitter's power is within 1e-4 relative of mean(Le)*area()*pi");

  // An independent quadrature integral of Le * cosTheta over the emitting
  // hemisphere at a fixed point, times area(), cross-checks the same
  // formula without going through it.
  constexpr std::uint32_t kDraws = 1u << 16;
  auto sum = 0.0;
  for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
    const auto uv = gman::sample2D(kSeed, 0, 0, i, kDraws, 0u);
    const auto dir = gman::uniformHemisphere(uv.u1, uv.u2);
    const auto cosTheta = (double)dir.getZ();
    sum += 4.0 * cosTheta / (double)gman::uniformHemispherePdf();
  }
  const auto hemisphereIntegral = sum / (double)kDraws;
  const auto quadraturePower = hemisphereIntegral * area;
  const auto relQuad = std::fabs(quadraturePower - actualPower) / actualPower;
  std::printf("power: quadrature %.6f vs power() %.6f (%.2e relative)\n", quadraturePower, actualPower, relQuad);
  check(relQuad < 1e-3, "power: the quadrature integral agrees with power within 1e-3 relative");

  // A delta emitter's power is exactly 0, from gman::emitters itself.
  auto deltaSphere = gman::make<GMANRaySphere>(1.0f, -1.0f, 1.0f, 360.0f, GMANParameterList());
  const auto pointLight = GMANLight(GMAN_LIGHT_POINT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(), GMANVector());
  auto deltaAppearance = gman::Appearance();
  deltaAppearance.lights = {&pointLight};
  deltaSphere->setAppearance(deltaAppearance);

  auto deltaBuilder = gman::WorldBuilder();
  deltaBuilder.add(std::move(deltaSphere));
  const auto deltaWorld = std::move(deltaBuilder).freeze();
  const auto deltaList = gman::emitters(deltaWorld);
  check(deltaList.size() == 1, "power: one delta emitter enumerated");
  check(deltaList[0].power == 0.0f, "power: a delta emitter's power is exactly 0");
}

// sample, delta.
void testSampleDelta() {
  const auto pointLight =
      GMANLight(GMAN_LIGHT_POINT, GMANColor(5.0f, 5.0f, 5.0f), GMANPoint(0.0f, 0.0f, -5.0f), GMANVector());
  const auto emitter = gman::Emitter{&pointLight, nullptr, 0.0f};
  const auto p = GMANPoint(1.0f, 0.0f, 0.0f);

  auto directL = GMANVector();
  auto directCl = GMANColor();
  pointLight.sample(p, directL, directCl);
  directL = gman::normalized(directL).value_or(directL);

  constexpr std::uint32_t kDraws = 1u << 8;
  auto allMatch = true;
  for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
    const auto uv = gman::sample2D(kSeed, 1, 0, i, kDraws, 0u);
    const auto s = gman::sample(emitter, p, uv.u1, uv.u2);
    const auto wiMatches = std::fabs(s.wi.getX() - directL.getX()) < 1e-6 &&
                           std::fabs(s.wi.getY() - directL.getY()) < 1e-6 &&
                           std::fabs(s.wi.getZ() - directL.getZ()) < 1e-6;
    const auto clMatches = std::fabs(s.Cl.getRed() - directCl.getRed() * std::numbers::pi_v<RtFloat>) < 1e-4 &&
                           std::fabs(s.Cl.getGreen() - directCl.getGreen() * std::numbers::pi_v<RtFloat>) < 1e-4 &&
                           std::fabs(s.Cl.getBlue() - directCl.getBlue() * std::numbers::pi_v<RtFloat>) < 1e-4;
    if (!wiMatches || !clMatches || s.pdf != 1.0f || !s.isDelta) {
      allMatch = false;
    }
  }
  check(allMatch, "sample delta: every draw matches light->sample scaled by pi, pdf 1, isDelta true");
}

// sample, area.
void testSampleArea() {
  auto sphere = GMANRaySphere(2.0f, -2.0f, 2.0f, 360.0f, GMANParameterList());
  const auto light = GMANLight(GMAN_LIGHT_AREA, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(), GMANVector());
  auto appearance = gman::Appearance();
  appearance.areaLight = &light;
  sphere.setAppearance(appearance);
  const auto emitter = gman::Emitter{&light, &sphere, 0.0f};

  // p outside the sphere, along -z: the sphere's own centre is at the
  // origin, radius 2, so d = 10 and N (p -> centre) is +z.
  const auto p = GMANPoint(0.0f, 0.0f, -10.0f);
  const auto d = 10.0;
  const auto radius = 2.0;
  const auto receiverNormal = GMANVector(0.0f, 0.0f, 1.0f);

  constexpr std::uint32_t kDraws = 1u << 16;
  auto terms = std::vector<double>();
  terms.reserve(kDraws);
  auto wiWithinBoundingRegion = true;
  for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
    const auto uv = gman::sample2D(kSeed, 2, 0, i, kDraws, 0u);
    const auto s = gman::sample(emitter, p, uv.u1, uv.u2);
    if (!(s.distance >= d - radius - 1e-4 && s.distance <= d + radius + 1e-4)) {
      wiWithinBoundingRegion = false;
    }
    const auto term = (s.pdf > 0.0f)
                          ? std::fabs((double)s.wi.dot(receiverNormal)) *
                                (double)((s.Cl.getRed() + s.Cl.getGreen() + s.Cl.getBlue()) / 3.0f) / (double)s.pdf
                          : 0.0;
    terms.push_back(term);
  }
  check(wiWithinBoundingRegion, "sample area: every draw's distance lies within the sphere's bounding region");

  const auto stat = meanStderr(terms);
  const auto expected = 4.0 * std::numbers::pi * (radius / d) * (radius / d);
  std::printf("sample area: mean %.6f (%.3f sigma from %.6f)\n", stat.mean,
              stat.stderrOfMean > 0.0 ? (stat.mean - expected) / stat.stderrOfMean : 0.0, expected);
  checkNear(stat.mean, expected, stat.stderrOfMean, 1e-4,
            "sample area: the cosine-weighted mean matches Le*pi*(radius/d)^2 within 5 sigma");

  // p at the sphere's own centre: every sampled normal points radially
  // outward, directly away from p, so cosTheta is negative everywhere and
  // Cl is black on every draw.
  const auto centre = GMANPoint(0.0f, 0.0f, 0.0f);
  auto allBlack = true;
  for (auto i = std::uint32_t{0}; i < 1024; ++i) {
    const auto uv = gman::sample2D(kSeed, 3, 0, i, 1024u, 0u);
    const auto s = gman::sample(emitter, centre, uv.u1, uv.u2);
    if (s.Cl.getRed() != 0.0f || s.Cl.getGreen() != 0.0f || s.Cl.getBlue() != 0.0f) {
      allBlack = false;
    }
  }
  check(allBlack, "sample area: a p on the non-emitting side reports Cl black on every draw");
}

// A sphere of object-space radius 1, uniformly scaled: its own irradiance
// and power both track the placed radius scale*1, not the object-space
// radius alone.
void testScaledSphere(RtFloat scale, std::uint32_t dim) {
  constexpr RtFloat kLe = 10.0f;
  auto place = GMANMatrix4();
  place = place * gman::scale<RtFloat>(scale, scale, scale);
  const auto transform = makeTransform(place);
  auto sphere = gman::make<GMANRaySphere>(1.0f, -1.0f, 1.0f, 360.0f, GMANParameterList(), transform);
  const auto light = GMANLight(GMAN_LIGHT_AREA, GMANColor(kLe, kLe, kLe), GMANPoint(), GMANVector());
  auto appearance = gman::Appearance();
  appearance.areaLight = &light;
  sphere->setAppearance(appearance);

  auto builder = gman::WorldBuilder();
  builder.add(std::move(sphere));
  const auto world = std::move(builder).freeze();
  const auto list = gman::emitters(world);
  check(list.size() == 1, "scaled sphere: one area emitter enumerated");

  const auto p = GMANPoint(0.0f, 0.0f, -10.0f);
  const auto receiverNormal = GMANVector(0.0f, 0.0f, 1.0f);
  const auto d = 10.0;

  constexpr std::uint32_t kDraws = 1u << 16;
  auto terms = std::vector<double>();
  terms.reserve(kDraws);
  for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
    const auto uv = gman::sample2D(kSeed, dim, 0, i, kDraws, 0u);
    const auto s = gman::sample(list[0], p, uv.u1, uv.u2);
    const auto term = (s.pdf > 0.0f)
                          ? std::fabs((double)s.wi.dot(receiverNormal)) *
                                (double)((s.Cl.getRed() + s.Cl.getGreen() + s.Cl.getBlue()) / 3.0f) / (double)s.pdf
                          : 0.0;
    terms.push_back(term);
  }
  const auto stat = meanStderr(terms);
  const auto placedRadius = (double)scale * 1.0;
  const auto expected = std::numbers::pi * (double)kLe * placedRadius * placedRadius / (d * d);
  std::printf("scaled sphere (x%.2f): irradiance mean %.6f (%.3f sigma from %.6f)\n", (double)scale, stat.mean,
              stat.stderrOfMean > 0.0 ? (stat.mean - expected) / stat.stderrOfMean : 0.0, expected);
  checkNear(stat.mean, expected, stat.stderrOfMean, 1e-6,
            "scaled sphere: the cosine-weighted mean matches pi*Le*(scale*radius)^2/d^2 within 5 sigma");

  const auto expectedPower =
      (double)std::numbers::pi * (double)kLe * 4.0 * std::numbers::pi * placedRadius * placedRadius;
  const auto relPower = std::fabs((double)list[0].power - expectedPower) / expectedPower;
  std::printf("scaled sphere (x%.2f): power %.6f, expected %.6f (%.2e relative)\n", (double)scale,
              (double)list[0].power, expectedPower, relPower);
  check(relPower < 1e-4, "scaled sphere: power is within 1e-4 relative of pi*Le*4*pi*(scale*radius)^2");
}

// A unit disk, rotated 45 degrees about y then scaled (2, 1, 1), both
// post-multiplied so the scale acts across the tilted disk in camera
// space rather than within the disk's own original plane: its own area
// Jacobian's |n'| moves off 1, and its power and samplePoint's own pdf
// both track the placed ellipse's true area, not the unit disk's own
// object-space area alone.
void testScaledDisk() {
  constexpr RtFloat kLe = 10.0f;
  auto place = GMANMatrix4();
  place = place * gman::rot<RtFloat>(GMANRadians(45.0f), 0.0f, 1.0f, 0.0f);
  place = place * gman::scale<RtFloat>(2.0f, 1.0f, 1.0f);
  const auto transform = makeTransform(place);
  auto diskOwner = gman::make<GMANRayDisk>(0.0f, 1.0f, 360.0f, GMANParameterList(), transform);
  auto* const disk = diskOwner.get();
  const auto light = GMANLight(GMAN_LIGHT_AREA, GMANColor(kLe, kLe, kLe), GMANPoint(), GMANVector());
  auto appearance = gman::Appearance();
  appearance.areaLight = &light;
  disk->setAppearance(appearance);

  auto builder = gman::WorldBuilder();
  builder.add(std::move(diskOwner));
  const auto world = std::move(builder).freeze();
  const auto list = gman::emitters(world);
  check(list.size() == 1, "scaled disk: one area emitter enumerated");

  // A_cam: pi times the magnitude of the cross product of the disk's own
  // placed object-space x and y axes -- the area of the ellipse the unit
  // circle spanning those axes becomes under the same linear map.
  auto const& placement = disk->getObjectToCamera();
  check(placement.has_value(), "scaled disk: the placement inverts");
  if (!placement) {
    return;
  }
  auto const& objectToCamera = *placement;
  const auto origin = gman::transformPoint(objectToCamera, GMANPoint(0.0f, 0.0f, 0.0f));
  const auto xTip = gman::transformPoint(objectToCamera, GMANPoint(1.0f, 0.0f, 0.0f));
  const auto yTip = gman::transformPoint(objectToCamera, GMANPoint(0.0f, 1.0f, 0.0f));
  const auto placedX = GMANVector(origin, xTip);
  const auto placedY = GMANVector(origin, yTip);
  const auto crossed = placedX.cross(placedY);
  const auto aCam = std::numbers::pi * std::sqrt((double)crossed.dot(crossed));

  // |n'|: the disk's own (0, 0, 1) normal transformed by transformNormal by
  // the placement, before normalizing.
  const auto nPrime = gman::transformNormal(objectToCamera, GMANVector(0.0f, 0.0f, 1.0f));
  const auto nPrimeMagnitude = (double)gman::magnitude(nPrime);
  std::printf("scaled disk: |n'| %.6f\n", nPrimeMagnitude);
  checkNear(nPrimeMagnitude, 0.791, 0.0, 0.01, "scaled disk: |n'| is close to 0.791, off 1 by the tilt and scale");

  const auto expectedPower = (double)std::numbers::pi * (double)kLe * aCam;
  const auto relPower = std::fabs((double)list[0].power - expectedPower) / expectedPower;
  std::printf("scaled disk: power %.6f, expected %.6f (%.2e relative)\n", (double)list[0].power, expectedPower,
              relPower);
  check(relPower < 1e-4, "scaled disk: power is within 1e-4 relative of pi*Le*A_cam");

  constexpr std::uint32_t kDraws = 1u << 16;
  auto inversePdf = std::vector<double>();
  inversePdf.reserve(kDraws);
  for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
    const auto uv = gman::sample2D(kSeed, 6, 0, i, kDraws, 0u);
    const auto ep = gman::samplePoint(list[0], uv.u1, uv.u2);
    inversePdf.push_back((ep.pdf > 0.0f) ? 1.0 / (double)ep.pdf : 0.0);
  }
  const auto stat = meanStderr(inversePdf);
  const auto relArea = std::fabs(stat.mean - aCam) / aCam;
  std::printf("scaled disk: mean(1/pdf) %.6f, A_cam %.6f (%.2e relative)\n", stat.mean, aCam, relArea);
  check(relArea < 1e-4, "scaled disk: mean(1/samplePoint pdf) is within 1e-4 relative of A_cam");
}

// gman::lightSolidAnglePdf: a sphere of radius 2 at the camera-space
// origin, rigidly placed -- the reference value and its own sidedness.
void testLightSolidAnglePdfReference() {
  auto sphere = GMANRaySphere(2.0f, -2.0f, 2.0f, 360.0f, GMANParameterList());
  const auto light = GMANLight(GMAN_LIGHT_AREA, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(), GMANVector());
  auto appearance = gman::Appearance();
  appearance.areaLight = &light;
  sphere.setAppearance(appearance);
  const auto emitter = gman::Emitter{&light, &sphere, 0.0f};

  // The near pole: hitNormal (0, 0, -1) faces p exactly. A sphere draws
  // uniformly in the cone it subtends from p, sin theta_max = 2 / 10, so the
  // density is 1 / (2 pi (1 - sqrt(0.96))) at every point it shows p.
  const auto p = GMANPoint(0.0f, 0.0f, -10.0f);
  const auto hitPoint = GMANPoint(0.0f, 0.0f, -2.0f);
  const auto hitNormal = GMANNormal(0.0f, 0.0f, -1.0f);

  const auto pdf = gman::lightSolidAnglePdf(emitter, p, hitPoint, hitNormal);
  const auto expected = 1.0 / (2.0 * std::numbers::pi * (1.0 - std::sqrt(0.96)));
  const auto relError = std::fabs((double)pdf - expected) / expected;
  std::printf("lightSolidAnglePdf reference: %.10f, expected %.10f (%.2e relative)\n", (double)pdf, expected, relError);
  check(relError < 1e-5,
        "lightSolidAnglePdf: the near-pole reference value matches 1 / (2 pi (1 - sqrt(0.96))) within 1e-5 relative");

  const auto awayNormal = GMANNormal(0.0f, 0.0f, 1.0f);
  const auto awayPdf = gman::lightSolidAnglePdf(emitter, p, hitPoint, awayNormal);
  check(awayPdf == 0.0f, "lightSolidAnglePdf: a hitNormal facing away from p reports exactly 0");
}

// gman::lightSolidAnglePdf against sample()'s own EmitterSample::pdf, at
// the first hit of the ray from p along the draw's wi on the emitter's own
// shape, with that hit's normal, filtered to the front-facing, non-delta
// draws either technique ever counts: of kDraws draws, requires at least
// kMinFrontFacing so the check cannot pass on an empty set.
void checkLightSolidAnglePdfConsistency(gman::Emitter const& emitter, GMANPoint const& p, std::uint32_t dim,
                                        std::string const& label) {
  constexpr std::uint32_t kDraws = 1u << 12;
  constexpr std::uint32_t kMinFrontFacing = 1u << 10;
  auto frontFacing = std::uint32_t{0};
  auto allMatch = true;
  for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
    const auto uv = gman::sample2D(kSeed, dim, 0, i, kDraws, 0u);
    const auto s = gman::sample(emitter, p, uv.u1, uv.u2);
    const auto black = s.Cl.getRed() == 0.0f && s.Cl.getGreen() == 0.0f && s.Cl.getBlue() == 0.0f;
    if (s.isDelta || black) {
      continue;
    }
    ++frontFacing;

    auto hit = GMANHit();
    if (!emitter.shape->intersect(GMANRay(p, s.wi), hit)) {
      allMatch = false;
      continue;
    }
    const auto pdf = gman::lightSolidAnglePdf(emitter, p, hit.point,
                                              GMANNormal(hit.normal.getX(), hit.normal.getY(), hit.normal.getZ()));
    const auto relError = std::fabs((double)pdf - (double)s.pdf) / (double)s.pdf;
    if (!(relError < 1e-5)) {
      allMatch = false;
    }
  }
  std::printf("%s: %u of %u draws front-facing\n", label.c_str(), frontFacing, kDraws);
  check(frontFacing >= kMinFrontFacing, label + ": at least 2^10 of 2^12 draws land front-facing");
  check(allMatch,
        label + ": lightSolidAnglePdf matches sample()'s own pdf within 1e-5 relative on every front-facing draw");
}

void testLightSolidAnglePdfConsistency() {
  const auto p = GMANPoint(0.0f, 0.0f, -10.0f);

  auto rigidSphere = GMANRaySphere(2.0f, -2.0f, 2.0f, 360.0f, GMANParameterList());
  const auto rigidLight = GMANLight(GMAN_LIGHT_AREA, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(), GMANVector());
  auto rigidAppearance = gman::Appearance();
  rigidAppearance.areaLight = &rigidLight;
  rigidSphere.setAppearance(rigidAppearance);
  checkLightSolidAnglePdfConsistency({&rigidLight, &rigidSphere, 0.0f}, p, 10u, "lightSolidAnglePdf consistency");

  // The same sphere, scaled non-uniformly: J varies pointwise over it.
  auto spherePlace = GMANMatrix4();
  spherePlace = spherePlace * gman::scale<RtFloat>(2.0f, 1.0f, 1.0f);
  const auto sphereTransform = makeTransform(spherePlace);
  auto scaledSphere = GMANRaySphere(2.0f, -2.0f, 2.0f, 360.0f, GMANParameterList(), sphereTransform);
  const auto scaledSphereLight = GMANLight(GMAN_LIGHT_AREA, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(), GMANVector());
  auto scaledSphereAppearance = gman::Appearance();
  scaledSphereAppearance.areaLight = &scaledSphereLight;
  scaledSphere.setAppearance(scaledSphereAppearance);
  checkLightSolidAnglePdfConsistency({&scaledSphereLight, &scaledSphere, 0.0f}, p, 11u,
                                     "lightSolidAnglePdf consistency, scaled sphere");

  // A unit disk, turned half a turn to face p, then rotated and scaled as
  // testScaledDisk's own placement is: |n'| differs from 1.
  auto diskPlace = GMANMatrix4();
  diskPlace = diskPlace * gman::rot<RtFloat>(GMANRadians(180.0f), 1.0f, 0.0f, 0.0f);
  diskPlace = diskPlace * gman::rot<RtFloat>(GMANRadians(45.0f), 0.0f, 1.0f, 0.0f);
  diskPlace = diskPlace * gman::scale<RtFloat>(2.0f, 1.0f, 1.0f);
  const auto diskTransform = makeTransform(diskPlace);
  auto disk = GMANRayDisk(0.0f, 1.0f, 360.0f, GMANParameterList(), diskTransform);
  const auto diskLight = GMANLight(GMAN_LIGHT_AREA, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(), GMANVector());
  auto diskAppearance = gman::Appearance();
  diskAppearance.areaLight = &diskLight;
  disk.setAppearance(diskAppearance);
  checkLightSolidAnglePdfConsistency({&diskLight, &disk, 0.0f}, p, 12u, "lightSolidAnglePdf consistency, scaled disk");
}

// Whether every draw from p onto a disk emitter is accepted and lit, or none
// is, and lightSolidAnglePdf for a hit at the disk's centre whose normal points
// at p agrees.
void checkDiskSide(gman::Emitter const& emitter, GMANPoint const& p, GMANVector const& towardP, bool lit,
                   std::string const& label, std::uint32_t dim) {
  constexpr std::uint32_t kDraws = 1u << 6;
  auto accepted = std::uint32_t{0};
  for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
    const auto uv = gman::sample2D(kSeed, dim, 0, i, kDraws, 0u);
    const auto s = gman::sample(emitter, p, uv.u1, uv.u2);
    if (s.pdf > 0.0f && !isBlack(s.Cl)) {
      ++accepted;
    }
  }
  const auto pdf = gman::lightSolidAnglePdf(emitter, p, GMANPoint(0.0f, 0.0f, 0.0f),
                                            GMANNormal(towardP.getX(), towardP.getY(), towardP.getZ()));
  if (lit) {
    check(accepted > 0 && pdf > 0.0f, label + ": the side the placed normal faces is lit");
  } else {
    check(accepted == 0 && pdf == 0.0f, label + ": the side away from the placed normal is dark");
  }
}

// A mirrored placement carries the disk's normal with it, and the lamp lights
// the side that placed normal faces, near enough to draw by solid angle and
// far enough to draw by area.
void testMirroredDisk(GMANMatrix4 const& mirror, std::string const& name, std::uint32_t dim) {
  const auto light = GMANLight(GMAN_LIGHT_AREA, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(), GMANVector());
  auto disk = GMANRayDisk(0.0f, 1.0f, 360.0f, GMANParameterList(), makeTransform(mirror));
  auto appearance = gman::Appearance();
  appearance.areaLight = &light;
  disk.setAppearance(appearance);
  const auto emitter = gman::Emitter{&light, &disk, 1.0f};

  auto const& placement = disk.getObjectToCamera();
  check(placement.has_value(), name + ": the placement inverts");
  if (!placement) {
    return;
  }
  auto normal = gman::transformNormal(*placement, disk.getNormal(0.0, 0.0));
  normal = gman::normalized(normal).value_or(normal);

  for (const auto distance : {0.25f, 4.0f}) {
    const auto towardFront = normal * distance;
    const auto towardBack = normal * -distance;
    const auto label = name + " at " + std::to_string(distance);
    checkDiskSide(emitter, GMANPoint(towardFront.getX(), towardFront.getY(), towardFront.getZ()), normal, true, label,
                  dim);
    checkDiskSide(emitter, GMANPoint(towardBack.getX(), towardBack.getY(), towardBack.getZ()), normal * -1.0f, false,
                  label, dim);
  }
}

void testMirroredDisks() {
  auto alongZ = GMANMatrix4();
  alongZ = alongZ * gman::scale<RtFloat>(1.0f, 1.0f, -1.0f);
  testMirroredDisk(alongZ, "disk mirrored along z", 15u);
  auto alongX = GMANMatrix4();
  alongX = alongX * gman::scale<RtFloat>(-1.0f, 1.0f, 1.0f);
  testMirroredDisk(alongX, "disk mirrored along x", 16u);
}

// upRectangle wound the other way: its plane normal is -y.
std::vector<GMANPoint> downRectangle(RtFloat x0, RtFloat x1, RtFloat z0, RtFloat z1, RtFloat y) {
  auto loop = upRectangle(x0, x1, z0, z1, y);
  std::ranges::reverse(loop);
  return loop;
}

// Two faces side by side, their areas standing 1 : 3, the larger at x > 0.
std::vector<std::vector<GMANPoint>> unevenPanel(RtFloat y) {
  return {upRectangle(-2.0f, -1.0f, -1.0f, 0.0f, y), upRectangle(1.0f, 2.0f, -1.0f, 2.0f, y)};
}

// A tagged two-face mesh beside a world's other emitters is one area emitter,
// and the warning still names only the bare polygon and degenerate sphere.
void testPolygonEnumeration() {
  const auto logPath = std::string("emitter_polygon_enumeration.log");
  std::remove(logPath.c_str());
  setLogFile(logPath.c_str());
  setScreenOutput(false);

  const auto meshLight = GMANLight(GMAN_LIGHT_AREA, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(), GMANVector());
  auto mesh = buildTaggedMesh(solidFaces(unevenPanel(0.0f)), areaLightAppearance(meshLight));
  auto const* const meshShape = mesh.get();
  const auto w = buildEmitterWorld(std::move(mesh));
  const auto list = gman::emitters(w->world);

  setLogFile("/dev/null");
  setScreenOutput(true);

  check(list.size() == 3, "polygon enumeration: the point light, the sphere and the mesh are three emitters");
  auto meshEmitters = std::size_t{0};
  for (auto const& e : list) {
    if (e.shape == meshShape && e.light == &meshLight) {
      ++meshEmitters;
    }
  }
  check(meshEmitters == 1, "polygon enumeration: the two-face mesh is one area emitter naming its own light");
  check(countOccurrences(readFile(logPath), "2 area-light primitive(s)") == 1,
        "polygon enumeration: the warning still counts only the bare polygon and degenerate sphere");
}

void testPolygonPower() {
  auto w = MeshWorld(solidFaces(unevenPanel(0.0f)), kPanelRadiance);
  const auto emitter = soleEmitter(w, "polygon power");
  if (!emitter) {
    return;
  }
  const auto expected = std::numbers::pi * 4.0 * 4.0;
  const auto relative = std::fabs((double)emitter->power - expected) / expected;
  std::printf("polygon power: %.6f, pi * mean(Le) * A %.6f (%.2e relative)\n", (double)emitter->power, expected,
              relative);
  check(relative < 1e-5, "polygon power: pi * mean(Le) * A for radiance (2, 4, 6) and area 4 within 1e-5 relative");
}

void testPolygonFaceChoice() {
  auto w = MeshWorld(solidFaces(unevenPanel(0.0f)), kPanelRadiance);
  const auto emitter = soleEmitter(w, "polygon face choice");
  if (!emitter) {
    return;
  }
  auto onSmaller = std::uint32_t{0};
  for (auto i = std::uint32_t{0}; i < kPanelDraws; ++i) {
    const auto uv = gman::sample2D(kSeed, 15, 0, i, kPanelDraws, 0u);
    if (gman::samplePoint(*emitter, uv.u1, uv.u2).point.getX() < 0.0f) {
      ++onSmaller;
    }
  }
  const auto share = (double)onSmaller / (double)kPanelDraws;
  const auto sigma = std::sqrt(0.25 * 0.75 / (double)kPanelDraws);
  std::printf("polygon face choice: the smaller face holds %.6f of the draws, expected 0.25\n", share);
  checkNear(share, 0.25, sigma, 0.0, "polygon face choice: the face of area 1 in a mesh of areas 1 : 3 takes 1/4");
}

// The pdf over the solid angle a panel subtends integrates to 1: a midpoint
// quadrature of lightSolidAnglePdf * cos / d^2 over the panel's own area.
void testPolygonPdfIntegratesToOne() {
  auto w = MeshWorld(solidFaces({downRectangle(-1.0f, 1.0f, -1.0f, 1.0f, 2.0f)}), kPanelRadiance);
  const auto emitter = soleEmitter(w, "polygon pdf integral");
  if (!emitter) {
    return;
  }
  const auto receiver = GMANPoint(0.3f, 0.0f, -0.2f);
  const auto panelNormal = GMANNormal(0.0f, -1.0f, 0.0f);
  constexpr int kGrid = 128;
  const auto cell = 2.0 / (double)kGrid;
  auto total = 0.0;
  for (auto row = 0; row < kGrid; ++row) {
    for (auto column = 0; column < kGrid; ++column) {
      const auto x = -1.0 + ((double)column + 0.5) * cell;
      const auto z = -1.0 + ((double)row + 0.5) * cell;
      const auto hit = GMANPoint((RtFloat)x, 2.0f, (RtFloat)z);
      const auto pdf = static_cast<double>(gman::lightSolidAnglePdf(*emitter, receiver, hit, panelNormal));
      const auto dx = x - (double)receiver.getX();
      const auto dy = 2.0 - (double)receiver.getY();
      const auto dz = z - (double)receiver.getZ();
      const auto distanceSquared = dx * dx + dy * dy + dz * dz;
      const auto cosTheta = dy / std::sqrt(distanceSquared);
      total += pdf * cosTheta / distanceSquared * cell * cell;
    }
  }
  std::printf("polygon pdf integral: %.6f, expected 1\n", total);
  check(std::fabs(total - 1.0) < 1e-3,
        "polygon pdf integral: lightSolidAnglePdf integrates to 1 over the panel within 1e-3");
}

void testPolygonPdfConsistency() {
  auto w = MeshWorld(
      solidFaces({downRectangle(-2.0f, -1.0f, -1.0f, 0.0f, 2.0f), downRectangle(1.0f, 2.0f, -1.0f, 2.0f, 2.0f)}),
      kPanelRadiance);
  const auto emitter = soleEmitter(w, "polygon lightSolidAnglePdf consistency");
  if (!emitter) {
    return;
  }
  checkLightSolidAnglePdfConsistency(*emitter, GMANPoint(0.3f, 0.0f, -0.2f), 16u,
                                     "polygon lightSolidAnglePdf consistency");
}

bool colorsEqual(GMANColor const& a, GMANColor const& b) {
  return a.getRed() == b.getRed() && a.getGreen() == b.getGreen() && a.getBlue() == b.getBlue();
}

// A polygon lights the side its plane normal faces and no other: sample
// reports Le there and black behind, and lightSolidAnglePdf is 0 behind.
void testPolygonOneSided() {
  auto w = MeshWorld(solidFaces({downRectangle(-1.0f, 1.0f, -1.0f, 1.0f, 2.0f)}), kPanelRadiance);
  const auto emitter = soleEmitter(w, "polygon one-sided");
  if (!emitter) {
    return;
  }
  const auto lit = GMANPoint(0.3f, 0.0f, -0.2f);
  const auto dark = GMANPoint(0.3f, 4.0f, -0.2f);
  const auto radiance = w.light.getCl();
  const auto black = GMANColor(0.0f, 0.0f, 0.0f);

  constexpr std::uint32_t kDraws = 1u << 8;
  auto litSideLit = true;
  auto litSidePdfPositive = true;
  auto darkSideBlack = true;
  auto darkSidePdfZero = true;
  for (auto i = std::uint32_t{0}; i < kDraws; ++i) {
    const auto uv = gman::sample2D(kSeed, 17, 0, i, kDraws, 0u);
    litSideLit = litSideLit && colorsEqual(gman::sample(*emitter, lit, uv.u1, uv.u2).Cl, radiance);
    darkSideBlack = darkSideBlack && colorsEqual(gman::sample(*emitter, dark, uv.u1, uv.u2).Cl, black);
    const auto ep = gman::samplePoint(*emitter, uv.u1, uv.u2);
    litSidePdfPositive = litSidePdfPositive && gman::lightSolidAnglePdf(*emitter, lit, ep.point, ep.normal) > 0.0f;
    darkSidePdfZero = darkSidePdfZero && gman::lightSolidAnglePdf(*emitter, dark, ep.point, ep.normal) == 0.0f;
  }
  check(litSideLit, "polygon one-sided: from the emitting side every draw's Cl is Le");
  check(litSidePdfPositive, "polygon one-sided: from the emitting side lightSolidAnglePdf is positive");
  check(darkSideBlack, "polygon one-sided: from the far side every draw's Cl is black");
  check(darkSidePdfZero, "polygon one-sided: from the far side lightSolidAnglePdf is 0");
}

void testPolygonLightChoiceWeight() {
  auto w = MeshWorld(solidFaces(unevenPanel(2.0f)), kPanelRadiance);
  const auto emitter = soleEmitter(w, "polygon light choice");
  if (!emitter) {
    return;
  }
  const auto beside = gman::lightChoiceWeight(*emitter, GMANPoint(5.0f, 2.0f, 0.0f));
  const auto distant = gman::lightChoiceWeight(*emitter, GMANPoint(1000.0f, -500.0f, 3000.0f));
  check(std::isfinite(beside) && beside > 0.0f,
        "polygon light choice: the weight beside the panel is positive and finite");
  check(std::isfinite(distant) && distant > 0.0f,
        "polygon light choice: the weight far from the panel is positive and finite");
  check(beside > distant, "polygon light choice: the weight falls with distance");
}

// gman::emitterIndex names a hit primitive's emitter: a sphere by itself, a
// polygon mesh by itself and by each of its faces, and nothing for an
// untagged sphere, a bare polygon with no mesh or a null primitive, which a
// delta emitter's null shape must not match.
void testEmitterIndex() {
  const auto sphereLight = GMANLight(GMAN_LIGHT_AREA, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(), GMANVector());
  const auto meshLight = GMANLight(GMAN_LIGHT_AREA, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(), GMANVector());
  const auto pointLight =
      GMANLight(GMAN_LIGHT_POINT, GMANColor(5.0f, 5.0f, 5.0f), GMANPoint(0.0f, 0.0f, -5.0f), GMANVector());

  auto builder = gman::WorldBuilder();
  auto taggedOwner = gman::make<GMANRaySphere>(1.0f, -1.0f, 1.0f, 360.0f, GMANParameterList());
  auto* const taggedSphere = taggedOwner.get();
  taggedSphere->setAppearance(areaLightAppearance(sphereLight));
  builder.add(std::move(taggedOwner));
  auto mesh = buildTaggedMesh(solidFaces(unevenPanel(0.0f)), areaLightAppearance(meshLight));
  auto const* const meshShape = mesh.get();
  builder.add(std::move(mesh));
  auto untaggedOwner = gman::make<GMANRaySphere>(1.0f, -1.0f, 1.0f, 360.0f, GMANParameterList());
  auto* const untaggedSphere = untaggedOwner.get();
  builder.add(std::move(untaggedOwner));
  const auto bare = GMANRayPolygon(upRectangle(-1.0f, 1.0f, -1.0f, 1.0f, 3.0f), GMANParameterList());

  const auto world = std::move(builder).freeze();
  auto list = gman::emitters(world);
  check(list.size() == 2 && list[0].shape == taggedSphere && list[1].shape == meshShape,
        "emitter index: the tagged sphere and the mesh are the world's two emitters");
  if (list.size() != 2) {
    return;
  }

  const auto sphereHit = gman::emitterIndex(list, taggedSphere);
  check(sphereHit && *sphereHit == 0, "emitter index: the tagged sphere names its own emitter");
  const auto meshHit = gman::emitterIndex(list, meshShape);
  check(meshHit && *meshHit == 1, "emitter index: the mesh names its own emitter");
  for (auto f = std::size_t{0}; f < meshShape->getFaceCount(); ++f) {
    const auto faceHit = gman::emitterIndex(list, &meshShape->getFace(f));
    check(faceHit && *faceHit == 1,
          "emitter index: face " + std::to_string(f) + " of the mesh names the mesh's emitter");
  }
  check(!gman::emitterIndex(list, untaggedSphere), "emitter index: an untagged sphere names no emitter");
  check(!gman::emitterIndex(list, &bare), "emitter index: a bare polygon with no mesh names no emitter");

  list.push_back({&pointLight, nullptr, 0.0f});
  check(!gman::emitterIndex(list, nullptr), "emitter index: a null primitive names no emitter, a delta one included");
}

// samplePoint, delta.
void testSamplePointDelta() {
  const auto pointLight =
      GMANLight(GMAN_LIGHT_POINT, GMANColor(5.0f, 5.0f, 5.0f), GMANPoint(0.0f, 0.0f, -5.0f), GMANVector());
  const auto emitter = gman::Emitter{&pointLight, nullptr, 0.0f};

  const auto ep = gman::samplePoint(emitter, 0.25f, 0.75f);
  check(ep.point.getX() == 0.0f && ep.point.getY() == 0.0f && ep.point.getZ() == -5.0f,
        "samplePoint delta: point is the light's own position");
  check(ep.Le.getRed() == 5.0f && ep.Le.getGreen() == 5.0f && ep.Le.getBlue() == 5.0f,
        "samplePoint delta: Le equals cl, undoubled");
  check(ep.pdf == 1.0f, "samplePoint delta: pdf is exactly 1");
  check(ep.isDelta, "samplePoint delta: isDelta is true");
}

// appearance.lights excludes an illuminated area light, whatever else
// illuminates the same primitive.
void testAppearanceExcludesAreaLight() {
  auto attributes = GMANAttributes();
  auto areaLightOwner = gman::make<GMANLight>(GMAN_LIGHT_AREA, GMANColor(4.0f, 4.0f, 4.0f), GMANPoint(), GMANVector());
  auto* const areaLight = areaLightOwner.get();
  const auto areaHandle = gmanLightSourceMgr().add(std::move(areaLightOwner));
  auto pointLightOwner =
      gman::make<GMANLight>(GMAN_LIGHT_POINT, GMANColor(2.0f, 2.0f, 2.0f), GMANPoint(), GMANVector());
  auto* const pointLight = pointLightOwner.get();
  const auto pointHandle = gmanLightSourceMgr().add(std::move(pointLightOwner));

  attributes.setIlluminate(areaHandle, RI_TRUE);
  attributes.setAreaLight(areaHandle);
  attributes.setIlluminate(pointHandle, RI_TRUE);

  const auto appearance = gman::appearanceOf(attributes);
  check(appearance.areaLight == areaLight, "appearance: areaLight names the illuminated area light");

  auto areaInLights = false;
  for (auto const* light : appearance.lights) {
    if (light == areaLight) {
      areaInLights = true;
    }
  }
  check(!areaInLights, "appearance: lights omits the area light");
  check(appearance.lights.size() == 1 && appearance.lights[0] == pointLight,
        "appearance: lights contains only the ordinary point light");
}

} // namespace

int main() {
  testEnumeration();
  testAmbientLightsFirstSeen();
  testSingularEnumeration();
  testSingularEmitters();
  testPower();
  testSampleDelta();
  testSampleArea();
  testScaledSphere(2.0f, 4);
  testScaledSphere(0.5f, 5);
  testScaledDisk();
  testLightSolidAnglePdfReference();
  testLightSolidAnglePdfConsistency();
  testMirroredDisks();
  testPolygonEnumeration();
  testPolygonPower();
  testPolygonFaceChoice();
  testPolygonPdfIntegratesToOne();
  testPolygonPdfConsistency();
  testPolygonOneSided();
  testPolygonLightChoiceWeight();
  testEmitterIndex();
  testSamplePointDelta();
  testAppearanceExcludesAreaLight();

  return checkSummary("gman::emitters/sample/samplePoint answer a delta and an area emitter through one interface");
}
