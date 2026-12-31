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

#include <cstdint>

#include "gman/rayexport.h"
#include "gmancolor.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmanocclude.h"
#include "gmanpoint.h"
#include "gmanprimitive.h"
#include "gmanray.h"
#include "gmanraybvh.h"
#include "gmanrayprimitive.h"
#include "gmanreal.h"
#include "gmanshading.h"
#include "gmanvector.h"

namespace gman {

// The stop condition of the composite loop: a stack deeper than this many
// surfaces bounds a pathological scene rather than tracing it forever.
// Used by the walk of GMANRayOccluder::transmission and by the front-to-back
// composite of a render loop over the same stack.
inline constexpr int kMaxCompositeLayers = 16;

// The number of shadow rays cast for a dome light at a shading point when no
// count is given: a full 4 x 4 multi-jittered grid. The constructors of
// GMANRayOccluder default to it, and the dome light count of the ray tracer
// is this value when its lightsamples option is unset or invalid.
inline constexpr std::uint32_t kDefaultDomeLightSamples = 16;

// hitPoint displaced along Ng by the self-shadow offset, oriented toward
// reference by the sign of Ng . reference. Ng does not guarantee an
// orientation, and an offset on the wrong side would place the new origin
// inside the surface. reference is towardLight for a shadow ray (the offset
// lands toward the light), and the direction of the incoming ray for a
// composite loop (the offset lands on the far side of the surface that the ray
// continues through), each unit length by construction. surfaceMagnitude is the
// camera-space magnitude of the surface of hitPoint (0 for a free point),
// which scales the offset to the size of the surface, not to the camera
// distance alone.
GMANRAY_EXPORT GMANPoint offsetOrigin(GMANPoint const& hitPoint, GMANVector const& Ng, GMANVector const& reference,
                                      Real surfaceMagnitude);

// The light a blocker passes a shadow ray. straightThrough passes the BSDF's
// straight-through transmittance T alone (BSDF::shadowTransmittance), the light
// a path that continues in the ray's direction carries. straightAndDiffuse also
// passes its diffuse transmittance D (BSDF::tauD), for a hit that takes no
// bounce through a diffuse sheet and credits that light in the shadow ray: in
// the ray tracer, a hit of a shader without definesBSDF(), every dome light and,
// at Option "raytracer" "integer gathersamples" 0, every hit.
enum class ShadowTransmissionMode { straightThrough, straightAndDiffuse };

// What one blocker does to a shadow ray: coverage is the blocker's opacity
// at the hit, clamped by clampCoverage, transmittance the factor the ray's
// running transmission is multiplied by, and isDiffuseTransmitter true when
// some channel of coverage * D is above 0, D the BSDF's diffuse transmittance
// (BSDF::tauD), in either mode.
struct GMANRAY_EXPORT BlockerTransmittance {
  GMANColor coverage;
  GMANColor transmittance;
  bool isDiffuseTransmitter = false;
};

// A blocker's factor on a shadow ray: per channel (1 - c) + c * T, c the
// coverage, from gman::opacity at the shadow ray's hit, and T the
// BSDF's straight-through thin transmittance along the ray's direction,
// from gman::bsdf at that hit (BSDF::shadowTransmittance). In mode
// straightAndDiffuse the factor is (1 - c) + c * (T + D), D the BSDF's
// diffuse transmittance (BSDF::tauD). A null-shader appearance gives c = Os
// and a Lambert lobe, so T and D are black and the factor 1 - Os. A
// non-finite channel of the factor is taken as 0, so a NaN transmittance
// blocks the light. hit is the hit of shadowRay on the blocker whose
// appearance is appearance.
GMANRAY_EXPORT BlockerTransmittance blockerTransmittance(
    GMANRay const& shadowRay, GMANHit const& hit, Appearance const& appearance, GMANMatrix4 const& cameraToWorld,
    ShadowTransmissionMode mode = ShadowTransmissionMode::straightThrough);

// Whether a shadow ray that starts inside its mesh's facets passes hit, the
// first surface it crosses. origin is the primitive the shadow ray starts
// from and hitPrimitive the primitive of hit. True when all three hold:
// hitPrimitive and origin are polygons of one mesh; hit's shading normal
// faces towardLight, so the crossing is from behind the normals of the mesh,
// whatever the winding of the polygon; and hit.t is at most the diagonal of
// origin's bounding box, so only the ray leaving the solid near its origin
// passes.
GMANRAY_EXPORT bool passesTerminatorExit(GMANHit const& hit, GMANRayPrimitive const& hitPrimitive,
                                         GMANVector const& towardLight, GMANPrimitive const& origin);

// The transmittance of a shadow walk, split into v, the full product of
// (1 - Os) + Os * shadowTransmittance over the blockers, and p, the product
// of (1 - Os) alone over the blockers. p is the pure coverage pass-through
// part, which a BSDF-sampled bounce also reaches through the passThrough of
// coverage. v - p is the dielectric shadowTransmittance part of every
// blocker, which no emitter hit after a delta transmission adds: multiple
// importance sampling of that part takes a straight walk along the BSDF draw.
// In mode straightAndDiffuse v multiplies (1 - Os) + Os * (T + D) per blocker,
// and v - p then also carries the diffuse transmittance D, which a renderer
// that samples no bounce through a diffuse sheet uses. p <= v, since the factor of
// each blocker is at least its (1 - Os) term, except where
// gman::blockerTransmittance blocks a non-finite channel: the factor of v is
// then 0 while that of p stays (1 - Os).
//
// crossedDiffuseTransmitter is true when
// BlockerTransmittance::isDiffuseTransmitter holds for a blocker composited
// into v, or for one reached past a black v under pastOpaque. A first hit that
// gman::passesTerminatorExit passes is no blocker.
struct GMANRAY_EXPORT ShadowWalkResult {
  GMANColor v = kWhite;
  GMANColor p = kWhite;
  bool crossedDiffuseTransmitter = false;
};

// A shadow walk with the structure of GMANRayOccluder::transmission, for a
// caller whose light has a position to aim at. It advances from origin over
// [0, maxDistance) along wi, compositing the factor of each blocker per
// channel. A v that is black in every channel ends the walk, unless pastOpaque
// is true and no diffuse transmitter is crossed yet: the walk then continues
// with the same geometry, v and p unchanged, to the first diffuse transmitter,
// to the light or to the layer cap. Past gman::kMaxCompositeLayers blockers, a
// v that is not black turns black, as does p, and crossedDiffuseTransmitter
// keeps its value. A delta draw keeps a fixed wi and shortens remaining by the
// hit.t of each blocker. An area draw re-aims at shadowTarget after every
// blocker, since the offset of a blocker scales with its size and could
// otherwise push the endpoint of the walk past the target of a small emitter.
// The walk ends, v and p as they stand, once shadowTarget lies at or behind its
// new origin. A non-null terminatorOrigin is the primitive whose facets a shadow
// ray starts inside: the first hit of the walk then passes without compositing
// when gman::passesTerminatorExit accepts it. cameraToWorld and mode are
// arguments of gman::blockerTransmittance. A blocker's textures are averaged
// over the width published for the receiver, narrowed in proportion to the
// distance left of maxDistance, and read at a point where none is published.
GMANRAY_EXPORT ShadowWalkResult shadowWalk(GMANRayBVH const& bvh, GMANPoint origin, GMANVector wi, Real maxDistance,
                                           bool isDelta, GMANPoint const& shadowTarget,
                                           GMANMatrix4 const& cameraToWorld, GMANPrimitive const* terminatorOrigin,
                                           ShadowTransmissionMode mode = ShadowTransmissionMode::straightThrough,
                                           bool pastOpaque = false);

} // namespace gman

/*
 * The occlusion test of the ray tracer. It casts a shadow ray from P toward
 * the light and calls nearestHit of bvh repeatedly. Each hit shortens the
 * remaining interval of the ray and composites the factor of that blocker
 * into the running transmission, until the interval is spent, transmission
 * is negligible or gman::kMaxCompositeLayers blockers are crossed; walk with
 * pastOpaque continues past a negligible transmission. The nearest hit at
 * each step lets the walk advance past exactly one blocker per call. The class
 * is public and standalone so a unit test can call transmission() and walk()
 * directly against a GMANRayBVH that the test builds. It is GMANRAY_EXPORT,
 * along with GMANRayBVH, as the API that the path tracer uses.
 *
 * The two constructors differ in the factor of a blocker. Built on a bvh alone,
 * each blocker contributes 1 - Appearance::Os and its shader is not evaluated,
 * so a clear glass blocker stops the light, an opacity map has no effect and a
 * diffuse sheet passes no light. The occluder is const and re-entrant, the
 * contract stated in the class comment of GMANRayBVH, and the radiosity solver
 * and its indirect pass shoot through it from threads. walk then ignores its
 * mode, answers p equal to v and reports no diffuse transmitter. Built with a
 * camera transform, each blocker contributes the factor of
 * gman::blockerTransmittance, from its shader's opacity, thin transmittance
 * and diffuse transmittance, in the mode passed to walk. transmission and
 * transmissionFromTerminator pass straightAndDiffuse, (1 - c) + c * (T + D)
 * per channel. Light then passes glass by the transmittance of the dielectric
 * and a diffuse sheet by its diffuse transmittance, a straight credit that
 * serves shaders without definesBSDF() and dome lights. The ray tracer walks
 * straightThrough for a BSDF-lit hit and gathers the sheet's glow instead,
 * unless Option "raytracer" "integer gathersamples" is 0. A cut-out card
 * shadows by its opacity map, which its shader holds.
 *
 * Either constructor also sets domeLightSamples(), the number of shadow rays
 * cast for a dome light at a shading point. It is
 * gman::kDefaultDomeLightSamples unless the caller passes a count, and 0
 * means no dome light is shadowed.
 */
class GMANRAY_EXPORT GMANRayOccluder : public gman::Occluder {
public:
  // Blockers contribute 1 - Appearance::Os; no shader is evaluated.
  explicit GMANRayOccluder(GMANRayBVH const& bvh, std::uint32_t domeLightSamples = gman::kDefaultDomeLightSamples)
      : bvh(bvh), shadesBlockers(false), domeSamples(domeLightSamples) {}

  // Blockers contribute gman::blockerTransmittance's factor. cameraToWorld is
  // copied.
  GMANRayOccluder(GMANRayBVH const& bvh, GMANMatrix4 const& cameraToWorld,
                  std::uint32_t domeLightSamples = gman::kDefaultDomeLightSamples)
      : bvh(bvh), cameraToWorld(cameraToWorld), shadesBlockers(true), domeSamples(domeLightSamples) {}

  GMANColor transmission(GMANLight const& light, GMANPoint const& P, GMANVector const& towardLight,
                         GMANVector const& Ng, gman::Real distance, gman::Real surfaceMagnitude) const override;

  // transmission, except that the walk's first hit contributes nothing,
  // and the walk continues past it, when gman::passesTerminatorExit passes
  // it for origin.
  GMANColor transmissionFromTerminator(GMANLight const& light, GMANPoint const& P, GMANVector const& towardLight,
                                       GMANVector const& Ng, gman::Real distance, gman::Real surfaceMagnitude,
                                       GMANPrimitive const& origin) const override;

  // The bvh passed to the constructor, for a caller that asks which surface a ray meets.
  GMANRayBVH const& getBVH() const { return bvh; }

  // The count passed to the constructor.
  std::uint32_t domeLightSamples() const override { return domeSamples; }

  // The gman::ShadowWalkResult, under mode, of the shadow ray from P toward
  // the light over distance, with v and p both black once
  // gman::transmissionNegligible accepts v. In mode straightAndDiffuse, v is
  // what transmission returns or, with a terminatorOrigin,
  // transmissionFromTerminator. terminatorOrigin and pastOpaque are as in
  // gman::shadowWalk. No blocker past the first gman::kMaxCompositeLayers is
  // composited, and v and p keep the light left. A blocker's textures are
  // averaged over the width published for the receiver, narrowed in proportion
  // to the distance left of distance, and read at a point where none is
  // published.
  gman::ShadowWalkResult walk(GMANPoint const& P, GMANVector const& towardLight, GMANVector const& Ng,
                              gman::Real distance, gman::Real surfaceMagnitude, GMANPrimitive const* terminatorOrigin,
                              gman::ShadowTransmissionMode mode, bool pastOpaque = false) const;

private:
  gman::BlockerTransmittance blockerFactor(GMANRay const& shadowRay, GMANHit const& hit,
                                           GMANRayPrimitive const& blocker, gman::ShadowTransmissionMode mode) const;

  GMANRayBVH const& bvh;
  GMANMatrix4 cameraToWorld;
  // Whether a blocker contributes gman::blockerTransmittance's factor, as the
  // shading constructor sets, or 1 - Appearance::Os, as the bvh-only one sets.
  bool shadesBlockers;
  std::uint32_t domeSamples;
};
