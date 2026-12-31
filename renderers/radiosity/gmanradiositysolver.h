/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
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

#include <array>
#include <chrono>
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

#include "gmancolor.h"
#include "gmanemitter.h"
#include "gmanpoint.h"
#include "gmanradiositymesh.h"
#include "gmanrayoccluder.h"
#include "gmanrayprimitive.h"
#include "gmanreal.h"
#include "gmanvector.h"

// An element's two faces: front along its normal, back against it.
enum class GMANRadiositySide : std::size_t { front = 0, back = 1 };

namespace gman {

// The points an element takes bounce light at, placed as that many samples are.
inline constexpr std::size_t kReceivingPoints = 4;

// A point that receives light, its surfaceMagnitude GMANPrimitive::getMagnitude
// of the primitive it lies on. N is surfacePoint's, so a polygon's lies within 90
// degrees of the element's normal.
struct RadiosityReceiver {
  GMANPoint P;
  GMANVector N;
  Real surfaceMagnitude = 0;
};

// One point of an element: a true-surface point, surfacePoint's normal there, the
// share of the element's true area it stands for and the primitive it lies on.
struct RadiositySample {
  GMANPoint P;
  GMANVector N;
  Real weight = 0;
  GMANRayPrimitive const* primitive = nullptr;
};

// Per side of an element, each of its points' share of the mean there, the share
// of the points' area that is open and exposed there, and the exposed share of the
// area that is open, or of all the area where none is.
struct RadiositySideShares {
  std::vector<std::array<Real, 2>> ofPoint;
  std::array<Real, 2> open{};
  std::array<Real, 2> exposed{};
};

// Where an element takes its bounce light, and each point's share of it. Its
// exposed share is that of the element's samples, which measure it more finely
// than the receiving points do.
struct RadiosityElementReceivers {
  std::vector<RadiosityReceiver> points;
  RadiositySideShares shares;
};

// Four of a shooter's samples, spread over its element: one quarter for each
// receiving point, the one that point takes alone first.
using RadiosityQuarter = std::array<RadiositySample, 4>;

// What an element side has yet to send, its bounce apart from its glow, whose
// first arrival H_ind leaves out.
struct RadiosityShot {
  GMANColor bounce;
  GMANColor glow;

  GMANColor radiosity() const { return bounce + glow; }
};

// The plane of the samples of a shooter cut from a polygon: its unit normal toward
// the shooting side and the least height of a sample along that normal.
struct RadiosityPlane {
  GMANVector outward;
  WideReal height = 0;
};

// One side of a round: its element, the face it shoots from, that face's samples,
// a quarter of them for each receiving point, the element's centre and area, the
// distance from that centre to the farthest sample, the samples' plane where the
// element is cut from a polygon and the side's shot.
struct RadiosityShooter {
  std::size_t element = 0;
  GMANRadiositySide side = GMANRadiositySide::front;
  bool shootsItself = false;
  std::vector<RadiositySample> samples;
  std::array<RadiosityQuarter, kReceivingPoints> quarters;
  GMANPoint centre;
  Real area = 0;
  Real reach = 0;
  std::optional<RadiosityPlane> plane;
  RadiosityShot shot;
};

// The point at an element's middle: surfacePoint at its cell's centre, or, for a
// clipped polygon cell whose centre lies outside, the element's centre and plane
// normal.
RadiosityReceiver radiosityReceiver(GMANRadiosityMesh const& mesh, std::size_t element);

// An element's true area A_i: a cut polygon element's clipped area, a group's
// area, or a quadric element's mean surfacePoint density over the centres of a
// sqrt(samples) x sqrt(samples) subgrid of its cell, the midpoint rule.
// samples must be a perfect square with an even root; GMANError
// otherwise.
Real radiosityElementArea(GMANRadiosityMesh const& mesh, std::size_t element, std::size_t samples);

// An element's samples at the same subgrid centres, those on the surface
// sharing area in proportion to their densities. With none on the
// surface, the element's receiver point stands alone with all of area.
std::vector<RadiositySample> placeRadiositySamples(GMANRadiosityMesh const& mesh, std::size_t element, Real area,
                                                   std::size_t samples);

// F(receiver <- shooter) over these samples of the shooter, per channel, indexed
// by the receiver side each sample arrives on (GMANRadiositySide). Only samples
// whose segment to the receiver leaves the shooter on shootingSide contribute.
std::array<GMANColor, 2> radiosityFormFactors(GMANRayOccluder const& occluder, RadiosityReceiver const& receiver,
                                              std::span<RadiositySample const> shooter, GMANRadiositySide shootingSide);

// The mean change from one value of after to the next over the latest half, from
// after[n / 2] to after[n], its last. after holds at least two values.
Real latestHalfSlope(std::span<Real const> after);

} // namespace gman

// A solve's answer, per element side and per node side, in the shading
// units GMANRadiositySolver documents.
class GMANRadiositySolution {
public:
  std::size_t getElementCount() const { return areas.size(); }
  std::size_t getNodeCount() const { return nodeIndirect.size() / 2; }

  // A_i, the element's true area.
  gman::Real getArea(std::size_t element) const { return areas[element]; }

  // H_d, the glow and H_ind. The glow of a side is what reaches it of the
  // light that goes from a lamp through one diffuse transmitting element and
  // straight on; H_ind is the rest of the bounce light that reaches it.
  GMANColor const& getDirect(std::size_t element, GMANRadiositySide side) const {
    return direct[sideIndex(element, side)];
  }
  GMANColor const& getIndirect(std::size_t element, GMANRadiositySide side) const {
    return indirect[sideIndex(element, side)];
  }
  GMANColor const& getGlow(std::size_t element, GMANRadiositySide side) const { return glow[sideIndex(element, side)]; }

  // The mean H_ind of that side over every element touching any node in the
  // node's sameNode group, each weighted by A_i times the open and exposed share
  // of its receiving points there, or by A_i alone where none of them is both.
  GMANColor const& getNodeIndirect(std::size_t node, GMANRadiositySide side) const {
    return nodeIndirect[sideIndex(node, side)];
  }

  std::size_t getShotCount() const { return shotCount; }

  // True when the shot cap, not convergence, ended the solve.
  bool reachedShotCap() const { return shotCapReached; }

private:
  friend class GMANRadiositySolver;

  static std::size_t sideIndex(std::size_t index, GMANRadiositySide side) {
    return 2 * index + static_cast<std::size_t>(side);
  }

  std::vector<gman::Real> areas;
  std::vector<GMANColor> direct;
  std::vector<GMANColor> glow;
  std::vector<GMANColor> indirect;
  std::vector<GMANColor> nodeIndirect;
  std::size_t shotCount = 0;
  bool shotCapReached = false;
};

/*
 * Diffuse interreflection over a GMANRadiosityMesh by progressive
 * refinement (Cohen, Chen, Wallace & Greenberg 1988), reporting only the
 * indirect light H_ind, since the ray tracer computes direct light and the
 * glow itself. The glow is the light that goes from a lamp through one
 * diffuse transmitting element and straight on.
 *
 * Units are the ray tracer's shading units. H, a side's incident shading
 * irradiance, is what GMANSurfaceEnv::diffuse returns and a shader scales
 * by Kd * Cs; rho is a side's diffuse reflectance per channel and tau its
 * diffuse transmittance, the fraction of the light arriving on a side that
 * exits by the opposite side; B = rho * H is its radiosity. A surface of
 * radiosity B adds B * F to a receiver's H, F the point-to-area form factor.
 * In a closed enclosure of uniform rho, no tau and direct H_d,
 * H = H_d / (1 - rho).
 *
 * Every element is two-sided: front along its normal, back against it,
 * each with its own H_d, H_ind, glow and unshot radiosity.
 *
 * An element has samples, the points it shoots from and takes direct light at,
 * and up to four receiving points, where it takes bounce light: a quarter in
 * from its edges, or from those of the box that holds a group's faces. Each point
 * of a group has its own face's normal. A point is covered on one side when a
 * walk along its normal there, a fiftieth of the mesh's element size long, passes
 * less than half the light in every channel. A side's H_d is the mean over the
 * samples open there, and its H_ind, glow and gain of unshot radiosity are the
 * mean over the receiving points open there, both weighted by area; a side with
 * none open takes the mean over them all.
 *
 * Where surfaces coincide, one of them sends light on: the first that a ray meets
 * there, and on an exact tie the one the world lists first, from either side and
 * whatever its opacity. Surfaces coincide within the self-shadow offset of
 * gman::offsetOrigin. A point is hidden on a side where a ray from just off that
 * side meets another surface before the point's own primitive, and exposed
 * elsewhere. Each mean above leaves the hidden points out, unless every point it
 * would take is hidden. The exposed share of a side is the share of its open
 * samples' area, or of all their area where none is open, that is exposed, and
 * the side reflects, transmits and absorbs that share of its means. So a lamp
 * flush on a ceiling, or a shape listed twice, sends on the light of one
 * surface, and a floor under a crate sends on what lands beside the crate. H_d,
 * the glow and H_ind are reported unscaled, as the ray tracer reads them where
 * it draws the surface.
 *
 * What a side receives at a sample is the ray tracer's own diffuse(+N) or
 * diffuse(-N) there, through the element primitive's own lights and the
 * occluder, and the light of the lamps, the area emitters the solve is given:
 * one draw on each lamp by gman::sample, which adds Cl |cos| T / (pi pdf) to
 * the side that faces it. A dome light casts its own rays at every sample.
 * The draws come from gman::sample2D with a fixed seed, the element's index,
 * the lamp's index and the sample's index, so they depend on no worker or
 * schedule. T is the occluder's transmission along a walk that stops short of
 * the lamp by the clearance of a form-factor walk. A lamp adds nothing to its
 * own elements, so the faces of a concave mesh lamp do not light each other and
 * the bounce of that light is missing. Receiver points and form-factor samples
 * lie on the true surface, not on a curved primitive's facet.
 *
 * F(point <- shooter) sums, over shooter samples, a_k |cos_r| |cos_s| T /
 * (pi r^2 + a_k) (Wallace, Elmquist & Haines 1989, the disc approximation), a_k
 * the sample's share of the shooter's true area A_i. The samples a receiving
 * point takes follow its distance from the shooter's centre, in units of the
 * shooter's reach, the distance from that centre to its farthest sample: all of
 * them under 2, its own four from 2 to 4 and one of those beyond. The sum over a
 * part of the samples is scaled by A_i over the area that part stands for.
 * Samples at one point of one face, as a group's places with no face over them
 * give, are one of their summed share when all of them are taken. A
 * sample contributes only when its segment leaves the shooter on the shooting
 * side, and it deposits on whichever receiver side the segment arrives at. A
 * quadric element and a group also shoot to themselves, since their faces may
 * face each other; an element cut from a polygon does not. Form factors are
 * recomputed at every shot: nothing is kept between shots.
 *
 * T is GMANRayOccluder::transmission from the receiving point toward the
 * sample, so every surface crossed attenuates by 1 - Os per channel. The
 * walk stops short of the shooter's own surface by max(1e-4 r, 3e-5
 * max|P|), the relative term keeping a flat shooter's plane out of it and
 * the floor matching the occluder's own self-shadow offset ceiling.
 *
 * Shots go in rounds. A round takes up to kShotsPerRound sides of largest
 * unshot power, max-channel(unshot) * A_i, strongest first, ties to the lowest
 * element and then front. A side takes a place only when that power is over its
 * least, which is 0 until the solve converges, so a side without unshot power
 * takes none, and a round holds no more shots than the shot cap has left. What
 * a side has yet to send is two colours, its bounce and its glow, whose sum U
 * is the radiosity its shot sends. Every side of a round sends what it held
 * when the round began: each gives up both colours before the first shot, and
 * what it gains during the round waits for a later one. A shot adds bounce * F
 * to every receiver side's H_ind and glow * F to its glow, and adds rho * U * F
 * to its unshot bounce and tau * U * F to that of its opposite side, each times
 * the receiver side's exposed share, so a diffuse transmitting element passes the
 * light it receives on to the far side.
 * The initial bounce of a side is rho * H_d of that side and its initial glow
 * tau * H_d of the opposite side, each H_d times the exposed share of its own
 * side. A side sends its glow with its first shot, and what arrives from it is
 * each receiver side's glow. The glow bounces on as any other light does, but
 * H_ind leaves it out: the ray tracer draws its first arrival, by the gather
 * where a shader defines its BSDF and by the shadow ray elsewhere.
 * The solve stops, between rounds, once total unshot power is at most the larger
 * of two amounts: kConvergence of the total direct power, the sum of
 * max-channel(initial unshot) A_i, and kBounceShare of the bounce light that
 * the surfaces have absorbed, the sum over the sides of max-channel(H_ind) A_i
 * times the side's exposed share times what rho + tau leaves of 1 in their
 * largest channel, never below 0.
 * Unshot light is absorbed in the end or leaves the scene, so where the second
 * amount decides, at most about kBounceShare of the bounce is still to come.
 *
 * That stop measures the whole scene, so a dim room beside a sunlit roof would
 * still wait for its bounce light. A solve that converged therefore goes on to
 * finish the dim surfaces. A side's light is the largest channel of the sum of
 * its H_d, glow and H_ind, and its least is kBounceShare of that light times
 * A_i, found afresh before every round of the finish. The finish ends when no
 * side is over its least, and never returns to the solve's stop. Light under
 * Real's epsilon times the brightest side's light counts as that much: light
 * that leaks into a sealed shape is that faint, and following it would take
 * thousands of shots.
 *
 * The solve and the finish together stop after kMaxShotsPerSide shots per side,
 * reported by reachedShotCap where the solve has not converged or a side is
 * still over its least. A solve that meets the cap has no finish. With no direct
 * power the solve shoots nothing, and every glow and H_ind is 0.
 *
 * The result, a GMANRadiositySolution, holds each element's A_i and its H_d,
 * glow and H_ind per side, H_ind summed as it arrives, and each node's H_ind
 * per side: the mean over every element touching the node's sameNode group,
 * weighted by A_i times the open and exposed share of the element's receiving
 * points on that side, or by A_i alone where nothing there is both. So a closed
 * quadric's seam and poles carry one value while separate primitives, and the
 * cut faces and groups of a mesh, keep their own.
 *
 * The elements' direct light runs in parallel through gman::parallelFor, each
 * body writing its own element's receiving points, area and H_d. Rounds run in
 * sequence, one call of gman::parallelFor each, whose bodies are the receivers.
 * A receiver's body writes only its own two sides' H_ind, glow and unshot, takes
 * the round's shots in the round's order and sums each shot's samples in a fixed
 * order. So the solution depends only on the mesh's element and node order and
 * the lamps' order, and is the same at any worker count. GMANError on a
 * reflectance or transmittance count other than the mesh's element count, on a
 * channel of either outside [0, 1], on a sample count that is not a perfect
 * square with an even root or on light that is not finite, found as unshot power
 * above the stop that no side holds or, in the finish, as a brightest side's
 * light that is not finite.
 */
class GMANRadiositySolver {
public:
  // A root divisible by 4 keeps every sample of a quadric off the receiving points
  // and the cell's centre, so its every self ray has positive length. A group's
  // receiving points can fall on its samples, as where both take the middle of
  // one face, and a segment of no length adds nothing.
  static constexpr std::size_t kDefaultSamples = 16;
  // The shares of the direct power and of the bounce light absorbed at which
  // the unshot power stops the solve. kBounceShare is also the share of a
  // side's own light over which its unshot power makes it shoot in the finish.
  static constexpr gman::Real kConvergence{1e-3};
  static constexpr gman::Real kBounceShare{1e-2};
  static constexpr std::size_t kMaxShotsPerSide = 64;
  // The shots of one round, a call of gman::parallelFor.
  static constexpr std::size_t kShotsPerRound = 16;

  // workers is gman::parallelFor's worker count for the elements' direct light
  // and for each round's receivers; 0, the default, means the hardware's
  // concurrency.
  //
  // With progress on, the solve writes progress lines at every log level: the
  // elements whose direct light it has found, once per heartbeat; a line after
  // a round, when gman::ProgressPace finds one due on a multiple of its stride
  // or once heartbeat has passed since the last line; and a line for each of
  // its steps that takes gman::kProgressInterval or longer: the direct light of
  // all the elements, the shooting, converged or at the shot cap, the finish of
  // the dim surfaces and the node averages. Progress is the unshot power over
  // the amount that stops the solve, and its percent is how far the logarithm
  // of the lowest progress so far has gone from its first value to 0, clamped
  // to [0, 100%]. Each shooting line gives the shots fired, the seconds a shot
  // took over the latest half of the rounds, the unshot fraction and the time
  // elapsed. It ends with the time and the shots left to convergence, then
  // "then the dim surfaces"; with the time left until the shot cap, where that
  // ends the solve first; or, where the progress has not fallen over the latest
  // half, saying it is still estimating. The progress is read once a round, and
  // the fall of its logarithm, the seconds and the shots a round are
  // gman::latestHalfSlope's of those readings. The closing line of a shooting
  // that converged ends "then the dim surfaces" too. In the finish a line after
  // a round, once heartbeat has passed since the finish began or since its last
  // line, gives the finish's shots and time, with the time left unknown, and
  // its closing line gives both and whether it met the shot cap. A solve that
  // met the cap has no line of a finish. At LOGLVL_DEBUG every such line is
  // written, one for each new whole percent and each heartbeat, with a line
  // before the solve shoots (elements, sides, shot cap), or one saying that a
  // solve with no direct power is skipped.
  //
  // At LOGLVL_DEBUG, with or without progress, it logs one line per shot when
  // its round is over, beginning "Radiosity: trace:": the shot's number from 1,
  // the shooter's side index, its share of the unshot power before the round,
  // that unshot power as a fraction of the direct power, and the round's seconds
  // over its shots.
  //
  // A solve given no transmittance gives the result of one given a black tau
  // for every element.
  GMANRadiositySolution solve(GMANRadiosityMesh const& mesh, GMANRayOccluder const& occluder,
                              std::vector<GMANColor> const& reflectance, std::size_t samples = kDefaultSamples,
                              int workers = 0, bool progress = false,
                              std::chrono::duration<gman::Real> heartbeat = kHeartbeat) const;

  // The solve with transmittance, each element's tau, one per element.
  GMANRadiositySolution solve(GMANRadiosityMesh const& mesh, GMANRayOccluder const& occluder,
                              std::vector<GMANColor> const& reflectance, std::vector<GMANColor> const& transmittance,
                              std::size_t samples = kDefaultSamples, int workers = 0, bool progress = false,
                              std::chrono::duration<gman::Real> heartbeat = kHeartbeat) const;

  // The solve with transmittance and lamps, whose light adds to H_d. Each lamp
  // is an area emitter, one with a shape, such as gman::emitters lists.
  GMANRadiositySolution solve(GMANRadiosityMesh const& mesh, GMANRayOccluder const& occluder,
                              std::vector<GMANColor> const& reflectance, std::vector<GMANColor> const& transmittance,
                              std::vector<gman::Emitter> const& lamps, std::size_t samples = kDefaultSamples,
                              int workers = 0, bool progress = false,
                              std::chrono::duration<gman::Real> heartbeat = kHeartbeat) const;

private:
  static constexpr std::chrono::duration<gman::Real> kHeartbeat{60};

  // A fresh result sized for elementCount elements and nodeCount nodes,
  // every accumulator zeroed.
  static GMANRadiositySolution makeEmptySolution(std::size_t elementCount, std::size_t nodeCount);

  // Every element's receiving points, area and exposed shares, and each side's
  // direct irradiance, element by element through gman::parallelFor. With progress
  // on, logs the elements done once per heartbeat, and the whole count when
  // finished, the latter as gman::ProgressPace writes a closing line.
  static void initializeReceivers(GMANRadiosityMesh const& mesh, GMANRayOccluder const& occluder,
                                  std::vector<gman::Emitter> const& lamps, std::size_t samples, int workers,
                                  GMANRadiositySolution& solution,
                                  std::vector<gman::RadiosityElementReceivers>& receivers, bool progress,
                                  std::chrono::duration<gman::Real> heartbeat);

  // Fires each shooter's shot, in their order, at every receiver element (the
  // shooter itself included when it shoots to itself), adding what its bounce
  // brings to each receiver side's H_ind and what its glow brings to that side's
  // glow. With dH the two together times the receiver side's exposed share, adds
  // rho * dH to the side's unshot bounce and tau * dH to the unshot bounce of the
  // opposite side.
  static void fireRound(GMANRayOccluder const& occluder, std::vector<gman::RadiosityElementReceivers> const& receivers,
                        std::vector<GMANColor> const& reflectance, std::vector<GMANColor> const& transmittance,
                        std::vector<gman::RadiosityShooter> const& shooters, GMANRadiositySolution& solution,
                        std::vector<gman::RadiosityShot>& unshot, int workers);
};
