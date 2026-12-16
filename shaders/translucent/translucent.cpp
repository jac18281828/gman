/* SPDX-License-Identifier: LGPL-2.1-or-later */

#include <algorithm>
#include <cmath>
#include <string_view>

#include "gman/export.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanloadable.h"
#include "gmanlog.h"
#include "gmanparameterlist.h"
#include "gmanshader.h"
#include "gmanshaderenvironment.h"
#include "gmanshaderparams.h"
#include "gmansurfaceshader.h"
#include "ri.h"

namespace gmanshader {

namespace {

constexpr RtFloat kDefaultKd = 0.5f;
constexpr RtFloat kDefaultKt = 0.5f;

RtFloat coefficient(RtFloat value) {
  return std::isfinite(value) ? std::clamp(value, RtFloat{0}, RtFloat{1}) : RtFloat{0};
}

bool supplied(GMANParameterList const& parameters, std::string_view name) { return !parameters.floats(name).empty(); }

RtFloat limitedToHeadroom(RtFloat kd, RtFloat kt) {
  if (kd + kt > RtFloat{1}) {
    return RtFloat{1} - kd;
  }
  return kt;
}

struct Coefficients {
  RtFloat kd;
  RtFloat kt;
};

Coefficients coefficientsOf(GMANParameterList const& parameters) {
  const auto givenKd = getFloatParam(parameters, RI_KD, kDefaultKd);
  const auto givenKt = getFloatParam(parameters, "Kt", kDefaultKt);
  const auto kd = coefficient(givenKd);
  const auto kt = limitedToHeadroom(kd, coefficient(givenKt));
  const auto changedKd = supplied(parameters, RI_KD) && givenKd != kd;
  const auto changedKt = supplied(parameters, "Kt") && givenKt != kt;
  if (changedKd || changedKt) {
    warningOnce("translucent: Kd {:.3g} and Kt {:.3g} must each lie in [0, 1] and sum to at most 1; using Kd {:.3g} "
                "and Kt {:.3g}",
                givenKd, givenKt, kd, kt);
  }
  return {kd, kt};
}

} // namespace

class translucent : public GMANSurfaceShader {
public:
  explicit translucent(GMANParameterList const& parameters)
      : translucent(getFloatParam(parameters, RI_KA, 1.0), coefficientsOf(parameters)) {}

  GMANColor computeCi(GMANSurfaceEnv const& se) const override;
  GMANColor computeOi(GMANSurfaceEnv const& se) const override;
  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override;

private:
  translucent(RtFloat ka, Coefficients const& coefficients) : ka(ka), kd(coefficients.kd), kt(coefficients.kt) {}

  const RtFloat ka;
  const RtFloat kd;
  const RtFloat kt;
};

GMANColor translucent::computeCi(GMANSurfaceEnv const& se) const {
  const auto nf = se.faceforward(se.N, se.I, se.Ng);
  auto lit = se.ambient() * ka;
  lit = lit + (se.diffuse(nf) + se.indirectDiffuse()) * kd;
  lit = lit + se.diffuse(-nf) * kt;
  return GMANColor(se.Cs.getRed() * se.Os.getRed() * lit.getRed(), se.Cs.getGreen() * se.Os.getGreen() * lit.getGreen(),
                   se.Cs.getBlue() * se.Os.getBlue() * lit.getBlue());
}

GMANColor translucent::computeOi(GMANSurfaceEnv const& se) const { return se.Os; }

gman::BSDF translucent::bsdf(GMANSurfaceEnv const& se) const {
  auto closure = gman::BSDF(se.N);
  closure.addLambert(GMANColor(kd * se.Cs.getRed(), kd * se.Cs.getGreen(), kd * se.Cs.getBlue()));
  closure.addDiffuseTransmission(GMANColor(kt * se.Cs.getRed(), kt * se.Cs.getGreen(), kt * se.Cs.getBlue()));
  return closure;
}

} // namespace gmanshader

static GMANLoadableObjectInfo loadableInfo = {
    "Translucent surface shader",
    "GMAN",
    "A thin surface shader with diffuse transmission.",
};

extern "C" GMAN_PLUGIN_EXPORT GMANLoadableObjectInfo* GMANGetLoadableInfo(void) { return &loadableInfo; }

extern "C" GMAN_PLUGIN_EXPORT GMANShader* GMANLoadShader(GMANParameterList const& parameters) {
  return new gmanshader::translucent(parameters);
}

extern "C" GMAN_PLUGIN_EXPORT RtVoid GMANDestroyShader(GMANShader* shader) { delete shader; }
