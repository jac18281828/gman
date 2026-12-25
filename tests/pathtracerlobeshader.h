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

#pragma once

/*
 * Appearances of chosen BSDF lobes, for path tracer tests that load no shader
 * plugin.
 */

#include <functional>
#include <memory>
#include <utility>

#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanreal.h"
#include "gmanshading.h"
#include "gmansurfaceshader.h"
#include "gmanvector.h"

namespace glasstest {

// A surface whose BSDF holds the lobes that addLobes adds, over the shading
// normal turned to the side of the geometric normal, and whose opacity is Os.
class LobeShader final : public GMANSurfaceShader {
public:
  explicit LobeShader(std::function<void(gman::BSDFBuilder&)> addLobes) : addLobes(std::move(addLobes)) {}

  GMANColor computeCi(GMANSurfaceEnv const&) const override { return gman::kBlack; }
  GMANColor computeOi(GMANSurfaceEnv const& se) const override { return se.Os; }
  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override {
    const auto n = GMANVector(se.N.getX(), se.N.getY(), se.N.getZ());
    const auto ng = GMANVector(se.Ng.getX(), se.Ng.getY(), se.Ng.getZ());
    auto builder = gman::BSDFBuilder(n.dot(ng) < gman::Real{0} ? -n : n);
    addLobes(builder);
    return builder.build();
  }

private:
  std::function<void(gman::BSDFBuilder&)> addLobes;
};

inline gman::Appearance lobeAppearance(std::function<void(gman::BSDFBuilder&)> addLobes, gman::Real os = 1.0f) {
  auto appearance = gman::Appearance();
  appearance.shader = std::make_shared<LobeShader>(std::move(addLobes));
  appearance.Os = GMANColor(os, os, os);
  return appearance;
}

// A dielectric of index eta and transmission weight transmit. At eta 1 its
// Fresnel reflectance is 0, so at transmit 1 it is invisible to the light that
// crosses it.
inline gman::Appearance dielectricAppearance(gman::Real eta, gman::Real transmit = 1.0f, gman::Real os = 1.0f) {
  return lobeAppearance(
      [eta, transmit](gman::BSDFBuilder& builder) {
        builder.addDielectric(gman::kWhite, GMANColor(transmit, transmit, transmit), eta);
      },
      os);
}

inline gman::Appearance glossyAppearance(gman::Real reflectance, gman::Real alpha) {
  return lobeAppearance([reflectance, alpha](gman::BSDFBuilder& builder) {
    builder.addGGX(GMANColor(reflectance, reflectance, reflectance), alpha);
  });
}

// An opaque surface of no shader: a Lambert lobe of reflectance.
inline gman::Appearance matteAppearance(gman::Real reflectance) {
  auto appearance = gman::Appearance();
  appearance.Cs = GMANColor(reflectance, reflectance, reflectance);
  appearance.Os = GMANColor(1.0f, 1.0f, 1.0f);
  return appearance;
}

} // namespace glasstest
