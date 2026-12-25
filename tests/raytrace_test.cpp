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
 * GMANRayTracer. A ray past kMaxTraceDepth and a miss answer background; a
 * single hit's shading matches gman::shade called directly; the self-shadow
 * offset applies to a traced ray exactly as it does to a shadow ray
 * (tests/rayoccluder_test.cpp's own model); and a chain of rays ends by its
 * weight below the cutoff in every channel, which counts the transmission in
 * front of a composite layer, or by its length, going straight on through
 * glass at kMaxTraceDepth. gman::weightCutoff reads the cutoff from the
 * options. Checks 9 to 13 pin the composite of
 * partly opaque layers along a traced ray: each layer adds its colour through
 * the transmission left, the background shows through what remains, a
 * per-channel opacity passes each channel by its own, the composite stops at
 * gman::kMaxCompositeLayers, and an opaque layer casts no ray behind it.
 */

#include <cmath>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanbsdf.h"
#include "gmanindirectpass.h"
#include "gmanlightsourcemgr.h"
#include "gmanmath.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanray.h"
#include "gmanraybbox.h"
#include "gmanraydisk.h"
#include "gmanrayoccluder.h"
#include "gmanraysphere.h"
#include "gmanraytracerenderer.h"
#include "gmanshaderenvironment.h"
#include "gmanshading.h"
#include "gmansurfaceshader.h"
#include "gmantransform.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "maketransform.h"
#include "ri.h"

namespace {

constexpr RtFloat kTol = (RtFloat)1.0e-5;

// Checks 7 and 8: the pass's constant enters through one addition along a
// path with no accumulated render error, so 1e-6 -- tighter than kTol's
// 1e-5, sized for the longer chains the other checks trace -- still holds.
constexpr RtFloat kIndirectPassTol = (RtFloat)1.0e-6;

// Checks 9 to 13: every layer is one flat disk wide enough to cover the ray
// at every z the stack reaches, spaced well past the composite's gap.
constexpr RtFloat kLayerRadius = 100.0f;
constexpr RtFloat kLayerSpacing = 1.0f;
constexpr RtFloat kFirstLayerZ = 2.0f;
constexpr RtFloat kThinLayerOpacity = 0.05f;
constexpr int kShallowStackDepth = 8;
constexpr int kDeepStackDepth = 20;
constexpr RtFloat kStackSeparation = 0.01f;

bool colorNear(GMANColor const& a, GMANColor const& b, RtFloat tol) {
  return std::fabs(a.getRed() - b.getRed()) <= tol && std::fabs(a.getGreen() - b.getGreen()) <= tol &&
         std::fabs(a.getBlue() - b.getBlue()) <= tol;
}

bool colorExactly(GMANColor const& a, GMANColor const& b) {
  return a.getRed() == b.getRed() && a.getGreen() == b.getGreen() && a.getBlue() == b.getBlue();
}

// Opaque (Os = white), matching rayoccluder_test.cpp's own sphereAt: a
// bare GMANRayPrimitive's appearance defaults to black/transparent.
gman::Owned<GMANRaySphere> sphereAt(RtFloat radius, RtFloat cx, RtFloat cy, RtFloat cz) {
  auto place = GMANMatrix4();
  place = place * gman::trans<RtFloat>(cx, cy, cz);
  const auto transform = makeTransform(place);
  return gman::make<GMANRaySphere>(radius, -radius, radius, 360.0f, GMANParameterList(), transform);
}

// An arbitrary unit vector perpendicular to n.
GMANVector anyPerpendicular(GMANVector const& n) {
  const auto arbitrary = (std::fabs(n.getZ()) < 0.9f) ? GMANVector(0.0f, 0.0f, 1.0f) : GMANVector(1.0f, 0.0f, 0.0f);
  auto t = n.cross(arbitrary);
  t = gman::normalized(t).value_or(t);
  return t;
}

// Wraps a stack- or member-owned shader for Appearance::shader, which owns
// whatever it holds: this alias shares the caller's own lifetime instead,
// owning nothing and freeing nothing.
std::shared_ptr<GMANSurfaceShader const> asAppearanceShader(GMANSurfaceShader const& shader) {
  return std::shared_ptr<GMANSurfaceShader const>(&shader, [](GMANSurfaceShader const*) {});
}

// Always the same fixed colour, regardless of se -- a sentinel for
// checks that expect no shading (C.1) or that only care
// whether shading ran at all, not what it computed.
class FixedColorShader : public GMANSurfaceShader {
public:
  explicit FixedColorShader(GMANColor color) : color_(color) {}
  GMANColor computeCi(GMANSurfaceEnv const& /*se*/) const override { return color_; }
  GMANColor computeOi(GMANSurfaceEnv const& se) const override { return se.Os; }

private:
  GMANColor color_;
};

// Cs tinted by the illuminance loop's diffuse() -- Ci depends on P/N (via
// diffuse()'s own N.L term) and is neither black nor, for the fixtures
// below, equal to background.
class LambertianTestShader : public GMANSurfaceShader {
public:
  GMANColor computeCi(GMANSurfaceEnv const& se) const override {
    const auto n = GMANVector(se.N.getX(), se.N.getY(), se.N.getZ());
    const auto lit = se.diffuse(n);
    return GMANColor(se.Cs.getRed() * lit.getRed(), se.Cs.getGreen() * lit.getGreen(), se.Cs.getBlue() * lit.getBlue());
  }
  GMANColor computeOi(GMANSurfaceEnv const& se) const override { return se.Os; }
};

// Ci is the sum of se.ambient() and se.indirectDiffuse(), scaled by Cs --
// constant over the whole surface (neither has a direction to depend on),
// so a self-hit on this sphere (the only primitive in checkSelfShadowSweep's
// fixture) is unambiguously distinguishable from a genuine escape to a
// distinct background. With an indirect-light pass bound, Ci rises by Cs
// times the pass's answer.
class AmbientTestShader : public GMANSurfaceShader {
public:
  GMANColor computeCi(GMANSurfaceEnv const& se) const override {
    const auto lit = se.ambient() + se.indirectDiffuse();
    return GMANColor(se.Cs.getRed() * lit.getRed(), se.Cs.getGreen() * lit.getGreen(), se.Cs.getBlue() * lit.getBlue());
  }
  GMANColor computeOi(GMANSurfaceEnv const& se) const override { return se.Os; }
};

// Returns factor times the trace along the reflection of I about N, which it
// traces at a weight of factor, counting its own computeCi invocations.
class CountingMirror : public GMANSurfaceShader {
public:
  explicit CountingMirror(RtFloat factor) : factor_(factor) {}
  mutable int computeCiCallCount = 0;

  GMANColor computeCi(GMANSurfaceEnv const& se) const override {
    ++computeCiCallCount;
    const auto scale = GMANColor(factor_, factor_, factor_);
    return scale * se.trace(se.reflect(se.I, se.N), scale);
  }
  GMANColor computeOi(GMANSurfaceEnv const& se) const override { return se.Os; }

private:
  RtFloat factor_;
};

// Traces down +z at a weight of weight.
class TracingShader : public GMANSurfaceShader {
public:
  explicit TracingShader(RtFloat weight) : weight_(weight) {}
  GMANColor computeCi(GMANSurfaceEnv const& se) const override {
    return se.trace(GMANVector(0.0f, 0.0f, 1.0f), GMANColor(weight_, weight_, weight_));
  }
  GMANColor computeOi(GMANSurfaceEnv const& se) const override { return se.Os; }

private:
  RtFloat weight_;
};

// Kr = 1, perfect reflection: Ci is the traced colour along the real
// reflection of I about N, the production formula GMANSurfaceEnv::reflect
// applies.
class PerfectMirrorShader : public GMANSurfaceShader {
public:
  GMANColor computeCi(GMANSurfaceEnv const& se) const override {
    const auto reflected = se.reflect(se.I, se.N);
    return se.trace(reflected, gman::kWhite);
  }
  GMANColor computeOi(GMANSurfaceEnv const& se) const override { return se.Os; }
};

// Fixed colour, counting its own computeCi invocations: lets check 13 see
// whether a layer behind another was ever shaded.
class CountingColorShader : public GMANSurfaceShader {
public:
  explicit CountingColorShader(GMANColor color) : color_(color) {}
  mutable int computeCiCallCount = 0;

  GMANColor computeCi(GMANSurfaceEnv const& /*se*/) const override {
    ++computeCiCallCount;
    return color_;
  }
  GMANColor computeOi(GMANSurfaceEnv const& se) const override { return se.Os; }

private:
  GMANColor color_;
};

// A CountingColorShader whose BSDF is a clear dielectric.
class CountingGlass : public CountingColorShader {
public:
  using CountingColorShader::CountingColorShader;

  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override {
    auto builder = gman::BSDFBuilder(GMANVector(se.N.getX(), se.N.getY(), se.N.getZ()));
    builder.addDielectric(gman::kWhite, 1.5f);
    return builder.build();
  }
};

// Answers c unconditionally: proves the indirect-light wiring itself,
// independent of any host's own prepare()/irradiance() contract.
class ConstantIndirectPassFixture : public gman::IndirectPass {
public:
  explicit ConstantIndirectPassFixture(GMANColor const& c) : c_(c) {}
  void prepare(GMANWorld const& /*world*/, GMANRayOccluder const& /*occluder*/,
               GMANOptions const& /*options*/) override {}
  GMANColor irradiance(GMANHit const& /*hit*/, GMANVector const& /*I*/) const override { return c_; }

private:
  GMANColor c_;
};

// A sphere at (0,0,5) radius 1, Lambertian-shaded, lit by one distant
// light from lightDirection -- shared by checks 3 and 6. bvh and
// occluder are built in place: GMANRayOccluder holds bvh by reference,
// so a copy or move of this fixture would leave its occluder on the
// original's bvh.
class LambertianHitFixture {
public:
  explicit LambertianHitFixture(GMANVector const& lightDirection)
      : occluder(bvh), light_(GMAN_LIGHT_DISTANT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(), lightDirection) {
    auto sphere = sphereAt(1.0f, 0.0f, 0.0f, 5.0f);
    auto appearance = gman::Appearance();
    appearance.shader = asAppearanceShader(shader);
    appearance.Cs = GMANColor(0.8f, 0.3f, 0.2f);
    appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
    appearance.lights = {&light_};
    sphere->setAppearance(appearance);
    builder_.add(std::move(sphere));
  }

  // Adds an extra primitive before build(); ownership passes to the
  // fixture's own world, matching sphereAt's own convention.
  void addPrimitive(gman::Owned<GMANPrimitive> primitive) { builder_.add(std::move(primitive)); }

  void build() {
    world_ = std::move(builder_).freeze();
    bvh.build(world_);
  }

  LambertianTestShader shader;
  GMANRayBVH bvh;
  GMANRayOccluder occluder;

private:
  gman::WorldBuilder builder_;
  GMANWorld world_;
  GMANLight light_;
};

// The SurfacePoint a bare GMANHit doesn't carry, built the same way
// checks 3 and 6 each need it to call gman::shade directly against a
// hand-built ray's own hit and compare it with what trace() found.
gman::SurfacePoint surfacePointFromHit(GMANHit const& hit, GMANVector const& r0, GMANPoint const& p0) {
  auto point = gman::SurfacePoint();
  point.P = hit.point;
  point.N = GMANNormal(hit.normal.getX(), hit.normal.getY(), hit.normal.getZ());
  point.Ng = point.N;
  point.I = r0;
  point.E = p0;
  point.u = hit.u;
  point.v = hit.v;
  point.s = hit.u;
  point.t = hit.v;
  return point;
}

// Single-hit layers along +z from the origin, each a disk of Os os shaded
// by shader, which the caller keeps alive: what a trace() down +z crosses.
class LayerStack {
public:
  void addLayer(RtFloat z, GMANSurfaceShader const& shader, GMANColor const& os) {
    auto place = GMANMatrix4();
    place = place * gman::trans<RtFloat>(0.0f, 0.0f, z);
    const auto transform = makeTransform(place);
    auto disk = gman::make<GMANRayDisk>(0.0f, kLayerRadius, 360.0f, GMANParameterList(), transform);
    auto appearance = gman::Appearance();
    appearance.shader = asAppearanceShader(shader);
    appearance.Os = os;
    disk->setAppearance(appearance);
    builder_.add(std::move(disk));
  }

  GMANColor trace(GMANColor const& background, int depth = 0) {
    auto bvh = GMANRayBVH();
    if (!world_) {
      world_ = std::move(builder_).freeze();
    }
    bvh.build(*world_);
    const auto occluder = GMANRayOccluder(bvh);
    const auto cameraToWorld = GMANMatrix4();
    const auto tracer = GMANRayTracer(bvh, occluder, cameraToWorld, background, depth);
    return tracer.trace(GMANPoint(0.0f, 0.0f, 0.0f), GMANVector(0.0f, 0.0f, 1.0f), GMANVector(), 0.0f, gman::kWhite);
  }

private:
  gman::WorldBuilder builder_;
  std::optional<GMANWorld> world_;
};

GMANColor channelScaled(GMANColor const& a, GMANColor const& b) {
  return GMANColor(a.getRed() * b.getRed(), a.getGreen() * b.getGreen(), a.getBlue() * b.getBlue());
}

GMANColor sum(GMANColor const& a, GMANColor const& b) {
  return GMANColor(a.getRed() + b.getRed(), a.getGreen() + b.getGreen(), a.getBlue() + b.getBlue());
}

// Check 1: a GMANRayTracer built at a depth past kMaxTraceDepth, trace()ing
// toward a primitive that would be hit, returns exactly background --
// without touching the sentinel shader at all: a mutated depth guard
// would reach it and return the sentinel colour instead.
void checkDepthLimitTermination() {
  auto builder = gman::WorldBuilder();
  auto sphere = sphereAt(1.0f, 0.0f, 0.0f, 5.0f);
  auto shader = FixedColorShader(GMANColor(0.9f, 0.1f, 0.1f));
  auto appearance = gman::Appearance();
  appearance.shader = asAppearanceShader(shader);
  appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  sphere->setAppearance(appearance);
  builder.add(std::move(sphere));

  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  const auto cameraToWorld = GMANMatrix4();
  const auto background = GMANColor(0.2f, 0.2f, 0.8f);
  const auto tracer = GMANRayTracer(bvh, occluder, cameraToWorld, background, GMANRayTracer::kMaxTraceDepth + 1);

  const auto result =
      tracer.trace(GMANPoint(0.0f, 0.0f, 0.0f), GMANVector(0.0f, 0.0f, 1.0f), GMANVector(), 0.0f, gman::kWhite);
  check(colorExactly(result, background), "check 1: a depth past kMaxTraceDepth returns exactly background");
}

// Check 2: a GMANRayTracer at depth == 0, trace()ing a direction that
// clears every primitive, returns background, not black.
void checkEscapeReturnsBackground() {
  auto builder = gman::WorldBuilder();
  auto sphere = sphereAt(1.0f, 0.0f, 0.0f, 5.0f);
  auto shader = FixedColorShader(GMANColor(0.9f, 0.1f, 0.1f));
  auto appearance = gman::Appearance();
  appearance.shader = asAppearanceShader(shader);
  appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  sphere->setAppearance(appearance);
  builder.add(std::move(sphere));

  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  const auto cameraToWorld = GMANMatrix4();
  const auto background = GMANColor(0.2f, 0.2f, 0.8f);
  const auto tracer = GMANRayTracer(bvh, occluder, cameraToWorld, background, 0);

  // Away from the sphere entirely (it sits at +z).
  const auto result =
      tracer.trace(GMANPoint(0.0f, 0.0f, 0.0f), GMANVector(0.0f, 0.0f, -1.0f), GMANVector(), 0.0f, gman::kWhite);
  check(colorExactly(result, background), "check 2: a direction clearing every primitive returns exactly background");
  check(!(result.getRed() == 0.0f && result.getGreen() == 0.0f && result.getBlue() == 0.0f),
        "check 2: a miss does not return black");
}

// Check 3: trace() toward a real hit returns the same colour gman::shade
// produces for that hit directly. Ng == the zero vector degrades
// trace()'s own self-shadow offset to none (GMANSurfaceEnv's own
// contract), so the ray trace() casts internally is bit-identical to the
// one built here by hand, and the two shading paths should agree tightly.
void checkRealHitMatchesDirectShade() {
  // Direction is light -> scene; (0,0,1) makes toward-light (0,0,-1), the
  // same side as the sphere's own outward normal at the tested hit point
  // (0,0,4), so N.dot(towardLight) > 0 and diffuse() actually lights it.
  auto fixture = LambertianHitFixture(GMANVector(0.0f, 0.0f, 1.0f));
  fixture.build();

  const auto cameraToWorld = GMANMatrix4();
  const auto background = GMANColor(0.1f, 0.1f, 0.1f);
  const auto tracer = GMANRayTracer(fixture.bvh, fixture.occluder, cameraToWorld, background, 0);

  const auto p0 = GMANPoint(0.0f, 0.0f, 0.0f);
  const auto r0 = GMANVector(0.0f, 0.0f, 1.0f);
  const auto traced = tracer.trace(p0, r0, GMANVector(), 0.0f, gman::kWhite);

  const auto ray = GMANRay(p0, r0, RI_EPSILON, RI_INFINITY);
  auto hit = GMANHit();
  auto const* hitPrimitive = static_cast<GMANRayPrimitive const*>(nullptr);
  const auto gotHit = fixture.bvh.nearestHit(ray, hit, hitPrimitive);
  check(gotHit, "check 3 setup: the hand-built ray hits the sphere");
  if (!gotHit) {
    return;
  }

  const auto point = surfacePointFromHit(hit, r0, p0);
  const auto direct = gman::shade(hitPrimitive->getAppearance(), point, cameraToWorld, &fixture.occluder, nullptr);

  check(colorNear(traced, direct.Ci, kTol),
        "check 3: trace()'s single-hit shading matches gman::shade called directly");
  check(!colorNear(direct.Ci, GMANColor(0.0f, 0.0f, 0.0f), kTol) && !colorNear(direct.Ci, background, kTol),
        "check 3 setup: the fixture's Ci is neither black nor background");
}

// Check 4: swept, following rayoccluder_test.cpp's own
// testSelfShadowAtScale model -- real hits from GMANRaySphere::
// intersect only, since a hand-placed point lacks the float
// error a real hit's own arithmetic leaves. At each hit, trace() a
// near-grazing, outward direction: the case most likely to clip back
// into the surface without the offset. The sphere is this fixture's only
// primitive and lit ambient (constant Ci), so a self-hit is
// distinguishable from a genuine escape to a distinct background.
void checkSelfShadowSweepAppliesOffset() {
  const auto radius = 3.0f;
  auto builder = gman::WorldBuilder();
  auto sphereOwner = sphereAt(radius, 0.0f, 0.0f, 0.0f);
  auto* const sphere = sphereOwner.get();
  auto shader = AmbientTestShader();
  auto appearance = gman::Appearance();
  appearance.shader = asAppearanceShader(shader);
  appearance.Cs = GMANColor(0.4f, 0.6f, 0.2f);
  appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  const auto ambient = GMANLight(GMAN_LIGHT_AMBIENT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(), GMANVector());
  appearance.lights = {&ambient};
  sphere->setAppearance(appearance);
  builder.add(std::move(sphereOwner));

  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  const auto cameraToWorld = GMANMatrix4();
  const auto background = GMANColor(1.0f, 1.0f, 1.0f); // white, distinct from the sphere's dim ambient Ci
  const auto tracer = GMANRayTracer(bvh, occluder, cameraToWorld, background, 0);

  constexpr auto kThetaSteps = 72;
  constexpr auto kPhiSteps = 36;
  const auto grazingAngle = (RtFloat)1.0e-3; // radians: Ng.dot(R) = sin(grazingAngle), small and positive
  auto sampleCount = 0;
  auto selfHitCount = 0;
  auto notOutwardCount = 0;

  for (auto ti = 0; ti < kThetaSteps; ++ti) {
    const auto theta = (RtFloat)ti / (RtFloat)kThetaSteps * 2.0f * std::numbers::pi_v<RtFloat>;
    for (auto pi = 1; pi < kPhiSteps; ++pi) { // skip the poles: theta is undefined there
      const auto phi = (RtFloat)pi / (RtFloat)kPhiSteps * std::numbers::pi_v<RtFloat>;
      const auto dir = GMANVector((RtFloat)(std::sin(phi) * std::cos(theta)),
                                  (RtFloat)(std::sin(phi) * std::sin(theta)), (RtFloat)std::cos(phi));
      const auto origin = GMANPoint(dir.getX() * 5.0f * radius, dir.getY() * 5.0f * radius, dir.getZ() * 5.0f * radius);
      const auto direction = GMANVector(origin, GMANPoint(0.0f, 0.0f, 0.0f));
      const auto ray = GMANRay(origin, direction);
      auto hit = GMANHit();
      if (!sphere->intersect(ray, hit)) {
        continue;
      }
      ++sampleCount;

      const auto ng = GMANVector(hit.normal.getX(), hit.normal.getY(), hit.normal.getZ());
      const auto tangent = anyPerpendicular(ng);
      auto grazeR = tangent * std::cos(grazingAngle) + ng * std::sin(grazingAngle);
      grazeR = gman::normalized(grazeR).value_or(grazeR);
      if (ng.dot(grazeR) <= 0.0f) {
        ++notOutwardCount;
        continue;
      }

      const auto magnitude = sphere->getMagnitude();
      const auto result = tracer.trace(hit.point, grazeR, ng, magnitude, gman::kWhite);
      if (!colorNear(result, background, kTol)) {
        ++selfHitCount;
      }
    }
  }

  check(sampleCount > 500, "check 4: enough samples were gathered to trust a zero count");
  check(notOutwardCount == 0, "check 4 setup: every swept direction is outward (Ng.dot(R) > 0)");
  check(selfHitCount == 0, "check 4: every near-grazing outward trace() escapes to background, no self-hits (" +
                               std::to_string(selfHitCount) + "/" + std::to_string(sampleCount) + " self-hit)");
}

// The computeCi runs and the colour of a ray traced from the centre of a closed
// sphere of CountingMirror(factor) by a tracer at depth. Every direction from
// dead centre meets the sphere at normal incidence, so the reflection runs back
// and forth along one diameter and every ray traced meets the sphere.
struct MirrorChain {
  int runs;
  GMANColor colour;
};

MirrorChain traceMirrorSphere(RtFloat factor, int depth, GMANColor const& background,
                              gman::Real cutoff = gman::kDefaultWeightCutoff) {
  const auto radius = 5.0f;
  auto builder = gman::WorldBuilder();
  auto sphere = sphereAt(radius, 0.0f, 0.0f, 0.0f);
  auto shader = CountingMirror(factor);
  auto appearance = gman::Appearance();
  appearance.shader = asAppearanceShader(shader);
  appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  sphere->setAppearance(appearance);
  builder.add(std::move(sphere));

  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  const auto cameraToWorld = GMANMatrix4();
  const auto tracer = GMANRayTracer(bvh, occluder, cameraToWorld, background, depth, nullptr, nullptr, cutoff);

  auto r0 = GMANVector(0.6f, 0.3f, 0.75f);
  r0 = gman::normalized(r0).value_or(r0);
  const auto result = tracer.trace(GMANPoint(0.0f, 0.0f, 0.0f), r0, GMANVector(), 0.0f, gman::kWhite);
  return {shader.computeCiCallCount, result};
}

// Check 5: a chain from depth 0 runs computeCi once per ray it casts. At a
// factor of 1 it casts from depths 0 to 31, the ray at depth 32 composites the
// sphere at depth 33, and that hit's ray returns the background. At a factor
// below 1 it ends once the product of the factors is below the cutoff.
void checkChainEndsByDepthAndWeight() {
  const auto background = GMANColor(1.0f, 1.0f, 0.0f);
  const auto whole = traceMirrorSphere(1.0f, 0, background);
  check(whole.runs == 33, "check 5: computeCi runs 33 times at a factor of 1, got " + std::to_string(whole.runs));
  check(colorExactly(whole.colour, background), "check 5: the chain ended by depth returns exactly background");
  const auto half = traceMirrorSphere(0.5f, 0, background);
  check(half.runs == 8, "check 5: computeCi runs 8 times at a factor of 0.5, got " + std::to_string(half.runs));
  const auto quarter = traceMirrorSphere(0.25f, 0, background);
  check(quarter.runs == 4, "check 5: computeCi runs 4 times at a factor of 0.25, got " + std::to_string(quarter.runs));
  const auto none = traceMirrorSphere(0.0f, 0, background);
  check(none.runs == 1, "check 5: computeCi runs once at a factor of 0, got " + std::to_string(none.runs));
}

// The cutoff of options whose cutoff option holds value.
gman::Real cutoffOfOption(GMANOptions::NamedOptionValue value) {
  auto options = GMANOptions();
  options.setNamedOption("raytracer", "cutoff", std::move(value));
  return gman::weightCutoff(options);
}

// Check 5f: the option gives a cutoff above 0 and at most 1 as it is, and the
// default for anything else; a tracer's cutoff reaches the tracers of the hits
// it shades.
void checkCutoffOption() {
  using Reals = std::vector<gman::Real>;
  check(gman::weightCutoff(GMANOptions()) == 0.005f, "check 5f: an absent cutoff is 0.005");
  check(cutoffOfOption(Reals{0.001f}) == 0.001f, "check 5f: a cutoff of 0.001 is taken");
  check(cutoffOfOption(Reals{1.0f}) == 1.0f, "check 5f: a cutoff of 1 is taken");
  for (const auto refused : {0.0f, -0.1f, 1.5f}) {
    check(cutoffOfOption(Reals{refused}) == 0.005f, "check 5f: a cutoff of " + std::to_string(refused) + " is 0.005");
  }
  check(cutoffOfOption(std::vector<int>{1}) == 0.005f, "check 5f: an integer cutoff is 0.005");
  check(cutoffOfOption(Reals{}) == 0.005f, "check 5f: an empty cutoff is 0.005");

  const auto background = GMANColor(1.0f, 1.0f, 0.0f);
  const auto half = traceMirrorSphere(0.5f, 0, background, 0.001f);
  check(half.runs == 10,
        "check 5f: at 0.001 computeCi runs 10 times at a factor of 0.5, got " + std::to_string(half.runs));
  const auto quarter = traceMirrorSphere(0.25f, 0, background, 0.001f);
  check(quarter.runs == 5,
        "check 5f: at 0.001 computeCi runs 5 times at a factor of 0.25, got " + std::to_string(quarter.runs));
}

// Check 5b: a weight below the cutoff in two channels and not in the third
// still casts its ray, whichever the third.
void checkOneChannelCasts() {
  const auto wallColor = GMANColor(0.2f, 0.4f, 0.6f);
  auto shader = FixedColorShader(wallColor);
  auto builder = gman::WorldBuilder();
  auto sphere = sphereAt(1.0f, 0.0f, 0.0f, 5.0f);
  auto appearance = gman::Appearance();
  appearance.shader = asAppearanceShader(shader);
  appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  sphere->setAppearance(appearance);
  builder.add(std::move(sphere));

  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  const auto cameraToWorld = GMANMatrix4();
  const auto background = GMANColor(0.1f, 0.1f, 0.1f);
  const auto tracer = GMANRayTracer(bvh, occluder, cameraToWorld, background, 0);

  const auto castsAt = [&](GMANColor const& weight, std::string const& name) {
    const auto result =
        tracer.trace(GMANPoint(0.0f, 0.0f, 0.0f), GMANVector(0.0f, 0.0f, 1.0f), GMANVector(), 0.0f, weight);
    check(colorNear(result, wallColor, kTol), "check 5b: a weight of " + name + " casts its ray");
  };
  castsAt(GMANColor(1.0f, 0.0f, 0.0f), "(1, 0, 0)");
  castsAt(GMANColor(0.0f, 1.0f, 0.0f), "(0, 1, 0)");
  castsAt(GMANColor(0.0f, 0.0f, 1.0f), "(0, 0, 1)");
}

// Check 5c: the weight of a layer's ray takes the transmission in front of the
// layer, channel by channel. An opaque layer tracing at a weight of 0.3 behind a
// layer of Os 0.99 casts nothing, and behind a layer of Os 0.9, in every channel
// or in green alone at (0.99, 0.9, 0.99), it casts.
void checkTransmissionWeighsTheRay() {
  auto frontShader = FixedColorShader(GMANColor(0.3f, 0.2f, 0.1f));
  auto tracing = TracingShader(0.3f);
  const auto runsBehind = [&](GMANColor const& opacity) {
    auto met = CountingColorShader(GMANColor(0.2f, 0.4f, 0.6f));
    auto stack = LayerStack();
    stack.addLayer(kFirstLayerZ, frontShader, opacity);
    stack.addLayer(kFirstLayerZ + kLayerSpacing, tracing, GMANColor(1.0f, 1.0f, 1.0f));
    stack.addLayer(kFirstLayerZ + 2.0f * kLayerSpacing, met, GMANColor(1.0f, 1.0f, 1.0f));
    stack.trace(GMANColor(0.1f, 0.1f, 0.1f));
    return met.computeCiCallCount;
  };
  const auto behindThick = runsBehind(GMANColor(0.99f, 0.99f, 0.99f));
  check(behindThick == 0, "check 5c: behind an Os of 0.99 the ray is not cast, got " + std::to_string(behindThick));
  const auto behindThin = runsBehind(GMANColor(0.9f, 0.9f, 0.9f));
  check(behindThin == 1, "check 5c: behind an Os of 0.9 the ray is cast, got " + std::to_string(behindThin));
  const auto behindTinted = runsBehind(GMANColor(0.99f, 0.9f, 0.99f));
  check(behindTinted == 1,
        "check 5c: behind an Os of (0.99, 0.9, 0.99) the ray is cast, got " + std::to_string(behindTinted));
}

// Check 5d: at kMaxTraceDepth a ray passes two clear dielectrics unshaded and
// returns the colour of the opaque surface behind them, or the background when
// nothing lies behind them.
void checkRayAtTheDepthLimitPassesGlass() {
  const auto wallColor = GMANColor(0.2f, 0.4f, 0.6f);
  const auto background = GMANColor(0.1f, 0.5f, 0.9f);
  auto wallShader = FixedColorShader(wallColor);
  for (const auto walled : {true, false}) {
    auto glass = CountingGlass(GMANColor(0.9f, 0.9f, 0.9f));
    auto stack = LayerStack();
    stack.addLayer(kFirstLayerZ, glass, GMANColor(1.0f, 1.0f, 1.0f));
    stack.addLayer(kFirstLayerZ + kLayerSpacing, glass, GMANColor(1.0f, 1.0f, 1.0f));
    if (walled) {
      stack.addLayer(kFirstLayerZ + 2.0f * kLayerSpacing, wallShader, GMANColor(1.0f, 1.0f, 1.0f));
    }
    const auto traced = stack.trace(background, GMANRayTracer::kMaxTraceDepth);
    if (walled) {
      check(colorNear(traced, wallColor, kTol), "check 5d: the ray returns the wall behind the glass");
    } else {
      check(colorExactly(traced, background), "check 5d: the ray returns the background behind the glass");
    }
    check(glass.computeCiCallCount == 0,
          "check 5d: the glass is not shaded, got " + std::to_string(glass.computeCiCallCount));
  }
}

// Check 5e: at kMaxTraceDepth a mirror is composited, and its own ray returns
// the background.
void checkMirrorAtTheDepthLimit() {
  const auto background = GMANColor(1.0f, 1.0f, 0.5f);
  const auto chain = traceMirrorSphere(0.5f, GMANRayTracer::kMaxTraceDepth, background);
  check(chain.runs == 1, "check 5e: the mirror is shaded once, got " + std::to_string(chain.runs));
  check(colorNear(chain.colour, GMANColor(0.5f, 0.5f, 0.25f), kTol),
        "check 5e: the mirror returns its factor times the background");
}

// Check 6: trace()'s own nested shade() call threads the occluder
// through, not just returns a hit's unshadowed colour. A blocker sphere
// sits on the shadow ray from the traced hit toward its one light, off
// the primary ray's own axis so it cannot occlude that ray too, only
// the shadow ray to the light. LambertianTestShader has no ambient
// term, so a fully blocked light leaves Ci exactly black; a mutation
// that dropped the occluder from trace()'s own nested shade() call
// would light the hit unshadowed instead, matching this fixture's own
// without-occluder reference below.
void checkNestedOccluderShadowsBlocker() {
  // lightDirection (0.8, 0, 0.6): towardLight = (-0.8, 0, -0.6), off the
  // primary ray's z-axis, so the shadow ray from the hit point (0,0,4)
  // and the blocker placed on it lie off the primary ray
  // from the origin to that hit.
  auto fixture = LambertianHitFixture(GMANVector(0.8f, 0.0f, 0.6f));

  // On the shadow ray from (0,0,4) toward towardLight, at parameter 5:
  // (0,0,4) + 5*(-0.8,0,-0.6) = (-4,0,1). Distance from the primary
  // ray's own line (the z-axis) is 4, well clear of this blocker's own
  // radius 1.
  auto blocker = sphereAt(1.0f, -4.0f, 0.0f, 1.0f);
  auto blockerShader = FixedColorShader(GMANColor(0.0f, 0.0f, 0.0f));
  auto blockerAppearance = gman::Appearance();
  blockerAppearance.shader = asAppearanceShader(blockerShader);
  blockerAppearance.Os = GMANColor(1.0f, 1.0f, 1.0f); // fully opaque
  blocker->setAppearance(blockerAppearance);
  fixture.addPrimitive(std::move(blocker));
  fixture.build();

  const auto cameraToWorld = GMANMatrix4();
  const auto background = GMANColor(0.1f, 0.1f, 0.1f);
  const auto tracer = GMANRayTracer(fixture.bvh, fixture.occluder, cameraToWorld, background, 0);

  const auto p0 = GMANPoint(0.0f, 0.0f, 0.0f);
  const auto r0 = GMANVector(0.0f, 0.0f, 1.0f);
  const auto traced = tracer.trace(p0, r0, GMANVector(), 0.0f, gman::kWhite);

  const auto ray = GMANRay(p0, r0, RI_EPSILON, RI_INFINITY);
  auto hit = GMANHit();
  auto const* hitPrimitive = static_cast<GMANRayPrimitive const*>(nullptr);
  const auto gotHit = fixture.bvh.nearestHit(ray, hit, hitPrimitive);
  check(gotHit, "check 6 setup: the hand-built ray hits the sphere, not the blocker");
  if (!gotHit) {
    return;
  }

  const auto point = surfacePointFromHit(hit, r0, p0);

  const auto withOccluder =
      gman::shade(hitPrimitive->getAppearance(), point, cameraToWorld, &fixture.occluder, nullptr);
  const auto withoutOccluder = gman::shade(hitPrimitive->getAppearance(), point, cameraToWorld, nullptr, nullptr);

  check(colorExactly(withOccluder.Ci, GMANColor(0.0f, 0.0f, 0.0f)),
        "check 6 setup: the blocker leaves the occluded reference exactly black (no ambient term)");
  check(!colorNear(withoutOccluder.Ci, GMANColor(0.0f, 0.0f, 0.0f), kTol),
        "check 6 setup: the same hit is clearly lit once the occluder is dropped");

  check(colorNear(traced, withOccluder.Ci, kTol),
        "check 6: trace()'s nested shade() call applies the occluder, matching the shadowed reference");
  check(!colorNear(traced, withoutOccluder.Ci, kTol),
        "check 6: trace()'s result does not match the unshadowed reference");
}

// The renderer-path check: a mutation leaving hitSurfacePoint's own
// surfaceMagnitude at 0 must fail this. A radius-1000 sphere placed so its
// hits sit at max|P| ~ 5 (M ~ 2005, the large-primitive-row fixture's own
// placement), lit from a steep graze so N.L stays small and positive --
// the case most sensitive to a wrong (too small) magnitude. Every lit hit,
// traced through a real GMANRayOccluder via GMANRayTracer::trace, must
// return the same colour gman::shade gives the same hit with no occluder
// at all: the sphere is the scene's only primitive, so a correct offset
// leaves the occluder nothing to shadow.
void checkLargeSphereRendererPathAppliesMagnitude() {
  const auto radius = 1000.0f;
  const auto centreZ = radius + 5.0f;
  auto builder = gman::WorldBuilder();
  auto sphereOwner = sphereAt(radius, 0.0f, 0.0f, centreZ);
  auto* const sphere = sphereOwner.get();
  auto shader = LambertianTestShader();
  auto appearance = gman::Appearance();
  appearance.shader = asAppearanceShader(shader);
  appearance.Cs = GMANColor(0.8f, 0.3f, 0.2f);
  appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);

  // 87 degrees off the near pole's own normal -- a strongly grazing
  // shadow ray, the case selfshadowsweep_test.cpp's own large-primitive
  // row uses too.
  const auto grazeAngle = GMANRadians(87.0f);
  const auto towardLight = GMANVector((RtFloat)std::sin(grazeAngle), 0.0f, (RtFloat)-std::cos(grazeAngle));
  const auto light = GMANLight(GMAN_LIGHT_DISTANT, GMANColor(1.0f, 1.0f, 1.0f), GMANPoint(),
                               GMANVector(-towardLight.getX(), -towardLight.getY(), -towardLight.getZ()));
  appearance.lights = {&light};
  sphere->setAppearance(appearance);
  builder.add(std::move(sphereOwner));

  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  const auto cameraToWorld = GMANMatrix4();
  const auto background = GMANColor(1.0f, 1.0f, 0.0f); // unreached: every sampled ray hits the sphere
  const auto tracer = GMANRayTracer(bvh, occluder, cameraToWorld, background, 0);

  const auto p0 = GMANPoint(0.0f, 0.0f, 0.0f);
  constexpr auto kThetaSteps = 36;
  constexpr auto kConeSteps = 12;
  // Keeps every sampled hit's own max|P| close to 5, the large-primitive
  // row's own reasoning.
  constexpr RtFloat kMaxConeAngle = (RtFloat)0.05;

  auto checked = 0;
  auto mismatched = 0;
  for (auto ti = 0; ti < kThetaSteps; ++ti) {
    const auto theta = (RtFloat)ti / (RtFloat)kThetaSteps * 2.0f * std::numbers::pi_v<RtFloat>;
    for (auto ci = 1; ci <= kConeSteps; ++ci) {
      const auto phi = (RtFloat)ci / (RtFloat)kConeSteps * kMaxConeAngle;
      const auto r0 = GMANVector((RtFloat)(std::sin(phi) * std::cos(theta)), (RtFloat)(std::sin(phi) * std::sin(theta)),
                                 (RtFloat)std::cos(phi));
      auto hit = GMANHit();
      if (!sphere->intersect(GMANRay(p0, r0), hit)) {
        continue;
      }
      ++checked;

      // Ng == zero: p0 is a free camera-space point, not on any surface
      // (GMANRayTracer::trace's own contract), so this offsets nothing.
      const auto traced = tracer.trace(p0, r0, GMANVector(), 0.0f, gman::kWhite);

      const auto point = surfacePointFromHit(hit, r0, p0);
      const auto withoutOccluder = gman::shade(sphere->getAppearance(), point, cameraToWorld, nullptr, nullptr);
      if (!colorNear(traced, withoutOccluder.Ci, kTol)) {
        ++mismatched;
      }
    }
  }

  check(checked >= 40, "renderer-path check: enough hits were gathered to trust a zero count");
  check(mismatched == 0,
        "renderer-path check: every traced hit through a real occluder matches the same shading with none, "
        "the only primitive being the sphere itself (" +
            std::to_string(mismatched) + "/" + std::to_string(checked) + " mismatched)");
}

// Check 7: a GMANRayTracer bound to an indirect-light pass answering c
// traces into an AmbientTestShader sphere (Cs = Os = 1, no light bound,
// so Ci is indirectDiffuse() alone) and returns exactly c above the same
// trace with no pass bound -- the primary-hit wiring GMANRayTracer::trace's
// own gman::shade call carries.
void checkIndirectPassReachesPrimaryHit() {
  auto builder = gman::WorldBuilder();
  auto sphere = sphereAt(1.0f, 0.0f, 0.0f, 5.0f);
  auto shader = AmbientTestShader();
  auto appearance = gman::Appearance();
  appearance.shader = asAppearanceShader(shader);
  appearance.Cs = GMANColor(1.0f, 1.0f, 1.0f);
  appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  sphere->setAppearance(appearance);
  builder.add(std::move(sphere));

  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  const auto cameraToWorld = GMANMatrix4();
  const auto background = GMANColor(0.1f, 0.1f, 0.1f);
  const auto c = GMANColor(0.05f, 0.07f, 0.09f);
  const auto pass = ConstantIndirectPassFixture(c);

  const auto unbound = GMANRayTracer(bvh, occluder, cameraToWorld, background, 0);
  const auto bound = GMANRayTracer(bvh, occluder, cameraToWorld, background, 0, &pass);

  const auto p0 = GMANPoint(0.0f, 0.0f, 0.0f);
  const auto r0 = GMANVector(0.0f, 0.0f, 1.0f);
  const auto unboundResult = unbound.trace(p0, r0, GMANVector(), 0.0f, gman::kWhite);
  const auto boundResult = bound.trace(p0, r0, GMANVector(), 0.0f, gman::kWhite);

  const auto delta = boundResult - unboundResult;
  check(colorNear(delta, c, kIndirectPassTol),
        "check 7: a primary hit through a bound indirect-light pass differs from the unbound trace by exactly c");
}

// Check 8: a mirror hit's own reflected ray, cast by GMANRayTracer::trace's
// child tracer, reaches a second sphere -- proof the pass reaches through
// the child tracer, not only the depth-0 one: the far sphere's
// AmbientTestShader shifts its hit by exactly c. The reflection direction is
// computed the same way GMANReflect does (gmanslapi.cpp), and the second
// sphere is placed exactly along it, so the geometry needs no
// hand-solved placement.
void checkIndirectPassReachesChildTracer() {
  // A throwaway probe, outside every world, purely to find
  // where the primary ray will hit the mirror sphere before the real
  // fixture below is built around that hit.
  const auto mirrorProbe = std::unique_ptr<GMANRaySphere>(sphereAt(1.0f, 0.3f, 0.0f, 5.0f));
  const auto p0 = GMANPoint(0.0f, 0.0f, 0.0f);
  const auto r0 = GMANVector(0.0f, 0.0f, 1.0f);
  const auto primaryRay = GMANRay(p0, r0);
  auto mirrorHit = GMANHit();
  check(mirrorProbe->intersect(primaryRay, mirrorHit), "check 8 setup: the primary ray hits the mirror sphere");

  const auto n = GMANVector(mirrorHit.normal.getX(), mirrorHit.normal.getY(), mirrorHit.normal.getZ());
  auto reflected = r0 - n * (r0.dot(n) * 2.0f);
  reflected = gman::normalized(reflected).value_or(reflected);

  const auto farDistance = 8.0f;
  const auto farRadius = 2.0f;
  const auto farCentre = GMANPoint(mirrorHit.point.getX() + reflected.getX() * farDistance,
                                   mirrorHit.point.getY() + reflected.getY() * farDistance,
                                   mirrorHit.point.getZ() + reflected.getZ() * farDistance);

  auto builder = gman::WorldBuilder();
  auto mirrorSphere = sphereAt(1.0f, 0.3f, 0.0f, 5.0f);
  auto mirrorShader = PerfectMirrorShader();
  auto mirrorAppearance = gman::Appearance();
  mirrorAppearance.shader = asAppearanceShader(mirrorShader);
  mirrorAppearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  mirrorSphere->setAppearance(mirrorAppearance);
  builder.add(std::move(mirrorSphere));

  auto farSphere = sphereAt(farRadius, farCentre.getX(), farCentre.getY(), farCentre.getZ());
  auto farShader = AmbientTestShader();
  auto farAppearance = gman::Appearance();
  farAppearance.shader = asAppearanceShader(farShader);
  farAppearance.Cs = GMANColor(1.0f, 1.0f, 1.0f);
  farAppearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  farSphere->setAppearance(farAppearance);
  builder.add(std::move(farSphere));

  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  const auto cameraToWorld = GMANMatrix4();
  const auto background = GMANColor(0.1f, 0.1f, 0.1f);
  const auto c = GMANColor(0.05f, 0.07f, 0.09f);
  const auto pass = ConstantIndirectPassFixture(c);

  const auto unbound = GMANRayTracer(bvh, occluder, cameraToWorld, background, 0);
  const auto bound = GMANRayTracer(bvh, occluder, cameraToWorld, background, 0, &pass);

  const auto unboundResult = unbound.trace(p0, r0, GMANVector(), 0.0f, gman::kWhite);
  const auto boundResult = bound.trace(p0, r0, GMANVector(), 0.0f, gman::kWhite);

  const auto delta = boundResult - unboundResult;
  check(colorNear(delta, c, kIndirectPassTol),
        "check 8: a mirror's reflected hit, shaded by the child tracer, differs by exactly c -- the pass reaches "
        "through the child tracer");
}

// Check 9: a layer of Os 0.5 and colour C before an opaque wall of colour W
// returns C + 0.5 W: the layer passes half of what lies behind it.
void checkPartlyOpaqueLayerShowsWallBehind() {
  const auto layerColor = GMANColor(0.3f, 0.2f, 0.1f);
  const auto wallColor = GMANColor(0.2f, 0.4f, 0.6f);
  auto layerShader = FixedColorShader(layerColor);
  auto wallShader = FixedColorShader(wallColor);
  auto stack = LayerStack();
  stack.addLayer(kFirstLayerZ, layerShader, GMANColor(0.5f, 0.5f, 0.5f));
  stack.addLayer(kFirstLayerZ + kLayerSpacing, wallShader, GMANColor(1.0f, 1.0f, 1.0f));

  const auto traced = stack.trace(GMANColor(0.1f, 0.1f, 0.1f));
  const auto expected = sum(layerColor, channelScaled(GMANColor(0.5f, 0.5f, 0.5f), wallColor));
  check(colorNear(traced, expected, kTol), "check 9: a layer of Os 0.5 before an opaque wall returns C + 0.5 W");
}

// Check 10: the same layer over a miss returns C + 0.5 background: the
// ray that leaves the scene reads the layer over the background a miss
// returns.
void checkPartlyOpaqueLayerOverBackground() {
  const auto layerColor = GMANColor(0.3f, 0.2f, 0.1f);
  const auto background = GMANColor(0.1f, 0.5f, 0.9f);
  auto layerShader = FixedColorShader(layerColor);
  auto stack = LayerStack();
  stack.addLayer(kFirstLayerZ, layerShader, GMANColor(0.5f, 0.5f, 0.5f));

  const auto traced = stack.trace(background);
  const auto expected = sum(layerColor, channelScaled(GMANColor(0.5f, 0.5f, 0.5f), background));
  check(colorNear(traced, expected, kTol), "check 10: a layer of Os 0.5 over a miss returns C + 0.5 background");
}

// Check 10b: a stack traces the same answer every time it is asked.
void checkLayerStackTracesRepeatedly() {
  const auto layerColor = GMANColor(0.3f, 0.2f, 0.1f);
  const auto background = GMANColor(0.1f, 0.5f, 0.9f);
  auto layerShader = FixedColorShader(layerColor);
  auto stack = LayerStack();
  stack.addLayer(kFirstLayerZ, layerShader, GMANColor(0.5f, 0.5f, 0.5f));

  const auto first = stack.trace(background);
  const auto second = stack.trace(background);
  check(colorNear(second, first, kTol), "check 10b: a second trace of one layer stack returns what the first did");
}

// Check 11: a layer of per-channel Os (0.5, 0.25, 0.75) before the wall
// returns C + (0.5, 0.75, 0.25) W channel by channel.
void checkPerChannelOpacityComposites() {
  const auto layerColor = GMANColor(0.3f, 0.2f, 0.1f);
  const auto wallColor = GMANColor(0.2f, 0.4f, 0.6f);
  const auto passed = GMANColor(0.5f, 0.75f, 0.25f);
  auto layerShader = FixedColorShader(layerColor);
  auto wallShader = FixedColorShader(wallColor);
  auto stack = LayerStack();
  stack.addLayer(kFirstLayerZ, layerShader, GMANColor(0.5f, 0.25f, 0.75f));
  stack.addLayer(kFirstLayerZ + kLayerSpacing, wallShader, GMANColor(1.0f, 1.0f, 1.0f));

  const auto traced = stack.trace(GMANColor(0.1f, 0.1f, 0.1f));
  const auto expected = sum(layerColor, channelScaled(passed, wallColor));
  check(colorNear(traced, expected, kTol),
        "check 11: a layer of per-channel Os (0.5, 0.25, 0.75) returns C + (0.5, 0.75, 0.25) W channel by channel");
}

GMANColor traceThinStack(int layerCount) {
  auto shader = FixedColorShader(GMANColor(0.1f, 0.05f, 0.02f));
  auto stack = LayerStack();
  for (auto layer = 0; layer < layerCount; ++layer) {
    stack.addLayer(kFirstLayerZ + static_cast<RtFloat>(layer) * kLayerSpacing, shader,
                   GMANColor(kThinLayerOpacity, kThinLayerOpacity, kThinLayerOpacity));
  }
  return stack.trace(GMANColor(0.1f, 0.2f, 0.3f));
}

// Check 12: a stack of Os 0.05 layers 20 deep returns what a stack 16 deep
// returns and differs from a stack 8 deep, so trace() composites no more
// than gman::kMaxCompositeLayers layers and no fewer.
void checkTraceObeysLayerCap() {
  const auto shallow = traceThinStack(kShallowStackDepth);
  const auto atCap = traceThinStack(gman::kMaxCompositeLayers);
  const auto deep = traceThinStack(kDeepStackDepth);
  check(colorNear(deep, atCap, kTol), "check 12: a 20-layer stack returns what a 16-layer stack returns");
  check(!colorNear(shallow, atCap, kStackSeparation), "check 12: an 8-layer stack differs from a 16-layer one");
}

// Check 13: a counting shader behind an opaque layer goes unshaded, and
// behind a layer of Os 0.5 is shaded once.
void checkOpaqueLayerStopsTheComposite() {
  const auto white = GMANColor(1.0f, 1.0f, 1.0f);
  auto frontShader = FixedColorShader(GMANColor(0.3f, 0.2f, 0.1f));

  auto behindOpaque = CountingColorShader(GMANColor(0.2f, 0.4f, 0.6f));
  auto opaqueStack = LayerStack();
  opaqueStack.addLayer(kFirstLayerZ, frontShader, white);
  opaqueStack.addLayer(kFirstLayerZ + kLayerSpacing, behindOpaque, white);
  opaqueStack.trace(GMANColor(0.1f, 0.1f, 0.1f));
  check(behindOpaque.computeCiCallCount == 0, "check 13: a shader behind an opaque layer goes unshaded, got " +
                                                  std::to_string(behindOpaque.computeCiCallCount));

  auto behindPartlyOpaque = CountingColorShader(GMANColor(0.2f, 0.4f, 0.6f));
  auto partlyOpaqueStack = LayerStack();
  partlyOpaqueStack.addLayer(kFirstLayerZ, frontShader, GMANColor(0.5f, 0.5f, 0.5f));
  partlyOpaqueStack.addLayer(kFirstLayerZ + kLayerSpacing, behindPartlyOpaque, white);
  partlyOpaqueStack.trace(GMANColor(0.1f, 0.1f, 0.1f));
  check(behindPartlyOpaque.computeCiCallCount == 1, "check 13: a shader behind a layer of Os 0.5 is shaded once, got " +
                                                        std::to_string(behindPartlyOpaque.computeCiCallCount));
}

} // namespace

int main() {
  checkDepthLimitTermination();
  checkEscapeReturnsBackground();
  checkRealHitMatchesDirectShade();
  checkSelfShadowSweepAppliesOffset();
  checkChainEndsByDepthAndWeight();
  checkOneChannelCasts();
  checkTransmissionWeighsTheRay();
  checkRayAtTheDepthLimitPassesGlass();
  checkMirrorAtTheDepthLimit();
  checkCutoffOption();
  checkNestedOccluderShadowsBlocker();
  checkLargeSphereRendererPathAppliesMagnitude();
  checkIndirectPassReachesPrimaryHit();
  checkIndirectPassReachesChildTracer();
  checkPartlyOpaqueLayerShowsWallBehind();
  checkPartlyOpaqueLayerOverBackground();
  checkLayerStackTracesRepeatedly();
  checkPerChannelOpacityComposites();
  checkTraceObeysLayerCap();
  checkOpaqueLayerStopsTheComposite();

  return checkSummary("GMANRayTracer: depth-limit termination, background on miss, single-hit shading matches "
                      "gman::shade, self-shadow swept clean, chains ended by weight and depth, the nested "
                      "shade() call applies the occluder, a bound indirect-light pass reaches both a primary "
                      "hit and a child tracer's own reflected hit, and partly opaque layers composite front to "
                      "back over the background up to the layer cap");
}
