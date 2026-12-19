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
 * tests/rib/backlit_specular_behind.rib, backlit_specular_front.rib and
 * backlit_specular_area.rib light a two-sided plastic plane with Ks 1 from
 * behind it, from in front of it and by an area light behind it. The centre
 * of the plane reads black lit from behind, by a point light or under
 * gmanraytracer an area light, and above black lit from in front, under
 * gmanraytracer and gmanzbuffer alike. gmanzbuffer drops area lights from
 * shading, so it has no area fixture.
 */

#include <cstdio>
#include <string>

#include "centremean.h"
#include "check.h"

namespace {

constexpr auto kRayTracerFlag = "gmanraytracer";

bool black(translucenttest::ChannelMean const& mean) {
  return !(mean.red > 0.0) && !(mean.green > 0.0) && !(mean.blue > 0.0);
}

bool lit(translucenttest::ChannelMean const& mean) { return mean.red > 0.0 && mean.green > 0.0 && mean.blue > 0.0; }

void checkCentre(std::string const& gman, std::string const& rendererFlag, std::string const& ribDir,
                 std::string const& name, bool expectLit, std::string const& what) {
  const auto render = translucenttest::renderFixture(gman, rendererFlag, ribDir, name);
  if (!render.image.ok) {
    return;
  }
  const auto actual = translucenttest::centreMean(render.image);
  check(expectLit ? lit(actual) : black(actual), rendererFlag + ": " + what + " reads " +
                                                     translucenttest::describe(actual) + ", expected " +
                                                     (expectLit ? "above 0 in every channel" : "0 in every channel"));
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 4) {
    std::fprintf(stderr, "usage: %s <gman-binary> <renderer-flag> <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto rendererFlag = std::string(argv[2]);
  const auto ribDir = std::string(argv[3]);

  checkCentre(gman, rendererFlag, ribDir, "backlit_specular_behind", false, "a plane lit by a point light behind it");
  checkCentre(gman, rendererFlag, ribDir, "backlit_specular_front", true,
              "a plane lit by a point light in front of it");
  if (rendererFlag == kRayTracerFlag) {
    checkCentre(gman, rendererFlag, ribDir, "backlit_specular_area", false, "a plane lit by an area light behind it");
  }

  return checkSummary(
      ("a plastic plane has no highlight from a light behind it and a highlight from a light in front under " +
       rendererFlag)
          .c_str());
}
