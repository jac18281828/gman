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
 * PixelScale and isSmoothOnScreen against arcs built by hand, then the first
 * level at which known cages are smooth.
 */

#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanoptions.h"
#include "gmanreal.h"
#include "gmansubdivision.h"
#include "gmansubdivisionscreen.h"
#include "gmanvector.h"
#include "gmanviewingsysteminputs.h"

namespace {

using gman::PixelScale;
using gman::Real;
using gman::SubdivisionArc;
using gman::SubdivisionLevel;
using gman::SubdivisionTags;
using gman::ViewingSystemInputs;
using Faces = std::vector<std::vector<int>>;
using Window = GMANOptions::ScreenWindowStruct;
using Arcs = std::vector<SubdivisionArc>;

constexpr auto kTolerance = Real{1e-3};
// The field of view, in degrees, whose half angle has the tangent 1/2.
constexpr auto kFov = Real{53.130102};
constexpr auto kSquare = Window{Real{-1}, Real{1}, Real{-1}, Real{1}};
constexpr auto kPerspectivePixels = 500;
constexpr auto kOrthographicPixels = 100;
constexpr auto kInfinity = std::numeric_limits<Real>::infinity();
// Errors a tenth of a pixel either side of half.
constexpr auto kFine = Real{0.45};
constexpr auto kCoarse = Real{0.55};

ViewingSystemInputs camera(std::string const& projection, Window const& window, int xres, int yres) {
  return {.projectionName = projection,
          .fov = kFov,
          .fovDefaulted = false,
          .screenWindow = window,
          .clipping = {},
          .xres = xres,
          .yres = yres};
}

// A perspective scale of pixels at a distance of 1.
PixelScale perspective(int pixels) { return PixelScale(camera("perspective", kSquare, pixels, pixels)); }

PixelScale orthographic(int pixels) { return PixelScale(camera("orthographic", kSquare, 2 * pixels, 2 * pixels)); }

// An arc along x about centre, whose middle stands error along y from the middle of its chord.
SubdivisionArc bent(GMANVector const& centre, Real length, Real error) {
  auto const half = GMANVector(length / 2, 0, 0);
  return {centre - half, centre + GMANVector(0, error, 0), centre + half};
}

// An arc of length 1 at depth z, whose error covers pixels under perspective(kPerspectivePixels).
SubdivisionArc offBy(Real pixels, Real z) {
  auto const error = pixels * std::abs(z) / static_cast<Real>(kPerspectivePixels);
  return bent({0, 0, z}, Real{1}, error);
}

bool near(Real a, Real b) { return std::abs(a - b) <= kTolerance; }

bool isSmooth(Arcs const& arcs, PixelScale const& scale) { return gman::isSmoothOnScreen(arcs, scale); }

void checkScales() {
  auto const eye = perspective(kPerspectivePixels);
  check(near(eye.pixelsPerUnit(1), 500) && near(eye.pixelsPerUnit(10), 50), "perspective: the scale falls");
  auto const flat = orthographic(kOrthographicPixels);
  check(near(flat.pixelsPerUnit(1), 100) && near(flat.pixelsPerUnit(10), 100), "orthographic: one scale");
  auto const other = PixelScale(camera("fisheye", kSquare, kPerspectivePixels, kPerspectivePixels));
  check(near(other.pixelsPerUnit(10), 50), "another projection name is perspective");
  auto const mirrored = Window{1, -1, 1, -1};
  auto const backwards = PixelScale(camera("perspective", mirrored, kPerspectivePixels, kPerspectivePixels));
  check(near(backwards.pixelsPerUnit(1), 500), "a mirrored window has the same scale");
  auto negative = camera("perspective", kSquare, kPerspectivePixels, kPerspectivePixels);
  negative.fov = -kFov;
  check(near(PixelScale(negative).pixelsPerUnit(1), 500), "a negative fov has the same scale");
  auto const noWidth = PixelScale(camera("orthographic", Window{1, 1, -1, 1}, 200, 200));
  auto const noHeight = PixelScale(camera("perspective", Window{-1, 1, 1, 1}, 200, 200));
  check(noWidth.pixelsPerUnit(1) == 0 && noHeight.pixelsPerUnit(1) == 0, "a window without area has no scale");
  check(isSmooth({offBy(kCoarse, 10)}, noWidth), "a window of no width shows nothing coarse");
}

// A straight arc and a coarse one that holds share of their length.
Arcs withCoarseShare(Real share) {
  auto const centre = GMANVector(0, 0, 10);
  return {bent(centre, 1 - share, 0), bent(centre, share, Real{0.02})};
}

void checkShare() {
  auto const scale = perspective(kPerspectivePixels);
  check(isSmooth(withCoarseShare(Real{0.005}), scale), "coarse edges of 0.5% of the length are smooth");
  check(!isSmooth(withCoarseShare(Real{0.02}), scale), "coarse edges of 2% of the length are not");
}

void checkLengthNotCount() {
  auto arcs = Arcs{offBy(kCoarse, 10)};
  arcs.insert(arcs.end(), 200, bent({0, 0, 10}, Real{0.01}, 0));
  check(!isSmooth(arcs, perspective(kPerspectivePixels)), "one long coarse edge among many short fine ones");
}

void checkBehindTheEye() {
  auto const scale = perspective(kPerspectivePixels);
  for (auto const z : {Real{10}, Real{-10}}) {
    auto const what = "at z " + std::to_string(z) + ": ";
    check(isSmooth({offBy(kFine, z)}, scale), what + "0.45 pixels is fine");
    check(!isSmooth({offBy(kCoarse, z)}, scale), what + "0.55 pixels is coarse");
  }
}

// An edge of length 100 whose middle passes within 0.12 of the eye is seen from 100, where a pixel is 0.2.
void checkNearTheEye() {
  auto const scale = perspective(kPerspectivePixels);
  auto const centre = GMANVector(0, 0, Real{0.01});
  check(isSmooth({bent(centre, 100, Real{0.09})}, scale), "near the eye: 0.45 pixels at the edge's length is fine");
  check(!isSmooth({bent(centre, 100, Real{0.11})}, scale), "near the eye: 0.55 pixels at the edge's length is coarse");
}

void checkOrthographic() {
  auto const scale = orthographic(kOrthographicPixels);
  for (auto const z : {Real{5}, Real{500}}) {
    auto const what = "orthographic at z " + std::to_string(z) + ": ";
    check(isSmooth({bent({0, 0, z}, 1, Real{0.0045})}, scale), what + "0.45 pixels is fine");
    check(!isSmooth({bent({0, 0, z}, 1, Real{0.0055})}, scale), what + "0.55 pixels is coarse");
  }
}

// Pixels of 100 to a unit along one axis and 250 along the other.
void checkFinerAxis() {
  for (auto const& [xres, yres] : {std::pair{200, 500}, std::pair{500, 200}}) {
    auto const scale = PixelScale(camera("orthographic", kSquare, xres, yres));
    auto const what = std::to_string(xres) + " by " + std::to_string(yres) + ": ";
    check(near(scale.pixelsPerUnit(1), 250), what + "the finer axis sets the scale");
    check(isSmooth({bent({0, 0, 5}, 1, kFine / 250)}, scale), what + "0.45 of a finer pixel is fine");
    check(!isSmooth({bent({0, 0, 5}, 1, kCoarse / 250)}, scale), what + "0.55 of a finer pixel is coarse");
  }
}

// At 1e8 pixels and a distance of 1000, the rounding limit covers about 48 pixels.
void checkRounding() {
  constexpr auto kHalfWindow = Real{5e-6};
  auto const window = Window{-kHalfWindow, kHalfWindow, -kHalfWindow, kHalfWindow};
  auto const scale = PixelScale(camera("perspective", window, kPerspectivePixels, kPerspectivePixels));
  auto const limit = 4 * std::numeric_limits<Real>::epsilon() * 1000;
  auto const centre = GMANVector(0, 0, 1000);
  check(isSmooth({bent(centre, 1, limit * Real{0.8})}, scale), "an error within rounding is fine");
  check(!isSmooth({bent(centre, 1, limit * Real{1.25})}, scale), "an error above rounding is coarse");
}

void checkNoLength() {
  auto const scale = perspective(kPerspectivePixels);
  auto const atEye = SubdivisionArc{};
  check(!isSmooth({atEye, offBy(kCoarse, 10)}, scale), "an edge of no length at the eye is left out");
  auto const loop = SubdivisionArc{{0, 0, 10}, {0, 1, 10}, {0, 0, 10}};
  check(isSmooth({loop, atEye}, scale) && isSmooth({}, scale), "arcs with no length are smooth");
  auto const endless = SubdivisionArc{{0, 0, 10}, {0, 0, 10}, {kInfinity, 0, 10}};
  check(isSmooth({endless}, scale), "an edge to infinity ends the search");
}

struct Cage {
  std::vector<Real> points;
  Faces faces;
};

// The cube of half width 1 about centre.
Cage cubeAt(GMANVector const& centre) {
  auto cage = Cage{{}, {{0, 1, 3, 2}, {4, 6, 7, 5}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 5, 7, 3}}};
  for (auto const x : {Real{-1}, Real{1}}) {
    for (auto const y : {Real{-1}, Real{1}}) {
      for (auto const z : {Real{-1}, Real{1}}) {
        cage.points.insert(cage.points.end(), {centre.getX() + x, centre.getY() + y, centre.getZ() + z});
      }
    }
  }
  return cage;
}

std::optional<SubdivisionLevel> levelOf(Cage const& cage, SubdivisionTags const& tags = {}) {
  auto sizes = std::vector<int>();
  auto indices = std::vector<int>();
  for (auto const& face : cage.faces) {
    sizes.push_back(static_cast<int>(face.size()));
    indices.insert(indices.end(), face.begin(), face.end());
  }
  return SubdivisionLevel::of(cage.points.size() / 3, sizes, indices, tags);
}

// The cage refined steps times.
Cage refinedCage(Cage cage, int steps) {
  auto level = levelOf(cage);
  for (auto step = 0; level && step < steps; ++step) {
    cage.points = level->refineVertex(cage.points, 3);
    level = level->refined();
  }
  cage.faces.clear();
  for (auto f = std::size_t{0}; level && f < level->faceCount(); ++f) {
    cage.faces.emplace_back(level->face(f).begin(), level->face(f).end());
  }
  return cage;
}

// One cage that holds both, apart.
Cage joined(Cage first, Cage const& second) {
  auto const offset = static_cast<int>(first.points.size() / 3);
  first.points.insert(first.points.end(), second.points.begin(), second.points.end());
  for (auto face : second.faces) {
    for (auto& vertex : face) {
      vertex += offset;
    }
    first.faces.push_back(face);
  }
  return first;
}

// The first level, the cage being level 0, that is smooth, up to bound.
std::optional<int> firstSmoothLevel(Cage const& cage, SubdivisionTags const& tags, PixelScale const& scale, int bound) {
  auto level = levelOf(cage, tags);
  auto points = cage.points;
  for (auto step = 0; level && step <= bound; ++step) {
    if (gman::isSmoothOnScreen(level->drawnArcs(points), scale)) {
      return step;
    }
    if (step < bound) {
      points = level->refineVertex(points, 3);
      level = level->refined();
    }
  }
  return std::nullopt;
}

void checkLevel(Cage const& cage, PixelScale const& scale, int expected, std::string const& what,
                SubdivisionTags const& tags = {}) {
  auto const found = firstSmoothLevel(cage, tags, scale, expected + 1);
  check(found == expected, what + ": smooth first at level " + std::to_string(expected));
}

SubdivisionTags everyEdgeCreased(Faces const& faces, Real sharpness) {
  auto tags = SubdivisionTags();
  for (auto const& face : faces) {
    for (auto k = std::size_t{0}; k < face.size(); ++k) {
      tags.creases.push_back({{face[k], face[(k + 1) % face.size()]}, sharpness});
    }
  }
  return tags;
}

void checkCubeLevels() {
  auto const eye = perspective(kPerspectivePixels);
  checkLevel(cubeAt({0, 0, 5}), eye, 4, "cube at z 5");
  checkLevel(cubeAt({0, 0, -5}), eye, 4, "cube at z -5");
  checkLevel(cubeAt({0, 0, 20}), eye, 3, "cube at z 20");
  checkLevel(cubeAt({0, 0, 1000}), eye, 0, "cube at z 1000");
  checkLevel(cubeAt({0, 0, 0}), eye, 5, "cube round the eye");
  auto const flat = orthographic(kOrthographicPixels);
  checkLevel(cubeAt({0, 0, 5}), flat, 4, "orthographic cube at z 5");
  checkLevel(cubeAt({0, 0, 500}), flat, 4, "orthographic cube at z 500");
}

void checkOtherLevels() {
  auto const eye = perspective(kPerspectivePixels);
  auto const fine = refinedCage(cubeAt({Real{1.5}, 0, 5}), 4);
  checkLevel(joined(cubeAt({Real{-1.5}, 0, 5}), fine), eye, 3, "a coarse cube beside a fine one");
  auto const cube = cubeAt({0, 0, 5});
  checkLevel(cube, eye, 5, "cube with every edge a crease at 3", everyEdgeCreased(cube.faces, Real{3}));
  auto const square = Cage{{-1, -1, 5, 1, -1, 5, 1, 1, 5, -1, 1, 5}, {{0, 1, 2, 3}}};
  auto open = SubdivisionTags();
  open.interpolateBoundary = true;
  checkLevel(square, eye, 0, "flat square", open);
}

} // namespace

int main() {
  checkScales();
  checkShare();
  checkLengthNotCount();
  checkBehindTheEye();
  checkNearTheEye();
  checkOrthographic();
  checkFinerAxis();
  checkRounding();
  checkNoLength();
  checkCubeLevels();
  checkOtherLevels();
  return checkSummary("subdivisionscreen: all assertions passed");
}
