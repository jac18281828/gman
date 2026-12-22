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
 * Each of the eight surface shaders that override bsdf defines its BSDF, and
 * gman::shadeWithClosure under ambient, dome, point and distant lights returns,
 * bit for bit, gman::shade's Ci and Oi under the ambient and dome lights alone
 * and gman::bsdf's closure, with the same occluder and tracer calls as that
 * gman::shade: none for a light with a direction, and one trace() call for
 * mirror and two for glass. paintedplastic carries all three of its maps and
 * shinymetal its environment map, and the point carries a shadow origin, a
 * primitive and a shading normal that is neither unit length nor parallel to Ng.
 */

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include <tiffio.h>

#include "check.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmandictionary.h"
#include "gmanlightsourcemgr.h"
#include "gmanmatrix4.h"
#include "gmannormal.h"
#include "gmanocclude.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpoint.h"
#include "gmanprimitive.h"
#include "gmanreal.h"
#include "gmanshading.h"
#include "gmansurfaceshader.h"
#include "gmantrace.h"
#include "gmanvector.h"
#include "pathtracerscene.h"
#include "ri.h"

namespace {

constexpr std::uint32_t kDomeRays = 8;

gman::Real real(double value) { return static_cast<gman::Real>(value); }

GMANColor colour(double r, double g, double b) { return GMANColor(real(r), real(g), real(b)); }

GMANVector vec(double x, double y, double z) { return GMANVector(real(x), real(y), real(z)); }

GMANPoint pt(double x, double y, double z) { return GMANPoint(real(x), real(y), real(z)); }

GMANNormal nrm(double x, double y, double z) { return GMANNormal(real(x), real(y), real(z)); }

bool sameColor(GMANColor const& a, GMANColor const& b) {
  return a.getRed() == b.getRed() && a.getGreen() == b.getGreen() && a.getBlue() == b.getBlue();
}

bool sameVector(GMANVector const& a, GMANVector const& b) {
  return a.getX() == b.getX() && a.getY() == b.getY() && a.getZ() == b.getZ();
}

bool samePoint(GMANPoint const& a, GMANPoint const& b) {
  return a.getX() == b.getX() && a.getY() == b.getY() && a.getZ() == b.getZ();
}

bool sameLobe(gman::Lobe const& a, gman::Lobe const& b) {
  return a.kind == b.kind && sameColor(a.weight, b.weight) && a.alpha == b.alpha && a.eta == b.eta &&
         sameColor(a.transmitWeight, b.transmitWeight);
}

bool sameClosure(gman::BSDF const& a, gman::BSDF const& b) {
  if (a.lobeCount() == 0 || a.lobeCount() != b.lobeCount() || !sameVector(a.shadingNormal(), b.shadingNormal()) ||
      !sameVector(a.baseNormal(), b.baseNormal())) {
    return false;
  }
  for (auto i = std::size_t{0}; i < a.lobeCount(); ++i) {
    if (!sameLobe(a.lobe(i), b.lobe(i))) {
      return false;
    }
  }
  return true;
}

class PlainPrimitive : public GMANPrimitive {
public:
  gman::Owned<GMANPrimitive> clone() const override { return gman::make<PlainPrimitive>(*this); }
};

struct OccluderCall {
  bool fromTerminator;
  GMANLight const* light;
  GMANPoint P;
  GMANVector towardLight;
  GMANVector Ng;
  gman::Real distance;
  gman::Real surfaceMagnitude;
  GMANPrimitive const* origin;
};

bool sameCall(OccluderCall const& a, OccluderCall const& b) {
  return a.fromTerminator == b.fromTerminator && a.light == b.light && samePoint(a.P, b.P) &&
         sameVector(a.towardLight, b.towardLight) && sameVector(a.Ng, b.Ng) && a.distance == b.distance &&
         a.surfaceMagnitude == b.surfaceMagnitude && a.origin == b.origin;
}

GMANColor varyingWith(GMANVector const& w) {
  return colour(0.5 + 0.4 * w.getX(), 0.5 + 0.3 * w.getY(), 0.5 + 0.2 * w.getZ());
}

class VaryingOccluder : public gman::Occluder {
public:
  GMANColor transmission(GMANLight const& light, GMANPoint const& P, GMANVector const& towardLight,
                         GMANVector const& Ng, gman::Real distance, gman::Real surfaceMagnitude) const override {
    calls.push_back({false, &light, P, towardLight, Ng, distance, surfaceMagnitude, nullptr});
    return varyingWith(towardLight);
  }

  GMANColor transmissionFromTerminator(GMANLight const& light, GMANPoint const& P, GMANVector const& towardLight,
                                       GMANVector const& Ng, gman::Real distance, gman::Real surfaceMagnitude,
                                       GMANPrimitive const& origin) const override {
    calls.push_back({true, &light, P, towardLight, Ng, distance, surfaceMagnitude, &origin});
    return varyingWith(towardLight);
  }

  std::uint32_t domeLightSamples() const override { return kDomeRays; }

  mutable std::vector<OccluderCall> calls;
};

struct TracerCall {
  GMANPoint P;
  GMANVector R;
  GMANVector Ng;
  gman::Real surfaceMagnitude;
};

class VaryingTracer : public gman::Tracer {
public:
  GMANColor trace(GMANPoint const& P, GMANVector const& R, GMANVector const& Ng,
                  gman::Real surfaceMagnitude) const override {
    calls.push_back({P, R, Ng, surfaceMagnitude});
    return varyingWith(R);
  }

  mutable std::vector<TracerCall> calls;
};

bool sameTracerCalls(std::vector<TracerCall> const& a, std::vector<TracerCall> const& b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (auto i = std::size_t{0}; i < a.size(); ++i) {
    if (!samePoint(a[i].P, b[i].P) || !sameVector(a[i].R, b[i].R) || !sameVector(a[i].Ng, b[i].Ng) ||
        a[i].surfaceMagnitude != b[i].surfaceMagnitude) {
      return false;
    }
  }
  return true;
}

bool sameCalls(std::vector<OccluderCall> const& a, std::vector<OccluderCall> const& b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (auto i = std::size_t{0}; i < a.size(); ++i) {
    if (!sameCall(a[i], b[i])) {
      return false;
    }
  }
  return true;
}

struct Texel {
  unsigned char r;
  unsigned char g;
  unsigned char b;
};

bool writeRow(std::string const& path, std::vector<Texel> const& texels) {
  auto* tif = TIFFOpen(path.c_str(), "w");
  if (tif == nullptr) {
    return false;
  }
  TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, static_cast<std::uint32_t>(texels.size()));
  TIFFSetField(tif, TIFFTAG_IMAGELENGTH, static_cast<std::uint32_t>(1));
  TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 8);
  TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, 3);
  TIFFSetField(tif, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
  TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB);
  TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, 1);
  auto row = std::vector<unsigned char>();
  for (auto const& texel : texels) {
    row.insert(row.end(), {texel.r, texel.g, texel.b});
  }
  const auto ok = TIFFWriteScanline(tif, row.data(), 0, 0) >= 0;
  TIFFClose(tif);
  return ok;
}

constexpr char const* kBaseMap = "shaderclosures_base.tif";
constexpr char const* kOpacityMap = "shaderclosures_opacity.tif";
constexpr char const* kNormalMap = "shaderclosures_normal.tif";
constexpr char const* kEnvironmentMap = "shaderclosures_environment.tif";

bool writeMaps() {
  auto ok = writeRow(kBaseMap, {{250, 120, 40}, {30, 200, 90}, {60, 80, 230}, {220, 220, 20}});
  ok = writeRow(kOpacityMap, {{255, 0, 0}, {160, 0, 0}, {90, 0, 0}, {200, 0, 0}}) && ok;
  ok = writeRow(kNormalMap, {{191, 128, 238}, {128, 191, 238}, {90, 150, 220}, {170, 100, 230}}) && ok;
  ok = writeRow(kEnvironmentMap, {{255, 40, 40}, {40, 255, 40}, {40, 40, 255}, {255, 255, 40}}) && ok;
  return ok;
}

GMANParameterList stringParams(std::vector<std::pair<RtToken, std::string>> const& named) {
  static GMANDictionary dictionary;
  auto tokens = std::vector<RtToken>();
  auto text = named;
  auto pointers = std::vector<char*>(text.size());
  auto values = std::vector<RtPointer>();
  for (auto i = std::size_t{0}; i < text.size(); ++i) {
    tokens.push_back(text[i].first);
    pointers[i] = text[i].second.data();
    values.push_back(&pointers[i]);
  }
  return GMANParameterList(dictionary, static_cast<int>(tokens.size()), tokens.data(), values.data());
}

struct ShaderCase {
  char const* name;
  GMANParameterList params;
  std::size_t traceCalls;
  bool readsLights;
  bool castsDomeRays;
};

std::vector<ShaderCase> shaderCases() {
  auto cases = std::vector<ShaderCase>();
  cases.push_back({"glass", GMANParameterList(), 2, false, false});
  cases.push_back({"matte", matteParams(0.8f), 0, true, true});
  cases.push_back({"metal", GMANParameterList(), 0, true, false});
  cases.push_back({"mirror", GMANParameterList(), 1, false, false});
  cases.push_back(
      {"paintedplastic",
       stringParams(
           {{RI_TEXTURENAME, kBaseMap}, {"string opacityname", kOpacityMap}, {"string normalname", kNormalMap}}),
       0, true, true});
  cases.push_back({"plastic", GMANParameterList(), 0, true, true});
  cases.push_back({"shinymetal", stringParams({{RI_TEXTURENAME, kEnvironmentMap}}), 0, true, false});
  cases.push_back({"translucent", GMANParameterList(), 0, true, true});
  return cases;
}

struct Lights {
  GMANLight ambient = GMANLight(GMAN_LIGHT_AMBIENT, colour(0.2, 0.15, 0.1), GMANPoint(), GMANVector());
  GMANLight dome = GMANLight(GMAN_LIGHT_DOME, colour(0.3, 0.4, 0.5), GMANPoint(), GMANVector());
  GMANLight point = GMANLight(GMAN_LIGHT_POINT, colour(60.0, 50.0, 40.0), pt(3.0, 3.0, 6.0), GMANVector());
  GMANLight distant = GMANLight(GMAN_LIGHT_DISTANT, colour(1.0, 0.9, 0.8), GMANPoint(), vec(-0.7, -0.2, -0.7));
};

struct Rig {
  VaryingOccluder occluder;
  VaryingTracer tracer;
};

struct Tally {
  std::size_t terminatorDomeRays = 0;
};

void checkShader(ShaderCase const& shaderCase, Tally& tally) {
  const auto name = std::string(shaderCase.name);
  const auto shader = loadShader(name, shaderCase.params);
  check(shader != nullptr, name + ": loads");
  if (shader == nullptr) {
    return;
  }
  check(shader->definesBSDF(), name + ": definesBSDF is true");

  const auto lights = Lights();
  const auto primitive = PlainPrimitive();
  const auto cameraToWorld = gman::rot(real(0.5), real(0.0), real(1.0), real(0.0));
  const auto indirect = colour(0.05, 0.1, 0.15);

  auto appearance = gman::Appearance();
  appearance.shader = shader;
  appearance.lights = {&lights.point, &lights.ambient, &lights.distant, &lights.dome};
  appearance.Cs = colour(0.8, 0.6, 0.4);
  appearance.Os = colour(0.9, 0.9, 0.9);

  auto point = gman::SurfacePoint();
  point.P = pt(1.0, 2.0, 3.0);
  point.N = nrm(0.9, 0.1, 0.5);
  point.Ng = nrm(0.0, 0.0, 1.0);
  point.I = vec(0.3, 0.0, -1.0);
  point.E = pt(0.0, 0.0, 0.0);
  point.u = real(0.3);
  point.v = real(0.6);
  point.s = real(0.3);
  point.t = real(0.6);
  point.dPdu = vec(1.0, 0.0, 0.0);
  point.dPdv = vec(0.0, 1.0, 0.0);
  point.surfaceMagnitude = real(4.0);
  point.shadowOrigin = pt(1.1, 2.0, 3.2);
  point.primitive = &primitive;

  auto fillRig = Rig();
  const auto fill =
      gman::shadeWithClosure(appearance, point, cameraToWorld, &fillRig.occluder, &fillRig.tracer, &indirect);
  check(fill.has_value(), name + ": shadeWithClosure answers");
  if (!fill) {
    return;
  }

  auto reduced = appearance;
  reduced.lights = {&lights.ambient, &lights.dome};
  auto referenceRig = Rig();
  const auto reference =
      gman::shade(reduced, point, cameraToWorld, &referenceRig.occluder, &referenceRig.tracer, &indirect);
  check(sameColor(fill->Ci, reference.Ci), name + ": Ci equals shade's under the ambient and dome lights alone");
  check(sameColor(fill->Oi, reference.Oi), name + ": Oi equals shade's");
  check(sameClosure(fill->closure, gman::bsdf(appearance, point, cameraToWorld)),
        name + ": the closure equals gman::bsdf's in lobes and both normals");

  check(fillRig.occluder.calls.empty() != shaderCase.castsDomeRays,
        name + (shaderCase.castsDomeRays ? ": the fill casts dome rays through the occluder"
                                         : ": the fill casts no occluder ray"));
  check(sameCalls(fillRig.occluder.calls, referenceRig.occluder.calls),
        name + ": the occluder calls equal shade's, in sequence");
  auto lightsWithDirection = std::size_t{0};
  for (auto const& call : fillRig.occluder.calls) {
    lightsWithDirection += call.light->hasDirection() ? 1 : 0;
    tally.terminatorDomeRays += call.fromTerminator ? 1 : 0;
  }
  check(lightsWithDirection == 0, name + ": no occluder call for a light with a direction");
  check(sameTracerCalls(fillRig.tracer.calls, referenceRig.tracer.calls) &&
            fillRig.tracer.calls.size() == shaderCase.traceCalls,
        name + ": " + std::to_string(shaderCase.traceCalls) + " trace() calls, as shade makes");

  auto fullRig = Rig();
  const auto full = gman::shade(appearance, point, cameraToWorld, &fullRig.occluder, &fullRig.tracer, &indirect);
  const auto sameAsFull = sameColor(full.Ci, fill->Ci);
  check(sameAsFull == !shaderCase.readsLights,
        name + (shaderCase.readsLights ? ": shade under every light differs from the fill's Ci"
                                       : ": shade under every light equals the fill's Ci"));
}

} // namespace

int main() {
  check(writeMaps(), "the base, opacity, normal and environment maps write");

  auto tally = Tally();
  for (auto const& shaderCase : shaderCases()) {
    checkShader(shaderCase, tally);
  }
  check(tally.terminatorDomeRays > 0, "some dome ray starts at the terminator");
  return checkSummary("shaderclosures: each shader's fill equals shade and bsdf, ray for ray");
}
