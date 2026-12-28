/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
 *
 * Author: John Cairns <john@2ad.com>
 */

/* LJL - March 2001 - Moved Environment from shaders here */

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

#include <cmath>
#include <cstddef>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "gman/export.h"
#include "gmancolor.h"
#include "gmancoordinatesystems.h"
#include "gmanerror.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmannormal.h"
#include "gmanocclude.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanshadingnormal.h"
#include "gmanslapi.h"
#include "gmantexture.h"
#include "gmantrace.h"
#include "gmanvector.h"
#include "ri.h"

/*
 * The spaces and builtins that shader environments share. Every point, vector
 * and normal in an env is in camera space. The matrices cameraToWorld,
 * objectToCamera, cameraToObject, shaderToCamera and cameraToShader relate
 * camera space to the other spaces, and transform, vtransform and ntransform
 * convert through them and through the named coordinate systems of
 * coordinateSystems. Every shadeop below forwards to the SL runtime in
 * gmannoise.cpp and gmanslapi.cpp. The field order is the binary interface
 * within a release; a plugin rebuilds against each release that changes it.
 */
struct GMAN_EXPORT GMANShaderEnv {
  // The inverse of world-to-camera (GMANOptions::getCameraToWorld, set at
  // RiWorldBegin), copied here by whoever fills the env, as gman::shade does.
  // It is the identity by default, so for a shader run before RiWorldBegin the
  // two spaces coincide.
  GMANMatrix4 cameraToWorld;

  // Object space, the coordinate system current at the primitive, and shader
  // space, the one current at the request that names the shader, RiSurface or
  // RiDisplacement (RISpec 3.2 Sec 15.7). Each is the matrix that takes a point
  // to camera space and the matrix that takes a camera-space point back, both
  // at shutter time 0. Every matrix is the identity by default, so before a
  // primitive fills them each space coincides with camera space. An inverse is
  // empty where its space's matrix has none.
  GMANMatrix4 objectToCamera;
  std::optional<GMANMatrix4> cameraToObject = GMANMatrix4();
  GMANMatrix4 shaderToCamera;
  std::optional<GMANMatrix4> cameraToShader = GMANMatrix4();

  // The coordinate systems the scene named with RiCoordinateSystem before this
  // primitive was requested, which transform, vtransform and ntransform
  // resolve a name against after the five spaces above. It is null by default,
  // and null names none. The pointer is never freed through this member and is
  // valid for the shader call the env is filled for: for a surface, one
  // gman::shade, gman::shadeWithBSDF, gman::albedo, gman::bsdf or
  // gman::opacity call.
  gman::CoordinateSystems const* coordinateSystems = nullptr;

  // ---- noise family (gmannoise.cpp), defined in
  // gmanshaderenvironment.cpp ----
  // A single generator shared by every GMANShaderEnv, matching real SL's
  // noise() being a pure function of its argument, not of shader
  // instance. gmannoise.cpp's periodic() is RSL's pnoise().
  gman::Real noise(gman::Real v) const;
  gman::Real noise(gman::Real u_, gman::Real v_) const;
  gman::Real noise(const GMANPoint& p) const;
  gman::Real noise(const GMANPoint& p, gman::Real t_) const;

  gman::Real pnoise(gman::Real v, gman::Real pv) const;
  gman::Real pnoise(const GMANPoint& p, const GMANPoint& pp) const;

  gman::Real cellnoise(gman::Real v) const;
  gman::Real cellnoise(const GMANPoint& p) const;

  // ---- texture() (gmantexture.cpp), defined in
  // gmanshaderenvironment.cpp ----
  // Samples map at (s, t) with the wrap modes that RiMakeTexture recorded in
  // its file, or clamp when the file records none. Averages map over the area
  // that the renderer publishes for the shaded point, and reads it at the
  // point where none is published. A shader holds map from
  // gman::TextureResolver::resolve, called once when the shader is built.
  GMANColor texture(gman::Texture const& map, gman::Real s, gman::Real t) const;

  // ---- environment() (gmantexture.cpp) and its world-space transform,
  // defined in gmanshaderenvironment.cpp ----
  // RSL's vtransform("current", "world", v): v is a direction, so translation
  // is ignored. Only the upper-left 3x3 of cameraToWorld applies, in
  // AGENTS.md's row-vector convention (p*M, translation in row 3).
  GMANVector toWorld(GMANVector const& v) const;

  // RISpec 3.2 Sec 15.7.2: the map's colour in world-space direction R,
  // where "the length of this vector is unimportant." environment() does no
  // space conversion: the shader selects the space, as in RSL. It reads map
  // at one point, bilinearly, with the wrap modes of texture() above, at the
  // lat-long coordinates of R.
  GMANColor environment(gman::Texture const& map, GMANVector const& R) const;

  // ---- RSL's transform, vtransform and ntransform (RISpec 3.2 Sec 15.7),
  // defined in gmanshaderenvironment.cpp ----
  // The point p moved between the spaces "current", "camera", "world",
  // "object" and "shader", and the names in coordinateSystems, matched exactly
  // and case-sensitively, the five first. "current" is camera space, the space
  // of every point, vector and normal in the env. The one-space form converts
  // from "current" to toSpace. The two-space form converts from fromSpace to
  // "current", then to toSpace. A name outside the five and coordinateSystems,
  // "screen", "raster" and "NDC" included, throws GMANError with code
  // RIE_BADTOKEN. A conversion that must use an empty inverse, or invert a
  // cameraToWorld that has none, throws GMANError with code RIE_MATH.
  GMANPoint transform(std::string_view toSpace, GMANPoint const& p) const;
  GMANPoint transform(std::string_view fromSpace, std::string_view toSpace, GMANPoint const& p) const;

  // The direction v moved between the same spaces and under the same errors as
  // transform. Translation is ignored, and the result is not normalized.
  // vtransform("world", v) is toWorld(v).
  GMANVector vtransform(std::string_view toSpace, GMANVector const& v) const;
  GMANVector vtransform(std::string_view fromSpace, std::string_view toSpace, GMANVector const& v) const;

  // The normal n moved between the same spaces and under the same errors as
  // transform, by the inverse transpose of the matrix that moves a point. The
  // result is not normalized. A space with an empty inverse throws RIE_MATH in
  // either direction, since its inverse transpose does not exist.
  GMANNormal ntransform(std::string_view toSpace, GMANNormal const& n) const;
  GMANNormal ntransform(std::string_view fromSpace, std::string_view toSpace, GMANNormal const& n) const;

  // ---- gmanslapi.cpp: already free functions, forwarded here so a
  // shader reaches every builtin the same way, through env. Named
  // GMANReflect/GMANRefract/GMANFresnel/GMANFaceForward in gmanslapi.cpp. ----
  GMANVector reflect(const GMANVector& i, const GMANVector& n) const { return GMANReflect(i, n); }
  GMANVector refract(const GMANVector& i, const GMANVector& n, gman::Real eta) const { return GMANRefract(i, n, eta); }
  void fresnel(const GMANVector& i, const GMANVector& n, gman::Real eta, gman::Real& kr, gman::Real& kt) const {
    GMANFresnel(i, n, eta, kr, kt);
  }
  GMANVector faceforward(const GMANVector& n, const GMANVector& i, const GMANVector& nr) const {
    return GMANFaceForward(n, i, nr);
  }
  gman::Real smoothstep(gman::Real min, gman::Real max, gman::Real value) const {
    return GMANSmoothStep(min, max, value);
  }

  template <class T> T spline(const std::string& basis, gman::Real value, int nvals, T fvals[]) const {
    if (basis == "catmull-rom")
      return GMANCatmullSpline<T>(value, nvals, fvals);
    if (basis == "bezier")
      return GMANBezierSpline<T>(value, nvals, fvals);
    if (basis == "b-spline" || basis == "bspline")
      return GMANBsplineSpline<T>(value, nvals, fvals);
    if (basis == "hermite")
      return GMANHermiteSpline<T>(value, nvals, fvals);
    if (basis == "linear")
      return GMANLinearSpline<T>(value, nvals, fvals);
    throw GMANError(RIE_BADTOKEN, RIE_ERROR, std::format("spline: unknown basis \"{}\"", basis).c_str());
  }
};

/*
 * The interface a surface shader is written against. A future
 * shading-language VM would target the same interface, since a C++ shader and
 * an SL-compiled shader need the same inputs and the same builtins. Every
 * point, vector and normal field is in camera space. The spaces and the
 * builtins that read no light and no surface field come from GMANShaderEnv. The
 * field order is the binary interface within a release; a plugin rebuilds
 * against each release that changes it.
 */
struct GMAN_EXPORT GMANSurfaceEnv : GMANShaderEnv {
  GMANColor Cs;    // surface color
  GMANColor Os;    // surface opacity
  GMANPoint P;     // surface position
  GMANVector dPdu; // derivative of surface position along u.
  GMANVector dPdv; // derivative of surface position along v.
  GMANNormal N;    // surface shading normal
  GMANNormal Ng;   // surface geometric normal

  gman::Real u; // surface parameters
  gman::Real v; // surface parameters

  gman::Real du; // change in surface parameters
  gman::Real dv; // change in surface parameters

  gman::Real s; // change in surface texture coordinates
  gman::Real t; // change in surface texture coordinates

  GMANPoint E;  // position of the eye
  GMANVector I; // incident ray direction

  gman::Real ncomps; // Number of color components
  gman::Real time;   // current shutter time
  gman::Real dtime;  // amount of time covered by this shading sample
  GMANVector dPdtime;

  GMANColor Ci; // incident ray color
  GMANColor Oi; // incident ray opacity

  // Lights active in the attribute scope that this surface is declared in
  // (RiIlluminate), resolved from handle to light at shading time. The
  // pointers refer into the storage of gmanLightSourceMgr() and are never
  // freed through this member. gman::shade and gman::albedo fill them all,
  // gman::shadeWithBSDF those without a direction, and gman::bsdf and
  // gman::opacity none for a shader whose definesBSDF() is true and all of
  // them for any other.
  std::vector<const GMANLight*> lights;

  // The renderer's occluder (gmanocclude.h), which reports whether light
  // reaches P. It is null by default. Null means every light is visible: the
  // z-buffer passes none. diffuse() and specular() call it for every light
  // with a direction on n's side, and diffuse() calls it domeLightSamples()
  // times for each dome light. ambient() does not call it.
  gman::Occluder const* occluder = nullptr;

  // The renderer's tracer, which supplies trace(). It is null by default. Null
  // means trace() returns black, so a shader's Kr * trace(...) term is zero,
  // the same degradation as shinymetal with an empty texturename. For a bound
  // Tracer, a ray that escapes the scene, or whose chain of rays the renderer
  // ends, returns the renderer's background colour instead.
  gman::Tracer const* tracer = nullptr;

  // The camera-space magnitude of this surface (the field of
  // gman::SurfacePoint, copied by gman::shade). It is 0 for a shader run with
  // no real surface. occludedContribution and trace() below forward it
  // unchanged to occluder and tracer.
  gman::Real surfaceMagnitude = 0.0;

  // The indirect light at this point, from gman::IndirectPass::irradiance. It
  // is null by default. The pointer is never freed through this member and is
  // valid for one gman::shade or gman::shadeWithBSDF call. Only
  // indirectDiffuse() uses it.
  GMANColor const* indirect = nullptr;

  // RSL's trace(P, R): the colour along R from the point P of this surface.
  // weight is the factor by which the shader multiplies that colour, and Ng is
  // passed for the renderer's self-shadow offset (see gmantrace.h). Black when
  // no tracer is bound.
  GMANColor trace(GMANVector const& R, GMANColor const& weight) const;

  // ---- illuminance loop, in the shape of RiSL: ambient(), diffuse() and
  // specular() sum the contributions of the currently active lights at P, so
  // the body of a shader stays the couple of lines that matte, plastic and
  // metal are in the RISpec. specular() is Blinn-Phong, the common
  // approximation to the more expensive integral of the RISpec. diffuse() and
  // specular() sum only the lights on n's side, N.L > 0, the hemisphere of the
  // RISpec's illuminance(P, N, PI/2). Each such light, and each direction that
  // the dome light estimate draws, is scaled by gman::bumpShadowing against N,
  // so a light beyond the horizon of N contributes nothing to a normal bent
  // toward it. ambient() sums the ambient lights, diffuse() sums every light
  // but an ambient light and specular() sums every light but an ambient light
  // or a dome light. ----
  // Sums the ambient lights, RenderMan's flat ambient term. A shader
  // weights it by Ka. Indirect light is not in it: see indirectDiffuse().
  GMANColor ambient() const {
    auto sum = GMANColor();
    for (auto i = std::size_t{0}; i < lights.size(); ++i) {
      if (lights[i]->getType() != GMAN_LIGHT_AMBIENT) {
        continue;
      }
      auto l = GMANVector();
      auto cl = GMANColor();
      lights[i]->sample(P, l, cl);
      sum = sum + cl;
    }
    return sum;
  }

  // The host's indirect light at this point, black when none is bound.
  // Diffuse light: a shader reflects it with Kd, alongside diffuse(), and
  // never with Ka.
  [[nodiscard]] GMANColor indirectDiffuse() const {
    if (indirect == nullptr) {
      return GMANColor();
    }
    return *indirect;
  }

  // Sums every light with a direction, scaled by N.L, gman::bumpShadowing
  // and this env's occluder. It then adds the radiance of each dome light
  // once, scaled by the visible fraction of that light: the mean, over the
  // occluder's domeLightSamples() directions drawn about n with density
  // cos(theta) / pi, of transmission times gman::bumpShadowing. A Lambert
  // surface under uniform radiance L reflects its albedo times L whichever
  // way its normal faces, less what the scene blocks. Each dome light is
  // unshadowed when the occluder is null, its domeLightSamples() is 0 or n
  // has no direction.
  GMANColor diffuse(const GMANVector& n) const {
    const auto nn = gman::normalized(n).value_or(n);
    auto sum = GMANColor();
    for (auto i = std::size_t{0}; i < lights.size(); ++i) {
      if (lights[i]->getType() == GMAN_LIGHT_AMBIENT) {
        continue;
      }
      auto l = GMANVector();
      auto cl = GMANColor();
      lights[i]->sample(P, l, cl);
      if (lights[i]->getType() == GMAN_LIGHT_DOME) {
        sum = sum + domeContribution(*lights[i], n, cl);
        continue;
      }
      const auto distance = lightDistance(*lights[i], l);
      l = gman::normalized(l).value_or(l);
      auto nDotL = nn.dot(l);
      if (nDotL > 0.0) {
        const auto bump = gman::bumpShadowing(N, nn, l);
        if (!(bump > 0.0)) {
          continue;
        }
        cl = occludedContribution(*lights[i], l, distance, cl);
        cl = cl * (nDotL * bump);
        sum = sum + cl;
      }
    }
    return sum;
  }

  // Black where v has no direction: a point with no view direction has no
  // highlight.
  GMANColor specular(const GMANVector& n, const GMANVector& v, gman::Real roughness) const {
    const auto view = gman::normalized(v);
    if (!view) {
      return GMANColor();
    }
    const auto nn = gman::normalized(n).value_or(n);
    auto const& vv = *view;
    auto sum = GMANColor();
    for (auto i = std::size_t{0}; i < lights.size(); ++i) {
      if (lights[i]->getType() == GMAN_LIGHT_AMBIENT || lights[i]->getType() == GMAN_LIGHT_DOME) {
        continue;
      }
      auto l = GMANVector();
      auto cl = GMANColor();
      lights[i]->sample(P, l, cl);
      const auto distance = lightDistance(*lights[i], l);
      l = gman::normalized(l).value_or(l);
      if (!(nn.dot(l) > 0.0)) {
        continue;
      }
      auto h = GMANVector(l.getX() + vv.getX(), l.getY() + vv.getY(), l.getZ() + vv.getZ());
      h = gman::normalized(h).value_or(h);
      auto nDotH = nn.dot(h);
      if (nDotH > 0.0) {
        const auto bump = gman::bumpShadowing(N, nn, l);
        if (!(bump > 0.0)) {
          continue;
        }
        cl = occludedContribution(*lights[i], l, distance, cl);
        auto exponent = static_cast<gman::Real>((roughness > RI_EPSILON) ? (1.0 / roughness) : (1.0 / RI_EPSILON));
        cl = cl * ((gman::Real)std::pow(nDotH, exponent) * bump);
        sum = sum + cl;
      }
    }
    return sum;
  }

private:
  // Scales cl's three channels by the matching channels of transmission.
  static GMANColor occluded(GMANColor cl, GMANColor const& transmission) { return cl * transmission; }

  // RI_INFINITY for a distant light, whose l from sample() has the length of
  // its from-to vector, which is not a distance. Otherwise the magnitude of
  // l, taken before a caller normalizes it.
  static gman::Real lightDistance(GMANLight const& light, GMANVector const& l) {
    return light.getType() == GMAN_LIGHT_DISTANT ? RI_INFINITY : gman::magnitude(l);
  }

  // cl scaled by this env's occluder, if it has one; cl unchanged
  // otherwise.
  GMANColor occludedContribution(GMANLight const& light, GMANVector const& towardLight, gman::Real distance,
                                 GMANColor cl) const {
    return occluder ? occluded(cl, occluder->transmission(light, P, towardLight, Ng, distance, surfaceMagnitude)) : cl;
  }

  // cl, the dome light's radiance, scaled by the fraction of it that is
  // visible about n through this env's occluder (see diffuse()). cl is
  // unchanged when the occluder is null, its domeLightSamples() is 0 or n has
  // no direction. Defined in gmanshaderenvironment.cpp, so every shader that
  // inlines diffuse() uses one estimator.
  GMANColor domeContribution(GMANLight const& dome, GMANVector const& n, GMANColor const& cl) const;
};

struct GMANLightEnv {
  GMANPoint P;     // surface position
  GMANVector dPdu; // derivative of surface position along u.
  GMANVector dPdv; // derivative of surface position along v.
  GMANNormal N;    // surface shading normal
  GMANNormal Ng;   // surface geometric normal

  gman::Real u; // surface parameters
  gman::Real v; // surface parameters

  gman::Real du; // change in surface parameters
  gman::Real dv; // change in surface parameters

  gman::Real s; // change in surface texture coordinates
  gman::Real t; // change in surface texture coordinates

  GMANPoint Ps; // Position being illuminated
  GMANPoint E;  // position of the eye

  gman::Real ncomps; // Number of color components
  gman::Real time;   // current shutter time
  gman::Real dtime;  // amount of time covered by this shading sample

  GMANColor Cl; // Outgoing light ray color
  GMANColor Ol; // Outgoing light ray opacity
};

struct GMANVolumeEnv {
  GMANPoint P; // surface position

  GMANVector I; // incident ray direction
  GMANPoint E;  // position of the eye

  GMANColor Ci; // incident ray color
  GMANColor Oi; // incident ray opacity

  gman::Real ncomps; // Number of color components
  gman::Real time;   // current shutter time
  gman::Real dtime;  // amount of time covered by this shading sample
};

/*
 * The interface a displacement shader reads: one point of a surface. Every
 * point, vector and normal field is in camera space, RSL's "current", and so is
 * the shader's answer. The spaces and builtins come from GMANShaderEnv. The
 * field order is the binary interface within a release; a plugin rebuilds
 * against each release that changes it.
 */
struct GMAN_EXPORT GMANDisplacementEnv : GMANShaderEnv {
  GMANPoint P;     // surface position
  GMANVector dPdu; // derivative of surface position along u.
  GMANVector dPdv; // derivative of surface position along v.
  GMANNormal N;    // surface shading normal
  GMANNormal Ng;   // surface geometric normal

  GMANPoint E; // position of the eye

  gman::Real u = 0; // surface parameters
  gman::Real v = 0; // surface parameters

  gman::Real du = 0; // change in surface parameters
  gman::Real dv = 0; // change in surface parameters

  gman::Real s = 0; // surface texture coordinates
  gman::Real t = 0; // surface texture coordinates

  gman::Real ncomps = 3; // Number of color components
  gman::Real time = 0;   // current shutter time
  gman::Real dtime = 0;  // amount of time covered by this shading sample
  GMANVector dPdtime;
};

struct GMANImagerEnv {
  GMANPoint P; // Pixel raster position

  GMANColor Ci;     // Pixel color
  GMANColor Oi;     // Pixel opacity
  gman::Real alpha; // fractional pixel coverage

  gman::Real ncomps; // Number of color components
  gman::Real time;   // current shutter time
  gman::Real dtime;  // amount of time covered by this shading sample
};
