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
 * A closure's base normal: the constructor and BSDFBuilder::build() set it to
 * the shading normal, withBaseNormal stores its argument bit for bit and
 * leaves its source unchanged, and gman::bsdf stamps the hit's N on the
 * closure of a null shader and of a shader that builds at another normal.
 */

#include <cstddef>
#include <memory>

#include "check.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanmatrix4.h"
#include "gmannormal.h"
#include "gmanshaderenvironment.h"
#include "gmanshading.h"
#include "gmansurfaceshader.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

GMANMatrix4 const kIdentity;

GMANVector const kUnitNormal(0.0f, 0.0f, 1.0f);
GMANVector const kBentNormal(0.3f, -0.5f, 0.8f);
GMANVector const kZeroNormal(0.0f, 0.0f, 0.0f);
GMANVector const kNormals[] = {kUnitNormal, kBentNormal, kZeroNormal};

GMANVector const kStampedNormal(0.7f, 0.1f, 2.3f);
GMANNormal const kHitNormal(0.2f, 0.4f, 1.7f);
GMANVector const kShaderNormal(0.0f, 1.0f, 0.0f);

GMANColor const kReflectance(0.6f, 0.3f, 0.8f);
GMANColor const kTint(0.9f, 0.5f, 0.2f);
constexpr RtFloat kAlpha = 0.3f;
constexpr RtFloat kEta = 1.5f;

bool colorExactly(GMANColor const& a, GMANColor const& b) {
  return a.getRed() == b.getRed() && a.getGreen() == b.getGreen() && a.getBlue() == b.getBlue();
}

bool vectorExactly(GMANVector const& a, GMANVector const& b) {
  return a.getX() == b.getX() && a.getY() == b.getY() && a.getZ() == b.getZ();
}

bool lobesExactly(gman::BSDF const& a, gman::BSDF const& b) {
  if (a.lobeCount() != b.lobeCount()) {
    return false;
  }
  for (auto i = std::size_t{0}; i < a.lobeCount(); ++i) {
    gman::Lobe const& la = a.lobe(i);
    gman::Lobe const& lb = b.lobe(i);
    if (la.kind != lb.kind || !colorExactly(la.weight, lb.weight) || la.alpha != lb.alpha || la.eta != lb.eta ||
        !colorExactly(la.transmitWeight, lb.transmitWeight)) {
      return false;
    }
  }
  return true;
}

gman::BSDF layeredClosure(GMANVector const& normal) {
  auto builder = gman::BSDFBuilder(normal);
  builder.addLambert(kReflectance);
  builder.addDiffuseTransmission(kReflectance);
  builder.addCoat(kTint, kAlpha, kEta);
  return builder.build();
}

void checkBaseNormalOfABuiltClosure() {
  for (auto const& normal : kNormals) {
    const auto byConstructor = gman::BSDF(normal);
    check(vectorExactly(byConstructor.baseNormal(), byConstructor.shadingNormal()),
          "a closure from the constructor has its base normal equal to its shading normal exactly");
    const auto byBuilder = layeredClosure(normal);
    check(vectorExactly(byBuilder.baseNormal(), byBuilder.shadingNormal()),
          "a closure from BSDFBuilder::build() has its base normal equal to its shading normal exactly");
  }
}

void checkWithBaseNormal() {
  const auto source = layeredClosure(kBentNormal);
  const auto stamped = source.withBaseNormal(kStampedNormal);
  check(vectorExactly(stamped.baseNormal(), kStampedNormal),
        "withBaseNormal returns a closure whose base normal is its argument bit for bit, unnormalized");
  check(lobesExactly(stamped, source) && vectorExactly(stamped.shadingNormal(), source.shadingNormal()),
        "withBaseNormal leaves the lobes and the shading normal unchanged");
  check(vectorExactly(source.baseNormal(), source.shadingNormal()) && lobesExactly(source, layeredClosure(kBentNormal)),
        "withBaseNormal leaves its source unchanged");
}

class BentNormalShader : public GMANSurfaceShader {
public:
  GMANColor computeCi(GMANSurfaceEnv const& se) const override { return se.Cs; }
  GMANColor computeOi(GMANSurfaceEnv const& se) const override { return se.Os; }
  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override {
    auto closure = gman::BSDF(kShaderNormal);
    closure.addLambert(se.Cs);
    closure.addCoat(kTint, kAlpha, kEta);
    return closure;
  }
};

std::shared_ptr<GMANSurfaceShader const> asAppearanceShader(GMANSurfaceShader const& shader) {
  return std::shared_ptr<GMANSurfaceShader const>(&shader, [](GMANSurfaceShader const*) {});
}

gman::SurfacePoint hitAt(GMANNormal const& normal) {
  auto point = gman::SurfacePoint();
  point.N = normal;
  point.Ng = normal;
  return point;
}

void checkBsdfStampsTheHitNormal() {
  const auto point = hitAt(kHitNormal);

  auto nullShader = gman::Appearance();
  nullShader.Cs = kReflectance;
  const auto fromNullShader = gman::bsdf(nullShader, point, kIdentity);
  check(fromNullShader.lobeCount() == 1 && vectorExactly(fromNullShader.baseNormal(), kHitNormal),
        "gman::bsdf with a null shader returns its Lambert lobe with the hit's N as the base normal, bit for bit");
  check(vectorExactly(fromNullShader.shadingNormal(), gman::BSDF(kHitNormal).shadingNormal()),
        "gman::bsdf with a null shader keeps the normalized N as the shading normal");

  const auto shader = BentNormalShader();
  auto shaded = gman::Appearance();
  shaded.shader = asAppearanceShader(shader);
  shaded.Cs = kReflectance;
  const auto fromShader = gman::bsdf(shaded, point, kIdentity);
  check(fromShader.lobeCount() == 2 && vectorExactly(fromShader.baseNormal(), kHitNormal),
        "gman::bsdf returns a shader's closure with the hit's N as the base normal, bit for bit");
  check(vectorExactly(fromShader.shadingNormal(), gman::BSDF(kShaderNormal).shadingNormal()),
        "gman::bsdf leaves the shading normal the shader built at");
}

} // namespace

int main() {
  checkBaseNormalOfABuiltClosure();
  checkWithBaseNormal();
  checkBsdfStampsTheHitNormal();
  return checkSummary("a closure carries a base normal, and gman::bsdf stamps the hit's N on it");
}
