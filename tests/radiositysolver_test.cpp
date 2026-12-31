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
 * GMANRadiositySolver against analytic answers: a closed sphere lit from
 * inside, form-factor closure in a cube, transmission through a
 * translucent square, diffuse transmission through a panel, two-sided
 * squares, a sphere lit from outside beside a floor, a thin tube, direct light
 * over an element's area, a floor with a card just before it, the bounce across
 * a far gap, a closed cube listed from other corners, a faint bounce beside
 * strong direct light, the stop
 * with and without absorption, shots in rounds, the time left, the shot cap, a
 * progress that rises, a dim cube beside a bright shape, light that grows, light
 * that leaks into a sealed cube, a shape listed twice, a card pasted on a wall,
 * a crate against a wall, faces that share an edge, a cloth card on a wall, the
 * nodes on a crate's outline, a light that is not finite, an element without
 * area, and bitwise identity across worker counts. Area lamps: a
 * sphere lamp in a closed sphere, a disk lamp near a floor, a tilted
 * polygon lamp, a lamp behind a plate, two coloured lamps beside a point
 * light, worker identity and the progress lines. Cloth: a diffuse
 * transmitting globe in a closed sphere, lit from its centre, light through two
 * diffuse transmitters in series and an area lamp's light through one.
 */

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <numbers>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "check.h"
#include "gmancolor.h"
#include "gmanemitter.h"
#include "gmanerror.h"
#include "gmanlightsourcemgr.h"
#include "gmanlog.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanradiositymesh.h"
#include "gmanradiositypass.h"
#include "gmanradiositysolver.h"
#include "gmanraybvh.h"
#include "gmanraycylinder.h"
#include "gmanraydisk.h"
#include "gmanrayoccluder.h"
#include "gmanraypolygon.h"
#include "gmanraypolygonmesh.h"
#include "gmanraysphere.h"
#include "gmanreal.h"
#include "gmanshading.h"
#include "gmanvector.h"
#include "gmanworld.h"
#include "maketransform.h"

namespace {

// ---- The closed sphere ----

// The sphere's radius, centre and light intensity.
constexpr double kSphereRadius = 1.0;
constexpr double kSphereCentreZ = 5.0;
constexpr double kSphereIntensity = 2.0;

// The largest element edge: the coarsest that dices the sphere into at
// least 100 elements (120; the next coarser gives 98), since the solve's
// cost grows with the square of the element count.
constexpr RtFloat kSphereMaxEdge = 0.42f;

// The sum of A_i against 4 pi R^2: the midpoint rule over each cell.
constexpr double kSphereAreaTolerance = 0.005;

// H_d at a true-surface point against I / R^2: float rounding only.
constexpr double kDirectTolerance = 1e-4;

// Each inner side's H_ind, and each inner node's, against rho H_d /
// (1 - rho): the disc approximation's near-field deficit varies element
// to element.
constexpr double kElementIndirectTolerance = 0.05;

// The A_i-weighted mean inner H_ind. A closure deficit eps becomes an
// error of about eps / (1 - rho), so rho = 0.8 amplifies it fivefold over
// rho = 0.5's twofold; the tolerances scale with that amplification.
constexpr double kMeanIndirectToleranceHalf = 0.025;
constexpr double kMeanIndirectToleranceEightTenths = 0.035;

// ---- Form-factor closure in a cube ----

// The cube's edge and each face's element edge: three elements a side.
constexpr double kCubeEdge = 1.0;
constexpr RtFloat kCubeMaxEdge = 0.34f;

// Each receiver's summed form factors against 1: the disc approximation
// and point sampling err most at a receiver beside an edge or corner.
constexpr double kClosureTolerance = 0.03;

// ---- Transmission through a translucent square ----

constexpr RtFloat kSquareMaxEdge = 0.5f;

// Square B's mean H_ind with the middle square against (1 - Os) times
// its value with the middle square absent: the same rays, scaled exactly,
// so float rounding only.
constexpr double kTransmissionTolerance = 1e-4;

// ---- Diffuse transmission through a panel ----

// Receiver C's mean H_ind with panel tau against tau times its value at tau 1. The solve
// stops with a little light unshot, and the order of shots varies with tau.
constexpr double kPanelTolerance = 1e-3;

// The panel's tau for the proportional and the per-channel checks.
constexpr RtFloat kPanelHalfTau = 0.5f;
constexpr RtFloat kPanelTintRed = 0.25f;
constexpr RtFloat kPanelTintGreen = 0.5f;
constexpr RtFloat kPanelTintBlue = 1.0f;

// ---- A cloth globe in a closed sphere ----

// A globe of that radius at the centre of the closed sphere, lit from its centre by a point light of
// that intensity, which reaches the inside of the globe alone.
constexpr double kGlobeRadius = 0.5;
constexpr double kGlobeIntensity = 1.0;

// The mean glow on the wall and the mean H_ind of each of the three surfaces against their closed
// forms. The disc approximation reads low, so no mean may exceed its closed form by more than
// kGlobeExcess.
constexpr double kGlowTolerance = 0.02;
constexpr double kGlobeIndirectTolerance = 0.045;
constexpr double kLosslessIndirectTolerance = 0.085;
constexpr double kGlobeExcess = 0.005;
// The rounding allowed where a closed form is 0.
constexpr double kGlobeDark = 1e-6;

// ---- Two sides ----

// The lit side's mean H_d under reversed winding: the same cells in a
// different order, so float rounding only.
constexpr double kWindingTolerance = 1e-5;

// ---- A sphere lit from outside beside a floor ----

// A coarse sphere: the lit-from-outside checks hold at any resolution.
constexpr RtFloat kOutsideSphereMaxEdge = 0.7f;
constexpr double kOutsideIntensity = 10.0;

// The sum of A_i H_d over the sphere's outer sides against I times the solid angle of the sphere at
// the light.
constexpr double kOutsidePowerTolerance = 0.005;

// Nodes sameNode joins across the u seam carry equal H_ind to this
// relative tolerance.
constexpr double kSeamTolerance = 1e-5;

// ---- A thin tube ----

// A tube far thinner than the element size, so that one element wraps right round it.
constexpr double kTubeRadius = 0.5;
constexpr double kTubeHalfLength = 5.0;
constexpr double kTubeDepth = 8.0;
constexpr RtFloat kTubeMaxEdge = 2.5f;

// ---- A point light close over a floor ----

// The floor's mean H_d against I times the solid angle it subtends at the light, over its area.
constexpr double kPointFloorTolerance = 0.01;

// ---- An element half in shade ----

// A card covers the element up to each of these x in turn, one either side of its centre, and H_d
// against half of the light.
constexpr double kCardEdges[] = {0.45, 0.55};
constexpr double kHalfShadeTolerance = 0.1;

// ---- A floor with a card before it ----

// A 2 by 1 floor of two elements at that depth, and a card before it: that near, within a cover walk
// of the floor, or clear of it. The card reaches from beyond the floor's outer edge to 0.05 past the
// first element's middle, or over the whole element.
constexpr gman::WideReal kCardedFloorDepth = 5.0;
constexpr gman::WideReal kCoveringGap = 0.004;
constexpr gman::WideReal kClearGap = 0.1;
constexpr gman::WideReal kShortCardEdge = 0.55;
constexpr gman::WideReal kWholeCardEdge = 1.0;

// Cards that pass less than half the light and more than half. The first element's H_d under the whole
// card of the one, and under the short card of the other, which shades half of its samples.
constexpr gman::WideReal kCoveringOs = 0.6;
constexpr gman::WideReal kCoveringCardDirect = 0.4;
constexpr gman::WideReal kOpenOs = 0.4;
constexpr gman::WideReal kOpenCardDirect = 0.8;
constexpr gman::WideReal kOpenCardTolerance = 0.02;

// The lit square facing the floor, this far before it, and its point light this far before the square.
constexpr gman::WideReal kFacingDistance = 3.0;
constexpr gman::WideReal kFacingLightDistance = 2.0;
constexpr gman::WideReal kFacingReflectance = 0.5;

// An H_ind against the one it should equal, and the share of its bare value that the first element's
// keeps under the short card standing clear.
constexpr gman::WideReal kCoveredBounceTolerance = 0.03;
constexpr gman::WideReal kClearCardLow = 0.4;
constexpr gman::WideReal kClearCardHigh = 0.6;

// ---- The bounce across a far gap ----

// A black unit square this far from a lit one, and the form factor to the whole lit square, or to the
// right triangle under its diagonal.
constexpr gman::WideReal kFarGap = 6.0;
constexpr gman::WideReal kFarSquareFactor = 0.008682;
constexpr gman::WideReal kFarTriangleFactor = 0.004341;
constexpr gman::WideReal kFarFactorTolerance = 0.03;
constexpr gman::WideReal kFarReflectance = 0.5;

// ---- A faint bounce beside strong direct light ----

// The intensity of the light on the reflecting square, and of the black square's own light, whose H_d
// outweighs its H_ind by more than a Real resolves.
constexpr double kFaintIntensity = 0.01;
constexpr double kGlaringIntensity = 1e5;
constexpr double kFaintBounceTolerance = 1e-3;

// ---- No direct power ----

constexpr RtFloat kNoDirectPowerMaxEdge = 0.5f;

// ---- Shots in rounds ----

// A closed cube of edge 2, four elements a face, of this reflectance.
constexpr std::size_t kRoundElements = 24;
constexpr double kRoundReflectance = 0.5;

// The A_i-weighted H_ind of its sides against rho / (1 - rho) of their H_d.
constexpr double kRoundEnergyTolerance = 0.04;

// The line at this many shots gives the shots left within this factor of those that came.
constexpr std::size_t kEstimateShots = 64;
constexpr std::size_t kEstimateFactor = 2;

// The shots of the latest half of the last line's readings, rounds 5 to 9.
constexpr std::size_t kLatestHalfShots = 80;

// The most that printing seconds a shot to three figures can raise it, with room to spare.
constexpr double kThreeFigureRounding = 1.01;

// ---- A closed box with few elements ----

// A cube of edge 2 reflecting half, one element a face: its sides' A_i-weighted H_ind against
// rho / (1 - rho) of their H_d.
constexpr std::size_t kBoxElements = 6;
constexpr gman::WideReal kBoxEnergyTolerance = 0.05;

// The corners a face of the cube can start its list from, and how far apart that ratio may lie between
// the cubes whose three far faces start from each.
constexpr std::size_t kFaceCorners = 4;
constexpr gman::WideReal kCornerSpread = 0.005;

// ---- A dim cube beside a bright shape ----

// A closed cube of edge 2 lit from its centre with intensity 1, and a card or a cube of this reflectance
// this far from it, lit this many times as brightly. The dim cube's H_ind may differ this much from a lone
// cube's.
constexpr double kBrightIntensity = 3e5;
constexpr double kBrightReflectance = 0.8;
constexpr double kBrightDistance = 6.0;
constexpr gman::WideReal kDimTolerance = 0.03;

// More shots than the two cubes take, and fewer than they take when every side shoots while any side has
// light to send.
constexpr std::size_t kDimShotLimit = 800;

// The reflectance of a dim cube by the card whose sides' limits rise while the finish runs, and more shots than
// it takes, fewer than it takes against the limits of the finish's start.
constexpr double kRisingLimitReflectance = 0.9;
constexpr std::size_t kRisingLimitShots = 160;

// ---- Light that grows ----

// Two cubes, one in the other, whose faces reflect and transmit this share each, and the shots of the cap on
// their 12 elements and the card's one.
constexpr double kGrowingShare = 0.8;
constexpr std::size_t kGrowingElements = 13;
constexpr std::size_t kGrowingShots = 1664;

// The share and the intensity of those cubes' light that take their faces' light past a Real's range before the
// shot cap, the card's direct light staying within it.
constexpr double kOverflowShare = 1.0;
constexpr double kOverflowIntensity = 1e30;

// ---- Light that leaks into a sealed shape ----

// A cube that reflects nearly all of its light and passes this share of it inside, where it is fainter than a
// Real's rounding of the light outside, and more shots than its solve takes.
constexpr double kSealedReflectance = 0.9;
constexpr double kLeakShare = 1e-9;
constexpr std::size_t kSealedShotLimit = 30;

// ---- A shape listed twice ----

// A cloth cube of half edge kInnerHalfEdge in the closed cube, both lit from their centre. Every face reflects
// kClothShare and a cloth face transmits as much. The A_i-weighted H_ind and glow of the closed cube and one
// cloth cube may differ this much between the world that lists the cloth cube once and the one that lists it
// twice.
constexpr double kInnerHalfEdge = 0.5;
constexpr double kClothShare = 0.3;
constexpr gman::WideReal kTwinTolerance = 1e-5;

// ---- A small sphere listed twice ----

// A sphere of this radius at this depth, lit from its centre, so small for its depth that it curves away from
// the rays beside a point. Listed twice, it bounces the light of one within kTwinTolerance.
constexpr double kSmallRadius = 0.1;
constexpr double kSmallDepth = 1000.0;

// ---- A card pasted on part of a wall ----

// A card of half edge kInnerHalfEdge this far inside the middle of the closed cube's far wall, a few units in the
// last place of the wall's depth. The cube's bounce over its closed form may differ this much from 1.
constexpr double kPastedGap = 2e-6;
constexpr gman::WideReal kPastedTolerance = 0.02;

// ---- A crate against a wall ----

// A crate of half edge kInnerHalfEdge against the middle of the closed cube's far wall covers a quarter of each of
// the wall's four elements, and the light beside the crate leaves what it covers dark. The A_i-weighted H_ind of
// all but the far wall's plane may differ this much between the world that lists the crate first and the one that
// lists it last.
constexpr gman::WideReal kCrateTolerance = 0.01;

// ---- Faces that share an edge ----

// The closed cube with two triangles a face, diced at an edge that puts samples on the diagonals, where a ray onto a
// sample meets the triangle listed first. Its bounce over its closed form may differ this much from 1.
constexpr RtFloat kSplitMaxEdge = 0.95f;
constexpr gman::WideReal kSplitTolerance = 0.06;

// ---- A cloth card on a wall ----

// A card of half edge kCubeEdge that reflects and transmits kClothShare, lit from before, where a square reflects
// kRoundReflectance of the light back onto it, and behind it a black square. A wall kPastedGap beyond the card hides
// the card's far side. The black square's glow and H_ind may differ by kTwinTolerance between the world with the wall
// and the one without it: the wall stands between the square and the card, yet passes the card's light, because a walk
// from the square stops short of the card by more than kPastedGap.

// ---- Nodes on a crate's outline ----

// A closed cube of this half edge, elements of edge 1, holds a crate of half edge kInnerHalfEdge, listed first, that
// covers the far wall's middle element. Each corner node of that element takes the mean H_ind of the three uncovered
// elements around it, within this share.
constexpr double kOutlineHalfEdge = 1.5;
constexpr gman::WideReal kOutlineTolerance = 1e-5;

// ---- The shot cap ----

// A closed cube of one element a face, reflecting almost everything, beside a black square outside
// it: each shot returns nearly all the power it takes, so the solve cannot converge within
// kMaxShotsPerSide shots per side of its 7 elements. Its 6 lit sides never divide that cap.
constexpr std::size_t kShotCapElements = 7;
constexpr double kShotCapReflectance = 0.999;
constexpr std::size_t kShotCapShots = 896;

// ---- A progress that rises ----

// A closed cube of edge 1 inside one of edge 2, one element a face, of this reflectance and
// transmittance. A face then sends on more than arrives, so the unshot power rises over the first
// round.
constexpr std::size_t kRisingElements = 12;
constexpr double kRisingShare = 0.6;

// ---- Worker-count identity ----

// An enclosing box of edge kEnclosureEdge centred at depth kEnclosureCentreZ,
// a quadric sphere inside, and a half-transparent wall between the light and
// part of the box.
constexpr double kEnclosureEdge = 4.0;
constexpr double kEnclosureCentreZ = 5.0;
constexpr double kEnclosureSphereRadius = 0.7;
constexpr double kEnclosureIntensity = 8.0;
constexpr double kEnclosureBlockerOs = 0.5;
constexpr double kEnclosureReflectance = 0.5;

// The element edge of the identity check: at least 64 elements.
constexpr RtFloat kIdentityMaxEdge = 1.4f;
constexpr std::size_t kIdentityMinElements = 64;

// The element edge of the progress logging checks, coarse because only the
// lines matter, and a heartbeat no solve of them reaches.
constexpr RtFloat kLoggingMaxEdge = 4.0f;
constexpr std::chrono::duration<gman::WideReal> kQuietHeartbeat{3600};
constexpr std::chrono::duration<gman::WideReal> kEveryTime{0};
constexpr RtFloat kPassElementSize = 0.5f;

// A line's whole percent against its fraction's: the truncation, and the three digits the fraction
// prints.
constexpr double kPercentTolerance = 1.1;

// The first shot's unshot fraction against 1: the same sum in the same order, so rounding only.
constexpr gman::WideReal kTraceTolerance = 1e-9;

// The bounds on the last shot's unshot fraction. A closed box that reflects half absorbs as much
// bounce light as the direct power, so the solve stops near kBounceShare of the direct power. The
// last shot's fraction is the one before its round.
constexpr gman::WideReal kLastUnshotLow = 0.01;
constexpr gman::WideReal kLastUnshotHigh = 0.02;

// ---- Two white squares ----

// Neither square absorbs, so the direct power alone stops the solve, within this many shots.
constexpr std::size_t kWhiteShotLimit = 10;

// ---- A closed sphere with a card outside it ----

// A coarse sphere, and a black card of this half edge that far from its centre, which no light
// reaches.
constexpr RtFloat kCardedMaxEdge = 1.2f;
constexpr double kCardedReflectance = 0.7;
constexpr double kCardDistance = 4.0;
constexpr double kCardHalfEdge = 8.0;
constexpr double kCardTolerance = 0.005;

// The worker counts compared against one worker.
constexpr int kIdentityWorkers[] = {3};

// ---- Area lamps ----

// A sphere lamp of that radius and radiance at the centre of the closed sphere, the walls' and the
// lamp's own reflectances solved for.
constexpr double kLampRadius = 0.3;
constexpr double kLampRadiance = 2.0;
constexpr double kLampWallReflectances[] = {0.5, 0.8};
constexpr double kLampOwnReflectances[] = {0.0, 0.6};

// The mean H_d, and the mean H_ind, against their closed forms.
constexpr double kLampDirectTolerance = 0.005;
constexpr double kLampIndirectTolerance = 0.035;

// A disk lamp of radiance 1 above the middle of a square floor.
constexpr double kDiskRadius = 0.5;
constexpr double kDiskHeight = 1.0;
constexpr double kDiskDepth = 4.0;
constexpr double kFloorHalfEdge = 2.0;
constexpr RtFloat kOneElementEdge = 8.0f;
constexpr RtFloat kUnitElementEdge = 1.0f;

// The floor's mean H_d against L times the mean form factor: 16 draws a lamp resolve a near lamp
// only roughly on one element of 4 x 4, and closely on elements of edge 1.
constexpr double kOneElementTolerance = 0.25;
constexpr double kUnitElementTolerance = 0.03;
constexpr std::size_t kQuadratureSteps = 400;

// A unit square lamp of radiance 1, turned by this angle about x and then about y, over a floor.
constexpr double kLampTilt = 0.7;
constexpr RtFloat kTiltedEdge = 0.5f;

// A lamp's direct light through a plate of opacity 0.5 against half of that through a clear one:
// the same draws, scaled exactly, so float rounding only.
constexpr double kPlateTolerance = 1e-5;

// A warm and a cool disk lamp, this far either side of the floor's axis, and a white point light this
// far above the floor.
constexpr double kLampSpread = 0.8;
constexpr double kPointLightHeight = 0.5;
constexpr GMANColor kWarmLamp(2.0f, 1.0f, 0.5f);
constexpr GMANColor kCoolLamp(0.5f, 1.0f, 2.0f);

// Every solve of the three lights makes the same draws and walks, so float rounding only.
constexpr double kLightSumTolerance = 1e-5;

// ---- The latest half's slope ----

// A line falls by 1 a shot up to this shot and by 3 a shot from there to twice as many.
constexpr std::size_t kTurnShot = 10;

double relativeError(double measured, double expected) { return std::fabs(measured - expected) / std::fabs(expected); }

GMANTransform translation(double x, double y, double z) {
  auto matrix = GMANMatrix4();
  matrix = matrix * gman::trans<RtFloat>((RtFloat)x, (RtFloat)y, (RtFloat)z);
  return makeTransform(matrix);
}

gman::Appearance opaqueAppearance(std::vector<GMANLight const*> lights) {
  auto appearance = gman::Appearance();
  appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  appearance.lights = std::move(lights);
  return appearance;
}

GMANLight pointLight(GMANPoint const& position, double intensity) {
  auto const channel = (RtFloat)intensity;
  return GMANLight(GMAN_LIGHT_POINT, GMANColor(channel, channel, channel), position, GMANVector());
}

// The side of element facing point.
GMANRadiositySide sideFacing(GMANRadiosityMesh const& mesh, std::size_t element, GMANPoint const& point) {
  const auto receiver = gman::radiosityReceiver(mesh, element);
  return receiver.N.dot(GMANVector(receiver.P, point)) > 0 ? GMANRadiositySide::front : GMANRadiositySide::back;
}

GMANRadiositySide otherSide(GMANRadiositySide side) {
  return side == GMANRadiositySide::front ? GMANRadiositySide::back : GMANRadiositySide::front;
}

std::vector<GMANColor> uniformReflectance(std::size_t count, double rho) {
  return std::vector<GMANColor>(count, GMANColor((RtFloat)rho, (RtFloat)rho, (RtFloat)rho));
}

gman::Owned<GMANRayPolygon> polygon(std::vector<GMANPoint> vertices, gman::Appearance const& appearance) {
  auto result = gman::make<GMANRayPolygon>(std::move(vertices), GMANParameterList());
  result->setAppearance(appearance);
  return result;
}

// An axis-aligned square in the plane z, spanning [x0, x1] x [y0, y1],
// counter-clockwise seen from +z unless reversed.
std::vector<GMANPoint> squareXY(double x0, double x1, double y0, double y1, double z, bool reversed = false) {
  auto corners = std::vector<GMANPoint>{
      GMANPoint((RtFloat)x0, (RtFloat)y0, (RtFloat)z), GMANPoint((RtFloat)x1, (RtFloat)y0, (RtFloat)z),
      GMANPoint((RtFloat)x1, (RtFloat)y1, (RtFloat)z), GMANPoint((RtFloat)x0, (RtFloat)y1, (RtFloat)z)};
  if (reversed) {
    return {corners[3], corners[2], corners[1], corners[0]};
  }
  return corners;
}

// corners, listed from the one turn places after the first.
std::vector<GMANPoint> fromCorner(std::vector<GMANPoint> corners, std::size_t turn) {
  std::rotate(corners.begin(), corners.begin() + static_cast<std::ptrdiff_t>(turn), corners.end());
  return corners;
}

// The six faces of a cube of half edge h centred at depth cz, the three at +h listing their corners
// from turn places on.
void addCube(gman::WorldBuilder& builder, double h, double cz, gman::Appearance const& appearance,
             std::size_t turn = 0) {
  auto const at = [&](double x, double y, double z) { return GMANPoint((RtFloat)x, (RtFloat)y, (RtFloat)(cz + z)); };
  builder.add(polygon({at(-h, -h, -h), at(h, -h, -h), at(h, h, -h), at(-h, h, -h)}, appearance));
  builder.add(polygon(fromCorner({at(-h, -h, h), at(-h, h, h), at(h, h, h), at(h, -h, h)}, turn), appearance));
  builder.add(polygon({at(-h, -h, -h), at(-h, h, -h), at(-h, h, h), at(-h, -h, h)}, appearance));
  builder.add(polygon(fromCorner({at(h, -h, -h), at(h, -h, h), at(h, h, h), at(h, h, -h)}, turn), appearance));
  builder.add(polygon({at(-h, -h, -h), at(-h, -h, h), at(h, -h, h), at(h, -h, -h)}, appearance));
  builder.add(polygon(fromCorner({at(-h, h, -h), at(h, h, -h), at(h, h, h), at(-h, h, h)}, turn), appearance));
}

// The A_i-weighted mean of one side's value over elements [begin, end).
template <class Value>
GMANColor areaMean(GMANRadiositySolution const& solution, std::size_t begin, std::size_t end, Value value) {
  auto weight = double{0};
  double sum[3] = {0, 0, 0};
  for (auto e = begin; e < end; ++e) {
    const auto c = value(e);
    const auto area = double{solution.getArea(e)};
    weight += area;
    sum[0] += area * c.getRed();
    sum[1] += area * c.getGreen();
    sum[2] += area * c.getBlue();
  }
  return GMANColor((RtFloat)(sum[0] / weight), (RtFloat)(sum[1] / weight), (RtFloat)(sum[2] / weight));
}

// The first element index at or after begin whose primitive is not
// primitive: the end of primitive's contiguous run.
std::size_t runEnd(GMANRadiosityMesh const& mesh, std::size_t begin, GMANRayPrimitive const* primitive) {
  auto end = begin;
  while (end < mesh.getElementCount() && mesh.getElementPrimitive(end) == primitive) {
    ++end;
  }
  return end;
}

gman::Owned<GMANRaySphere> sphereAt(double radius, double z, gman::Appearance const& appearance) {
  auto sphere = gman::make<GMANRaySphere>((RtFloat)radius, (RtFloat)-radius, (RtFloat)radius, 360.0f,
                                          GMANParameterList(), translation(0, 0, z));
  sphere->setAppearance(appearance);
  return sphere;
}

// The solve on one worker, which starts no thread.
GMANRadiositySolution solveSerial(GMANRadiosityMesh const& mesh, GMANRayOccluder const& occluder,
                                  std::vector<GMANColor> const& reflectance) {
  return GMANRadiositySolver().solve(mesh, occluder, reflectance, GMANRadiositySolver::kDefaultSamples, 1);
}

GMANRadiositySolution solveSerial(GMANRadiosityMesh const& mesh, GMANRayOccluder const& occluder,
                                  std::vector<GMANColor> const& reflectance,
                                  std::vector<GMANColor> const& transmittance) {
  return GMANRadiositySolver().solve(mesh, occluder, reflectance, transmittance, GMANRadiositySolver::kDefaultSamples,
                                     1);
}

void report(char const* fixture, GMANRadiositySolution const& solution) {
  std::printf("solver: %s elements=%zu shots=%zu stop=%s\n", fixture, solution.getElementCount(),
              solution.getShotCount(), solution.reachedShotCap() ? "cap" : "convergence");
}

bool bitwiseEqual(GMANColor const& a, GMANColor const& b) {
  RtFloat const left[3] = {a.getRed(), a.getGreen(), a.getBlue()};
  RtFloat const right[3] = {b.getRed(), b.getGreen(), b.getBlue()};
  return std::memcmp(left, right, sizeof(left)) == 0;
}

bool solutionsBitwiseEqual(GMANRadiositySolution const& a, GMANRadiositySolution const& b) {
  if (a.getElementCount() != b.getElementCount() || a.getNodeCount() != b.getNodeCount() ||
      a.getShotCount() != b.getShotCount()) {
    return false;
  }
  for (const auto side : {GMANRadiositySide::front, GMANRadiositySide::back}) {
    for (auto e = std::size_t{0}; e < a.getElementCount(); ++e) {
      if (!bitwiseEqual(a.getDirect(e, side), b.getDirect(e, side)) ||
          !bitwiseEqual(a.getGlow(e, side), b.getGlow(e, side)) ||
          !bitwiseEqual(a.getIndirect(e, side), b.getIndirect(e, side))) {
        return false;
      }
    }
    for (auto n = std::size_t{0}; n < a.getNodeCount(); ++n) {
      if (!bitwiseEqual(a.getNodeIndirect(n, side), b.getNodeIndirect(n, side))) {
        return false;
      }
    }
  }
  return true;
}

// The closed sphere's checks at one rho, over an already-solved mesh.
void checkClosedSphere(GMANRadiosityMesh const& mesh, GMANRadiositySolution const& solution, GMANPoint const& centre,
                       double rho, double meanTolerance) {
  const auto label = "closed sphere rho=" + std::to_string(rho).substr(0, 3);
  const auto expectedDirect = kSphereIntensity / (kSphereRadius * kSphereRadius);
  const auto expectedIndirect = rho * expectedDirect / (1 - rho);

  auto worstElement = double{0};
  auto weightedSum = double{0};
  auto areaSum = double{0};
  auto outerDark = true;
  for (auto e = std::size_t{0}; e < mesh.getElementCount(); ++e) {
    const auto inner = sideFacing(mesh, e, centre);
    const auto direct = static_cast<double>(solution.getDirect(e, inner).getRed());
    const auto indirect = static_cast<double>(solution.getIndirect(e, inner).getRed());
    worstElement = std::max(worstElement, relativeError(indirect, rho * direct / (1 - rho)));
    weightedSum += solution.getArea(e) * indirect;
    areaSum += solution.getArea(e);

    const auto outer = otherSide(inner);
    outerDark =
        outerDark && gman::isBlack(solution.getDirect(e, outer)) && gman::isBlack(solution.getIndirect(e, outer));
  }
  const auto meanError = relativeError(weightedSum / areaSum, expectedIndirect);

  // Every element touching a node shares its inner side index.
  const auto inner = sideFacing(mesh, 0, centre);
  auto worstNode = double{0};
  for (auto n = std::size_t{0}; n < mesh.getNodeCount(); ++n) {
    worstNode = std::max(worstNode, relativeError(solution.getNodeIndirect(n, inner).getRed(), expectedIndirect));
  }

  std::printf("%s: expected H_ind=%.6f mean=%.6f meanError=%.4g worstElement=%.4g worstNode=%.4g\n", label.c_str(),
              expectedIndirect, weightedSum / areaSum, meanError, worstElement, worstNode);
  check(worstElement < kElementIndirectTolerance, label + ": each inner side's H_ind is within 5% of rho H_d/(1-rho)");
  check(meanError < meanTolerance, label + ": the A_i-weighted mean inner H_ind is within tolerance");
  check(outerDark, label + ": every outer side's H_d and H_ind are 0");
  check(worstNode < kElementIndirectTolerance, label + ": every inner node's H_ind is within 5%");
}

void testClosedSphere() {
  const auto centre = GMANPoint(0.0f, 0.0f, (RtFloat)kSphereCentreZ);
  const auto light = pointLight(centre, kSphereIntensity);

  auto builder = gman::WorldBuilder();
  auto sphere = gman::make<GMANRaySphere>((RtFloat)kSphereRadius, (RtFloat)-kSphereRadius, (RtFloat)kSphereRadius,
                                          360.0f, GMANParameterList(), translation(0, 0, kSphereCentreZ));
  sphere->setAppearance(opaqueAppearance({&light}));
  builder.add(std::move(sphere));
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, kSphereMaxEdge);

  const auto elementCount = mesh.getElementCount();
  const auto half = solveSerial(mesh, occluder, uniformReflectance(elementCount, 0.5));
  report("closed sphere rho=0.5", half);

  auto areaSum = double{0};
  auto worstDirect = double{0};
  const auto expectedDirect = kSphereIntensity / (kSphereRadius * kSphereRadius);
  for (auto e = std::size_t{0}; e < elementCount; ++e) {
    areaSum += half.getArea(e);
    const auto inner = sideFacing(mesh, e, centre);
    worstDirect = std::max(worstDirect, relativeError(half.getDirect(e, inner).getRed(), expectedDirect));
  }
  const auto analyticArea = 4 * std::numbers::pi * kSphereRadius * kSphereRadius;
  const auto areaError = relativeError(areaSum, analyticArea);
  std::printf("closed sphere: elements=%zu nodes=%zu sum A_i=%.6f 4piR^2=%.6f areaError=%.4g worstDirect=%.4g\n",
              elementCount, mesh.getNodeCount(), areaSum, analyticArea, areaError, worstDirect);
  check(elementCount >= 100, "closed sphere: the mesh has at least 100 elements");
  check(areaError < kSphereAreaTolerance, "closed sphere: the sum of A_i is 4 pi R^2 within 0.5%");
  check(worstDirect < kDirectTolerance, "closed sphere: every inner side's H_d is I / R^2");

  checkClosedSphere(mesh, half, centre, 0.5, kMeanIndirectToleranceHalf);

  const auto eightTenths = solveSerial(mesh, occluder, uniformReflectance(elementCount, 0.8));
  report("closed sphere rho=0.8", eightTenths);
  checkClosedSphere(mesh, eightTenths, centre, 0.8, kMeanIndirectToleranceEightTenths);
}

void testCubeClosure() {
  const auto h = kCubeEdge / 2;
  const auto cz = 5.0;
  const auto centre = GMANPoint(0.0f, 0.0f, (RtFloat)cz);

  auto builder = gman::WorldBuilder();
  addCube(builder, h, cz, opaqueAppearance({}));
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, kCubeMaxEdge);

  const auto count = mesh.getElementCount();
  const auto samples = GMANRadiositySolver::kDefaultSamples;
  auto shooters = std::vector<std::vector<gman::RadiositySample>>(count);
  auto inner = std::vector<GMANRadiositySide>(count);
  for (auto e = std::size_t{0}; e < count; ++e) {
    shooters[e] = gman::placeRadiositySamples(mesh, e, gman::radiosityElementArea(mesh, e, samples), samples);
    inner[e] = sideFacing(mesh, e, centre);
  }

  auto worst = double{0};
  auto lowest = double{2};
  auto highest = double{0};
  for (auto r = std::size_t{0}; r < count; ++r) {
    const auto receiver = gman::radiosityReceiver(mesh, r);
    auto closure = double{0};
    for (auto s = std::size_t{0}; s < count; ++s) {
      if (s == r) {
        continue;
      }
      const auto factors = gman::radiosityFormFactors(occluder, receiver, shooters[s], inner[s]);
      closure += factors[static_cast<std::size_t>(inner[r])].getRed();
    }
    worst = std::max(worst, std::fabs(closure - 1));
    lowest = std::min(lowest, closure);
    highest = std::max(highest, closure);
  }
  std::printf("cube closure: elements=%zu K=%zu lowest=%.5f highest=%.5f worst=%.4g\n", count, samples, lowest, highest,
              worst);
  check(count == 54, "cube closure: three elements a side on each face");
  check(worst < kClosureTolerance, "cube closure: every receiver's form factors sum to 1 within 3%");
}

// Squares A (z = 5, rho = 0.5, lit) and B (z = 6, rho = 0, unlit), and,
// when middleOs is given, a larger unlit square at z = 5.5 of that
// opacity covering every A-B segment. Returns B's facing-side mean H_ind.
GMANColor transmittedIndirect(bool withMiddle, GMANColor const& middleOs) {
  const auto light = pointLight(GMANPoint(0.5f, 0.5f, 5.25f), 1.0);
  auto builder = gman::WorldBuilder();
  auto squareAOwner = polygon(squareXY(0, 1, 0, 1, 5), opaqueAppearance({&light}));
  auto* const squareA = squareAOwner.get();
  auto squareBOwner = polygon(squareXY(0, 1, 0, 1, 6), opaqueAppearance({}));
  auto* const squareB = squareBOwner.get();
  builder.add(std::move(squareAOwner));
  builder.add(std::move(squareBOwner));
  if (withMiddle) {
    auto middle = opaqueAppearance({});
    middle.Os = middleOs;
    builder.add(polygon(squareXY(-0.5, 1.5, -0.5, 1.5, 5.5), middle));
  }
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, kSquareMaxEdge);

  const auto endA = runEnd(mesh, 0, squareA);
  const auto endB = runEnd(mesh, endA, squareB);
  auto reflectance = std::vector<GMANColor>(mesh.getElementCount(), GMANColor(0.0f, 0.0f, 0.0f));
  for (auto e = std::size_t{0}; e < endA; ++e) {
    reflectance[e] = GMANColor(0.5f, 0.5f, 0.5f);
  }
  const auto solution = solveSerial(mesh, occluder, reflectance);
  report(withMiddle ? "transmission with middle" : "transmission without middle", solution);

  const auto facingA = GMANPoint(0.5f, 0.5f, 5.0f);
  return areaMean(solution, endA, endB,
                  [&](std::size_t e) { return solution.getIndirect(e, sideFacing(mesh, e, facingA)); });
}

void testTransmission() {
  const auto open = transmittedIndirect(false, GMANColor());
  const auto half = transmittedIndirect(true, GMANColor(0.5f, 0.5f, 0.5f));
  const auto opaque = transmittedIndirect(true, GMANColor(1.0f, 1.0f, 1.0f));
  const auto tinted = transmittedIndirect(true, GMANColor(0.25f, 0.5f, 1.0f));

  std::printf("transmission: open=%.6g half=%.6g opaque=%.6g tinted=(%.6g, %.6g, %.6g)\n", open.getRed(), half.getRed(),
              opaque.getRed(), tinted.getRed(), tinted.getGreen(), tinted.getBlue());
  check(open.getRed() > 0, "transmission: B receives light from A with the middle square absent");
  check(relativeError(half.getRed(), 0.5 * open.getRed()) < kTransmissionTolerance,
        "transmission: a middle square of Os 0.5 halves B's H_ind");
  check(opaque.getRed() == 0 && opaque.getGreen() == 0 && opaque.getBlue() == 0,
        "transmission: an opaque middle square leaves B's H_ind 0");
  check(relativeError(tinted.getRed(), 0.75 * open.getRed()) < kTransmissionTolerance &&
            relativeError(tinted.getGreen(), 0.5 * open.getGreen()) < kTransmissionTolerance && tinted.getBlue() == 0,
        "transmission: Os (0.25, 0.5, 1) scales each channel by 1 - Os");
}

bool hasNoGlow(GMANRadiositySolution const& solution) {
  for (auto e = std::size_t{0}; e < solution.getElementCount(); ++e) {
    for (const auto side : {GMANRadiositySide::front, GMANRadiositySide::back}) {
      if (!gman::isBlack(solution.getGlow(e, side))) {
        return false;
      }
    }
  }
  return true;
}

struct PanelSolve {
  GMANRadiositySolution solution;
  GMANColor receiverIndirect;
};

// Square A (z = 5, rho 0.5, lit), a larger panel (z = 6, rho 0, tau given, unlit) covering every segment from A to
// receiver C (z = 7, rho 0, unlit). The light at C is the indirect light that the panel transmits. C's mean H_ind
// is on the side facing the panel. withTransmittance false solves through the overload that gives none.
PanelSolve solveBehindPanel(GMANColor const& tau, bool withTransmittance) {
  const auto light = pointLight(GMANPoint(0.5f, 0.5f, 5.25f), 1.0);
  auto builder = gman::WorldBuilder();
  auto squareAOwner = polygon(squareXY(0, 1, 0, 1, 5), opaqueAppearance({&light}));
  auto* const squareA = squareAOwner.get();
  auto panelOwner = polygon(squareXY(-0.5, 1.5, -0.5, 1.5, 6), opaqueAppearance({}));
  auto* const panel = panelOwner.get();
  auto receiverOwner = polygon(squareXY(0, 1, 0, 1, 7), opaqueAppearance({}));
  builder.add(std::move(squareAOwner));
  builder.add(std::move(panelOwner));
  builder.add(std::move(receiverOwner));
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, kSquareMaxEdge);

  const auto endA = runEnd(mesh, 0, squareA);
  const auto endPanel = runEnd(mesh, endA, panel);
  auto reflectance = std::vector<GMANColor>(mesh.getElementCount(), GMANColor(0.0f, 0.0f, 0.0f));
  auto transmittance = reflectance;
  for (auto e = std::size_t{0}; e < endA; ++e) {
    reflectance[e] = GMANColor(0.5f, 0.5f, 0.5f);
  }
  for (auto e = endA; e < endPanel; ++e) {
    transmittance[e] = tau;
  }
  const auto solution = withTransmittance ? solveSerial(mesh, occluder, reflectance, transmittance)
                                          : solveSerial(mesh, occluder, reflectance);
  report("panel", solution);

  const auto facingPanel = GMANPoint(0.5f, 0.5f, 6.0f);
  const auto receiverIndirect = areaMean(solution, endPanel, mesh.getElementCount(), [&](std::size_t e) {
    return solution.getIndirect(e, sideFacing(mesh, e, facingPanel));
  });
  return {solution, receiverIndirect};
}

void testDiffuseTransmission() {
  const auto full = solveBehindPanel(GMANColor(1.0f, 1.0f, 1.0f), true).receiverIndirect;
  const auto half = solveBehindPanel(GMANColor(kPanelHalfTau, kPanelHalfTau, kPanelHalfTau), true).receiverIndirect;
  const auto tinted =
      solveBehindPanel(GMANColor(kPanelTintRed, kPanelTintGreen, kPanelTintBlue), true).receiverIndirect;
  const auto none = solveBehindPanel(GMANColor(0.0f, 0.0f, 0.0f), true);
  const auto omitted = solveBehindPanel(GMANColor(1.0f, 1.0f, 1.0f), false);

  std::printf("panel: full=%.6g half=%.6g tinted=(%.6g, %.6g, %.6g) none=%.6g\n", full.getRed(), half.getRed(),
              tinted.getRed(), tinted.getGreen(), tinted.getBlue(), none.receiverIndirect.getRed());
  check(full.getRed() > 0, "panel: receiver C gains indirect irradiance through a panel of tau 1");
  check(relativeError(half.getRed(), kPanelHalfTau * full.getRed()) < kPanelTolerance,
        "panel: a panel of tau 0.5 passes half of what tau 1 passes");
  check(relativeError(tinted.getRed(), kPanelTintRed * full.getRed()) < kPanelTolerance &&
            relativeError(tinted.getGreen(), kPanelTintGreen * full.getGreen()) < kPanelTolerance &&
            relativeError(tinted.getBlue(), kPanelTintBlue * full.getBlue()) < kPanelTolerance,
        "panel: a panel of tau (0.25, 0.5, 1) scales each channel by its tau");
  const auto dark = none.receiverIndirect;
  check(dark.getRed() == 0 && dark.getGreen() == 0 && dark.getBlue() == 0,
        "panel: with tau 0 receiver C gains no irradiance");
  check(solutionsBitwiseEqual(omitted.solution, none.solution),
        "panel: a solve given no transmittance is bitwise a solve given black");
  check(hasNoGlow(none.solution), "panel: without a diffuse transmitter every glow is exactly 0");
}

struct LitSquare {
  GMANRadiositySide litSide = GMANRadiositySide::front;
  double litMeanDirect = 0;
  bool unlitDark = true;
};

LitSquare solveLitSquare(bool reversed) {
  const auto lightPosition = GMANPoint(0.3f, 0.6f, 6.0f);
  const auto light = pointLight(lightPosition, 1.0);
  auto builder = gman::WorldBuilder();
  builder.add(polygon(squareXY(0, 1, 0, 1, 5, reversed), opaqueAppearance({&light})));
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, 0.25f);

  const auto count = mesh.getElementCount();
  const auto solution = solveSerial(mesh, occluder, uniformReflectance(count, 0.5));
  report(reversed ? "two sides reversed" : "two sides", solution);

  auto result = LitSquare();
  result.litSide = sideFacing(mesh, 0, lightPosition);
  result.litMeanDirect =
      areaMean(solution, 0, count, [&](std::size_t e) { return solution.getDirect(e, result.litSide); }).getRed();
  for (auto e = std::size_t{0}; e < count; ++e) {
    const auto unlit = otherSide(result.litSide);
    result.unlitDark = result.unlitDark && gman::isBlack(solution.getDirect(e, unlit)) &&
                       gman::isBlack(solution.getIndirect(e, unlit));
  }
  return result;
}

void testTwoSides() {
  const auto forward = solveLitSquare(false);
  const auto reversed = solveLitSquare(true);
  std::printf("two sides: lit side %d mean H_d=%.7g; reversed lit side %d mean H_d=%.7g\n", (int)forward.litSide,
              forward.litMeanDirect, (int)reversed.litSide, reversed.litMeanDirect);
  check(forward.litMeanDirect > 0, "two sides: the lit side receives direct light");
  check(forward.unlitDark && reversed.unlitDark, "two sides: the unlit side's H_d and H_ind are 0");
  check(reversed.litSide == otherSide(forward.litSide), "two sides: reversing the winding moves the lit side index");
  check(relativeError(reversed.litMeanDirect, forward.litMeanDirect) < kWindingTolerance,
        "two sides: reversing the winding leaves the lit side's mean H_d unchanged");
}

void testLitFromOutside() {
  const auto centre = GMANPoint(0.0f, 0.0f, 5.0f);
  // On the +x side, where the sphere's u = 0 meridian runs.
  const auto lightPosition = GMANPoint(3.0f, 2.0f, 5.5f);
  const auto light = pointLight(lightPosition, kOutsideIntensity);

  auto builder = gman::WorldBuilder();
  auto sphereOwner = gman::make<GMANRaySphere>(1.0f, -1.0f, 1.0f, 360.0f, GMANParameterList(), translation(0, 0, 5));
  auto* const sphere = sphereOwner.get();
  sphere->setAppearance(opaqueAppearance({&light}));
  builder.add(std::move(sphereOwner));
  const auto floorCorners = std::vector<GMANPoint>{GMANPoint(-1.4f, -1.3f, 3.6f), GMANPoint(1.4f, -1.3f, 3.6f),
                                                   GMANPoint(1.4f, -1.3f, 6.4f), GMANPoint(-1.4f, -1.3f, 6.4f)};
  auto floor = polygon(floorCorners, opaqueAppearance({&light}));
  builder.add(std::move(floor));
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, kOutsideSphereMaxEdge);

  const auto count = mesh.getElementCount();
  const auto solution = solveSerial(mesh, occluder, uniformReflectance(count, 0.5));
  report("lit from outside", solution);

  const auto sphereEnd = runEnd(mesh, 0, sphere);
  auto power = gman::WideReal{0};
  for (auto e = std::size_t{0}; e < sphereEnd; ++e) {
    const auto outer = otherSide(sideFacing(mesh, e, centre));
    power += solution.getArea(e) * solution.getDirect(e, outer).getRed();
  }
  const auto toLight = GMANVector(centre, lightPosition);
  const auto distanceSquared = gman::WideReal{toLight.dot(toLight)};
  const auto solidAngle = 2 * std::numbers::pi * (1 - std::sqrt(1 - 1 / distanceSquared));
  const auto expectedPower = kOutsideIntensity * solidAngle;

  const auto above = GMANPoint(0.0f, 0.0f, 5.0f);
  const auto floorIndirect = static_cast<double>(areaMean(solution, sphereEnd, count, [&](std::size_t e) {
                                                   return solution.getIndirect(e, sideFacing(mesh, e, above));
                                                 }).getRed());

  // The sphere's grid: nu from element 0's corners, row-major nodes.
  auto const& first = mesh.getElement(0);
  const auto nu = first.corners[3] - first.corners[0] - 1;
  const auto nv = sphereEnd / nu;
  auto worstSeamNode = double{0};
  auto leastSeamElement = double{1};
  auto joined = true;
  for (auto j = std::size_t{1}; j < nv; ++j) {
    const auto seamStart = j * (nu + 1);
    const auto seamEnd = seamStart + nu;
    joined = joined && mesh.sameNode(seamStart, seamEnd);
    // The elements either side of the seam in row j, and their shared
    // outer side.
    const auto leftElement = j * nu;
    const auto rightElement = j * nu + nu - 1;
    const auto outer = otherSide(sideFacing(mesh, leftElement, centre));
    const auto a = static_cast<double>(solution.getNodeIndirect(seamStart, outer).getRed());
    const auto b = static_cast<double>(solution.getNodeIndirect(seamEnd, outer).getRed());
    worstSeamNode = std::max(worstSeamNode, relativeError(a, b));

    const auto left = static_cast<double>(solution.getIndirect(leftElement, outer).getRed());
    const auto right = static_cast<double>(solution.getIndirect(rightElement, outer).getRed());
    leastSeamElement = std::min(leastSeamElement, relativeError(left, right));
  }

  std::printf("lit from outside: elements=%zu sphere nu=%zu nv=%zu power=%.6g expected %.6g floor H_ind=%.6g "
              "worstSeamNode=%.3g leastSeamElement=%.3g\n",
              count, nu, nv, power, expectedPower, floorIndirect, worstSeamNode, leastSeamElement);
  check(relativeError(power, expectedPower) < kOutsidePowerTolerance,
        "lit from outside: the outer sides take the light of the sphere's solid angle");
  check(floorIndirect > 0, "lit from outside: the floor's facing side gains H_ind from the sphere");
  check(joined, "lit from outside: sameNode joins each seam row's u = 0 and u = 1 nodes");
  check(worstSeamNode < kSeamTolerance, "lit from outside: joined seam nodes carry equal outer H_ind");
  check(leastSeamElement > 100 * kSeamTolerance,
        "lit from outside: the elements either side of the seam differ, so the seam check can fail");
}

// A black tube lit by a distant light that comes from -x: its front sides, along its own outward
// normals, take all the light.
void testTubeSides() {
  const auto light = GMANLight(GMAN_LIGHT_DISTANT, gman::kWhite, GMANPoint(), GMANVector(1.0f, 0.0f, 0.0f));
  auto builder = gman::WorldBuilder();
  auto tube = gman::make<GMANRayCylinder>((RtFloat)kTubeRadius, (RtFloat)-kTubeHalfLength, (RtFloat)kTubeHalfLength,
                                          360.0f, GMANParameterList(), translation(0, 0, kTubeDepth));
  tube->setAppearance(opaqueAppearance({&light}));
  builder.add(std::move(tube));
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, kTubeMaxEdge);

  const auto count = mesh.getElementCount();
  const auto solution = solveSerial(mesh, occluder, uniformReflectance(count, 0.0));

  auto front = gman::WideReal{0};
  auto back = gman::WideReal{0};
  for (auto e = std::size_t{0}; e < count; ++e) {
    front += solution.getArea(e) * solution.getDirect(e, GMANRadiositySide::front).getRed();
    back += solution.getArea(e) * solution.getDirect(e, GMANRadiositySide::back).getRed();
  }
  std::printf("tube: elements=%zu front=%.6g back=%.6g\n", count, front, back);
  check(front > 0, "tube: the front sides hold the light");
  check(back == 0, "tube: the back sides hold none");
}

// A point light close over the middle of a floor: the floor's mean H_d is the light's flux through it
// over its area.
void testPointLightOverFloor() {
  const auto floorZ = kDiskDepth + kDiskHeight;
  const auto lightPosition = GMANPoint(0.0f, 0.0f, (RtFloat)(floorZ - kPointLightHeight));
  const auto light = pointLight(lightPosition, 1.0);
  auto builder = gman::WorldBuilder();
  builder.add(polygon(squareXY(-kFloorHalfEdge, kFloorHalfEdge, -kFloorHalfEdge, kFloorHalfEdge, floorZ),
                      opaqueAppearance({&light})));
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, kUnitElementEdge);

  const auto count = mesh.getElementCount();
  const auto solution = solveSerial(mesh, occluder, uniformReflectance(count, 0.0));
  const auto mean = areaMean(solution, 0, count, [&](std::size_t e) {
                      return solution.getDirect(e, sideFacing(mesh, e, lightPosition));
                    }).getRed();

  const auto square = kFloorHalfEdge * kFloorHalfEdge;
  const auto solidAngle = 4 * std::asin(square / (square + kPointLightHeight * kPointLightHeight));
  const auto expected = solidAngle / (4 * square);
  std::printf("point light over a floor: elements=%zu mean H_d=%.6g expected %.6g\n", count, mean, expected);
  check(relativeError(mean, expected) < kPointFloorTolerance,
        "point light over a floor: the mean H_d is I times the floor's solid angle over its area");
}

// H_d of a square of one element under a distant light, a card over it up to x = cardEdge.
double halfShadedDirect(double cardEdge) {
  const auto light = GMANLight(GMAN_LIGHT_DISTANT, gman::kWhite, GMANPoint(), GMANVector(0.0f, 0.0f, 1.0f));
  auto builder = gman::WorldBuilder();
  builder.add(polygon(squareXY(0, 1, 0, 1, 5), opaqueAppearance({&light})));
  builder.add(polygon(squareXY(-1, cardEdge, -1, 2, 4), opaqueAppearance({})));
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, kUnitElementEdge);

  const auto solution = solveSerial(mesh, occluder, uniformReflectance(mesh.getElementCount(), 0.0));
  const auto facingLight = GMANPoint(0.5f, 0.5f, 4.0f);
  return solution.getDirect(0, sideFacing(mesh, 0, facingLight)).getRed();
}

void testHalfShadedElement() {
  for (const auto cardEdge : kCardEdges) {
    const auto direct = halfShadedDirect(cardEdge);
    std::printf("half shaded element: card to x = %.2f, H_d=%.6g\n", cardEdge, direct);
    check(std::fabs(direct - 0.5) <= kHalfShadeTolerance,
          "half shaded element: with the card to x = " + std::to_string(cardEdge).substr(0, 4) + ", H_d is 0.5");
  }
}

// A black card of opacity os, gap before the floor, from beyond its outer edge to x = edge.
struct FloorCard {
  gman::WideReal edge = 0;
  gman::WideReal gap = kCoveringGap;
  gman::WideReal os = 1;
};

// What lights a floor: a distant light square to it, or the bounce of a lit square facing it.
enum class FloorLight { distant, facingSquare };

// The first floor element's H_d and H_ind and the second's, on the side toward the light, and the
// H_ind at the corner they share.
struct FloorReading {
  gman::WideReal direct = 0;
  gman::WideReal besideDirect = 0;
  gman::WideReal indirect = 0;
  gman::WideReal besideIndirect = 0;
  gman::WideReal corner = 0;
};

// The floor spans x from 0 to 2 and y from 0 to 1, its first element the half below x = 1. Elements
// have edge 1.
FloorReading solveFloor(FloorLight lit, std::optional<FloorCard> const& card) {
  const auto lightPosition = GMANPoint(1.0f, 0.5f, (RtFloat)(kCardedFloorDepth - 1));
  const auto distant = GMANLight(GMAN_LIGHT_DISTANT, gman::kWhite, GMANPoint(), GMANVector(0.0f, 0.0f, 1.0f));
  const auto facingDepth = kCardedFloorDepth - kFacingDistance;
  const auto lamp = pointLight(GMANPoint(1.0f, 0.5f, (RtFloat)(facingDepth + kFacingLightDistance)), 1.0);

  auto builder = gman::WorldBuilder();
  auto floorLights = std::vector<GMANLight const*>();
  if (lit == FloorLight::distant) {
    floorLights.push_back(&distant);
  }
  auto floorOwner = polygon(squareXY(0, 2, 0, 1, kCardedFloorDepth), opaqueAppearance(floorLights));
  auto const* const floor = floorOwner.get();
  builder.add(std::move(floorOwner));
  auto const* facing = static_cast<GMANRayPrimitive const*>(nullptr);
  if (lit == FloorLight::facingSquare) {
    auto square = polygon(squareXY(-2, 4, -2.5, 3.5, facingDepth), opaqueAppearance({&lamp}));
    facing = square.get();
    builder.add(std::move(square));
  }
  if (card) {
    auto appearance = opaqueAppearance({});
    appearance.Os = GMANColor((RtFloat)card->os, (RtFloat)card->os, (RtFloat)card->os);
    builder.add(polygon(squareXY(-1, card->edge, -1, 2, kCardedFloorDepth - card->gap), appearance));
  }
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, kUnitElementEdge);

  const auto floorEnd = runEnd(mesh, 0, floor);
  const auto facingEnd = runEnd(mesh, floorEnd, facing);
  auto reflectance = uniformReflectance(mesh.getElementCount(), 0.0);
  if (lit == FloorLight::facingSquare) {
    for (auto e = std::size_t{0}; e < facingEnd; ++e) {
      reflectance[e] = GMANColor((RtFloat)kFacingReflectance, (RtFloat)kFacingReflectance, (RtFloat)kFacingReflectance);
    }
  }
  const auto solution = solveSerial(mesh, occluder, reflectance);
  report("carded floor", solution);
  check(floorEnd == 2 && mesh.getElement(0).centre.getX() < 1, "carded floor: two elements, the first below x = 1");

  const auto side = sideFacing(mesh, 0, lightPosition);
  auto reading = FloorReading{solution.getDirect(0, side).getRed(), solution.getDirect(1, side).getRed(),
                              solution.getIndirect(0, side).getRed(), solution.getIndirect(1, side).getRed(), 0};
  for (const auto corner : mesh.getElement(0).corners) {
    if (std::fabs(mesh.getNode(corner).position.getX() - 1) < kDirectTolerance) {
      reading.corner = solution.getNodeIndirect(corner, side).getRed();
    }
  }
  return reading;
}

void testDirectUnderACard() {
  const auto shortCard = solveFloor(FloorLight::distant, FloorCard{.edge = kShortCardEdge});
  const auto wholeCard = solveFloor(FloorLight::distant, FloorCard{.edge = kWholeCardEdge});
  const auto coveringCard = solveFloor(FloorLight::distant, FloorCard{.edge = kWholeCardEdge, .os = kCoveringOs});
  const auto openCard = solveFloor(FloorLight::distant, FloorCard{.edge = kShortCardEdge, .os = kOpenOs});
  std::printf("direct under a card: short %.6g, whole %.6g beside %.6g, covering %.6g, open %.6g\n", shortCard.direct,
              wholeCard.direct, wholeCard.besideDirect, coveringCard.direct, openCard.direct);

  check(std::fabs(shortCard.direct - 1) < kDirectTolerance,
        "direct under a card: a card just before half an element leaves its H_d that of the open half");
  check(wholeCard.direct == 0 && std::fabs(wholeCard.besideDirect - 1) < kDirectTolerance,
        "direct under a card: a card over a whole element leaves its H_d 0 and the next element's 1");
  check(std::fabs(coveringCard.direct - kCoveringCardDirect) < kDirectTolerance,
        "direct under a card: with every sample covered the mean is over them all");
  check(std::fabs(openCard.direct - kOpenCardDirect) < kOpenCardTolerance,
        "direct under a card: a card that passes more than half the light covers no sample");
}

void testBounceUnderACard() {
  const auto bare = solveFloor(FloorLight::facingSquare, std::nullopt);
  const auto shortCard = solveFloor(FloorLight::facingSquare, FloorCard{.edge = kShortCardEdge});
  const auto wholeCard = solveFloor(FloorLight::facingSquare, FloorCard{.edge = kWholeCardEdge});
  const auto clearCard = solveFloor(FloorLight::facingSquare, FloorCard{.edge = kShortCardEdge, .gap = kClearGap});
  std::printf("bounce under a card: bare %.6g, short %.6g, whole %.6g corner %.6g beside %.6g, clear %.6g\n",
              bare.indirect, shortCard.indirect, wholeCard.indirect, wholeCard.corner, wholeCard.besideIndirect,
              clearCard.indirect);

  check(bare.indirect > 0 && relativeError(shortCard.indirect, bare.indirect) < kCoveredBounceTolerance,
        "bounce under a card: a card just before half an element leaves its H_ind as it was");
  check(relativeError(wholeCard.corner, wholeCard.besideIndirect) < kCoveredBounceTolerance,
        "bounce under a card: the corner beside a covered element reads the open element's H_ind");
  check(clearCard.indirect > kClearCardLow * bare.indirect && clearCard.indirect < kClearCardHigh * bare.indirect,
        "bounce under a card: a card standing clear of half an element halves its H_ind");
}

// The H_ind of a black unit square over the radiosity of the lit shape, of outline lit, that faces it
// from kFarGap away.
gman::WideReal bounceAcrossAGap(std::vector<GMANPoint> lit) {
  const auto litDepth = kSphereCentreZ;
  const auto between = GMANPoint(0.5f, 0.5f, (RtFloat)(litDepth + kFarGap / 2));
  const auto light = pointLight(between, 1.0);
  auto builder = gman::WorldBuilder();
  builder.add(polygon(std::move(lit), opaqueAppearance({&light})));
  builder.add(polygon(squareXY(0, 1, 0, 1, litDepth + kFarGap), opaqueAppearance({})));
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, kOneElementEdge);

  auto reflectance = uniformReflectance(mesh.getElementCount(), 0.0);
  reflectance[0] = GMANColor((RtFloat)kFarReflectance, (RtFloat)kFarReflectance, (RtFloat)kFarReflectance);
  const auto solution = solveSerial(mesh, occluder, reflectance);
  report("far gap", solution);
  const auto radiosity = kFarReflectance * solution.getDirect(0, sideFacing(mesh, 0, between)).getRed();
  return solution.getIndirect(1, sideFacing(mesh, 1, between)).getRed() / radiosity;
}

void testBounceAcrossAGap() {
  const auto square = bounceAcrossAGap(squareXY(0, 1, 0, 1, kSphereCentreZ));
  const auto corners = squareXY(0, 1, 0, 1, kSphereCentreZ);
  const auto triangle = bounceAcrossAGap({corners[0], corners[1], corners[2]});
  std::printf("far gap: form factor %.6f of a square, %.6f of a triangle\n", square, triangle);
  check(relativeError(square, kFarSquareFactor) < kFarFactorTolerance,
        "far gap: the black square's H_ind over the lit square's radiosity is their form factor within 3%");
  check(relativeError(triangle, kFarTriangleFactor) < kFarFactorTolerance,
        "far gap: a clipped element of half the square sends half as much, within 3%");
}

// The mean H_ind of a black square under its own light of ownIntensity, facing a square 1 away that
// reflects half of a faint light.
GMANColor faintBounce(double ownIntensity) {
  const auto between = GMANPoint(0.5f, 0.5f, 5.5f);
  const auto faint = pointLight(between, kFaintIntensity);
  const auto own = pointLight(between, ownIntensity);
  auto builder = gman::WorldBuilder();
  auto reflectingOwner = polygon(squareXY(0, 1, 0, 1, 5), opaqueAppearance({&faint}));
  auto const* const reflecting = reflectingOwner.get();
  builder.add(std::move(reflectingOwner));
  builder.add(polygon(squareXY(0, 1, 0, 1, 6), opaqueAppearance({&own})));
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, kSquareMaxEdge);

  const auto reflectingEnd = runEnd(mesh, 0, reflecting);
  const auto count = mesh.getElementCount();
  auto reflectance = uniformReflectance(count, 0.0);
  for (auto e = std::size_t{0}; e < reflectingEnd; ++e) {
    reflectance[e] = GMANColor(0.5f, 0.5f, 0.5f);
  }
  const auto solution = solveSerial(mesh, occluder, reflectance);
  return areaMean(solution, reflectingEnd, count,
                  [&](std::size_t e) { return solution.getIndirect(e, sideFacing(mesh, e, between)); });
}

void testFaintBounce() {
  const auto alone = faintBounce(0).getRed();
  const auto glared = faintBounce(kGlaringIntensity).getRed();
  std::printf("faint bounce: H_ind=%.6g, beside its own direct light %.6g\n", alone, glared);
  check(alone > 0, "faint bounce: the black square gains H_ind");
  check(relativeError(glared, alone) < kFaintBounceTolerance,
        "faint bounce: strong direct light on the black square leaves its H_ind as it was");
}

void testLatestHalfSlope() {
  auto turning = std::vector<gman::Real>{0};
  for (auto shot = std::size_t{1}; shot <= 2 * kTurnShot; ++shot) {
    const auto fall = shot <= kTurnShot ? gman::Real{1} : gman::Real{3};
    turning.push_back(turning.back() - fall);
  }
  check(gman::latestHalfSlope(turning) == -3, "latest half slope: a line that turns halfway gives its later slope");
  check(gman::latestHalfSlope(std::vector<gman::Real>{5, 3}) == -2,
        "latest half slope: two values give their difference");
}

const std::string kProgressLog = "radiosityprogress.log";
const std::string kProgressMark = "Radiosity: ";

// The text after "Radiosity: " of every line solve logs under that prefix, in order.
template <class Solve> std::vector<std::string> radiosityLinesDuring(Solve const& solve) {
  std::remove(kProgressLog.c_str());
  setLogFile(kProgressLog.c_str());
  setScreenOutput(false);
  solve();
  setLogFile("/dev/null");
  setScreenOutput(true);

  auto in = std::ifstream(kProgressLog);
  auto lines = std::vector<std::string>();
  auto line = std::string();
  while (std::getline(in, line)) {
    const auto at = line.find(kProgressMark);
    if (at != std::string::npos) {
      lines.push_back(line.substr(at + kProgressMark.size()));
    }
  }
  return lines;
}

std::vector<std::string> linesContaining(std::vector<std::string> const& lines, std::string_view part) {
  auto found = std::vector<std::string>();
  for (auto const& line : lines) {
    if (line.find(part) != std::string::npos) {
      found.push_back(line);
    }
  }
  return found;
}

struct ShotTrace {
  bool parsed = false;
  std::size_t shot = 0;
  std::size_t side = 0;
  gman::WideReal share = 0;
  gman::WideReal unshot = 0;
  gman::WideReal seconds = 0;
};

ShotTrace parseShotTrace(std::string const& line) {
  auto in = std::istringstream(line);
  auto trace = ShotTrace();
  auto words = std::array<std::string, 6>();
  in >> words[0] >> words[1] >> trace.shot >> words[2] >> trace.side >> words[3] >> trace.share >> words[4] >>
      trace.unshot >> words[5] >> trace.seconds;
  trace.parsed = !in.fail() && words[0] == "trace:" && words[1] == "shot" && words[2] == "side" &&
                 words[3] == "share" && words[4] == "unshot" && words[5] == "seconds";
  return trace;
}

std::vector<ShotTrace> shotTraces(std::vector<std::string> const& lines) {
  auto traces = std::vector<ShotTrace>();
  for (auto const& line : linesContaining(lines, "trace: ")) {
    traces.push_back(parseShotTrace(line));
  }
  return traces;
}

// The shots of each round in order, a round being a run of one unshot fraction.
std::vector<std::size_t> roundSizes(std::vector<ShotTrace> const& traces) {
  auto sizes = std::vector<std::size_t>();
  for (auto i = std::size_t{0}; i < traces.size(); ++i) {
    if (i == 0 || traces[i].unshot != traces[i - 1].unshot) {
      sizes.push_back(0);
    }
    ++sizes.back();
  }
  return sizes;
}

// The lines solve logs at the debug level, its shot trace among them.
template <class Solve> std::vector<std::string> debugLinesDuring(Solve const& solve) {
  setLogLevel(LOGLVL_DEBUG);
  auto lines = radiosityLinesDuring(solve);
  setLogLevel(LOGLVL_WARNING);
  return lines;
}

struct LoggedSolve {
  GMANRadiositySolution solution;
  std::vector<std::string> shootingLines;
  std::vector<std::string> lines;
  std::vector<ShotTrace> traces;
  gman::WideReal seconds = 0;
};

std::vector<std::string> linesStarting(std::vector<std::string> const& lines, std::string_view prefix) {
  auto found = std::vector<std::string>();
  std::ranges::copy_if(lines, std::back_inserter(found),
                       [&](std::string const& line) { return line.starts_with(prefix); });
  return found;
}

// The world of builder meshed at maxEdge and solved, with progress and the shot trace.
LoggedSolve solveLogged(gman::WorldBuilder builder, RtFloat maxEdge, std::vector<GMANColor> const& reflectance,
                        std::vector<GMANColor> const& transmittance, std::chrono::duration<gman::WideReal> heartbeat,
                        int workers = 1) {
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, maxEdge);

  auto logged = LoggedSolve();
  logged.lines = debugLinesDuring([&] {
    const auto start = std::chrono::steady_clock::now();
    logged.solution = GMANRadiositySolver().solve(mesh, occluder, reflectance, transmittance,
                                                  GMANRadiositySolver::kDefaultSamples, workers, true, heartbeat);
    logged.seconds = std::chrono::duration<gman::WideReal>(std::chrono::steady_clock::now() - start).count();
  });
  logged.shootingLines = linesContaining(logged.lines, " shots at ");
  logged.traces = shotTraces(logged.lines);
  return logged;
}

LoggedSolve solveCappedCube(std::chrono::duration<gman::WideReal> heartbeat) {
  const auto light = pointLight(GMANPoint(0.0f, 0.0f, (RtFloat)kSphereCentreZ), 1.0);
  auto builder = gman::WorldBuilder();
  addCube(builder, kCubeEdge / 2, kSphereCentreZ, opaqueAppearance({&light}));
  builder.add(polygon(squareXY(0, 1, 0, 1, kSphereCentreZ + kCardDistance), opaqueAppearance({})));
  auto reflectance = uniformReflectance(kShotCapElements, kShotCapReflectance);
  reflectance.back() = GMANColor();
  return solveLogged(std::move(builder), kOneElementEdge, reflectance, uniformReflectance(kShotCapElements, 0.0),
                     heartbeat);
}

// Two unit squares facing each other, 1 apart.
gman::WorldBuilder facingSquares(GMANLight const& light) {
  auto builder = gman::WorldBuilder();
  builder.add(polygon(squareXY(0, 1, 0, 1, 5), opaqueAppearance({&light})));
  builder.add(polygon(squareXY(0, 1, 0, 1, 6), opaqueAppearance({&light})));
  return builder;
}

// A lit square with rho = 0 on every element: unshot starts and stays at
// 0, so the solve returns before its first shot.
void testNoDirectPower() {
  const auto lightPosition = GMANPoint(0.5f, 0.5f, 6.0f);
  const auto light = pointLight(lightPosition, 1.0);
  auto builder = gman::WorldBuilder();
  builder.add(polygon(squareXY(0, 1, 0, 1, 5), opaqueAppearance({&light})));
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, kNoDirectPowerMaxEdge);

  const auto count = mesh.getElementCount();
  const auto solution = solveSerial(mesh, occluder, uniformReflectance(count, 0.0));
  report("no direct power", solution);

  const auto progressLines = debugLinesDuring([&] {
    GMANRadiositySolver().solve(mesh, occluder, uniformReflectance(count, 0.0), GMANRadiositySolver::kDefaultSamples, 1,
                                true);
  });
  check(progressLines.size() == 2 &&
            progressLines.front().starts_with("direct light at " + std::to_string(count) + " elements in ") &&
            progressLines.back().find("direct light misses every diffuse surface") != std::string::npos,
        "no direct power: a solve with progress on logs its direct light, then one line saying there is none");

  const auto lit = sideFacing(mesh, 0, lightPosition);
  auto litDirect = double{0};
  auto everyIndirectZero = true;
  for (auto e = std::size_t{0}; e < count; ++e) {
    litDirect = std::max(litDirect, (double)solution.getDirect(e, lit).getRed());
    for (const auto side : {GMANRadiositySide::front, GMANRadiositySide::back}) {
      auto const& indirect = solution.getIndirect(e, side);
      everyIndirectZero =
          everyIndirectZero && indirect.getRed() == 0 && indirect.getGreen() == 0 && indirect.getBlue() == 0;
    }
  }

  auto everyNodeIndirectZero = true;
  for (auto n = std::size_t{0}; n < mesh.getNodeCount(); ++n) {
    for (const auto side : {GMANRadiositySide::front, GMANRadiositySide::back}) {
      auto const& nodeIndirect = solution.getNodeIndirect(n, side);
      everyNodeIndirectZero = everyNodeIndirectZero && nodeIndirect.getRed() == 0 && nodeIndirect.getGreen() == 0 &&
                              nodeIndirect.getBlue() == 0;
    }
  }

  std::printf("no direct power: elements=%zu litDirect=%.6g\n", count, litDirect);
  check(litDirect > 0, "no direct power: the lit side's H_d is greater than 0");
  check(everyIndirectZero, "no direct power: every element side's H_ind is exactly 0");
  check(everyNodeIndirectZero, "no direct power: every node side's H_ind is exactly 0");
}

// The message of the GMANError that solve throws for these arguments, empty where it throws none.
std::string rejection(GMANRadiosityMesh const& mesh, GMANRayOccluder const& occluder,
                      std::vector<GMANColor> const& reflectance, std::vector<GMANColor> const& transmittance,
                      std::size_t samples = GMANRadiositySolver::kDefaultSamples) {
  try {
    GMANRadiositySolver().solve(mesh, occluder, reflectance, transmittance, samples, 1);
  } catch (GMANError const& error) {
    return error.getMessage();
  }
  return {};
}

void testRejectsBadInput() {
  const auto light = pointLight(GMANPoint(0.5f, 0.5f, 6.0f), 1.0);
  auto builder = gman::WorldBuilder();
  builder.add(polygon(squareXY(0, 1, 0, 1, 5), opaqueAppearance({&light})));
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, 0.5f);

  const auto count = mesh.getElementCount();
  const auto valid = uniformReflectance(count, 0.5);
  auto tooBright = valid;
  tooBright[1] = GMANColor(0.5f, 1.5f, 0.5f);
  auto negative = valid;
  negative[0] = GMANColor(0.5f, 0.5f, -0.1f);
  const auto noTransmission = uniformReflectance(count, 0.0);

  const auto reflectanceOutOfRange = std::string("a surface's reflectance is outside [0, 1]");
  const auto unevenRoot = std::string("samples must be a perfect square with an even root");
  check(rejection(mesh, occluder, valid, noTransmission).empty() &&
            rejection(mesh, occluder, valid, noTransmission, 4).empty(),
        "bad input: valid reflectance, transmittance and sample counts solve");
  check(rejection(mesh, occluder, uniformReflectance(count + 1, 0.5), noTransmission) == "one reflectance per element",
        "bad input: a reflectance count mismatch throws, naming the count");
  check(rejection(mesh, occluder, tooBright, noTransmission) == reflectanceOutOfRange &&
            rejection(mesh, occluder, negative, noTransmission) == reflectanceOutOfRange,
        "bad input: a reflectance channel outside [0, 1] throws, naming the range");
  check(rejection(mesh, occluder, valid, noTransmission, 9) == unevenRoot &&
            rejection(mesh, occluder, valid, noTransmission, 15) == unevenRoot &&
            rejection(mesh, occluder, valid, noTransmission, 0) == unevenRoot,
        "bad input: a sample count that is not a square of an even root throws, naming the rule");

  auto opaqueRejects = false;
  try {
    GMANRadiositySolver().solve(mesh, occluder, valid, 9, 1);
  } catch (GMANError const&) {
    opaqueRejects = true;
  }
  check(opaqueRejects, "bad input: a solve without a transmittance takes the caller's sample count");

  auto transmitsTooMuch = noTransmission;
  transmitsTooMuch[1] = GMANColor(0.5f, 1.5f, 0.5f);
  auto transmitsNegative = noTransmission;
  transmitsNegative[0] = GMANColor(0.5f, 0.5f, -0.1f);
  const auto transmittanceOutOfRange = std::string("a surface's transmittance is outside [0, 1]");
  check(rejection(mesh, occluder, valid, uniformReflectance(count + 1, 0.0)) == "one transmittance per element",
        "bad input: a transmittance count mismatch throws, naming the count");
  check(rejection(mesh, occluder, valid, transmitsTooMuch) == transmittanceOutOfRange &&
            rejection(mesh, occluder, valid, transmitsNegative) == transmittanceOutOfRange,
        "bad input: a transmittance channel outside [0, 1] throws, naming the range");
}

// A closed box of polygons lit by a point light inside it, a sphere that
// shoots to itself, and a polygon of Os kEnclosureBlockerOs between the
// light and part of the box. Every element reflects kEnclosureReflectance.
class Enclosure {
public:
  explicit Enclosure(RtFloat maxEdge)
      : light(pointLight(GMANPoint(0.0f, 1.2f, (RtFloat)kEnclosureCentreZ), kEnclosureIntensity)), occluder(bvh) {
    auto builder = gman::WorldBuilder();
    const auto h = kEnclosureEdge / 2;
    const auto lit = opaqueAppearance({&light});
    auto const at = [](double x, double y, double z) {
      return GMANPoint((RtFloat)x, (RtFloat)y, (RtFloat)(kEnclosureCentreZ + z));
    };
    builder.add(polygon({at(-h, -h, -h), at(h, -h, -h), at(h, h, -h), at(-h, h, -h)}, lit));
    builder.add(polygon({at(-h, -h, h), at(-h, h, h), at(h, h, h), at(h, -h, h)}, lit));
    builder.add(polygon({at(-h, -h, -h), at(-h, h, -h), at(-h, h, h), at(-h, -h, h)}, lit));
    builder.add(polygon({at(h, -h, -h), at(h, -h, h), at(h, h, h), at(h, h, -h)}, lit));
    builder.add(polygon({at(-h, -h, -h), at(-h, -h, h), at(h, -h, h), at(h, -h, -h)}, lit));
    builder.add(polygon({at(-h, h, -h), at(h, h, -h), at(h, h, h), at(-h, h, h)}, lit));

    auto sphere = gman::make<GMANRaySphere>((RtFloat)kEnclosureSphereRadius, (RtFloat)-kEnclosureSphereRadius,
                                            (RtFloat)kEnclosureSphereRadius, 360.0f, GMANParameterList(),
                                            translation(-0.8, -1.0, kEnclosureCentreZ));
    sphere->setAppearance(lit);
    builder.add(std::move(sphere));

    auto blocker = opaqueAppearance({});
    blocker.Os = GMANColor((RtFloat)kEnclosureBlockerOs, (RtFloat)kEnclosureBlockerOs, (RtFloat)kEnclosureBlockerOs);
    builder.add(polygon({at(1.0, -0.5, -1.0), at(1.0, -0.5, 1.0), at(1.0, 1.8, 1.0), at(1.0, 1.8, -1.0)}, blocker));

    world = std::move(builder).freeze();
    bvh.build(world);
    mesh.build(world, maxEdge);
    reflectance = uniformReflectance(mesh.getElementCount(), kEnclosureReflectance);
  }

  GMANRadiositySolution solve(int workers) const {
    return GMANRadiositySolver().solve(mesh, occluder, reflectance, GMANRadiositySolver::kDefaultSamples, workers);
  }

  GMANRadiositySolution solveLogged(std::chrono::duration<gman::WideReal> heartbeat) const {
    return GMANRadiositySolver().solve(mesh, occluder, reflectance, GMANRadiositySolver::kDefaultSamples, 1, true,
                                       heartbeat);
  }

  std::size_t elementCount() const { return mesh.getElementCount(); }

private:
  GMANLight light;
  GMANWorld world;
  GMANRayBVH bvh;
  GMANRayOccluder occluder;
  GMANRadiosityMesh mesh;
  std::vector<GMANColor> reflectance;
};

bool isFiniteColor(GMANColor const& c) {
  return std::isfinite(c.getRed()) && std::isfinite(c.getGreen()) && std::isfinite(c.getBlue());
}

// The percent every shooting line leads with never falls: a heartbeat line
// repeats the high-water mark.
bool percentsNeverFall(std::vector<std::string> const& shootingLines) {
  auto previous = 0;
  for (auto const& line : shootingLines) {
    const auto percent = std::stoi(line);
    if (percent < previous) {
      return false;
    }
    previous = percent;
  }
  return true;
}

// The percent every shooting line leads with is how far the least unshot fraction so far has come
// toward kConvergence, on a log scale.
bool percentsMeasureUnshot(std::vector<std::string> const& shootingLines) {
  constexpr auto mark = std::string_view(" s/shot, ");
  auto travelled = 0.0;
  for (auto const& line : shootingLines) {
    const auto unshot = std::stod(line.substr(line.find(mark) + mark.size()));
    travelled = std::max(travelled, std::log(unshot) / std::log(GMANRadiositySolver::kConvergence));
    if (std::fabs(std::stoi(line) - 100 * std::min(travelled, 1.0)) > kPercentTolerance) {
      return false;
    }
  }
  return true;
}

void testShootingProgressLines() {
  const auto enclosure = Enclosure(kLoggingMaxEdge);
  auto shots = std::size_t{0};
  const auto everyRound = debugLinesDuring([&] { shots = enclosure.solveLogged(kEveryTime).getShotCount(); });
  const auto onPercents = debugLinesDuring([&] { enclosure.solveLogged(kQuietHeartbeat); });
  const auto capped = solveCappedCube(kQuietHeartbeat);
  const auto rounds = roundSizes(shotTraces(everyRound));
  const auto cappedRounds = roundSizes(capped.traces);
  std::printf("shooting progress: elements=%zu shots=%zu rounds=%zu, capped cube %zu lines in %zu rounds\n",
              enclosure.elementCount(), shots, rounds.size(), capped.shootingLines.size(), cappedRounds.size());

  const auto everyRoundLines = linesContaining(everyRound, " shots at ");
  check(everyRoundLines.size() == rounds.size(),
        "shooting progress: a heartbeat that is always due logs a line a round");
  check(!capped.shootingLines.empty() && capped.shootingLines.size() < cappedRounds.size(),
        "shooting progress: with no heartbeat due, a line logs only on a new percent, so some rounds log none");
  check(percentsNeverFall(everyRoundLines), "shooting progress: the percent never falls between lines");

  check(!everyRound.empty() && everyRound.front().starts_with("direct light at 1 of "),
        "shooting progress: the first line is the first element's direct light");
  const auto receiversDone = [](std::vector<std::string> const& lines) {
    return linesContaining(linesContaining(lines, "direct light at "), " elapsed");
  };
  check(receiversDone(everyRound).size() == enclosure.elementCount() && receiversDone(onPercents).empty(),
        "shooting progress: the receiver count logs at every element when due, and on no element when not");
  const auto shooting = linesContaining(everyRound, "shooting ");
  check(shooting.size() == 1 && !rounds.empty() && !everyRoundLines.empty() &&
            everyRoundLines.front().find("(" + std::to_string(rounds.front()) + " shots at ") != std::string::npos,
        "shooting progress: the first shooting line follows the first round");
  const auto estimates = linesContaining(everyRoundLines, " left for ~");
  check(!estimates.empty() && estimates.front() == everyRoundLines.front() &&
            estimates.back().ends_with(" more shots, then the dim surfaces"),
        "shooting progress: from the first round a line gives the time and the shots left");
}

void testShotTrace() {
  const auto enclosure = Enclosure(kLoggingMaxEdge);
  auto shots = std::size_t{0};
  const auto debugLines = debugLinesDuring([&] { shots = enclosure.solve(1).getShotCount(); });
  const auto quietLines = radiosityLinesDuring([&] { enclosure.solve(1); });

  const auto traces = shotTraces(debugLines);
  const auto rounds = roundSizes(traces);
  const auto firstRound = rounds.empty() ? std::size_t{0} : rounds.front();
  auto wellFormed = traces.size() == shots;
  auto sharesValid = true;
  auto sidesInRange = true;
  auto sidesVary = false;
  auto unshotFalls = true;
  for (auto i = std::size_t{0}; i < traces.size(); ++i) {
    wellFormed = wellFormed && traces[i].parsed && traces[i].shot == i + 1 && traces[i].seconds >= 0;
    sharesValid = sharesValid && traces[i].share > 0 && traces[i].share <= 1 && traces[i].unshot > 0;
    sidesInRange = sidesInRange && traces[i].side < 2 * enclosure.elementCount();
    sidesVary = sidesVary || traces[i].side != traces.front().side;
    unshotFalls = unshotFalls && (i < firstRound || traces[i].unshot < traces.front().unshot);
  }
  std::printf("shot trace: shots=%zu rounds=%zu last unshot=%.6g\n", shots, rounds.size(),
              traces.empty() ? 0.0 : traces.back().unshot);
  check(shots > 0 && wellFormed,
        "shot trace: debug level logs one numbered trace line per shot, with no progress asked");
  check(sharesValid && !traces.empty() && std::fabs(traces.front().unshot - 1) < kTraceTolerance,
        "shot trace: each share lies in (0, 1] and the first shot starts from all the direct power");
  check(sidesInRange && sidesVary, "shot trace: every shooter side is a side of the mesh, and the shooters differ");
  check(rounds.size() > 1 && unshotFalls,
        "shot trace: the unshot fraction after the first round stays below the first's");
  check(!traces.empty() && traces.back().unshot > kLastUnshotLow && traces.back().unshot < kLastUnshotHigh,
        "shot trace: the solve stops at kBounceShare of the bounce light absorbed");
  check(linesContaining(quietLines, "trace: ").empty(), "shot trace: warning level logs no trace line");
}

// Two white squares, which absorb nothing, facing each other with a point light between them.
void testWhiteSquares() {
  const auto light = pointLight(GMANPoint(0.5f, 0.5f, 5.5f), 1.0);
  const auto squares = solveLogged(facingSquares(light), kOneElementEdge, uniformReflectance(2, 1.0),
                                   uniformReflectance(2, 0.0), kEveryTime);
  const auto shots = squares.solution.getShotCount();
  std::printf("white squares: elements=%zu shots=%zu\n", squares.solution.getElementCount(), shots);
  check(squares.solution.getElementCount() == 2 && shots > 0 && shots <= kWhiteShotLimit,
        "white squares: a solve that absorbs nothing stops on the direct power");
  check(squares.shootingLines.size() == roundSizes(squares.traces).size() &&
            percentsMeasureUnshot(squares.shootingLines),
        "white squares: the percent is the unshot fraction's way to kConvergence on a log scale");
  auto const& traces = squares.traces;
  check(traces.size() > 1 && traces[0].share == traces[1].share && traces[0].side < traces[1].side,
        "white squares: of two sides of one unshot power, the lower shoots first");
}

// A light of infinite intensity, which leaves no side a power to compare after one round.
void testLightNotFinite() {
  const auto light = pointLight(GMANPoint(0.5f, 0.5f, 5.5f), std::numeric_limits<double>::infinity());
  auto bvh = GMANRayBVH();
  const auto world = facingSquares(light).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, kOneElementEdge);

  auto message = std::string();
  try {
    const auto solution = solveSerial(mesh, occluder, uniformReflectance(mesh.getElementCount(), 0.5));
    report("light not finite", solution);
  } catch (GMANError const& error) {
    message = error.getMessage();
  }
  check(message == "the light is not finite", "light not finite: the solve throws GMANError saying so");
}

// The A_i-weighted sum of value over the first count elements, both sides.
template <class Value> gman::WideReal areaSum(GMANRadiositySolution const& solution, std::size_t count, Value value) {
  auto sum = gman::WideReal{0};
  for (auto e = std::size_t{0}; e < count; ++e) {
    for (const auto side : {GMANRadiositySide::front, GMANRadiositySide::back}) {
      sum += gman::WideReal{solution.getArea(e)} * value(e, side).getRed();
    }
  }
  return sum;
}

// The A_i-weighted H_ind of a closed cube's sides, those of the first count elements, over rho / (1 - rho)
// of their H_d, rho being kRoundReflectance.
gman::WideReal closedCubeBounce(GMANRadiositySolution const& solution, std::size_t count) {
  const auto indirect =
      areaSum(solution, count, [&](std::size_t e, GMANRadiositySide side) { return solution.getIndirect(e, side); });
  const auto direct =
      areaSum(solution, count, [&](std::size_t e, GMANRadiositySide side) { return solution.getDirect(e, side); });
  return indirect / (kRoundReflectance / (1 - kRoundReflectance) * direct);
}

// The cube of edge 2 lit from its centre, its elements' edges at most maxEdge, solved at
// kRoundReflectance with its far faces listed from turn places on.
GMANRadiositySolution solveClosedCube(RtFloat maxEdge, std::size_t turn) {
  const auto light = pointLight(GMANPoint(0.0f, 0.0f, (RtFloat)kSphereCentreZ), 1.0);
  auto builder = gman::WorldBuilder();
  addCube(builder, kCubeEdge, kSphereCentreZ, opaqueAppearance({&light}), turn);
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, maxEdge);
  return solveSerial(mesh, occluder, uniformReflectance(mesh.getElementCount(), kRoundReflectance));
}

void testClosedBox() {
  const auto solution = solveClosedCube(kOneElementEdge, 0);
  report("closed box", solution);
  const auto bounce = closedCubeBounce(solution, solution.getElementCount());
  std::printf("closed box: elements=%zu H_ind power over its closed form %.4f\n", solution.getElementCount(), bounce);
  check(solution.getElementCount() == kBoxElements && relativeError(bounce, 1) < kBoxEnergyTolerance,
        "closed box of 6 elements: the sum of A_i H_ind is rho / (1 - rho) of that of A_i H_d");
}

// The first count elements of total reflecting dim, the rest kBrightReflectance.
std::vector<GMANColor> dimAndBright(std::size_t count, std::size_t total, double dim = kRoundReflectance) {
  auto reflectance = uniformReflectance(total, kBrightReflectance);
  std::ranges::copy(uniformReflectance(count, dim), reflectance.begin());
  return reflectance;
}

// The dim cube, one element a face, before a card lit on the side turned away from it.
LoggedSolve solveBesideCard(std::chrono::duration<gman::WideReal> heartbeat, double reflectance = kRoundReflectance) {
  const auto light = pointLight(GMANPoint(0.0f, 0.0f, (RtFloat)kSphereCentreZ), 1.0);
  const auto bright = pointLight(GMANPoint(0.0f, 0.0f, (RtFloat)(kSphereCentreZ + kBrightDistance)), kBrightIntensity);
  auto builder = gman::WorldBuilder();
  addCube(builder, kCubeEdge, kSphereCentreZ, opaqueAppearance({&light}));
  builder.add(polygon(squareXY(-1, 1, -1, 1, kSphereCentreZ + kBrightDistance - 1), opaqueAppearance({&bright})));
  return solveLogged(std::move(builder), kOneElementEdge, dimAndBright(kBoxElements, kBoxElements + 1, reflectance),
                     uniformReflectance(kBoxElements + 1, 0.0), heartbeat);
}

// The dim cube beside a bright one, both of four elements a face.
LoggedSolve solveBesideCube(int workers) {
  const auto light = pointLight(GMANPoint(0.0f, 0.0f, (RtFloat)kSphereCentreZ), 1.0);
  const auto bright = pointLight(GMANPoint(0.0f, 0.0f, (RtFloat)(kSphereCentreZ + kBrightDistance)), kBrightIntensity);
  auto builder = gman::WorldBuilder();
  addCube(builder, kCubeEdge, kSphereCentreZ, opaqueAppearance({&light}));
  addCube(builder, kCubeEdge, kSphereCentreZ + kBrightDistance, opaqueAppearance({&bright}));
  return solveLogged(std::move(builder), kUnitElementEdge, dimAndBright(kRoundElements, 2 * kRoundElements),
                     uniformReflectance(2 * kRoundElements, 0.0), kEveryTime, workers);
}

void testDimCubes() {
  const auto card = solveBesideCard(kEveryTime);
  const auto cube = solveBesideCube(1);
  report("dim cube, bright card", card.solution);
  report("dim cube, bright cube", cube.solution);
  const auto byCard = closedCubeBounce(card.solution, kBoxElements);
  const auto byCube = closedCubeBounce(cube.solution, kRoundElements);
  const auto lone = closedCubeBounce(solveClosedCube(kOneElementEdge, 0), kBoxElements);
  const auto loneFine = closedCubeBounce(solveClosedCube(kUnitElementEdge, 0), kRoundElements);
  std::printf("dim cube: H_ind power over its closed form %.4f by a card, %.4f alone; %.4f by a cube, %.4f alone\n",
              byCard, lone, byCube, loneFine);
  check(relativeError(byCard, lone) < kDimTolerance, "dim cube: a bright card beside it leaves its H_ind as it was");
  check(relativeError(byCube, loneFine) < kDimTolerance,
        "dim cube: a bright cube beside it leaves its H_ind as it was");
  check(cube.solution.getShotCount() < kDimShotLimit, "dim cube: only the sides over their own least shoot again");

  const auto rising = solveBesideCard(kQuietHeartbeat, kRisingLimitReflectance);
  report("dim cube of rising limits", rising.solution);
  check(rising.solution.getShotCount() < kRisingLimitShots,
        "dim cube: each round of the finish takes its least from the light then");

  for (const auto workers : kIdentityWorkers) {
    check(solutionsBitwiseEqual(cube.solution, solveBesideCube(workers).solution),
          "dim cube: " + std::to_string(workers) + " workers match one bit for bit");
  }
}

// The finish's lines, a round each and one to close, after the solve's closing line.
void testDimSurfaceLines() {
  const auto every = solveBesideCard(kEveryTime);
  const auto rounds = roundSizes(every.traces);
  const auto solveRounds = every.shootingLines.size();
  auto solveShots = std::size_t{0};
  for (auto round = std::size_t{0}; round < solveRounds && round < rounds.size(); ++round) {
    solveShots += rounds[round];
  }
  const auto lines = linesStarting(every.lines, "dim surfaces");
  const auto finishShots = every.solution.getShotCount() - solveShots;
  std::printf("dim surface lines: %zu rounds of the solve, %zu of the finish\n", solveRounds,
              rounds.size() - solveRounds);

  const auto solved = linesStarting(every.lines, "converged after " + std::to_string(solveShots) + " shots, ");
  check(solved.size() == 1 && solved.front().ends_with(", then the dim surfaces"),
        "dim surface lines: a solve that converged closes saying the dim surfaces follow");
  check(rounds.size() > solveRounds && lines.size() == rounds.size() - solveRounds + 1 &&
            std::all_of(lines.begin(), lines.end() - 1,
                        [](std::string const& line) {
                          return line.starts_with("dim surfaces, ") && line.ends_with(", time left unknown");
                        }),
        "dim surface lines: a heartbeat that is always due gives a line a round, with no time left");
  check(!lines.empty() &&
            lines.back().starts_with("dim surfaces converged after " + std::to_string(finishShots) + " more shots in "),
        "dim surface lines: the closing line gives the finish's own shots and time");

  const auto quiet = linesStarting(solveBesideCard(kQuietHeartbeat).lines, "dim surfaces");
  check(quiet.size() == 1 && quiet.front().starts_with("dim surfaces converged after "),
        "dim surface lines: with no heartbeat due, the closing line alone reports the finish");
}

// Two cubes, one in the other, whose faces send on more than arrives, lit by light, before a card lit by bright:
// the card's light is soon spent and the cubes' own grows for as long as it is shot.
gman::WorldBuilder growingCubes(GMANLight const& light, GMANLight const& bright) {
  auto builder = gman::WorldBuilder();
  addCube(builder, kCubeEdge / 2, kSphereCentreZ, opaqueAppearance({&light}));
  addCube(builder, kCubeEdge, kSphereCentreZ, opaqueAppearance({&light}));
  builder.add(polygon(squareXY(-1, 1, -1, 1, kSphereCentreZ + kBrightDistance - 1), opaqueAppearance({&bright})));
  return builder;
}

// The cubes pass share of their light on, the card none.
std::vector<GMANColor> growingTransmittance(double share) {
  auto transmittance = uniformReflectance(kGrowingElements, share);
  transmittance.back() = GMANColor();
  return transmittance;
}

LoggedSolve solveGrowingCubes() {
  const auto light = pointLight(GMANPoint(0.0f, 0.0f, (RtFloat)kSphereCentreZ), 1.0);
  const auto bright = pointLight(GMANPoint(0.0f, 0.0f, (RtFloat)(kSphereCentreZ + kBrightDistance)), kBrightIntensity);
  return solveLogged(growingCubes(light, bright), kOneElementEdge, uniformReflectance(kGrowingElements, kGrowingShare),
                     growingTransmittance(kGrowingShare), kEveryTime);
}

// The message of the GMANError that a solve of builder's world throws, empty where it throws none.
std::string solveError(gman::WorldBuilder builder, RtFloat maxEdge, std::vector<GMANColor> const& reflectance,
                       std::vector<GMANColor> const& transmittance) {
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, maxEdge);
  try {
    solveSerial(mesh, occluder, reflectance, transmittance);
  } catch (GMANError const& error) {
    return error.getMessage();
  }
  return {};
}

void testGrowingLightOverflows() {
  const auto light = pointLight(GMANPoint(0.0f, 0.0f, (RtFloat)kSphereCentreZ), kOverflowIntensity);
  const auto bright = pointLight(GMANPoint(0.0f, 0.0f, (RtFloat)(kSphereCentreZ + kBrightDistance)),
                                 kOverflowIntensity * kBrightIntensity);
  const auto message =
      solveError(growingCubes(light, bright), kOneElementEdge, uniformReflectance(kGrowingElements, kOverflowShare),
                 growingTransmittance(kOverflowShare));
  check(message == "the light is not finite", "growing light: light that overflows in the finish throws GMANError");
}

void testGrowingCubesAtShotCap() {
  const auto capped = solveGrowingCubes();
  report("growing cubes", capped.solution);
  const auto lines = linesStarting(capped.lines, "dim surfaces");
  check(capped.solution.getElementCount() == kGrowingElements && capped.solution.reachedShotCap() &&
            capped.solution.getShotCount() == kGrowingShots &&
            linesStarting(capped.lines, "converged after ").size() == 1,
        "growing light: the solve converges, and the finish stops at the shot cap and reports it");
  check(!lines.empty() && lines.back().starts_with("dim surfaces stopped at the shot cap after "),
        "growing light: the finish's closing line says the shot cap stopped it");
}

void testLeakIntoASealedCube() {
  const auto light = pointLight(GMANPoint(0.0f, 0.0f, 1.0f), 1.0);
  auto builder = gman::WorldBuilder();
  addCube(builder, kCubeEdge, kSphereCentreZ, opaqueAppearance({&light}));
  const auto sealed =
      solveLogged(std::move(builder), kOneElementEdge, uniformReflectance(kBoxElements, kSealedReflectance),
                  uniformReflectance(kBoxElements, kLeakShare), kEveryTime);
  report("leak into a sealed cube", sealed.solution);
  check(sealed.solution.getShotCount() < kSealedShotLimit,
        "sealed cube: light fainter than a Real's rounding takes few shots");
}

// The A_i-weighted H_ind and glow of the elements a cloth test reads, and the solve's shots.
struct ClothSolve {
  gman::WideReal indirect = 0;
  gman::WideReal glow = 0;
  std::size_t shots = 0;
};

ClothSolve solveClothCubes(std::size_t copies) {
  const auto light = pointLight(GMANPoint(0.0f, 0.0f, (RtFloat)kSphereCentreZ), 1.0);
  auto builder = gman::WorldBuilder();
  addCube(builder, kCubeEdge, kSphereCentreZ, opaqueAppearance({&light}));
  for (auto copy = std::size_t{0}; copy < copies; ++copy) {
    addCube(builder, kInnerHalfEdge, kSphereCentreZ, opaqueAppearance({&light}));
  }
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, kOneElementEdge);

  const auto count = mesh.getElementCount();
  auto transmittance = uniformReflectance(count, kClothShare);
  std::fill_n(transmittance.begin(), kBoxElements, GMANColor());
  const auto solution = solveSerial(mesh, occluder, uniformReflectance(count, kClothShare), transmittance);
  report(copies == 1 ? "cloth cube listed once" : "cloth cube listed twice", solution);
  const auto once = 2 * kBoxElements;
  return {areaSum(solution, once, [&](std::size_t e, GMANRadiositySide side) { return solution.getIndirect(e, side); }),
          areaSum(solution, once, [&](std::size_t e, GMANRadiositySide side) { return solution.getGlow(e, side); }),
          solution.getShotCount()};
}

void testShapeListedTwice() {
  const auto once = solveClothCubes(1);
  const auto twice = solveClothCubes(2);
  std::printf("listed twice: H_ind power %.6g and glow %.6g once, %.6g and %.6g twice\n", once.indirect, once.glow,
              twice.indirect, twice.glow);
  check(once.glow > 0 && relativeError(twice.glow, once.glow) < kTwinTolerance,
        "listed twice: a cloth cube passes its light on once");
  check(relativeError(twice.indirect, once.indirect) < kTwinTolerance,
        "listed twice: a cloth cube bounces its light as one cube does");
  check(twice.shots == once.shots, "listed twice: a cloth cube takes the shots of one cube");
}

// The world of builder, its elements' edges at most maxEdge, solved at kRoundReflectance.
GMANRadiositySolution solveRoundWorld(gman::WorldBuilder builder, RtFloat maxEdge) {
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, maxEdge);
  return solveSerial(mesh, occluder, uniformReflectance(mesh.getElementCount(), kRoundReflectance));
}

// The A_i-weighted H_ind of the first of copies small spheres in one place, and the solve's shots.
std::pair<gman::WideReal, std::size_t> solveSmallSpheres(std::size_t copies) {
  const auto light = pointLight(GMANPoint(0.0f, 0.0f, (RtFloat)kSmallDepth), 1.0);
  auto builder = gman::WorldBuilder();
  for (auto copy = std::size_t{0}; copy < copies; ++copy) {
    builder.add(sphereAt(kSmallRadius, kSmallDepth, opaqueAppearance({&light})));
  }
  const auto solution = solveRoundWorld(std::move(builder), kOneElementEdge);
  report(copies == 1 ? "small sphere listed once" : "small sphere listed twice", solution);
  const auto once = solution.getElementCount() / copies;
  return {areaSum(solution, once, [&](std::size_t e, GMANRadiositySide side) { return solution.getIndirect(e, side); }),
          solution.getShotCount()};
}

void testSmallSphereListedTwice() {
  const auto [once, onceShots] = solveSmallSpheres(1);
  const auto [twice, twiceShots] = solveSmallSpheres(2);
  std::printf("small sphere: H_ind power %.6g once, %.6g twice\n", once, twice);
  check(once > 0 && relativeError(twice, once) < kTwinTolerance,
        "small sphere listed twice: it bounces its light as one sphere does");
  check(twiceShots == onceShots, "small sphere listed twice: it takes the shots of one sphere");
}

void testPastedCard() {
  const auto light = pointLight(GMANPoint(0.0f, 0.0f, (RtFloat)kSphereCentreZ), 1.0);
  auto builder = gman::WorldBuilder();
  addCube(builder, kCubeEdge, kSphereCentreZ, opaqueAppearance({&light}));
  builder.add(polygon(squareXY(-kInnerHalfEdge, kInnerHalfEdge, -kInnerHalfEdge, kInnerHalfEdge,
                               kSphereCentreZ + kCubeEdge - kPastedGap),
                      opaqueAppearance({&light})));
  const auto solution = solveRoundWorld(std::move(builder), kUnitElementEdge);
  report("pasted card", solution);
  const auto bounce = closedCubeBounce(solution, kRoundElements);
  std::printf("pasted card: H_ind power over its closed form %.4f\n", bounce);
  check(relativeError(bounce, 1) < kPastedTolerance,
        "pasted card: a card on part of a wall leaves a closed cube its rho H_d / (1 - rho)");
}

// The A_i-weighted H_ind of every element of the closed cube and the crate that lies outside the far wall's plane.
gman::WideReal crateBounce(bool crateFirst) {
  const auto light = pointLight(GMANPoint(-0.8f, -0.75f, 5.2f), 1.0);
  const auto appearance = opaqueAppearance({&light});
  const auto wallDepth = kSphereCentreZ + kCubeEdge;
  auto builder = gman::WorldBuilder();
  if (crateFirst) {
    addCube(builder, kInnerHalfEdge, wallDepth - kInnerHalfEdge, appearance);
  }
  addCube(builder, kCubeEdge, kSphereCentreZ, appearance);
  if (!crateFirst) {
    addCube(builder, kInnerHalfEdge, wallDepth - kInnerHalfEdge, appearance);
  }
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, kUnitElementEdge);

  const auto count = mesh.getElementCount();
  const auto solution = solveSerial(mesh, occluder, uniformReflectance(count, kRoundReflectance));
  report(crateFirst ? "crate listed first" : "crate listed last", solution);
  return areaSum(solution, count, [&](std::size_t e, GMANRadiositySide side) {
    return mesh.getElement(e).centre.getZ() < wallDepth ? solution.getIndirect(e, side) : GMANColor();
  });
}

void testCrateAgainstAWall() {
  const auto first = crateBounce(true);
  const auto last = crateBounce(false);
  std::printf("crate against a wall: H_ind power %.6g listed first, %.6g listed last\n", first, last);
  check(relativeError(first, last) < kCrateTolerance,
        "crate against a wall: the wall sends on what lands beside the crate, whichever is listed first");
}

void testSplitFaces() {
  const auto light = pointLight(GMANPoint(0.0f, 0.0f, (RtFloat)kSphereCentreZ), 1.0);
  const auto appearance = opaqueAppearance({&light});
  auto whole = gman::WorldBuilder();
  addCube(whole, kCubeEdge, kSphereCentreZ, appearance);
  const auto cube = std::move(whole).freeze();
  auto builder = gman::WorldBuilder();
  for (auto const& face : cube.ofType<GMANRayPolygon>()) {
    auto const& corners = face.getOuterLoop();
    builder.add(polygon({corners[3], corners[0], corners[2]}, appearance));
    builder.add(polygon({corners[0], corners[1], corners[2]}, appearance));
  }
  const auto solution = solveRoundWorld(std::move(builder), kSplitMaxEdge);
  report("split faces", solution);
  const auto bounce = closedCubeBounce(solution, solution.getElementCount());
  std::printf("split faces: H_ind power over its closed form %.4f\n", bounce);
  check(relativeError(bounce, 1) < kSplitTolerance,
        "split faces: samples on the edge two faces share send all their light on");
}

// What the black square takes through the cloth card, with the wall behind the card or without it.
ClothSolve solveClothCard(bool onAWall) {
  const auto light = pointLight(GMANPoint(0.0f, 0.0f, (RtFloat)kSphereCentreZ), 1.0);
  const auto wallDepth = kSphereCentreZ + kCubeEdge;
  auto builder = gman::WorldBuilder();
  const auto add = [&](double depth) {
    builder.add(polygon(squareXY(-kCubeEdge, kCubeEdge, -kCubeEdge, kCubeEdge, depth), opaqueAppearance({&light})));
  };
  add(wallDepth + kCubeEdge);
  add(wallDepth - kPastedGap);
  add(kSphereCentreZ - kCubeEdge);
  if (onAWall) {
    add(wallDepth);
  }
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, kOneElementEdge);

  const auto count = mesh.getElementCount();
  auto reflectance = uniformReflectance(count, kRoundReflectance);
  reflectance[0] = GMANColor();
  reflectance[1] = uniformReflectance(1, kClothShare).front();
  auto transmittance = std::vector<GMANColor>(count);
  transmittance[1] = reflectance[1];
  const auto solution = solveSerial(mesh, occluder, reflectance, transmittance);
  report(onAWall ? "cloth card on a wall" : "bare cloth card", solution);
  return {areaSum(solution, 1, [&](std::size_t e, GMANRadiositySide side) { return solution.getIndirect(e, side); }),
          areaSum(solution, 1, [&](std::size_t e, GMANRadiositySide side) { return solution.getGlow(e, side); }),
          solution.getShotCount()};
}

void testClothCardOnAWall() {
  const auto bare = solveClothCard(false);
  const auto walled = solveClothCard(true);
  std::printf("cloth card: H_ind power %.6g and glow %.6g bare, %.6g and %.6g on a wall\n", bare.indirect, bare.glow,
              walled.indirect, walled.glow);
  check(bare.glow > 0 && relativeError(walled.glow, bare.glow) < kTwinTolerance,
        "cloth card on a wall: it passes on its lamp's light as a bare card does");
  check(bare.indirect > 0 && relativeError(walled.indirect, bare.indirect) < kTwinTolerance,
        "cloth card on a wall: it passes on bounce light as a bare card does");
}

void testNodesOnACratesOutline() {
  const auto light = pointLight(GMANPoint(-1.0f, -1.0f, (RtFloat)kSphereCentreZ), 1.0);
  const auto appearance = opaqueAppearance({&light});
  const auto wallDepth = kSphereCentreZ + kOutlineHalfEdge;
  auto builder = gman::WorldBuilder();
  addCube(builder, kInnerHalfEdge, wallDepth - kInnerHalfEdge, appearance);
  addCube(builder, kOutlineHalfEdge, kSphereCentreZ, appearance);
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, kUnitElementEdge);
  const auto count = mesh.getElementCount();
  const auto solution = solveSerial(mesh, occluder, uniformReflectance(count, kRoundReflectance));
  report("crate outline", solution);

  const auto middle = GMANPoint(0.0f, 0.0f, (RtFloat)wallDepth);
  auto covered = kBoxElements;
  while (covered < count && gman::magnitude(GMANVector(middle, mesh.getElement(covered).centre)) > kInnerHalfEdge) {
    ++covered;
  }
  check(covered < count, "crate outline: the far wall has an element under the crate");
  if (covered == count) {
    return;
  }
  const auto side = sideFacing(mesh, covered, GMANPoint(0.0f, 0.0f, (RtFloat)kSphereCentreZ));
  for (const auto node : mesh.getElement(covered).corners) {
    auto sum = gman::WideReal{0};
    auto area = gman::WideReal{0};
    for (auto e = kBoxElements; e < count; ++e) {
      auto const& corners = mesh.getElement(e).corners;
      if (e != covered && std::ranges::find(corners, node) != corners.end()) {
        sum += gman::WideReal{solution.getArea(e)} * solution.getIndirect(e, side).getRed();
        area += solution.getArea(e);
      }
    }
    const auto taken = solution.getNodeIndirect(node, side).getRed();
    std::printf("crate outline: node %zu takes %.6g, the uncovered elements around it %.6g\n", node, taken, sum / area);
    check(sum > 0 && relativeError(taken, sum / area) < kOutlineTolerance,
          "crate outline: a node takes the mean of the uncovered elements around it");
  }
}

// The closed box of four elements a face, listed from each corner in turn.
void testCornerOrder() {
  auto bounces = std::vector<gman::WideReal>();
  for (auto turn = std::size_t{0}; turn < kFaceCorners; ++turn) {
    bounces.push_back(closedCubeBounce(solveClosedCube(kUnitElementEdge, turn), kRoundElements));
  }
  const auto [lowest, highest] = std::ranges::minmax(bounces);
  std::printf("corner order: H_ind power over its closed form %.4f %.4f %.4f %.4f, %.4f apart\n", bounces[0],
              bounces[1], bounces[2], bounces[3], highest - lowest);
  check(highest - lowest < kCornerSpread,
        "corner order: a closed cube's H_ind does not follow the corner its faces' lists start from");
}

// The seconds a shot that the last shooting line gives, infinite without a line.
gman::WideReal lastSecondsAShot(std::vector<std::string> const& shootingLines) {
  constexpr auto mark = std::string_view(" shots at ");
  return shootingLines.empty() ? std::numeric_limits<gman::WideReal>::infinity()
                               : std::stod(shootingLines.back().substr(shootingLines.back().find(mark) + mark.size()));
}

// The shots left that the one line at shots gives, 0 without such a line.
std::size_t shotsLeftAt(std::vector<std::string> const& shootingLines, std::size_t shots) {
  constexpr auto mark = std::string_view(" left for ~");
  const auto lines = linesContaining(linesContaining(shootingLines, "(" + std::to_string(shots) + " shots at "), mark);
  return lines.size() == 1 ? std::stoul(lines.front().substr(lines.front().find(mark) + mark.size())) : 0;
}

void testRounds() {
  const auto light = pointLight(GMANPoint(0.0f, 0.0f, (RtFloat)kSphereCentreZ), 1.0);
  auto builder = gman::WorldBuilder();
  addCube(builder, kCubeEdge, kSphereCentreZ, opaqueAppearance({&light}));
  const auto cube =
      solveLogged(std::move(builder), kUnitElementEdge, uniformReflectance(kRoundElements, kRoundReflectance),
                  uniformReflectance(kRoundElements, 0.0), kEveryTime);
  const auto& solution = cube.solution;
  report("rounds", solution);

  const auto rounds = roundSizes(cube.traces);
  constexpr auto size = GMANRadiositySolver::kShotsPerRound;
  check(rounds.size() > 1 && rounds[0] == size && rounds[1] == size &&
            std::fabs(cube.traces.front().unshot - 1) < kTraceTolerance && cube.traces[size].unshot < 1,
        "rounds: shots 1 to 16 are one round from all the direct power, 17 to 32 the next from less");

  const auto bounce = closedCubeBounce(solution, solution.getElementCount());
  std::printf("rounds: H_ind power over its closed form %.4f\n", bounce);
  check(relativeError(bounce, 1) < kRoundEnergyTolerance,
        "rounds: the sum of A_i H_ind is rho / (1 - rho) of that of A_i H_d within 4%");

  const auto left = shotsLeftAt(cube.shootingLines, kEstimateShots);
  const auto came = solution.getShotCount() - kEstimateShots;
  std::printf("rounds: at %zu shots %zu left, %zu came\n", kEstimateShots, left, came);
  check(left >= came / kEstimateFactor && left <= came * kEstimateFactor,
        "rounds: the shots left at 64 are between half and twice those that came");

  const auto latestHalf = lastSecondsAShot(cube.shootingLines) * kLatestHalfShots;
  std::printf("rounds: latest half %.3g s of %.3g s\n", latestHalf, cube.seconds);
  check(latestHalf <= kThreeFigureRounding * cube.seconds,
        "rounds: the last line's seconds a shot, over its latest half, is within the solve's time");
}

// The mean H_ind inside a closed sphere lit from its centre, with a black card outside it or without.
double insideBounce(bool withCard) {
  const auto centre = GMANPoint(0.0f, 0.0f, (RtFloat)kSphereCentreZ);
  const auto light = pointLight(centre, kSphereIntensity);
  auto builder = gman::WorldBuilder();
  auto sphereOwner = sphereAt(kSphereRadius, kSphereCentreZ, opaqueAppearance({&light}));
  auto const* const sphere = sphereOwner.get();
  builder.add(std::move(sphereOwner));
  if (withCard) {
    builder.add(
        polygon(squareXY(-kCardHalfEdge, kCardHalfEdge, -kCardHalfEdge, kCardHalfEdge, kSphereCentreZ + kCardDistance),
                opaqueAppearance({})));
  }
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, kCardedMaxEdge);

  const auto sphereEnd = runEnd(mesh, 0, sphere);
  auto reflectance = uniformReflectance(mesh.getElementCount(), 0.0);
  for (auto e = std::size_t{0}; e < sphereEnd; ++e) {
    reflectance[e] = GMANColor((RtFloat)kCardedReflectance, (RtFloat)kCardedReflectance, (RtFloat)kCardedReflectance);
  }
  const auto solution = solveSerial(mesh, occluder, reflectance);
  report(withCard ? "sphere with card" : "sphere without card", solution);
  return areaMean(solution, 0, sphereEnd,
                  [&](std::size_t e) { return solution.getIndirect(e, sideFacing(mesh, e, centre)); })
      .getRed();
}

void testCardOutsideSphere() {
  const auto without = insideBounce(false);
  const auto with = insideBounce(true);
  std::printf("card outside a sphere: H_ind=%.6g without, %.6g with\n", without, with);
  check(without > 0 && relativeError(with, without) < kCardTolerance,
        "card outside a sphere: a surface no light reaches leaves the sphere's H_ind as it was");
}

// A lit square reflecting half its light, which the pass meshes, finds the
// reflectance of and solves, with progress requested or not, at the debug level
// or at the default.
std::vector<std::string> passLines(bool progress, bool debugging) {
  const auto light = pointLight(GMANPoint(0.5f, 0.5f, 6.0f), 1.0);
  auto appearance = opaqueAppearance({&light});
  appearance.Cs = GMANColor(0.5f, 0.5f, 0.5f);
  auto builder = gman::WorldBuilder();
  builder.add(polygon(squareXY(0, 1, 0, 1, 5), appearance));
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto options = GMANOptions();
  options.setRadiosityElementSize(kPassElementSize);
  options.setNamedOption("statistics", "progress", std::vector<int>{progress ? 1 : 0});
  const auto prepare = [&] { GMANRadiosityPass().prepare(world, occluder, options); };
  return debugging ? debugLinesDuring(prepare) : radiosityLinesDuring(prepare);
}

void testSetupPhaseLines() {
  check(passLines(false, false).empty(), "setup phases: a pass without progress requested logs no radiosity line");
  check(passLines(true, false).empty(), "setup phases: a quick pass with progress requested logs nothing by default");
  const auto unasked = passLines(false, true);
  check(linesContaining(unasked, "trace: ").size() == unasked.size(),
        "setup phases: without progress requested the debug level logs the shot trace alone");

  const auto lines = passLines(true, true);
  const auto positionOf = [&](std::string_view prefix) {
    for (auto i = std::size_t{0}; i < lines.size(); ++i) {
      if (lines[i].starts_with(prefix)) {
        return i;
      }
    }
    return lines.size();
  };
  const auto meshing = positionOf("meshing the scene at element size 0.5");
  const auto meshed = positionOf("meshed ");
  const auto reflected = positionOf("reflectance at ");
  const auto direct = positionOf("direct light at ");
  const auto shooting = positionOf("shooting ");
  const auto averaged = positionOf("node averages in ");
  check(meshing < meshed && meshed < reflected && reflected < direct && direct < shooting && shooting < averaged &&
            averaged + 1 == lines.size(),
        "setup phases: meshing, reflectance, direct light, shooting and node averages log in that order");

  auto elements = std::size_t{0};
  if (meshed < lines.size()) {
    elements = std::stoul(lines[meshed].substr(std::string_view("meshed ").size()));
  }
  check(elements > 0 && reflected < lines.size() && direct < lines.size() &&
            lines[meshed].starts_with("meshed " + std::to_string(elements) + " elements in ") &&
            lines[reflected].starts_with("reflectance at " + std::to_string(elements) + " elements in ") &&
            lines[direct].starts_with("direct light at " + std::to_string(elements) + " elements in "),
        "setup phases: each phase's line gives the element count and its time");
}

struct TimedSolve {
  GMANRadiositySolution solution;
  double seconds = 0;
};

TimedSolve timedSolve(Enclosure const& enclosure, int workers) {
  auto const start = std::chrono::steady_clock::now();
  auto solution = enclosure.solve(workers);
  auto const stop = std::chrono::steady_clock::now();
  return {std::move(solution), std::chrono::duration<double>(stop - start).count()};
}

bool hasNonzeroIndirect(GMANRadiositySolution const& solution) {
  for (auto e = std::size_t{0}; e < solution.getElementCount(); ++e) {
    for (const auto side : {GMANRadiositySide::front, GMANRadiositySide::back}) {
      auto const& indirect = solution.getIndirect(e, side);
      if (indirect.getRed() != 0 || indirect.getGreen() != 0 || indirect.getBlue() != 0) {
        return true;
      }
    }
  }
  return false;
}

GMANLight areaLight(double radiance) {
  auto const channel = (RtFloat)radiance;
  return GMANLight(GMAN_LIGHT_AREA, GMANColor(channel, channel, channel), GMANPoint(), GMANVector());
}

gman::Appearance lampAppearance(GMANLight const& light) {
  auto appearance = opaqueAppearance({});
  appearance.areaLight = &light;
  return appearance;
}

// A one-face polygon mesh, as a RIB Polygon is, with appearance on the face and the mesh.
struct OneFaceMesh {
  gman::Owned<GMANRayPolygonMesh> mesh;
  GMANRayPolygon const* face = nullptr;
};

OneFaceMesh oneFaceMesh(std::vector<GMANPoint> vertices, gman::Appearance const& appearance) {
  auto face = polygon(std::move(vertices), appearance);
  auto const* const faceAddress = face.get();
  auto faces = std::vector<gman::Owned<GMANRayPolygon>>();
  faces.push_back(std::move(face));
  auto mesh = gman::make<GMANRayPolygonMesh>(std::move(faces));
  mesh->setAppearance(appearance);
  return {std::move(mesh), faceAddress};
}

// A world, its BVH, its radiosity mesh and its area lamps.
class LampWorld {
public:
  LampWorld(gman::WorldBuilder builder, RtFloat elementSize) : world(std::move(builder).freeze()) {
    bvh.build(world);
    mesh.build(world, elementSize);
    lamps = gman::emitters(world);
    std::erase_if(lamps, [](gman::Emitter const& emitter) { return emitter.shape == nullptr; });
  }

  GMANRadiosityMesh const& getMesh() const { return mesh; }

  std::vector<gman::Emitter> const& getLamps() const { return lamps; }

  // The solve of black surfaces that pass transmittance diffusely.
  GMANRadiositySolution solveTransmitting(std::vector<GMANColor> const& transmittance) const {
    const auto occluder = GMANRayOccluder(bvh);
    const auto black = std::vector<GMANColor>(mesh.getElementCount());
    return GMANRadiositySolver().solve(mesh, occluder, black, transmittance, lamps,
                                       GMANRadiositySolver::kDefaultSamples, 1);
  }

  GMANRadiositySolution solve(std::vector<GMANColor> const& reflectance, int workers = 1, bool progress = false,
                              std::chrono::duration<gman::WideReal> heartbeat = kQuietHeartbeat) const {
    const auto occluder = GMANRayOccluder(bvh);
    const auto black = std::vector<GMANColor>(mesh.getElementCount());
    return GMANRadiositySolver().solve(mesh, occluder, reflectance, black, lamps, GMANRadiositySolver::kDefaultSamples,
                                       workers, progress, heartbeat);
  }

private:
  GMANWorld world;
  GMANRayBVH bvh;
  GMANRadiosityMesh mesh;
  std::vector<gman::Emitter> lamps;
};

bool isBlackColor(GMANColor const& c) { return c.getRed() == 0 && c.getGreen() == 0 && c.getBlue() == 0; }

// H_d of each element in [begin, end) on both sides is black.
bool directIsBlack(GMANRadiositySolution const& solution, std::size_t begin, std::size_t end) {
  auto black = true;
  for (auto e = begin; e < end; ++e) {
    black = black && isBlackColor(solution.getDirect(e, GMANRadiositySide::front)) &&
            isBlackColor(solution.getDirect(e, GMANRadiositySide::back));
  }
  return black;
}

// A sphere lamp at the centre of a sphere of radius R, whose inner sides see it under
// f = (r / R)^2: H_d = L f and H_d + H_ind = H_d / (1 - rho (1 - f) - rho rho_l f), rho_l the
// lamp's own reflectance.
void testLampInClosedSphere() {
  const auto light = areaLight(kLampRadiance);
  const auto centre = GMANPoint(0.0f, 0.0f, (RtFloat)kSphereCentreZ);
  auto builder = gman::WorldBuilder();
  auto wallOwner = sphereAt(kSphereRadius, kSphereCentreZ, opaqueAppearance({}));
  auto const* const wall = wallOwner.get();
  builder.add(std::move(wallOwner));
  builder.add(sphereAt(kLampRadius, kSphereCentreZ, lampAppearance(light)));
  const auto scene = LampWorld(std::move(builder), kSphereMaxEdge);
  auto const& mesh = scene.getMesh();
  const auto wallEnd = runEnd(mesh, 0, wall);
  const auto count = mesh.getElementCount();
  check(scene.getLamps().size() == 1 && wallEnd >= 100 && count > wallEnd,
        "lamp sphere: one lamp inside a wall of at least 100 elements");

  const auto f = (kLampRadius / kSphereRadius) * (kLampRadius / kSphereRadius);
  const auto expectedDirect = kLampRadiance * f;
  for (const auto rho : kLampWallReflectances) {
    for (const auto rhoLamp : kLampOwnReflectances) {
      auto reflectance = uniformReflectance(count, rho);
      for (auto e = wallEnd; e < count; ++e) {
        reflectance[e] = GMANColor((RtFloat)rhoLamp, (RtFloat)rhoLamp, (RtFloat)rhoLamp);
      }
      const auto solution = scene.solve(reflectance);
      const auto direct = areaMean(solution, 0, wallEnd, [&](std::size_t e) {
                            return solution.getDirect(e, sideFacing(mesh, e, centre));
                          }).getRed();
      const auto indirect = areaMean(solution, 0, wallEnd, [&](std::size_t e) {
                              return solution.getIndirect(e, sideFacing(mesh, e, centre));
                            }).getRed();
      const auto expectedIndirect = expectedDirect / (1 - rho * (1 - f) - rho * rhoLamp * f) - expectedDirect;
      const auto label =
          "lamp sphere rho=" + std::to_string(rho).substr(0, 3) + " rho_l=" + std::to_string(rhoLamp).substr(0, 3);
      std::printf("%s: H_d=%.6f expected %.6f, H_ind=%.6f expected %.6f\n", label.c_str(), direct, expectedDirect,
                  indirect, expectedIndirect);
      check(relativeError(direct, expectedDirect) < kLampDirectTolerance, label + ": mean H_d is L f within 0.5%");
      check(relativeError(indirect, expectedIndirect) < kLampIndirectTolerance,
            label + ": mean H_ind matches the closed form within 3.5%");
      check(directIsBlack(solution, wallEnd, count), label + ": the lamp's own H_d is 0");
    }
  }
}

struct ClothCase {
  double wallRho;
  double globeRho;
  GMANColor globeTau;
  double indirectTolerance;
};

// The closed forms of one channel: the light on the inside and the outside of the globe and on the
// wall, and the glow on the wall.
struct GlobeLight {
  double inside;
  double outside;
  double wall;
  double wallGlow;
};

// With f = r^2 of the globe's radius r under a wall of radius 1 and D = 1 / r^2,
// H_i = D + rho_g H_i + tau_g H_o, H_o = rho_w H_w and
// H_w = f (rho_g H_o + tau_g H_i) + (1 - f) rho_w H_w.
GlobeLight globeLight(double rhoW, double rhoG, double tauG) {
  const auto f = kGlobeRadius * kGlobeRadius;
  const auto direct = kGlobeIntensity / f;
  const auto glow = f * tauG * direct;
  const auto wall = glow / (1 - rhoG) / (1 - f * rhoG * rhoW - (1 - f) * rhoW - f * tauG * tauG * rhoW / (1 - rhoG));
  const auto outside = rhoW * wall;
  return {(direct + tauG * outside) / (1 - rhoG), outside, wall, glow};
}

// A diffuse transmitting globe of radius kGlobeRadius at the centre of the closed sphere's wall,
// lit by a point light at their common centre.
class Globe {
public:
  Globe() : centre(0.0f, 0.0f, (RtFloat)kSphereCentreZ), light(pointLight(centre, kGlobeIntensity)), occluder(bvh) {
    auto builder = gman::WorldBuilder();
    auto wallOwner = sphereAt(kSphereRadius, kSphereCentreZ, opaqueAppearance({&light}));
    auto const* const wall = wallOwner.get();
    builder.add(std::move(wallOwner));
    builder.add(sphereAt(kGlobeRadius, kSphereCentreZ, opaqueAppearance({&light})));
    world = std::move(builder).freeze();
    bvh.build(world);
    mesh.build(world, kSphereMaxEdge);
    wallEnd = runEnd(mesh, 0, wall);
  }

  GMANRadiositySolution solve(ClothCase const& cloth, int workers) const {
    const auto count = mesh.getElementCount();
    auto reflectance = uniformReflectance(count, cloth.wallRho);
    auto transmittance = uniformReflectance(count, 0.0);
    for (auto e = wallEnd; e < count; ++e) {
      reflectance[e] = GMANColor((RtFloat)cloth.globeRho, (RtFloat)cloth.globeRho, (RtFloat)cloth.globeRho);
      transmittance[e] = cloth.globeTau;
    }
    return GMANRadiositySolver().solve(mesh, occluder, reflectance, transmittance, GMANRadiositySolver::kDefaultSamples,
                                       workers);
  }

  GMANRadiosityMesh const& getMesh() const { return mesh; }
  std::size_t getWallEnd() const { return wallEnd; }
  GMANPoint const& getCentre() const { return centre; }

private:
  GMANPoint centre;
  GMANLight light;
  GMANWorld world;
  GMANRayBVH bvh;
  GMANRayOccluder occluder;
  GMANRadiosityMesh mesh;
  std::size_t wallEnd = 0;
};

std::array<double, 3> channels(GMANColor const& c) { return {c.getRed(), c.getGreen(), c.getBlue()}; }

// Whether measured is within tolerance of expected, and no more than kGlobeExcess above it.
void checkGlobeMean(std::string const& what, double measured, double expected, double tolerance) {
  std::printf("%s: %.5f, expected %.5f\n", what.c_str(), measured, expected);
  check(std::fabs(measured - expected) <= tolerance * expected + kGlobeDark,
        what + " is within tolerance of its closed form");
  check(measured <= (1 + kGlobeExcess) * expected + kGlobeDark, what + " is not above its closed form");
}

void checkGlobeCase(Globe const& globe, ClothCase const& cloth, std::string const& label) {
  auto const& mesh = globe.getMesh();
  const auto solution = globe.solve(cloth, 1);
  const auto wallEnd = globe.getWallEnd();
  const auto count = mesh.getElementCount();
  const auto inner = [&](std::size_t e) { return sideFacing(mesh, e, globe.getCentre()); };

  const auto insideMean =
      areaMean(solution, wallEnd, count, [&](std::size_t e) { return solution.getIndirect(e, inner(e)); });
  const auto outsideMean =
      areaMean(solution, wallEnd, count, [&](std::size_t e) { return solution.getIndirect(e, otherSide(inner(e))); });
  const auto wallMean =
      areaMean(solution, 0, wallEnd, [&](std::size_t e) { return solution.getIndirect(e, inner(e)); });
  const auto glowMean = areaMean(solution, 0, wallEnd, [&](std::size_t e) { return solution.getGlow(e, inner(e)); });

  const auto taus = channels(cloth.globeTau);
  const auto inside = channels(insideMean);
  const auto outside = channels(outsideMean);
  const auto wall = channels(wallMean);
  const auto glow = channels(glowMean);
  const auto directInside = kGlobeIntensity / (kGlobeRadius * kGlobeRadius);
  for (auto i = std::size_t{0}; i < taus.size(); ++i) {
    const auto expected = globeLight(cloth.wallRho, cloth.globeRho, taus[i]);
    const auto name = label + " channel " + std::to_string(i);
    checkGlobeMean(name + " glow on the wall", glow[i], expected.wallGlow, kGlowTolerance);
    checkGlobeMean(name + " H_ind inside the globe", inside[i], expected.inside - directInside,
                   cloth.indirectTolerance);
    checkGlobeMean(name + " H_ind outside the globe", outside[i], expected.outside, cloth.indirectTolerance);
    checkGlobeMean(name + " H_ind on the wall", wall[i], expected.wall - expected.wallGlow, cloth.indirectTolerance);
  }
}

void testClothGlobe() {
  const auto globe = Globe();
  const auto tinted = ClothCase{0.5, 0.3, GMANColor(0.5f, 0.25f, 0.1f), kGlobeIndirectTolerance};
  const auto half = ClothCase{0.5, 0.3, GMANColor(0.5f, 0.5f, 0.5f), kGlobeIndirectTolerance};
  checkGlobeCase(globe, half, "cloth globe (0.5, 0.3, 0.5)");
  checkGlobeCase(globe, tinted, "cloth globe (0.5, 0.3, tinted)");
  checkGlobeCase(globe, {0.0, 0.3, GMANColor(0.5f, 0.5f, 0.5f), kGlobeIndirectTolerance}, "cloth globe (0, 0.3, 0.5)");
  checkGlobeCase(globe, {0.8, 0.0, GMANColor(1.0f, 1.0f, 1.0f), kLosslessIndirectTolerance}, "cloth globe (0.8, 0, 1)");
  check(solutionsBitwiseEqual(globe.solve(half, 1), globe.solve(half, kIdentityWorkers[0])),
        "cloth globe: a solve with cloth gives the same bits with 1 worker and with 3");
}

// The point-to-disk form factor at distance a from the axis of a disk of radius r at height h.
gman::WideReal diskFormFactor(gman::WideReal a, gman::WideReal r, gman::WideReal h) {
  const auto sum = a * a + h * h + r * r;
  return (1 - (a * a + h * h - r * r) / std::sqrt(sum * sum - 4 * a * a * r * r)) / 2;
}

// The mean of diskFormFactor over the floor, by the midpoint rule.
gman::WideReal meanFloorFormFactor() {
  auto total = gman::WideReal{0};
  const auto step = 2 * kFloorHalfEdge / kQuadratureSteps;
  for (auto i = std::size_t{0}; i < kQuadratureSteps; ++i) {
    for (auto j = std::size_t{0}; j < kQuadratureSteps; ++j) {
      const auto x = -kFloorHalfEdge + (i + 0.5) * step;
      const auto y = -kFloorHalfEdge + (j + 0.5) * step;
      total += diskFormFactor(std::hypot(x, y), kDiskRadius, kDiskHeight);
    }
  }
  return total / (kQuadratureSteps * kQuadratureSteps);
}

// A floor at z = kDiskDepth + kDiskHeight under a disk lamp at z = kDiskDepth facing it, with an
// opacity-plateOs plate midway when plate is true.
struct LampFloor {
  LampWorld scene;
  std::size_t floorElements = 0;
  GMANPoint lampCentre;

  // The floor's mean H_d on the side facing the lamp.
  GMANColor meanDirect() const {
    const auto solution = scene.solve(uniformReflectance(scene.getMesh().getElementCount(), 0.0));
    return areaMean(solution, 0, floorElements,
                    [&](std::size_t e) { return solution.getDirect(e, sideFacing(scene.getMesh(), e, lampCentre)); });
  }
};

// A disk lamp at (x, 0, kDiskDepth) facing +z.
gman::Owned<GMANRayDisk> lampDisk(double x, GMANLight const& light) {
  const auto facingFloor = makeTransform(GMANMatrix4(gman::trans<RtFloat>((RtFloat)x, 0.0, (RtFloat)kDiskDepth)));
  auto disk = gman::make<GMANRayDisk>(0.0f, (RtFloat)kDiskRadius, 360.0f, GMANParameterList(), facingFloor);
  disk->setAppearance(lampAppearance(light));
  return disk;
}

LampFloor lampFloor(GMANLight const& light, RtFloat elementSize, std::optional<double> plateOs) {
  const auto floorZ = kDiskDepth + kDiskHeight;
  auto builder = gman::WorldBuilder();
  auto floorOwner =
      polygon(squareXY(-kFloorHalfEdge, kFloorHalfEdge, -kFloorHalfEdge, kFloorHalfEdge, floorZ), opaqueAppearance({}));
  auto const* const floor = floorOwner.get();
  builder.add(std::move(floorOwner));
  builder.add(lampDisk(0, light));
  if (plateOs) {
    auto plate = opaqueAppearance({});
    plate.Os = GMANColor((RtFloat)*plateOs, (RtFloat)*plateOs, (RtFloat)*plateOs);
    builder.add(polygon(squareXY(-2 * kFloorHalfEdge, 2 * kFloorHalfEdge, -2 * kFloorHalfEdge, 2 * kFloorHalfEdge,
                                 kDiskDepth + kDiskHeight / 2),
                        plate));
  }
  auto scene = LampWorld(std::move(builder), elementSize);
  const auto floorElements = runEnd(scene.getMesh(), 0, floor);
  return {std::move(scene), floorElements, GMANPoint(0.0f, 0.0f, (RtFloat)kDiskDepth)};
}

void testLampNearFloor() {
  const auto light = areaLight(1.0);
  const auto expected = meanFloorFormFactor();
  const auto one = lampFloor(light, kOneElementEdge, std::nullopt);
  const auto unit = lampFloor(light, kUnitElementEdge, std::nullopt);
  const auto oneMean = one.meanDirect().getRed();
  const auto unitMean = unit.meanDirect().getRed();
  std::printf("lamp floor: mean form factor %.6f; one element %.6f; elements of edge 1 %.6f\n", expected, oneMean,
              unitMean);
  check(one.floorElements == 1 && unit.floorElements == 16, "lamp floor: the floor meshes to 1 and 16 elements");
  check(relativeError(oneMean, expected) < kOneElementTolerance,
        "lamp floor: one element's H_d is L times the mean form factor within 25%");
  check(relativeError(unitMean, expected) < kUnitElementTolerance,
        "lamp floor: elements of edge 1 give L times the mean form factor within 3%");
}

// A lamp behind a plate that covers every line between lamp and floor.
void testLampShadow() {
  const auto light = areaLight(1.0);
  const auto clear = lampFloor(light, kUnitElementEdge, 0.0).meanDirect().getRed();
  const auto half = lampFloor(light, kUnitElementEdge, 0.5).meanDirect().getRed();
  const auto opaque = lampFloor(light, kUnitElementEdge, 1.0).meanDirect();
  std::printf("lamp shadow: clear %.6f, opacity 0.5 %.6f, opaque %.6f\n", clear, half, opaque.getRed());
  check(clear > 0, "lamp shadow: a clear plate passes the lamp's light");
  check(relativeError(half, 0.5 * clear) < kPlateTolerance, "lamp shadow: a plate of opacity 0.5 halves it");
  check(isBlackColor(opaque), "lamp shadow: an opaque plate leaves the floor's H_d 0");
}

// The floor's mean H_d under a warm lamp, a cool lamp and a point light of these colours. A black light
// adds nothing and leaves the others' draws as they are.
GMANColor threeLightDirect(GMANColor const& warm, GMANColor const& cool, GMANColor const& point) {
  const auto floorZ = kDiskDepth + kDiskHeight;
  const auto pointPosition = GMANPoint(0.0f, 0.0f, (RtFloat)(floorZ - kPointLightHeight));
  const auto warmLight = GMANLight(GMAN_LIGHT_AREA, warm, GMANPoint(), GMANVector());
  const auto coolLight = GMANLight(GMAN_LIGHT_AREA, cool, GMANPoint(), GMANVector());
  const auto pointSource = GMANLight(GMAN_LIGHT_POINT, point, pointPosition, GMANVector());

  auto builder = gman::WorldBuilder();
  auto floorOwner = polygon(squareXY(-kFloorHalfEdge, kFloorHalfEdge, -kFloorHalfEdge, kFloorHalfEdge, floorZ),
                            opaqueAppearance({&pointSource}));
  auto const* const floor = floorOwner.get();
  builder.add(std::move(floorOwner));
  builder.add(lampDisk(-kLampSpread, warmLight));
  builder.add(lampDisk(kLampSpread, coolLight));
  const auto scene = LampWorld(std::move(builder), kUnitElementEdge);

  auto const& mesh = scene.getMesh();
  const auto solution = scene.solve(uniformReflectance(mesh.getElementCount(), 0.0));
  return areaMean(solution, 0, runEnd(mesh, 0, floor),
                  [&](std::size_t e) { return solution.getDirect(e, sideFacing(mesh, e, pointPosition)); });
}

// Whether value is color scaled by one positive factor, every channel of color being positive.
bool inColorOf(GMANColor const& value, GMANColor const& color) {
  const auto red = double{value.getRed()} / color.getRed();
  const auto green = double{value.getGreen()} / color.getGreen();
  const auto blue = double{value.getBlue()} / color.getBlue();
  return red > 0 && std::fabs(green - red) <= kLightSumTolerance * red &&
         std::fabs(blue - red) <= kLightSumTolerance * red;
}

bool isSum(double total, double first, double second, double third) {
  const auto sum = first + second + third;
  return std::fabs(total - sum) <= kLightSumTolerance * sum;
}

// Two lamps of different colours beside a point light: each lights the floor in its own colour, and
// together they give the sum of each alone.
void testLampsBesideAPointLight() {
  const auto warm = threeLightDirect(kWarmLamp, gman::kBlack, gman::kBlack);
  const auto cool = threeLightDirect(gman::kBlack, kCoolLamp, gman::kBlack);
  const auto point = threeLightDirect(gman::kBlack, gman::kBlack, gman::kWhite);
  const auto all = threeLightDirect(kWarmLamp, kCoolLamp, gman::kWhite);
  std::printf("three lights: warm %.6f %.6f %.6f, cool %.6f %.6f %.6f, point %.6f, all %.6f %.6f %.6f\n", warm.getRed(),
              warm.getGreen(), warm.getBlue(), cool.getRed(), cool.getGreen(), cool.getBlue(), point.getRed(),
              all.getRed(), all.getGreen(), all.getBlue());
  check(inColorOf(warm, kWarmLamp), "three lights: the warm lamp alone lights the floor in its colour");
  check(inColorOf(cool, kCoolLamp), "three lights: the cool lamp alone lights the floor in its colour");
  check(inColorOf(point, gman::kWhite), "three lights: the point light alone lights the floor");
  check(isSum(all.getRed(), warm.getRed(), cool.getRed(), point.getRed()) &&
            isSum(all.getGreen(), warm.getGreen(), cool.getGreen(), point.getGreen()) &&
            isSum(all.getBlue(), warm.getBlue(), cool.getBlue(), point.getBlue()),
        "three lights: together they give the sum of each alone");
}

// point turned by kLampTilt about x, then about y, then moved by offset.
GMANPoint tilted(GMANPoint const& point, GMANPoint const& offset) {
  const auto c = std::cos(kLampTilt);
  const auto s = std::sin(kLampTilt);
  const auto x = gman::WideReal{point.getX()};
  const auto y = c * point.getY() - s * point.getZ();
  const auto z = s * point.getY() + c * point.getZ();
  return GMANPoint((RtFloat)(c * x + s * z + offset.getX()), (RtFloat)(y + offset.getY()),
                   (RtFloat)(-s * x + c * z + offset.getZ()));
}

// A tilted square lamp over a floor: the lamp takes no light from itself, though each of its
// elements names a face of the mesh that is the lamp.
void testTiltedPolygonLamp() {
  const auto light = areaLight(1.0);
  const auto offset = GMANPoint(1.0f, 2.0f, 6.0f);
  auto lamp = oneFaceMesh({tilted(GMANPoint(0.5f, 0.0f, -0.5f), offset), tilted(GMANPoint(0.5f, 0.0f, 0.5f), offset),
                           tilted(GMANPoint(-0.5f, 0.0f, 0.5f), offset), tilted(GMANPoint(-0.5f, 0.0f, -0.5f), offset)},
                          lampAppearance(light));
  auto floor = oneFaceMesh({GMANPoint(-1.0f, 0.0f, 4.0f), GMANPoint(-1.0f, 0.0f, 8.0f), GMANPoint(3.0f, 0.0f, 8.0f),
                            GMANPoint(3.0f, 0.0f, 4.0f)},
                           opaqueAppearance({}));
  auto const* const lampFace = lamp.face;
  auto const* const floorFace = floor.face;
  auto builder = gman::WorldBuilder();
  builder.add(std::move(lamp.mesh));
  builder.add(std::move(floor.mesh));
  const auto scene = LampWorld(std::move(builder), kTiltedEdge);
  auto const& mesh = scene.getMesh();
  const auto lampEnd = runEnd(mesh, 0, lampFace);
  const auto floorEnd = runEnd(mesh, lampEnd, floorFace);
  const auto solution = scene.solve(uniformReflectance(mesh.getElementCount(), 0.0));
  const auto lit = areaMean(solution, lampEnd, floorEnd, [&](std::size_t e) {
                     return solution.getDirect(e, sideFacing(mesh, e, offset));
                   }).getRed();
  auto worstSelf = gman::WideReal{0};
  for (auto e = std::size_t{0}; e < lampEnd; ++e) {
    for (const auto side : {GMANRadiositySide::front, GMANRadiositySide::back}) {
      worstSelf = std::max(worstSelf, (gman::WideReal)solution.getDirect(e, side).getRed());
    }
  }
  std::printf("tilted lamp: lamp elements %zu, worst own H_d %.6f, floor mean H_d %.6f\n", lampEnd, worstSelf, lit);
  check(lampEnd > 1 && floorEnd == mesh.getElementCount(), "tilted lamp: the lamp and the floor mesh to elements");
  check(directIsBlack(solution, 0, lampEnd), "tilted lamp: each of the lamp's elements has H_d 0 on both sides");
  check(lit > 0, "tilted lamp: the floor's side facing the lamp is lit");
}

void testLampWorkerIdentity() {
  const auto light = areaLight(kLampRadiance);
  auto builder = gman::WorldBuilder();
  builder.add(sphereAt(kSphereRadius, kSphereCentreZ, opaqueAppearance({})));
  builder.add(sphereAt(kLampRadius, kSphereCentreZ, lampAppearance(light)));
  const auto scene = LampWorld(std::move(builder), kSphereMaxEdge);
  const auto reflectance = uniformReflectance(scene.getMesh().getElementCount(), 0.5);
  const auto serial = scene.solve(reflectance, 1);
  for (const auto workers : kIdentityWorkers) {
    check(solutionsBitwiseEqual(serial, scene.solve(reflectance, workers)),
          "lamp worker identity: " + std::to_string(workers) + " workers match one bit for bit");
  }
}

// With lamps, one direct-light heartbeat an element covers its lights and its lamps, and the line that
// has every element follows them.
void testLampProgressLines() {
  const auto light = areaLight(1.0);
  const auto floor = lampFloor(light, kUnitElementEdge, std::nullopt);
  auto const& scene = floor.scene;
  const auto count = scene.getMesh().getElementCount();
  const auto reflectance = uniformReflectance(count, 0.5);
  const auto lines = debugLinesDuring([&] { scene.solve(reflectance, 1, true, kEveryTime); });

  const auto partial = linesContaining(lines, " of " + std::to_string(count) + " elements, ");
  const auto finished = "direct light at " + std::to_string(count) + " elements in ";
  auto lastPartial = std::size_t{0};
  auto finishedAt = lines.size();
  for (auto i = std::size_t{0}; i < lines.size(); ++i) {
    if (lines[i].starts_with("direct light at ") && lines[i].find(" of ") != std::string::npos) {
      lastPartial = i;
    }
    if (lines[i].starts_with(finished)) {
      finishedAt = i;
    }
  }
  check(partial.size() == count, "lamp progress: one heartbeat line for each element's lights and lamps");
  check(finishedAt < lines.size() && lastPartial < finishedAt,
        "lamp progress: the line that has every element follows the heartbeats");
}

void testShotCap() {
  const auto cube = solveCappedCube(kEveryTime);
  const auto shots = cube.solution.getShotCount();
  std::printf("shot cap: shots=%zu\n", shots);
  check(cube.solution.reachedShotCap() && shots == kShotCapShots,
        "shot cap: a closed cube at rho 0.999 beside a black square stops at the shot cap");

  const auto rounds = roundSizes(cube.traces).size();
  const auto endingAtCap = linesContaining(cube.shootingLines, "left until the shot cap ends the solve at this rate");
  check(cube.shootingLines.size() == rounds && endingAtCap.size() == rounds,
        "shot cap: every shooting line gives the time left until the cap");
  const auto closing = linesStarting(cube.lines, "stopped at the shot cap after ");
  check(closing.size() == 1 && closing.front().ends_with(" elapsed") &&
            linesStarting(cube.lines, "dim surfaces").empty(),
        "shot cap: a solve that meets it says nothing of dim surfaces and has no finish");
}

void testRisingProgress() {
  const auto light = pointLight(GMANPoint(0.0f, 0.0f, (RtFloat)kSphereCentreZ), 1.0);
  auto builder = gman::WorldBuilder();
  addCube(builder, kCubeEdge / 2, kSphereCentreZ, opaqueAppearance({&light}));
  addCube(builder, kCubeEdge, kSphereCentreZ, opaqueAppearance({&light}));
  const auto faces = uniformReflectance(kRisingElements, kRisingShare);
  const auto cubes = solveLogged(std::move(builder), kOneElementEdge, faces, faces, kEveryTime);
  std::printf("rising progress: shots=%zu\n", cubes.solution.getShotCount());
  auto const& lines = cubes.shootingLines;
  check(!lines.empty() && lines.front().ends_with("estimating time left"),
        "rising progress: a line before the progress has fallen says it is estimating");
  check(!cubes.solution.reachedShotCap() && !lines.empty() &&
            lines.back().ends_with(" more shots, then the dim surfaces"),
        "rising progress: the solve converges, and its last line gives the shots left");
  check(percentsNeverFall(lines), "rising progress: the percent never falls between lines");
}

// A lit square beside a disk of radius 0, whose one element has no area.
void testElementWithoutArea() {
  const auto light = pointLight(GMANPoint(0.5f, 0.5f, 4.0f), 1.0);
  auto builder = gman::WorldBuilder();
  builder.add(polygon(squareXY(0, 1, 0, 1, 5), opaqueAppearance({&light})));
  auto disk = gman::make<GMANRayDisk>(0.0f, 0.0f, 360.0f, GMANParameterList(), translation(2, 0.5, 4.5));
  disk->setAppearance(opaqueAppearance({&light}));
  builder.add(std::move(disk));
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, kOneElementEdge);

  const auto count = mesh.getElementCount();
  const auto solution = solveSerial(mesh, occluder, uniformReflectance(count, 0.5));
  auto finite = true;
  for (auto e = std::size_t{0}; e < count; ++e) {
    for (const auto side : {GMANRadiositySide::front, GMANRadiositySide::back}) {
      finite = finite && isFiniteColor(solution.getDirect(e, side)) && isFiniteColor(solution.getIndirect(e, side));
    }
  }
  report("element without area", solution);
  check(count == 2 && solution.getArea(1) == 0, "element without area: the disk meshes to one element of area 0");
  check(!solution.reachedShotCap() && finite, "element without area: the solve converges, every side finite");
}

void testWorkerCountIdentity() {
  const auto enclosure = Enclosure(kIdentityMaxEdge);
  const auto serial = timedSolve(enclosure, 1);
  std::printf("worker identity: elements=%zu shots=%zu workers=1 seconds=%.3f\n", enclosure.elementCount(),
              serial.solution.getShotCount(), serial.seconds);
  check(enclosure.elementCount() >= kIdentityMinElements, "worker identity: the mesh has at least 64 elements");
  check(serial.solution.getShotCount() > enclosure.elementCount(),
        "worker identity: the solve fires more shots than elements");
  check(hasNonzeroIndirect(serial.solution), "worker identity: some element side has nonzero indirect irradiance");
  check(!serial.solution.reachedShotCap(), "worker identity: the solve stopped on convergence, not on the shot cap");

  for (const auto workers : kIdentityWorkers) {
    const auto parallel = timedSolve(enclosure, workers);
    std::printf("worker identity: workers=%d shots=%zu seconds=%.3f\n", (int)workers, parallel.solution.getShotCount(),
                parallel.seconds);
    check(parallel.solution.getShotCount() == serial.solution.getShotCount(),
          "worker identity: " + std::to_string(workers) + " workers fire as many shots as one");
    check(solutionsBitwiseEqual(serial.solution, parallel.solution),
          "worker identity: " + std::to_string(workers) + " workers match one bit for bit");
  }
}

// The mean H_ind of the square C (z = 7) past two black sheets. A point light below lights the first
// (z = 5), which transmits all of it and shadows the second (z = 6), of transmittance secondTau, and C.
GMANColor indirectPastTwoSheets(RtFloat secondTau) {
  const auto light = pointLight(GMANPoint(0.5f, 0.5f, 4.5f), 1.0);
  auto builder = gman::WorldBuilder();
  auto firstOwner = polygon(squareXY(0, 1, 0, 1, 5), opaqueAppearance({&light}));
  auto const* const first = firstOwner.get();
  builder.add(std::move(firstOwner));
  auto secondOwner = polygon(squareXY(-0.5, 1.5, -0.5, 1.5, 6), opaqueAppearance({&light}));
  auto const* const second = secondOwner.get();
  builder.add(std::move(secondOwner));
  builder.add(polygon(squareXY(0, 1, 0, 1, 7), opaqueAppearance({&light})));
  auto bvh = GMANRayBVH();
  const auto world = std::move(builder).freeze();
  bvh.build(world);
  const auto occluder = GMANRayOccluder(bvh);
  auto mesh = GMANRadiosityMesh();
  mesh.build(world, kSquareMaxEdge);

  const auto endFirst = runEnd(mesh, 0, first);
  const auto endSecond = runEnd(mesh, endFirst, second);
  const auto count = mesh.getElementCount();
  auto transmittance = uniformReflectance(count, 0.0);
  for (auto e = std::size_t{0}; e < endFirst; ++e) {
    transmittance[e] = GMANColor(1.0f, 1.0f, 1.0f);
  }
  for (auto e = endFirst; e < endSecond; ++e) {
    transmittance[e] = GMANColor(secondTau, secondTau, secondTau);
  }
  const auto solution = solveSerial(mesh, occluder, uniformReflectance(count, 0.0), transmittance);

  const auto facingSheets = GMANPoint(0.5f, 0.5f, 6.0f);
  return areaMean(solution, endSecond, count,
                  [&](std::size_t e) { return solution.getIndirect(e, sideFacing(mesh, e, facingSheets)); });
}

void testLightThroughTwoSheets() {
  const auto full = static_cast<double>(indirectPastTwoSheets(1.0f).getRed());
  const auto half = static_cast<double>(indirectPastTwoSheets(kPanelHalfTau).getRed());
  std::printf("two sheets in series: H_ind %.6g, with the second at half tau %.6g\n", full, half);
  check(full > 0, "two sheets in series: the square past both gains H_ind");
  check(std::fabs(half - kPanelHalfTau * full) <= kPanelTolerance * full,
        "two sheets in series: that H_ind is in proportion to the second sheet's tau");
}

struct GlowPastSheet {
  double glow = 0;
  bool directDark = false;
};

// A disk lamp under a sheet of transmittance tau, which shadows a square above it from the lamp: the
// square's mean glow, and whether its H_d is black.
GlowPastSheet glowPastSheet(RtFloat tau) {
  const auto light = areaLight(1.0);
  const auto sheetZ = kDiskDepth + kDiskHeight;
  auto builder = gman::WorldBuilder();
  auto sheetOwner =
      polygon(squareXY(-kFloorHalfEdge, kFloorHalfEdge, -kFloorHalfEdge, kFloorHalfEdge, sheetZ), opaqueAppearance({}));
  auto const* const sheet = sheetOwner.get();
  builder.add(std::move(sheetOwner));
  auto squareOwner = polygon(squareXY(-kDiskRadius, kDiskRadius, -kDiskRadius, kDiskRadius, sheetZ + kDiskHeight),
                             opaqueAppearance({}));
  auto const* const square = squareOwner.get();
  builder.add(std::move(squareOwner));
  builder.add(lampDisk(0, light));
  const auto scene = LampWorld(std::move(builder), kUnitElementEdge);
  auto const& mesh = scene.getMesh();

  const auto sheetEnd = runEnd(mesh, 0, sheet);
  const auto squareEnd = runEnd(mesh, sheetEnd, square);
  auto transmittance = uniformReflectance(mesh.getElementCount(), 0.0);
  for (auto e = std::size_t{0}; e < sheetEnd; ++e) {
    transmittance[e] = GMANColor(tau, tau, tau);
  }
  const auto solution = scene.solveTransmitting(transmittance);

  const auto facingSheet = GMANPoint(0.0f, 0.0f, (RtFloat)sheetZ);
  const auto glow = areaMean(solution, sheetEnd, squareEnd,
                             [&](std::size_t e) { return solution.getGlow(e, sideFacing(mesh, e, facingSheet)); });
  return {glow.getRed(), squareEnd > sheetEnd && directIsBlack(solution, sheetEnd, squareEnd)};
}

void testAreaLampThroughASheet() {
  const auto full = glowPastSheet(1.0f);
  const auto half = glowPastSheet(kPanelHalfTau);
  std::printf("area lamp through a sheet: glow %.6g, at half tau %.6g\n", full.glow, half.glow);
  check(full.directDark && full.glow > 0, "area lamp through a sheet: the shadowed square gains a glow");
  check(std::fabs(half.glow - kPanelHalfTau * full.glow) <= kPanelTolerance * full.glow,
        "area lamp through a sheet: the glow is in proportion to the sheet's tau");
}

} // namespace

int main() {
  testClosedSphere();
  testCubeClosure();
  testTransmission();
  testDiffuseTransmission();
  testClothGlobe();
  testTwoSides();
  testLitFromOutside();
  testTubeSides();
  testPointLightOverFloor();
  testHalfShadedElement();
  testDirectUnderACard();
  testBounceUnderACard();
  testBounceAcrossAGap();
  testFaintBounce();
  testLatestHalfSlope();
  testNoDirectPower();
  testShootingProgressLines();
  testSetupPhaseLines();
  testShotTrace();
  testWhiteSquares();
  testRounds();
  testClosedBox();
  testCornerOrder();
  testDimCubes();
  testDimSurfaceLines();
  testGrowingCubesAtShotCap();
  testGrowingLightOverflows();
  testLeakIntoASealedCube();
  testShapeListedTwice();
  testSmallSphereListedTwice();
  testPastedCard();
  testCrateAgainstAWall();
  testSplitFaces();
  testClothCardOnAWall();
  testNodesOnACratesOutline();
  testLightNotFinite();
  testCardOutsideSphere();
  testRejectsBadInput();
  testShotCap();
  testRisingProgress();
  testElementWithoutArea();
  testWorkerCountIdentity();
  testLampInClosedSphere();
  testLampNearFloor();
  testLampShadow();
  testLampsBesideAPointLight();
  testTiltedPolygonLamp();
  testLampWorkerIdentity();
  testLampProgressLines();
  testLightThroughTwoSheets();
  testAreaLampThroughASheet();

  return checkSummary("GMANRadiositySolver matches its analytic fixtures");
}
