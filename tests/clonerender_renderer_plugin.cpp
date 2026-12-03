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
 * Test-only renderer that renders a clone of its world through another
 * renderer. The environment variable GMAN_CLONE_RENDERER names that renderer
 * as `gman -r` does, and the plugin loads it as lib<name>.so; a missing or
 * unloadable name throws GMANError at RIE_SEVERE. Its primitive factory and
 * depth are the loaded renderer's. render() clones the world it receives,
 * clones that clone, destroys the first clone, freezes the second and renders
 * the second, so the loaded renderer draws a clone two generations from the
 * scene after its own source has died.
 */

#include <cstdlib>
#include <string>
#include <utility>

#include "gmanerror.h"
#include "gmanloadable.h"
#include "gmanloadablerenderer.h"
#include "gmanrenderer.h"
#include "gmanworld.h"
#include "ri.h"

namespace {

char const* const kRendererVariable = "GMAN_CLONE_RENDERER";

std::string loadedLibraryName() {
  auto const* const name = std::getenv(kRendererVariable);
  if (name == nullptr || *name == '\0') {
    throw GMANError(RIE_SYSTEM, RIE_SEVERE, "GMAN_CLONE_RENDERER names no renderer.");
  }
  return "lib" + std::string(name) + ".so";
}

class CloneRenderer : public GMANRenderer {
public:
  CloneRenderer() : loaded(loadedLibraryName().c_str()) {}

  RtVoid illuminance(RtInt /*i*/, GMANPoint const& /*p*/, GMANVector const& /*axis*/, RtFloat /*angle*/) override {}
  RtVoid illuminate(RtInt /*i*/, GMANPoint const& /*p*/, GMANVector const& /*axis*/, RtFloat /*angle*/) override {}
  RtVoid solar(RtInt /*i*/, GMANVector const& /*axis*/, RtFloat /*angle*/) override {}

  RtFloat getDepth(int xs, int ys) const override { return loaded.getDepth(xs, ys); }

  RtVoid render(GMANWorld const& world, GMANFrameBuffer* frameBuffer, GMANViewingSystem* viewingSys,
                GMANOptions const& options, GMANAttributes const& attributes) override {
    auto secondClone = [&world] {
      const auto firstClone = world.clone();
      return firstClone.clone();
    }();
    secondClone.freeze();
    loaded.render(secondClone, frameBuffer, viewingSys, options, attributes);
  }

  GMANPrimitiveFactory* getPrimitiveFactory(RtVoid) override { return loaded.getPrimitiveFactory(); }

private:
  GMANLoadableRenderer loaded;
};

GMANLoadableObjectInfo loadableInfo = {
    "Clone renderer (test-only)",
    "John Cairns <john@2ad.com>",
    "Test-only: renders a clone of a clone of its world through the renderer GMAN_CLONE_RENDERER names.",
};

} // namespace

extern "C" GMAN_EXPORT GMANLoadableObjectInfo* GMANGetLoadableInfo(void) { return &loadableInfo; }

extern "C" GMAN_EXPORT GMANRenderer* GMANLoadRenderer(void) {
  static auto renderer = CloneRenderer();
  return &renderer;
}
