/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
 *
 * Author: John Cairns <john@2ad.com>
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

#include "gmanattributes.h"
#include "gmanframebuffer.h"
#include "gmanloadable.h"
#include "gmanloadablerenderer.h"
#include "gmanoptions.h"
#include "gmanprimitivefactory.h"
#include "gmanreal.h"
#include "gmanrenderer.h"
#include "gmanviewingsystem.h"
#include "gmanworld.h"
#include "ri.h"

namespace {

constexpr auto kLoadRendererFncName = "GMANLoadRenderer";

} // namespace

/*
 * RenderMan API GMANLoadableRenderer
 *
 */

// default constructor
GMANLoadableRenderer::GMANLoadableRenderer(const char* path) : GMANRenderer(), GMANLoadable(path), renderer(nullptr) {

  LoadRendererFnc loadRenderer = (LoadRendererFnc)loadSymbol(kLoadRendererFncName);

  if (loadRenderer == nullptr) {
    throw(GMANError(RIE_SYSTEM, RIE_SEVERE, "Loadable module missing renderer."));
  }

  renderer = loadRenderer();

  if (renderer == nullptr) {
    throw(GMANError(RIE_SYSTEM, RIE_SEVERE, "Loadable module missing renderer."));
  }
};

// default destructor
GMANLoadableRenderer::~GMANLoadableRenderer() = default;

/*
 * Default rendering interface.
 *
 * A renderer applies a lighting and environment model to the
 * primitives in world, applies the projection represented
 * by the viewing system, and uses this information to
 * produce a frame buffer with a representation of the environment.
 */
void GMANLoadableRenderer::render(GMANWorld const& world, GMANFrameBuffer* frameBuffer, GMANViewingSystem* viewingSys,
                                  const GMANOptions& options, const GMANAttributes& attributes)

{
  if (renderer) {
    renderer->render(world, frameBuffer, viewingSys, options, attributes);
  } else {
    throw(GMANError(RIE_SYSTEM, RIE_SEVERE, "No renderer available."));
  }
}

GMANPrimitiveFactory* GMANLoadableRenderer::getPrimitiveFactory() { return renderer->getPrimitiveFactory(); }

gman::Real GMANLoadableRenderer::getDepth(int xs, int ys) const { return renderer->getDepth(xs, ys); }
