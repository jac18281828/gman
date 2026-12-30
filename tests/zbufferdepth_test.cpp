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

#include <utility>

#include "check.h"
#include "gmanattributes.h"
#include "gmanframebuffer.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanparameterlist.h"
#include "gmanprimitivefactory.h"
#include "gmanreal.h"
#include "gmanvsperspective.h"
#include "gmanworld.h"
#include "gmanzbufferrenderer.h"
#include "maketransform.h"
#include "ri.h"

namespace {

constexpr int kRes = 41;
constexpr RtFloat kNearDistance = 5.0f;
constexpr RtFloat kFarDistance = 8.0f;

struct Depths {
  gman::Real centre;
  gman::Real corner;
};

Depths renderDiskAt(GMANZBufferRenderer& renderer, RtFloat distance) {
  auto options = GMANOptions();
  options.setFormat(kRes, kRes, 1.0);
  options.setPixelSamples(1.0, 1.0);

  auto screenWindow = GMANOptions::ScreenWindowStruct();
  screenWindow.left = -1.0;
  screenWindow.right = 1.0;
  screenWindow.bottom = -1.0;
  screenWindow.top = 1.0;
  auto viewingSys = gman::VSPerspective(kRes, kRes, screenWindow, GMANMatrix4(), 90.0, 0.5, 50.0);

  auto place = GMANMatrix4();
  place = place * gman::trans<RtFloat>(0.0, 0.0, distance);
  auto attr = GMANAttributes();
  auto builder = gman::WorldBuilder();
  builder.add(renderer.getPrimitiveFactory()->getRSDisk(0.0, 1.0, 360.0, GMANParameterList(), options, attr,
                                                        makeTransform(place)));

  auto frameBuffer = GMANFrameBuffer(kRes, kRes, options.getBackground());
  const auto world = std::move(builder).freeze();
  renderer.render(world, &frameBuffer, &viewingSys, options, attr);

  return {renderer.getDepth(kRes / 2, kRes / 2), renderer.getDepth(0, 0)};
}

} // namespace

int main() {
  auto renderer = GMANZBufferRenderer();

  const auto nearFrame = renderDiskAt(renderer, kNearDistance);
  check(nearFrame.centre < RI_INFINITY, "first frame: the disk sets the centre depth");
  check(nearFrame.corner == RI_INFINITY, "first frame: a corner the disk misses keeps RI_INFINITY");

  const auto farFrame = renderDiskAt(renderer, kFarDistance);
  check(farFrame.centre < RI_INFINITY, "second frame: the disk sets the centre depth");
  check(farFrame.corner == RI_INFINITY, "second frame: a corner the disk misses keeps RI_INFINITY");
  check(farFrame.centre > nearFrame.centre, "the farther disk gives the greater centre depth");

  return checkSummary("GMANZBufferRenderer::getDepth answers after render()");
}
