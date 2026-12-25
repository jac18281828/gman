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

#pragma once

/*
 * The floor of pathtracerscene.h under lamps and dome lights behind glass,
 * shared by the tests of light through glass. Every light is gray, so a
 * render is read from its red channel.
 */

#include <cmath>
#include <cstddef>
#include <functional>
#include <memory>
#include <numeric>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanattributes.h"
#include "gmanframebuffer.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpathtracerenderer.h"
#include "gmanpoint.h"
#include "gmanraydisk.h"
#include "gmanraypolygon.h"
#include "gmanraysphere.h"
#include "gmanreal.h"
#include "gmanshading.h"
#include "gmantransform.h"
#include "gmanvector.h"
#include "gmanvsperspective.h"
#include "gmanworld.h"
#include "maketransform.h"
#include "pathtracerlobeshader.h"
#include "pathtracerscene.h"
#include "ri.h"
#include "taggedmesh.h"

namespace glasstest {

inline constexpr int kGlassRes = 41;

using Build = std::function<void(gman::WorldBuilder&)>;

inline gman::Appearance emitting(GMANLight const& light, gman::Real os = 1.0f) {
  auto appearance = gman::Appearance();
  appearance.areaLight = &light;
  appearance.Cs = GMANColor(0.0f, 0.0f, 0.0f);
  appearance.Os = GMANColor(os, os, os);
  return appearance;
}

inline GMANTransform placedAt(GMANPoint const& centre) {
  auto place = GMANMatrix4();
  place = place * gman::trans<gman::Real>(centre.getX(), centre.getY(), centre.getZ());
  return makeTransform(place);
}

// A disk in the plane z = centre.z, emitting toward -z.
inline void addDiskLamp(gman::WorldBuilder& builder, gman::Appearance const& appearance, GMANPoint const& centre,
                        gman::Real radius) {
  auto disk = gman::make<GMANRayDisk>(0.0f, radius, 360.0f, GMANParameterList(), placedAt(centre));
  disk->setAppearance(appearance);
  builder.add(std::move(disk));
}

inline void addSphereAt(gman::WorldBuilder& builder, gman::Appearance const& appearance, GMANPoint const& centre,
                        gman::Real radius) {
  auto sphere = gman::make<GMANRaySphere>(radius, -radius, radius, 360.0f, GMANParameterList(), placedAt(centre));
  sphere->setAppearance(appearance);
  builder.add(std::move(sphere));
}

// A square mesh of half extent half in the plane z = centre.z, emitting toward
// -z.
inline void addPolygonLamp(gman::WorldBuilder& builder, gman::Appearance const& appearance, GMANPoint const& centre,
                           gman::Real half) {
  const auto x = centre.getX();
  const auto y = centre.getY();
  const auto z = centre.getZ();
  builder.add(taggedmesh::buildTaggedMesh(
      {taggedmesh::solidFace({GMANPoint(x - half, y - half, z), GMANPoint(x - half, y + half, z),
                              GMANPoint(x + half, y + half, z), GMANPoint(x + half, y - half, z)})},
      appearance));
}

inline void addSquare(gman::WorldBuilder& builder, gman::Appearance const& appearance,
                      std::vector<GMANPoint> const& loop) {
  auto polygon = gman::make<GMANRayPolygon>(loop, GMANParameterList());
  polygon->setAppearance(appearance);
  builder.add(std::move(polygon));
}

// count panes across z, between the floor and a lamp beyond it.
inline void addUprightPanes(gman::WorldBuilder& builder, gman::Appearance const& appearance, int count) {
  for (auto i = 0; i < count; ++i) {
    const auto z = 17.5f + 0.5f * static_cast<gman::Real>(i);
    addSquare(builder, appearance,
              {GMANPoint(-100.0f, -50.0f, z), GMANPoint(-100.0f, 100.0f, z), GMANPoint(100.0f, 100.0f, z),
               GMANPoint(100.0f, -50.0f, z)});
  }
}

// count panes across y, above the camera, between the floor and the sky.
inline void addLevelPanes(gman::WorldBuilder& builder, gman::Appearance const& appearance, int count) {
  for (auto i = 0; i < count; ++i) {
    const auto y = 1.0f + static_cast<gman::Real>(i);
    addSquare(builder, appearance,
              {GMANPoint(-500.0f, y, -500.0f), GMANPoint(-500.0f, y, 500.0f), GMANPoint(500.0f, y, 500.0f),
               GMANPoint(500.0f, y, -500.0f)});
  }
}

struct FloorRender {
  gman::Appearance floor;
  Build others;
  int samples;
  bool misEnabled = true;
};

inline gman::VSPerspective glassCamera() {
  return gman::VSPerspective(kGlassRes, kGlassRes, squareScreenWindow(), GMANMatrix4(), 90.0f, 0.5f, 50.0f);
}

// The red channel of every pixel wholly on the floor, clear of its edges.
inline std::vector<double> renderFloor(FloorRender const& scene) {
  auto options = GMANOptions();
  options.setFormat(kGlassRes, kGlassRes, 1.0f);
  options.setPixelSamples(1.0f, 1.0f);
  options.setPixelFilter(RiBoxFilter, 1.0f, 1.0f);
  options.setPathtracerSamples(scene.samples);
  options.setBackground(GMANColor(0.0f, 0.0f, 0.0f));

  auto viewingSys = glassCamera();
  auto renderer = GMANPathtraceRenderer();
  renderer.setMultipleImportanceSampling(scene.misEnabled);

  auto builder = gman::WorldBuilder();
  auto floor = buildFloor();
  floor->setAppearance(scene.floor);
  builder.add(std::move(floor));
  scene.others(builder);

  auto frameBuffer = GMANFrameBuffer(kGlassRes, kGlassRes, options.getBackground());
  const auto attr = GMANAttributes();
  const auto world = std::move(builder).freeze();
  renderer.render(world, &frameBuffer, &viewingSys, options, attr);
  check(renderer.droppedPathCount() == 0, "glass floor: droppedPathCount() is 0");

  auto block = std::vector<double>();
  for (auto py = 0; py < kGlassRes; ++py) {
    for (auto px = 0; px < kGlassRes; ++px) {
      if (pixelMeasured(viewingSys, px, py)) {
        block.push_back(channel(frameBuffer.getPixel(px, py), 0));
      }
    }
  }
  return block;
}

inline double blockMean(std::vector<double> const& block) {
  return std::accumulate(block.begin(), block.end(), 0.0) / static_cast<double>(block.size());
}

inline double rmsError(std::vector<double> const& block, std::vector<double> const& reference) {
  auto sum = 0.0;
  for (auto i = std::size_t{0}; i < block.size(); ++i) {
    sum += (block[i] - reference[i]) * (block[i] - reference[i]);
  }
  return std::sqrt(sum / static_cast<double>(block.size()));
}

} // namespace glasstest
