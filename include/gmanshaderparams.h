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

#include <cmath>
#include <numbers>
#include <string>
#include <string_view>

#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanmath.h"
#include "gmanparameterlist.h"
#include "gmanreal.h"

namespace gmanshader {

// The index of refraction of a coat when a shader's "float eta" is absent, not finite or not above 0.
constexpr gman::Real kDefaultCoatEta = 1.5f;

// Every shader parameter is optional (RiSurface "matte" may pass none of
// them), so each helper answers its default for a name the list does not
// carry. A name matches a parameter declared by RiDeclare or inline, in any
// dictionary; a parameter of the wrong type or too short for the helper
// answers the default too.
inline gman::Real getFloatParam(GMANParameterList const& pl, std::string_view name, gman::Real def) {
  auto const values = pl.floats(name);
  return values.empty() ? def : values[0];
}

inline GMANColor getColorParam(GMANParameterList const& pl, std::string_view name, GMANColor const& def) {
  auto const values = pl.floats(name);
  return values.size() < 3 ? def : GMANColor(values[0], values[1], values[2]);
}

inline std::string getStringParam(GMANParameterList const& pl, std::string_view name, std::string const& def) {
  auto const values = pl.strings(name);
  return values.empty() ? def : values[0];
}

// The index of refraction of a shader's coat: the inline-declared "float eta", kDefaultCoatEta when it is absent,
// not finite or not above 0. gman::BSDFBuilder::addCoat clamps any other value to [0.01, 100].
inline gman::Real getEtaParam(GMANParameterList const& pl) {
  const auto eta = getFloatParam(pl, "eta", kDefaultCoatEta);
  if (!(std::isfinite(eta) && eta > gman::Real{0})) {
    return kDefaultCoatEta;
  }
  return eta;
}

// Clamps an albedo() answer's channels to [0, 1], the range every override
// answers in; a NaN channel maps to 0.
inline GMANColor clampAlbedo(GMANColor const& c) {
  return GMANColor(GMANClamp(c.getRed(), gman::Real(0.0), gman::Real(1.0)),
                   GMANClamp(c.getGreen(), gman::Real(0.0), gman::Real(1.0)),
                   GMANClamp(c.getBlue(), gman::Real(0.0), gman::Real(1.0)));
}

// GGX's alpha whose D falls to half where specular()'s Blinn-Phong
// highlight does, for RenderMan roughness r: 0 for r <= 0 or NaN, which
// BSDFBuilder::addGGX raises to kMinGGXAlpha.
inline gman::Real alphaFromRoughness(gman::Real roughness) {
  if (!(roughness > (gman::Real)0.0)) {
    return (gman::Real)0.0;
  }
  const auto cosSquaredHalfMax = std::pow(4.0, -(double)roughness);
  return (gman::Real)std::sqrt((1.0 - cosSquaredHalfMax) / (std::numbers::sqrt2 - cosSquaredHalfMax));
}

// plastic's and paintedplastic's closure: a Lambert lobe of d under a coat of
// tint s (gman::BSDF::addCoat) at roughness's alpha and the index eta. d and s
// are each already clamped to [0, 1]. The coat scales the Lambert lobe by
// 1 - s * F per channel, so the two reflect at most the light that arrives.
inline void addPlasticLobes(gman::BSDF& closure, GMANColor const& d, GMANColor const& s, gman::Real roughness,
                            gman::Real eta) {
  closure.addLambert(d);
  closure.addCoat(s, alphaFromRoughness(roughness), eta);
}

// The same closure added to a BSDFBuilder: a Lambert lobe of d, then a coat of
// tint s (gman::BSDFBuilder::addCoat) at roughness's alpha and the index eta.
inline void addPlasticLobes(gman::BSDFBuilder& builder, GMANColor const& d, GMANColor const& s, gman::Real roughness,
                            gman::Real eta) {
  builder.addLambert(d);
  builder.addCoat(s, alphaFromRoughness(roughness), eta);
}

} // namespace gmanshader
