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
 * The diffuse transmitters that gman::blockerTransmittance, gman::shadowWalk
 * and GMANRayOccluder::walk report, with and without walking past opaque
 * blockers. Disks face along the z axis, on which the receiving point lies at
 * the origin and the light at z = 10. The terminator exit is walked over a mesh
 * of two squares that face the same way.
 */

#include <array>
#include <cmath>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanray.h"
#include "gmanraybvh.h"
#include "gmanraydisk.h"
#include "gmanrayoccluder.h"
#include "gmanrayprimitive.h"
#include "gmanreal.h"
#include "gmanshading.h"
#include "gmansurfaceshader.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "maketransform.h"
#include "ri.h"
#include "shadingtesthelpers.h"
#include "taggedmesh.h"

namespace {

using shadingtest::sameColor;

constexpr gman::Real kIndex = (gman::Real)1.5;
constexpr gman::Real kLightDistance = (gman::Real)10.0;
constexpr gman::Real kDiskTolerance = (gman::Real)0.125;
constexpr auto kThrough = gman::ShadowTransmissionMode::straightThrough;
constexpr auto kDiffuseToo = gman::ShadowTransmissionMode::straightAndDiffuse;
GMANPoint const kReceiver(0.0f, 0.0f, 0.0f);
GMANPoint const kLightPosition(0.0f, 0.0f, kLightDistance);
GMANVector const kTowardLight(0.0f, 0.0f, 1.0f);

enum class Material { diffuseTransmitter, lambert, dielectric };

class StubShader : public GMANSurfaceShader {
public:
  StubShader(Material material, gman::Real opacity) : material(material), opacity(opacity) {}

  GMANColor computeCi(GMANSurfaceEnv const&) const override { return gman::kBlack; }
  GMANColor computeOi(GMANSurfaceEnv const&) const override { return GMANColor(opacity, opacity, opacity); }
  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override {
    auto builder = gman::BSDFBuilder(GMANVector(se.N.getX(), se.N.getY(), se.N.getZ()));
    if (material == Material::diffuseTransmitter) {
      builder.addDiffuseTransmission(GMANColor(0.0f, 0.5f, 0.0f));
    }
    if (material == Material::lambert) {
      builder.addLambert(GMANColor(0.5f, 0.5f, 0.5f));
    }
    if (material == Material::dielectric) {
      builder.addDielectric(gman::kWhite, kIndex);
    }
    return builder.build();
  }

private:
  Material material;
  gman::Real opacity;
};

struct Disk {
  Material material;
  gman::Real opacity;
  gman::Real z;
};

struct Scene {
  GMANWorld world;
  GMANRayBVH bvh;

  Scene(std::string const& name, std::vector<Disk> const& disks) {
    auto builder = gman::WorldBuilder();
    for (auto const& disk : disks) {
      auto identity = GMANMatrix4();
      auto primitive = gman::make<GMANRayDisk>(disk.z, 1.0f, 360.0f, GMANParameterList(), makeTransform(identity));
      auto appearance = gman::Appearance();
      appearance.Os = GMANColor(disk.opacity, disk.opacity, disk.opacity);
      appearance.shader = std::make_shared<StubShader>(disk.material, disk.opacity);
      primitive->setAppearance(appearance);
      builder.add(std::move(primitive));
    }
    world = std::move(builder).freeze();
    bvh.build(world);

    auto tMin = gman::Real{0};
    for (auto const& disk : disks) {
      auto hit = GMANHit();
      auto const* primitive = static_cast<GMANRayPrimitive const*>(nullptr);
      const auto ray = GMANRay(kReceiver, kTowardLight, tMin, RI_INFINITY);
      const auto met = bvh.nearestHit(ray, hit, primitive);
      check(met && std::fabs(hit.point.getZ() - disk.z) <= kDiskTolerance, name + ": the axis meets every disk");
      tMin = disk.z + kDiskTolerance;
    }
  }
};

struct Walk {
  char const* name;
  gman::ShadowWalkResult result;
};

std::array<Walk, 3> threeWalks(GMANRayBVH const& bvh, bool pastOpaque,
                               GMANPrimitive const* terminatorOrigin = nullptr) {
  const auto identity = GMANMatrix4();
  const auto occluder = GMANRayOccluder(bvh, identity);
  const auto delta = gman::shadowWalk(bvh, kReceiver, kTowardLight, kLightDistance, true, kLightPosition, identity,
                                      terminatorOrigin, kThrough, pastOpaque);
  const auto area = gman::shadowWalk(bvh, kReceiver, kTowardLight, kLightDistance, false, kLightPosition, identity,
                                     terminatorOrigin, kThrough, pastOpaque);
  const auto walked = occluder.walk(kReceiver, kTowardLight, GMANVector(), kLightDistance, 0.0f, terminatorOrigin,
                                    kThrough, pastOpaque);
  return {Walk{"delta walk", delta}, Walk{"area walk", area}, Walk{"occluder walk", walked}};
}

struct Row {
  std::string name;
  std::vector<Disk> disks;
  std::optional<gman::Real> v; // absent: between black and white
  gman::Real p;
  bool crosses;
  bool crossesPast;
};

bool answers(std::optional<gman::Real> const& expected, GMANColor const& v) {
  if (expected) {
    return sameColor(v, GMANColor(*expected, *expected, *expected));
  }
  return v.getRed() > 0.0f && v.getRed() < 1.0f && v.getGreen() > 0.0f && v.getGreen() < 1.0f && v.getBlue() > 0.0f &&
         v.getBlue() < 1.0f;
}

void testRow(Row const& row) {
  const auto scene = Scene(row.name, row.disks);
  const auto stopping = threeWalks(scene.bvh, false);
  const auto passing = threeWalks(scene.bvh, true);
  for (auto i = std::size_t{0}; i < stopping.size(); ++i) {
    const auto label = row.name + ", " + stopping[i].name + ": ";
    auto const& stopped = stopping[i].result;
    auto const& passed = passing[i].result;
    check(answers(row.v, stopped.v), label + "v");
    check(sameColor(stopped.p, GMANColor(row.p, row.p, row.p)), label + "p");
    check(stopped.crossedDiffuseTransmitter == row.crosses, label + "crossing");
    check(passed.crossedDiffuseTransmitter == row.crossesPast, label + "crossing past opaque blockers");
    check(sameColor(stopped.v, passed.v) && sameColor(stopped.p, passed.p), label + "pastOpaque keeps v and p");
  }

  const auto occluder = GMANRayOccluder(scene.bvh, GMANMatrix4());
  const auto light = GMANLight(GMAN_LIGHT_POINT, gman::kWhite, kLightPosition, GMANVector());
  const auto walked = occluder.walk(kReceiver, kTowardLight, GMANVector(), kLightDistance, 0.0f, nullptr, kDiffuseToo);
  const auto transmitted = occluder.transmission(light, kReceiver, kTowardLight, GMANVector(), kLightDistance, 0.0f);
  check(sameColor(walked.v, transmitted), row.name + ": the walk's v is transmission");
}

void testTable() {
  constexpr auto transmitter = Material::diffuseTransmitter;
  constexpr auto lambert = Material::lambert;
  const auto rows = std::vector<Row>{
      {"none", {}, 1.0f, 1.0f, false, false},
      {"transmitter at Oi 1", {{transmitter, 1.0f, 3.0f}}, 0.0f, 0.0f, true, true},
      {"transmitter at Oi 0.5", {{transmitter, 0.5f, 3.0f}}, 0.5f, 0.5f, true, true},
      {"transmitter at Oi 0", {{transmitter, 0.0f, 3.0f}}, 1.0f, 1.0f, false, false},
      {"Lambert at Oi 1", {{lambert, 1.0f, 3.0f}}, 0.0f, 0.0f, false, false},
      {"Lambert at Oi 0.5", {{lambert, 0.5f, 3.0f}}, 0.5f, 0.5f, false, false},
      {"dielectric", {{Material::dielectric, 1.0f, 3.0f}}, std::nullopt, 0.0f, false, false},
      {"Lambert then transmitter", {{lambert, 1.0f, 3.0f}, {transmitter, 1.0f, 6.0f}}, 0.0f, 0.0f, false, true},
      {"transmitter past the light", {{lambert, 1.0f, 3.0f}, {transmitter, 1.0f, 13.0f}}, 0.0f, 0.0f, false, false},
  };
  for (auto const& row : rows) {
    testRow(row);
  }
}

void testTransmitterInEveryModeAndOccluder() {
  const auto scene = Scene("transmitter", {{Material::diffuseTransmitter, 1.0f, 3.0f}});
  auto hit = GMANHit();
  auto const* primitive = static_cast<GMANRayPrimitive const*>(nullptr);
  const auto ray = GMANRay(kReceiver, kTowardLight);
  if (!scene.bvh.nearestHit(ray, hit, primitive)) {
    return;
  }
  for (const auto mode : {kThrough, kDiffuseToo}) {
    const auto blocker = gman::blockerTransmittance(ray, hit, primitive->getAppearance(), GMANMatrix4(), mode);
    check(blocker.isDiffuseTransmitter, "blockerTransmittance reports the diffuse transmitter in both modes");
  }

  const auto occluder = GMANRayOccluder(scene.bvh, GMANMatrix4());
  const auto walked = occluder.walk(kReceiver, kTowardLight, GMANVector(), kLightDistance, 0.0f, nullptr, kDiffuseToo);
  check(!gman::isBlack(walked.v), "straightAndDiffuse passes light through the diffuse transmitter");
}

void testBvhOnlyOccluderReportsNoCrossing() {
  const auto scene = Scene("bvh only", {{Material::diffuseTransmitter, 0.5f, 3.0f}});
  const auto occluder = GMANRayOccluder(scene.bvh);
  const auto half = GMANColor(0.5f, 0.5f, 0.5f);
  for (const auto pastOpaque : {false, true}) {
    const auto walked =
        occluder.walk(kReceiver, kTowardLight, GMANVector(), kLightDistance, 0.0f, nullptr, kThrough, pastOpaque);
    check(sameColor(walked.v, half) && sameColor(walked.p, half), "bvh only: v and p are 1 - Os");
    check(!walked.crossedDiffuseTransmitter, "bvh only: no crossing");
  }
}

void testNegligibleWalkIsBlack() {
  const auto scene =
      Scene("nearly opaque", {{Material::lambert, 0.998f, 3.0f}, {Material::diffuseTransmitter, 1.0f, 6.0f}});
  for (const auto pastOpaque : {false, true}) {
    const auto walked = threeWalks(scene.bvh, pastOpaque)[2].result;
    check(gman::isBlack(walked.v) && gman::isBlack(walked.p), "negligible walk: v and p are black");
    check(walked.crossedDiffuseTransmitter == pastOpaque, "negligible walk: crossing only past it");
  }
}

taggedmesh::FaceSpec square(gman::Real z) {
  auto face = taggedmesh::solidFace(
      {GMANPoint(-2.0f, -2.0f, z), GMANPoint(2.0f, -2.0f, z), GMANPoint(2.0f, 2.0f, z), GMANPoint(-2.0f, 2.0f, z)});
  face.vertexNormals = std::vector<GMANVector>(4, kTowardLight);
  return face;
}

void testTerminatorExit() {
  auto appearance = gman::Appearance();
  appearance.shader = std::make_shared<StubShader>(Material::diffuseTransmitter, 1.0f);
  auto mesh = taggedmesh::buildTaggedMesh({square(-1.0f), square(1.0f)}, appearance);
  auto const& origin = mesh->getFace(0);
  auto builder = gman::WorldBuilder();
  builder.add(std::move(mesh));
  const auto world = std::move(builder).freeze();
  auto bvh = GMANRayBVH();
  bvh.build(world);
  for (auto const& walk : threeWalks(bvh, false)) {
    check(walk.result.crossedDiffuseTransmitter, std::string(walk.name) + ": the square ahead is a transmitter");
  }
  for (auto const& walk : threeWalks(bvh, false, &origin)) {
    check(sameColor(walk.result.v, gman::kWhite) && !walk.result.crossedDiffuseTransmitter,
          std::string(walk.name) + ": the terminator exit reports nothing");
  }
}

std::vector<Disk> stack(Disk const& first, Material rest, gman::Real restOpacity, Material last) {
  auto disks = std::vector<Disk>{first};
  for (auto i = 1; i < gman::kMaxCompositeLayers; ++i) {
    disks.push_back({rest, restOpacity, first.z + (gman::Real)0.25 * (gman::Real)i});
  }
  disks.push_back({last, restOpacity, (gman::Real)8.0});
  return disks;
}

void testLayerCap() {
  constexpr auto transmitter = Material::diffuseTransmitter;
  const auto clear =
      Scene("crossing before the cap", stack({transmitter, 0.5f, 1.0f}, Material::lambert, 0.0f, Material::lambert));
  for (auto const& walk : threeWalks(clear.bvh, false)) {
    check(walk.result.crossedDiffuseTransmitter, std::string(walk.name) + ": the crossing stands past the cap");
  }

  const auto opaque =
      Scene("transmitter past the cap", stack({Material::lambert, 1.0f, 1.0f}, Material::lambert, 1.0f, transmitter));
  for (auto const& walk : threeWalks(opaque.bvh, true)) {
    check(!walk.result.crossedDiffuseTransmitter, std::string(walk.name) + ": past opaque blockers ends at the cap");
  }
}

} // namespace

int main() {
  testTable();
  testTransmitterInEveryModeAndOccluder();
  testBvhOnlyOccluderReportsNoCrossing();
  testNegligibleWalkIsBlack();
  testTerminatorExit();
  testLayerCap();

  return checkSummary("shadow walks: the diffuse transmitters they cross");
}
