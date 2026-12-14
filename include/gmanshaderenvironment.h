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
#include <string>
#include <vector>

#include "gman/export.h"
#include "gmancolor.h"
#include "gmanerror.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmannormal.h"
#include "gmanocclude.h"
#include "gmanpoint.h"
#include "gmanshadingnormal.h"
#include "gmanslapi.h"
#include "gmantrace.h"
#include "gmanvector.h"
#include "ri.h"

namespace gman {
class TextureCache;
} // namespace gman

/*
 * The interface a surface shader is written against -- and the interface
 * a future shading-language VM would target, since a C++ shader and an
 * SL-compiled one both need the same inputs and the same builtins. Every
 * field is camera space; every shadeop below forwards to the SL runtime
 * in gmannoise.cpp/gmanslapi.cpp. New members append at the end, so
 * existing field offsets hold.
 */
struct GMAN_EXPORT GMANSurfaceEnv {
  GMANColor Cs;    // surface color
  GMANColor Os;    // surface opacity
  GMANPoint P;     // surface position
  GMANVector dPdu; // derivative of surface position along u.
  GMANVector dPdv; // derivative of surface position along v.
  GMANNormal N;    // surface shading normal
  GMANNormal Ng;   // surface geometric normal

  RtFloat u; // surface parameters
  RtFloat v; // surface parameters

  RtFloat du; // change in surface parameters
  RtFloat dv; // change in surface parameters

  RtFloat s; // change in surface texture coordinates
  RtFloat t; // change in surface texture coordinates

  GMANPoint E;  // position of the eye
  GMANVector I; // incident ray direction

  RtFloat ncomps; // Number of color components
  RtFloat time;   // current shutter time
  RtFloat dtime;  // amount of time covered by this shading sample
  GMANVector dPdtime;

  GMANColor Ci; // incident ray color
  GMANColor Oi; // incident ray opacity

  // Lights active in the attribute scope this surface was declared in
  // (RiIlluminate), resolved from handle to light at shading time. Not
  // owned: these point into gmanLightSourceMgr()'s storage.
  std::vector<const GMANLight*> lights;

  // World-to-camera's inverse (GMANOptions::getCameraToWorld, set at
  // RiWorldBegin), filled by gman::shade. Identity until then, so a
  // shader run before RiWorldBegin sees the two spaces as one.
  GMANMatrix4 cameraToWorld;

  // The renderer's answer to "does light reach P?" (gmanocclude.h), null
  // by default so existing field offsets hold. Null means every light is
  // visible: the z-buffer passes none, and a shader built against an
  // older header ignores this until rebuilt. diffuse() and specular()
  // consult it for every light with a direction, and diffuse() for each
  // dome light as often as the occluder's domeLightSamples() asks; ambient()
  // bypasses it.
  gman::Occluder const* occluder = nullptr;

  // The renderer's answer to trace(): null by default and last, after
  // occluder, so existing field offsets hold. Null means trace() returns
  // black -- a shader's Kr * trace(...) term simply vanishes, the same
  // degradation shinymetal already has with an empty texturename. A bound
  // Tracer whose cast ray escapes the scene, or whose recursion depth is
  // exhausted, answers with the renderer's own background colour instead.
  gman::Tracer const* tracer = nullptr;

  // This surface's own camera-space magnitude (gman::SurfacePoint's own
  // field, gman::shade's own copy). 0 for a shader run with no real
  // surface -- occludedContribution and trace() below forward it
  // unchanged to occluder/tracer.
  RtFloat surfaceMagnitude = 0.0;

  // The cache texture() and environment() sample through when set -- one
  // per gman::parallelFor worker (gmanparallel.h), so no two threads
  // share one. Null, the default, means gman::textureCache()'s
  // single process cache, which serves the z-buffer's single shading
  // thread; the ray tracer passes one cache per worker. Non-owning, valid
  // for one shading call. A shade re-entered through a Tracer forwards its
  // caller's own cache (gman::shade's own comment says so).
  gman::TextureCache* textureCache = nullptr;

  // The host's answer for indirect light at this point, from
  // gman::IndirectPass::irradiance -- null by default and last, after
  // textureCache, so existing field offsets hold. Non-owning, valid for
  // one gman::shade call. indirectDiffuse() reads it; nothing else does.
  GMANColor const* indirect = nullptr;

  // RSL's trace(P, R): the colour along R from this surface's own P, Ng
  // passed for the renderer's self-shadow offset (see gmantrace.h). Black
  // when no tracer is bound.
  GMANColor trace(GMANVector const& R) const;

  // ---- noise family (gmannoise.cpp), defined in
  // gmanshaderenvironment.cpp ----
  // A single generator shared by every GMANSurfaceEnv, matching real SL's
  // noise() being a pure function of its argument, not of shader
  // instance. gmannoise.cpp's periodic() is RSL's pnoise().
  RtFloat noise(RtFloat v) const;
  RtFloat noise(RtFloat u_, RtFloat v_) const;
  RtFloat noise(const GMANPoint& p) const;
  RtFloat noise(const GMANPoint& p, RtFloat t_) const;

  RtFloat pnoise(RtFloat v, RtFloat pv) const;
  RtFloat pnoise(const GMANPoint& p, const GMANPoint& pp) const;

  RtFloat cellnoise(RtFloat v) const;
  RtFloat cellnoise(const GMANPoint& p) const;

  // ---- texture() (gmantexture.cpp), defined in
  // gmanshaderenvironment.cpp ----
  // Declared here and defined there because this header is included by
  // every translation unit that shades, and gmantexture.h's own decoder
  // must not follow it in.
  // Samples through textureCache's three-argument sample when set,
  // gman::textureCache()'s process cache otherwise, applying the wrap
  // modes RiMakeTexture recorded in the file -- clamp when the file
  // carries none.
  GMANColor texture(const std::string& name, RtFloat s, RtFloat t) const;

  // ---- environment() (gmantexture.cpp) and its world-space transform,
  // defined in gmanshaderenvironment.cpp for the same reason as texture()
  // above ----
  // RSL's vtransform("current", "world", v): a direction, so translation
  // is ignored -- cameraToWorld's upper-left 3x3 only, in AGENTS.md's
  // row-vector convention (p*M, translation in row 3).
  GMANVector toWorld(GMANVector const& v) const;

  // RISpec 3.2 Sec 15.7.2: the map's colour in world-space direction R,
  // "the length of this vector is unimportant." environment() does no
  // space conversion itself -- the shader picks the space, as RSL's does.
  // Samples through textureCache when set, gman::textureCache() otherwise,
  // the same fallback texture() above uses.
  GMANColor environment(std::string const& name, GMANVector const& R) const;

  // ---- gmanslapi.cpp: already free functions, forwarded here so a
  // shader reaches every builtin the same way, through env. Named
  // GMANReflect/GMANRefract/GMANFresnel/GMANFaceForward in gmanslapi.cpp. ----
  GMANVector reflect(const GMANVector& i, const GMANVector& n) const { return GMANReflect(i, n); }
  GMANVector refract(const GMANVector& i, const GMANVector& n, RtFloat eta) const { return GMANRefract(i, n, eta); }
  RtVoid fresnel(const GMANVector& i, const GMANVector& n, RtFloat eta, RtFloat& kr, RtFloat& kt) const {
    GMANFresnel(i, n, eta, kr, kt);
  }
  GMANVector faceforward(const GMANVector& n, const GMANVector& i, const GMANVector& nr) const {
    return GMANFaceForward(n, i, nr);
  }
  RtFloat smoothstep(RtFloat min, RtFloat max, RtFloat value) const { return GMANSmoothStep(min, max, value); }

  template <class T> T spline(const std::string& basis, RtFloat value, RtInt nvals, T fvals[]) const {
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

  // ---- illuminance loop, RiSL's own shape: ambient()/diffuse()/
  // specular() sum the currently-active lights' contributions at P, so a
  // shader's own body stays the couple of lines matte/plastic/metal are
  // in the RISpec. Blinn-Phong for specular(), the common approximation
  // to the RISpec's own (more expensive) integral. Each light with a
  // direction, and each direction a dome light's estimate draws, is scaled
  // by gman::bumpShadowing against N, so a normal bent toward a light beyond
  // N's horizon receives none of it. ambient() sums the ambient lights,
  // diffuse() every light but an ambient one and specular() every light but
  // an ambient or a dome one. ----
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
  // and this env's occluder, then adds each dome light's radiance once,
  // scaled by the share of it the scene leaves visible: the mean, over the
  // occluder's domeLightSamples() directions drawn about n with density
  // cos(theta) / pi, of its transmission times gman::bumpShadowing. A Lambert
  // surface under uniform radiance L reflects its albedo times L whichever
  // way its normal faces, less what the scene blocks. A null occluder, one
  // answering 0, or an n with no direction leaves the dome unshadowed.
  GMANColor diffuse(const GMANVector& n) const {
    const auto nn = gman::normalized(n).value_or(n);
    const auto baseNormal = N.dot(nn) < 0.0f ? -N : N;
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
        const auto bump = gman::bumpShadowing(baseNormal, nn, l);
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
  GMANColor specular(const GMANVector& n, const GMANVector& v, RtFloat roughness) const {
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
      auto h = GMANVector(l.getX() + vv.getX(), l.getY() + vv.getY(), l.getZ() + vv.getZ());
      h = gman::normalized(h).value_or(h);
      auto nDotH = nn.dot(h);
      if (nDotH > 0.0) {
        const auto bump = gman::bumpShadowing(N, nn, l);
        if (!(bump > 0.0)) {
          continue;
        }
        cl = occludedContribution(*lights[i], l, distance, cl);
        auto exponent = static_cast<RtFloat>((roughness > RI_EPSILON) ? (1.0 / roughness) : (1.0 / RI_EPSILON));
        cl = cl * ((RtFloat)pow(nDotH, exponent) * bump);
        sum = sum + cl;
      }
    }
    return sum;
  }

private:
  // Scales cl's three channels by transmission's own.
  static GMANColor occluded(GMANColor cl, GMANColor const& transmission) { return cl * transmission; }

  // RI_INFINITY for a distant light, whose sample()'s l has the length of
  // its from-to vector, not a useful distance; otherwise l's own
  // magnitude, read before a caller normalizes it.
  static RtFloat lightDistance(GMANLight const& light, GMANVector const& l) {
    return light.getType() == GMAN_LIGHT_DISTANT ? RI_INFINITY : gman::magnitude(l);
  }

  // cl scaled by this env's occluder, if it has one; cl unchanged
  // otherwise.
  GMANColor occludedContribution(GMANLight const& light, GMANVector const& towardLight, RtFloat distance,
                                 GMANColor cl) const {
    return occluder ? occluded(cl, occluder->transmission(light, P, towardLight, Ng, distance, surfaceMagnitude)) : cl;
  }

  // cl, the dome light's radiance, scaled by the share of it this env's
  // occluder leaves visible about n (diffuse()'s own comment says how); cl
  // unchanged when the occluder is null, answers 0 or n has no direction.
  // Defined in gmanshaderenvironment.cpp, so every shader that inlines
  // diffuse() shares one estimator.
  GMANColor domeContribution(GMANLight const& dome, GMANVector const& n, GMANColor const& cl) const;
};

struct GMANLightEnv {
  GMANPoint P;     // surface position
  GMANVector dPdu; // derivative of surface position along u.
  GMANVector dPdv; // derivative of surface position along v.
  GMANNormal N;    // surface shading normal
  GMANNormal Ng;   // surface geometric normal

  RtFloat u; // surface parameters
  RtFloat v; // surface parameters

  RtFloat du; // change in surface parameters
  RtFloat dv; // change in surface parameters

  RtFloat s; // change in surface texture coordinates
  RtFloat t; // change in surface texture coordinates

  GMANPoint Ps; // Position being illuminated
  GMANPoint E;  // position of the eye

  RtFloat ncomps; // Number of color components
  RtFloat time;   // current shutter time
  RtFloat dtime;  // amount of time covered by this shading sample

  GMANColor Cl; // Outgoing light ray color
  GMANColor Ol; // Outgoing light ray opacity
};

struct GMANVolumeEnv {
  GMANPoint P; // surface position

  GMANVector I; // incident ray direction
  GMANPoint E;  // position of the eye

  GMANColor Ci; // incident ray color
  GMANColor Oi; // incident ray opacity

  RtFloat ncomps; // Number of color components
  RtFloat time;   // current shutter time
  RtFloat dtime;  // amount of time covered by this shading sample
};

struct GMANDisplacementEnv {
  GMANPoint P;     // surface position
  GMANVector dPdu; // derivative of surface position along u.
  GMANVector dPdv; // derivative of surface position along v.
  GMANNormal N;    // surface shading normal
  GMANNormal Ng;   // surface geometric normal

  GMANPoint E; // position of the eye

  RtFloat u; // surface parameters
  RtFloat v; // surface parameters

  RtFloat du; // change in surface parameters
  RtFloat dv; // change in surface parameters

  RtFloat s; // change in surface texture coordinates
  RtFloat t; // change in surface texture coordinates

  RtFloat ncomps; // Number of color components
  RtFloat time;   // current shutter time
  RtFloat dtime;  // amount of time covered by this shading sample
  GMANVector dPdtime;
};

struct GMANImagerEnv {
  GMANPoint P; // Pixel raster position

  GMANColor Ci;  // Pixel color
  GMANColor Oi;  // Pixel opacity
  RtFloat alpha; // fractional pixel coverage

  RtFloat ncomps; // Number of color components
  RtFloat time;   // current shutter time
  RtFloat dtime;  // amount of time covered by this shading sample
};
