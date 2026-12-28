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

#include <memory>
#include <optional>
#include <vector>

#include "gman/export.h"
#include "gmanattributes.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmancoordinatesystems.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmannormal.h"
#include "gmanocclude.h"
#include "gmanpoint.h"
#include "gmanprimitive.h"
#include "gmanray.h"
#include "gmanreal.h"
#include "gmansurfaceshader.h"
#include "gmantrace.h"
#include "gmantransform.h"
#include "gmanvector.h"

/*
 * The renderer-facing shading API: whatever more than one renderer needs
 * to shade a surface lives here, public, installed and GMAN_EXPORT, so a
 * renderer plugin -- in this tree or outside it -- keeps only its own
 * algorithm.
 */
namespace gman {

// The object and shader spaces of a primitive (RISpec 3.2 Sec 15.7): each
// space's matrix to camera space and its inverse, taken at shutter time 0. The
// inverse is empty where the matrix has none. coordinateSystems is the table of
// names the scene had declared when the primitive was requested, null when it
// had declared none. GMANSurfaceEnv's transform, vtransform and ntransform
// convert through them.
struct GMAN_EXPORT ShadingSpaces {
  GMANMatrix4 objectToCamera;
  std::optional<GMANMatrix4> cameraToObject = GMANMatrix4();
  GMANMatrix4 shaderToCamera;
  std::optional<GMANMatrix4> cameraToShader = GMANMatrix4();
  std::shared_ptr<CoordinateSystems const> coordinateSystems;
};

// What a primitive looks like, fixed when it is declared: its surface
// shader (the RISpec's matte default when the scene sets no surface,
// already built from its own Surface call's parameters), the lights active
// in its attribute scope (RiIlluminate) and the attribute's Cs/Os, which a
// primitive's own "Cs" and "Os" at a point override (SurfacePoint). Shared
// ownership, not a raw pointer: the ray tracer stores an Appearance in every
// primitive and shades after WorldEnd, when AttributeEnd may have released
// the last GMANAttributes that loaded this shader.
struct GMAN_EXPORT Appearance {
  std::shared_ptr<GMANSurfaceShader const> shader;
  std::vector<GMANLight const*> lights;
  GMANColor Cs;
  GMANColor Os;

  // The primitive's own pending RiAreaLightSource, non-owning, when one was
  // both declared and illuminated at declaration time; null otherwise.
  // Absent from lights: gman::emitters reads it directly, and a shader's
  // ambient()/diffuse()/specular() loops, which see lights alone, must not
  // sample it as a positioned light.
  GMANLight const* areaLight = nullptr;

  // The primitive's object and shader spaces, shared by every Appearance
  // copied from one appearanceOf call with a transform, so one set of matrices
  // serves every face of a mesh. Null for an Appearance built without one: the
  // fill then sets each space to the identity, which is camera space.
  std::shared_ptr<ShadingSpaces const> spaces;
};

// Resolves attributes' current surface shader, active lights and Cs/Os
// into an Appearance. It leaves spaces null, for a caller with no primitive.
GMAN_EXPORT Appearance appearanceOf(GMANAttributes const& attributes);

// The same Appearance with spaces set: objectToCamera is the transform at
// shutter time 0, the coordinate system current at the primitive, the shader
// space is the one attributes recorded with its surface, and the named
// coordinate systems are coordinateSystems, the pointer itself, so every request
// declared under one table shares it. A null coordinateSystems names none.
GMAN_EXPORT Appearance appearanceOf(GMANAttributes const& attributes, GMANTransform const& objectToCamera,
                                    std::shared_ptr<CoordinateSystems const> coordinateSystems);

// Where on a surface a point sits, and how it is seen -- every field
// camera space. I is the caller's own incident direction, and E its own
// eye position, rather than both assumed at the camera-space origin: an
// orthographic ray, or a secondary ray reflection/refraction casts, does
// not look from there. I is a unit vector, or zero where nothing views P.
struct GMAN_EXPORT SurfacePoint {
  GMANPoint P;
  GMANNormal N;
  GMANNormal Ng;
  GMANVector I;
  GMANPoint E;
  Real u = 0.0;
  Real v = 0.0;
  Real s = 0.0;
  Real t = 0.0;
  GMANVector dPdu;
  GMANVector dPdv;

  // The hit primitive's own camera-space magnitude
  // (GMANPrimitive::getMagnitude), 0 when
  // P names no real surface -- a renderer's self-shadow offset keys on
  // this alongside |P| itself, so a large primitive near the camera
  // offsets by its own size, not the camera distance alone.
  Real surfaceMagnitude = 0.0;

  // The camera-space point on the smooth surface the hit's vertex normals
  // imply (GMANHit::shadowOrigin). A shadow ray into N's hemisphere leaves
  // from the point gman::smoothShadowOrigin places between P and it; any
  // other shadow ray, and every one when it is empty, leaves from P.
  // gman::shadowStart then moves the start of a ray toward the viewer's side.
  std::optional<GMANPoint> shadowOrigin;

  // The primitive P lies on (GMANHit::primitive), non-owning and valid as
  // long as the hit's; null for a point built without one. A shadow ray
  // that starts inside its mesh's facets names it to the occluder
  // (Occluder::transmissionFromTerminator).
  GMANPrimitive const* primitive = nullptr;

  // The primitive's own "Cs" and "Os" at P: when set, each replaces the
  // appearance's Cs or Os for shade, albedo, bsdf and opacity; empty where
  // the primitive carries none.
  std::optional<GMANColor> Cs;
  std::optional<GMANColor> Os;
};

// The SurfacePoint a ray hit implies: P and N/Ng already camera space
// (GMANRayPrimitive::intersect's own contract), I the ray's own direction and E its own origin,
// rather than both assumed at the camera-space origin -- an orthographic ray, or a secondary ray,
// does not look from there. dPdu and dPdv are the hit's own. s and t default to u and v, the
// RISpec's own default texture-coordinate mapping. Precondition: a hit, hit.primitive non-null. A
// host's shading and gman::albedo share this one mapping, so the day s and t stop defaulting to u
// and v, albedo follows shading. A hit carrying a shadingNormal shades with it turned by
// gman::ensureValidReflection as N, so the view reflects about N above the facet. Ng is the hit's
// normal negated where it faces away from N, so a shader's faceforward(N, I, Ng) agrees with N
// whatever the polygon's winding; a hit without a shadingNormal gives N and Ng the hit's normal.
// The point carries the hit's shadowOrigin, primitive, Cs and Os.
GMAN_EXPORT SurfacePoint hitSurfacePoint(GMANRay const& ray, GMANHit const& hit);

// What shading a point produces: colour and opacity together, so a
// front-to-back compositor reads both from one call rather than shading
// the point twice.
struct GMAN_EXPORT Shading {
  GMANColor Ci;
  GMANColor Oi;
};

// Where a shadow ray leaves a surface point. terminatorOrigin is the primitive
// whose facets the ray starts inside, which the occluder may let the ray pass
// the first surface of (Occluder::transmissionFromTerminator); null when the
// ray starts outside them. Non-owning, valid as long as point.primitive is.
struct GMAN_EXPORT ShadowStart {
  GMANPoint origin;
  GMANPrimitive const* terminatorOrigin = nullptr;
};

// The start of the shadow ray from point toward towardLight, the rule that
// shade applies to every ray its occluder receives. The ray leaves from P,
// unless the point carries a shadowOrigin and towardLight lies in the
// hemisphere of N; then it leaves from gman::smoothShadowOrigin's point. When
// towardLight also lies below Ng, the geometric normal, that ray starts inside
// the facets of the mesh and terminatorOrigin is point.primitive (null stays
// null). A ray toward the side of the surface that I arrives from starts a
// rounding error nearer the viewer, along the surface, so that a P on the edge
// where two surfaces meet stays on the viewer's side of both.
GMAN_EXPORT ShadowStart shadowStart(SurfacePoint const& point, GMANVector const& towardLight);

// The start of any other ray that leaves point toward w, such as a reflection
// or a bounce, before gman::offsetOrigin raises it off the surface. A w toward
// the side that I arrives from starts a rounding error nearer the viewer, as in
// shadowStart; any other w starts at P.
GMAN_EXPORT GMANPoint rayStart(SurfacePoint const& point, GMANVector const& w);

// Fills a GMANSurfaceEnv from appearance and point and returns the
// shader's Ci, a NaN or infinite channel read as 0, and its Oi, unchanged:
// each renderer reads Oi as coverage where it composites. cameraToWorld is
// the camera's own world-to-camera inverse (GMANOptions::getCameraToWorld)
// -- an argument rather than a member of Appearance, since it belongs to
// the camera, not to what a primitive looks like. occluder answers the
// illuminance loop's "does light reach P?" (gmanocclude.h); a caller that
// omits it keeps every light visible. The occluder receives shadowStart's
// origin in place of P for every light, with the direction and distance
// measured from P; where shadowStart names a terminatorOrigin, the occluder's
// transmissionFromTerminator answers in place of transmission. tracer
// answers a shader's own trace() calls (gmantrace.h); a caller that omits
// it leaves trace() returning black.
// indirect is the host's answer for indirect light at this point
// (GMANSurfaceEnv::indirectDiffuse() returns it, for a shader to reflect with
// Kd); a caller that omits it leaves indirectDiffuse() black.
GMAN_EXPORT Shading shade(Appearance const& appearance, SurfacePoint const& point, GMANMatrix4 const& cameraToWorld,
                          Occluder const* occluder = nullptr, Tracer const* tracer = nullptr,
                          GMANColor const* indirect = nullptr);

// What shadeWithBSDF returns. Ci is the colour of the lights that have no
// direction alone, so it is no finished Shading: a caller adds the lights that
// have one by evaluating bsdf.
struct GMAN_EXPORT BSDFShading {
  GMANColor Ci;
  GMANColor Oi;
  BSDF bsdf;
};

// The shader's BSDF and the colour of the lights that have no direction at
// point, from one fill of a GMANSurfaceEnv, each equal to what shade and bsdf
// return for the same arguments. Ci is shade's Ci for an appearance whose
// lights are reduced, in order, to those without a direction
// (GMANLight::hasDirection): the ambient and dome lights, indirect light,
// trace() and whatever else the shader's computeCi adds. It is premultiplied by
// opacity as the shader does it, a NaN or infinite channel read as 0, and dome
// rays start where shade starts them. Oi is computeOi's answer, unclamped, as
// shade returns it. The BSDF is gman::bsdf's, with point.N, as given, for its
// base normal; the shader's bsdf runs with no occluder, tracer or indirect
// bound, as in gman::bsdf. A caller that sums the lights with a direction
// through that BSDF scales that sum by Oi.
//
// Empty for a null shader and for a shader whose definesBSDF() is false, with
// no other virtual of the shader run and no ray cast. Where definesBSDF() is
// false the caller shades the hit whole through shade, which needs a shader.
// One call fills the env once and calls computeCi, computeOi and bsdf once
// each. occluder, tracer and indirect are shade's.
GMAN_EXPORT std::optional<BSDFShading> shadeWithBSDF(Appearance const& appearance, SurfacePoint const& point,
                                                     GMANMatrix4 const& cameraToWorld,
                                                     Occluder const* occluder = nullptr, Tracer const* tracer = nullptr,
                                                     GMANColor const* indirect = nullptr);

// A surface's diffuse reflectance where shade would shade point: fills a
// GMANSurfaceEnv from appearance and point exactly as shade does, through
// the same fill so the two agree, with no occluder, tracer or
// indirect bound, and returns appearance.shader->albedo(env), a NaN or
// infinite channel read as 0. A null shader answers point.Cs, else
// appearance.Cs, clamped to [0, 1] per channel, a NaN channel to 0 -- what the
// default surface, matte with Kd = 1, answers.
GMAN_EXPORT GMANColor albedo(Appearance const& appearance, SurfacePoint const& point, GMANMatrix4 const& cameraToWorld);

// A surface's BSDF where shade would shade point: fills a GMANSurfaceEnv
// from appearance and point as shade and albedo do, with no occluder, tracer
// or indirect bound, and returns appearance.shader->bsdf(env). env.lights is
// empty where the shader's definesBSDF() is true and holds appearance.lights
// otherwise. A null shader answers one Lambert lobe of point.Cs, else
// appearance.Cs, at point.N, the base default's own answer. The BSDF returned
// carries point.N as its base normal (BSDF::baseNormal), as given, whatever
// normal the shader built it at.
GMAN_EXPORT BSDF bsdf(Appearance const& appearance, SurfacePoint const& point, GMANMatrix4 const& cameraToWorld);

// A surface's opacity where shade would shade point: fills a
// GMANSurfaceEnv from appearance and point exactly as gman::bsdf does, lights
// included, and returns appearance.shader->computeOi(env). A null shader
// answers point.Os, else appearance.Os, the opacity the default surface,
// matte, answers.
GMAN_EXPORT GMANColor opacity(Appearance const& appearance, SurfacePoint const& point,
                              GMANMatrix4 const& cameraToWorld);

} // namespace gman
