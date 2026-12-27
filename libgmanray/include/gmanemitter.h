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

#include <cstddef>
#include <optional>
#include <vector>

#include "gman/rayexport.h"
#include "gmancolor.h"
#include "gmanlightsourcemgr.h"
#include "gmannormal.h"
#include "gmanpoint.h"
#include "gmanrayprimitive.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "gmanworld.h"

/*
 * The renderer-facing emitter API. It lists what radiates light and offers one
 * interface that the next-event estimation of a path tracer and the shooting
 * pass of a radiosity solver both use. The API is public, installed and
 * GMANRAY_EXPORT.
 *
 * The interface has two queries. sample returns a direction and its arriving
 * radiance from a receiving point, for next-event estimation. samplePoint
 * returns a point on the emitter and its outgoing radiance there, for a
 * shooting pass that starts rays from the light.
 *
 * A delta light (point, spot or distant) is sampled through
 * GMANLight::sample() for both queries. An area emitter is a sphere, disk or
 * polygon mesh with a pending, illuminated RiAreaLightSource. Both queries
 * sample its shape. A dome light is a uniform radiance over the sphere at
 * infinity. It has no shape and is not a delta light. For a dome light, sample
 * returns a direction drawn uniformly over the sphere. samplePoint returns no
 * point (pdf 0), because no ray starts at infinity.
 *
 * For an area emitter, sample draws uniformly in the solid angle that the
 * emitter subtends from the receiving point wherever that has the lower
 * variance. The estimate at a point near an emitter then combines draws of
 * comparable weight. A polygon mesh is drawn by spherical triangles at every
 * distance, and a full sphere in its cone at every distance. A disk or a
 * partial sphere near the receiving point is drawn through a region that
 * contains it, and only the draws that land on it are kept. Beyond a distance
 * scaled by its size, a disk or a partial sphere is drawn uniformly by area,
 * which has the lower variance there. A sphere of negative thetamax is drawn
 * uniformly by area from every receiving point. lightSolidAnglePdf returns the
 * density of the draw that sample selects at the same receiving point.
 * samplePoint draws every area emitter uniformly by area.
 *
 * A sphere or a disk is eligible with a positive radius and a thetamax of
 * either sign; a sphere also needs a z range within its surface. Each emits on
 * the side its normal faces, which a negative thetamax turns over: a disk then
 * emits toward object -z and a sphere inward, lighting what lies inside it.
 *
 * A polygon mesh is one emitter. Every Polygon, GeneralPolygon, PointsPolygons
 * and PointsGeneralPolygons request builds one. sample fans each face into
 * spherical triangles. samplePoint draws uniformly by area over the faces, so
 * its area Jacobian is 1. Each face emits on one side only, along its plane
 * normal, which is the Newell normal of its outer loop. RiSides, RiOrientation
 * and vertex normals do not change that direction. Under a CTM of positive
 * determinant the vertices of a face run clockwise when seen from the side it
 * emits toward. In the camera's left-handed space with y up, the vertex order
 * (-a, y, -b) (-a, y, b) (a, y, b) (a, y, -b) emits toward +y and the reverse
 * order toward -y. A mirroring CTM flips the emission of a polygon; the
 * emission of a disk is unchanged. A mesh with a hole, a concave face or a
 * non-finite vertex is ineligible.
 */
namespace gman {

// One source of light. A delta light or a dome light is a shapeless emitter
// (shape null). A sphere, disk or polygon mesh primitive with an area light is
// an area emitter (shape non-null). light is never null. For a shapeless
// emitter it is the enumerated GMANLight, and for an area emitter it is the
// GMANLight of the area light. A dome light is the shapeless emitter whose
// light has getType() GMAN_LIGHT_DOME.
struct GMANRAY_EXPORT Emitter {
  GMANLight const* light;
  GMANRayPrimitive const* shape;
  // Phi, pi * mean(Le) * A_cam, with A_cam the placed area of the emitter.
  // Phi is exact for a disk, because the area Jacobian of a disk is constant
  // over its plane. It is exact for a polygon mesh, whose area is taken in
  // camera space with Jacobian 1. It is an estimate for a sphere under a
  // non-uniform placement, whose Jacobian varies pointwise. power feeds only
  // the light-choice weight, where any positive weight keeps the estimator
  // unbiased, so an error in power costs variance alone. power is 0 for a
  // shapeless emitter, which has no finite power.
  Real power;
};

// One next-event-estimation draw.
//
// wi is the direction toward the emitter. distance is the true distance to the
// sampled point, RI_INFINITY for a distant light and a dome light. shadowTarget
// is the end point of the shadow walk for an area draw. It lies on the query
// point's side of the emitter's surface at the sampled point, displaced along
// the surface normal by 16 half-ulps at 1.0 times the largest absolute
// coordinate among the query point, the sampled point and the emitter's
// shape. The walk's rounding error is smaller than that distance, so a walk
// from any query point ends short of the emitter's surface. The offset has
// no ceiling. It is unset and unread for a delta or dome light draw. Cl is the
// radiance arriving along wi, scaled by pi for a delta emitter and unscaled for
// a dome light.
//
// pdf is the density of the drawn direction per unit solid angle at the query
// point. It is 1 by convention for the discrete draw of a delta emitter and
// 1 / (4 pi) for the uniform draw of a dome light. An area draw by solid angle
// has the same density at every point it can reach under a rigid or uniformly
// scaled placement. An area draw by area has density d^2 / (A J cos), larger
// the nearer and the more oblique the point.
//
// A draw that yields no point has pdf 0 and every other field zero. It adds a
// zero to an estimate that divides by the number of draws.
struct GMANRAY_EXPORT EmitterSample {
  GMANVector wi;
  Real distance;
  GMANPoint shadowTarget;
  GMANColor Cl;
  Real pdf;
  bool isDelta;
};

// One shooting-pass draw. point is a point on the emitter and normal the
// normal of its emitting side, undefined for a delta emitter because it has no
// surface. Le is the radiance emitted there, without the pi scale that the Cl
// of an EmitterSample has for a delta emitter. pdf is the density of the drawn
// point, per unit area for an area emitter. A dome light has no point to start
// a ray from, so its draw has pdf 0 and every other field zero.
struct GMANRAY_EXPORT EmitterPoint {
  GMANPoint point;
  GMANNormal normal;
  GMANColor Le;
  Real pdf;
  bool isDelta;
};

// Returns the emitters of world.
//
// Every distinct light in the Appearance::lights of any primitive becomes one
// shapeless Emitter, a delta light or a dome light. Lights are deduplicated by
// pointer and listed in first-seen order. Ambient lights are excluded.
//
// Every primitive with a non-null Appearance::areaLight and an eligible,
// supported shape (sphere, disk or polygon mesh) adds one area Emitter. The
// mesh built by a polygon request is one emitter, and a polygon outside a mesh
// is unsupported. A mesh with no area is ineligible, and so is a mesh with a
// face that has a hole, a reflex vertex or a non-finite vertex. A warning with
// the count is logged once when primitives tagged with an Appearance::areaLight
// are ineligible or unsupported.
//
// When ambientLights is non-null, its contents are replaced by the distinct
// ambient lights of the same pass, deduplicated by pointer in first-seen order.
// This avoids a second walk over world.
GMANRAY_EXPORT std::vector<Emitter> emitters(GMANWorld const& world,
                                             std::vector<GMANLight const*>* ambientLights = nullptr);

// The index in emitters of the first emitter a ray that hit hitPrimitive has
// met: the one whose shape is hitPrimitive itself or, when hitPrimitive is a
// polygon of a mesh, that mesh. Empty when none matches, and for a null
// hitPrimitive, which no area emitter's shape names.
GMANRAY_EXPORT std::optional<std::size_t> emitterIndex(std::vector<Emitter> const& emitters,
                                                       GMANRayPrimitive const* hitPrimitive);

// A next-event-estimation draw toward emitter from p. u1 and u2 are the
// uniform random numbers of the draw.
//
// A delta emitter draws without u1 and u2: sample forwards to
// GMANLight::sample().
//
// A dome light draws without p. wi is uniformSphere(u1, u2), distance is
// RI_INFINITY, pdf is uniformSpherePdf(), isDelta is false and Cl is the
// radiance of the light, unscaled by pi. shadowTarget is unset.
//
// An area emitter is drawn by one of the cases below. A draw by solid angle
// covers only the part of the emitter that faces p and reports the radiance of
// the light as Cl.
//
// Polygon mesh: the draw is uniform in the solid angle that its emitting faces
// subtend from p. u1 selects a face and then one of its fan triangles (v0,
// v[i], v[i + 1]), each in proportion to its solid angle, over only the
// triangles of faces that have p strictly in front of them. The rescaled u1
// and u2 select a direction within the spherical triangle of that triangle
// (Arvo 1995). The drawn point is where that ray meets the plane of the
// triangle, and pdf is 1 / the solid angle of the mesh.
//
// Disk: the draw is by solid angle when the object-space distance from p to the
// bounding rectangle of its sector is below 0.75 times the radius of a full
// disk of the sector's area. The placed rectangle is drawn as a two-triangle
// mesh. A point is kept when it maps back inside the sector. pdf is 1 / the
// solid angle of the rectangle. Beyond that distance the disk is drawn
// uniformly by area.
//
// Sphere: a sphere of negative thetamax is drawn uniformly by area from every
// p. A full sphere of positive thetamax, or a zone within 1.5 times its radius
// of its full sphere, is drawn uniformly in the cone of directions from p that
// meet the full sphere, with cos theta = 1 - u1 (1 - cos theta_max) and
// phi = 2 pi u2, at the point where that direction first meets the sphere. A
// zone keeps a point only within its z and theta bounds. pdf is |L w|^3 /
// (|det L| * the solid angle of the cone), with L the linear part of the
// placement and w the object-space direction. Under a rigid placement it is
// 1 / the solid angle of the cone. A zone beyond that distance is drawn
// uniformly by area.
//
// Draw by area: a point on the shape is drawn uniformly by area and placed by
// the object-to-camera transform of the shape. pdf is d^2 / (A J cos), and Cl
// is black when the placed point emits away from p.
//
// A draw that cannot be placed has pdf 0, isDelta false and wi, distance,
// shadowTarget and Cl all zero. The cases are a shape with a singular
// placement (as under Scale 1 1 0), a polygon mesh with no area or one that
// subtends no solid angle from p (as from behind or within the plane of every
// face), a disk seen from on or behind its plane, a sphere of positive
// thetamax seen from on or inside it, a draw rejected outside the sector of a
// disk or a zone and a draw that is not finite.
GMANRAY_EXPORT EmitterSample sample(Emitter const& emitter, GMANPoint const& p, Real u1, Real u2);

// The solid-angle density that sample() reports in EmitterSample::pdf for a
// freshly drawn point on emitter, evaluated at a point already known: the
// hit of a BSDF-sampled bounce, which sample() did not draw. p is the
// receiving point, hitPoint the known point on emitter and hitNormal the
// normal of its emitting side there (a polygon face's plane normal), all in
// camera space. It is the density of the draw that sample() selects at the same p,
// computed from p and the emitter alone, so the two agree at every p.
// For a polygon mesh it is 1 / the solid angle that its emitting faces
// subtend from p, whichever face hitPoint lies on. For a disk near p it is
// 1 / the solid angle of its bounding rectangle. For a sphere drawn in its
// cone it is |L w|^3 / (|det L| * the cone's solid angle), with w the
// object-space direction from p to hitPoint. For a draw by area it is
// d^2 / (A J cos) at hitPoint.
// It is 0 when the cosine between hitNormal and the direction from hitPoint
// back to p is at or below 0 (the non-emitting side of emitter), or when p
// and hitPoint coincide. EmitterSample::pdf differs: it is nonzero for a
// back-facing draw by area, since the Cl of that draw is already black on
// that side and no weight computed from either pdf multiplies it.
// It is also 0 when the shape of emitter has a singular placement, as under
// Scale 1 1 0, is a polygon mesh with no area or one that subtends no solid
// angle from p, is a disk seen from on or behind its plane or is a sphere of
// positive thetamax seen from on or inside it. Precondition: emitter.shape !=
// nullptr (only an area emitter has a surface to place a known point against),
// checked by assert.
GMANRAY_EXPORT Real lightSolidAnglePdf(Emitter const& emitter, GMANPoint const& p, GMANPoint const& hitPoint,
                                       GMANNormal const& hitNormal);

// A shooting-pass draw on emitter. u1 and u2 are unused for a delta emitter.
// A polygon mesh is drawn uniformly by area, with the plane normal of its face
// and pdf 1 / area. An area emitter with a singular placement (as under Scale
// 1 1 0) or a polygon mesh with no area returns pdf 0, isDelta false and zero
// point, normal and Le. A dome light returns the same, since it has no point to
// start a ray from.
GMANRAY_EXPORT EmitterPoint samplePoint(Emitter const& emitter, Real u1, Real u2);

// The weight of emitter in the light choice of next-event estimation at p.
//
// A delta emitter has the mean channel of the radiance Cl of a fixed preview
// draw of sample().
//
// An area emitter has the weight power / (4 max(d^2, r^2)), with d the distance
// from p to its placed centre and r its bounding radius. This weight is
// strictly positive wherever the emitter contributes, unlike a fixed preview
// draw whose object-space point may face away from p. For a polygon mesh the
// centre and radius are those of its camera-space bounding box: the centre of
// the box and half its diagonal. The weight is 0 for an area emitter with a
// singular placement, as under Scale 1 1 0.
//
// A dome light has the weight pi times the mean radiance of its light, at every
// p. That is the irradiance of a surface facing the open dome light. The weight
// is 0 unless that value is finite and positive.
GMANRAY_EXPORT Real lightChoiceWeight(Emitter const& emitter, GMANPoint const& p);

} // namespace gman
