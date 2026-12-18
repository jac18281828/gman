/* SPDX-License-Identifier: LGPL-2.1-or-later */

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
 * A texture wrap name matches without regard to ASCII case, both as the
 * swrap and twrap argument of gman::makeTexture and as the recorded
 * "<swrap>,<twrap>" tag of a texture file, on the checker
 * tests/checkertexture.h writes (row 0: red, green; row 1: blue, white).
 * Periodic in s wraps 1.25 to red; black in t makes 1.5 black; an unreadable
 * tag falls back to clamp, which holds the right edge, green.
 */

#include <cmath>
#include <string>

#include "check.h"
#include "checkertexture.h"
#include "gmancolor.h"
#include "gmantexture.h"
#include "ri.h"

namespace {

constexpr RtFloat Tolerance = 1e-4f;
constexpr RtFloat BeyondRightEdge = 1.25f;
constexpr RtFloat BeyondBottomEdge = 1.5f;
constexpr RtFloat TopRowT = 0.25f;
constexpr RtFloat LeftColumnS = 0.25f;

bool isColor(GMANColor const& got, RtFloat red, RtFloat green, RtFloat blue) {
  return std::fabs(got.getRed() - red) <= Tolerance && std::fabs(got.getGreen() - green) <= Tolerance &&
         std::fabs(got.getBlue() - blue) <= Tolerance;
}

void checkPeriodicThenBlack(std::string const& texture, std::string const& label) {
  auto& cache = gman::textureCache();
  check(isColor(cache.sample(texture, BeyondRightEdge, TopRowT), 1.0f, 0.0f, 0.0f),
        label + ": s past the right edge wraps periodically to red");
  check(isColor(cache.sample(texture, LeftColumnS, BeyondBottomEdge), 0.0f, 0.0f, 0.0f),
        label + ": t past the bottom edge is black");
}

void checkRecordedTag() {
  const auto texture = std::string("wrapcase_tag.tif");
  check(writeCheckerTexture(texture, "PERIODIC", "Black"), texture + " writes with the tag \"PERIODIC,Black\"");
  checkPeriodicThenBlack(texture, "recorded tag \"PERIODIC,Black\"");
}

void checkUnreadableTag() {
  const auto texture = std::string("wrapcase_unreadable.tif");
  check(writeCheckerTexture(texture, "PERIODICS", "Black"), texture + " writes with the tag \"PERIODICS,Black\"");
  check(isColor(gman::textureCache().sample(texture, BeyondRightEdge, TopRowT), 0.0f, 1.0f, 0.0f),
        "unreadable tag \"PERIODICS,Black\": s past the right edge clamps to green");
}

void checkMakeTexture() {
  const auto picture = std::string("wrapcase_picture.tif");
  const auto texture = std::string("wrapcase_made.tex");
  check(writeCheckerTexture(picture), picture + " writes");
  check(gman::makeTexture(picture.c_str(), texture.c_str(), "Periodic", "BLACK"),
        "makeTexture(\"Periodic\", \"BLACK\") succeeds");
  checkPeriodicThenBlack(texture, "made with \"Periodic\", \"BLACK\"");

  const auto longer = std::string("wrapcase_longer.tex");
  check(!gman::makeTexture(picture.c_str(), longer.c_str(), "PERIODICS", "black"),
        "makeTexture(\"PERIODICS\", \"black\"): a longer name is no wrap mode");
  const auto shorter = std::string("wrapcase_shorter.tex");
  check(!gman::makeTexture(picture.c_str(), shorter.c_str(), "periodic", "BLAC"),
        "makeTexture(\"periodic\", \"BLAC\"): a shorter name is no wrap mode");
}

} // namespace

int main() {
  checkRecordedTag();
  checkUnreadableTag();
  checkMakeTexture();

  return checkSummary("a texture wrap name matches without regard to ASCII case");
}
