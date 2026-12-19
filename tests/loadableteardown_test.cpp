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
 * Process exit with three plugin objects alive. The loader cache is built at
 * the first load, inside main, so it is destroyed before anything declared at
 * file scope. Two holders are file-scope objects, filled in main: a surface
 * shader built from the lifetimeprobe plugin and an indirect pass built from
 * the constantindirect plugin. The third is a C API context built from the RIB
 * writer plugin, left open with no RiEnd and freed by the static context in
 * libgman, which is built before the file-scope objects of this test and
 * destroyed after them.
 *
 * The module of each holder stays open until the holder's plugin object is
 * destroyed, so every destructor runs in mapped code. The test passes on a
 * clean exit once the three holders are filled. A holder that released its
 * module early runs a destructor in unmapped code and the process dies.
 */

#include <memory>

#include "check.h"
#include "gmanindirectpass.h"
#include "gmanloadableshader.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanshader.h"
#include "gmantexture.h"
#include "ri.h"

namespace {

std::unique_ptr<GMANLoadableShader> heldShader;
gman::Owned<gman::IndirectPass, gman::Unload<gman::IndirectPass>> heldPass;

} // namespace

int main() {
  auto textures = gman::TextureRegistry();
  heldShader =
      gman::resolveLoadableShader("Surface", "lifetimeprobe", GMANParameterList(), textures, GMANShader::SURFACE);
  check(heldShader != nullptr, "a lifetimeprobe shader is held at exit");

  heldPass = gman::loadIndirectPass("constantindirect");
  check(heldPass != nullptr, "a constantindirect pass is held at exit");

  RiBegin("loadableteardown.rib");
  check(RiGetContext() != RI_NULL, "a RIB writer context is open at exit");

  return checkSummary("loadableteardown: three plugin objects outlive the loader cache");
}
