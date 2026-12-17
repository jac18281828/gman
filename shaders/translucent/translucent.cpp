/* SPDX-License-Identifier: LGPL-2.1-or-later */

#include <algorithm>
#include <cmath>

#include "gman/export.h"
#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanloadable.h"
#include "gmanparameterlist.h"
#include "gmanshader.h"
#include "gmanshaderenvironment.h"
#include "gmanshaderparams.h"
#include "gmansurfaceshader.h"
#include "ri.h"

namespace gmanshader {

namespace {

RtFloat coefficient(RtFloat value) {
  return std::isfinite(value) ? std::clamp(value, RtFloat{0}, RtFloat{1}) : RtFloat{0};
}

} // namespace

class translucent : public GMANSurfaceShader {
public:
  explicit translucent(GMANParameterList const& parameters)
      : ka(getFloatParam(parameters, RI_KA, 1.0)), kd(coefficient(getFloatParam(parameters, RI_KD, 0.5))),
        kt(std::min(coefficient(getFloatParam(parameters, "Kt", 0.5)), RtFloat{1} - kd)) {}

  GMANColor computeCi(GMANSurfaceEnv const& se) const override;
  GMANColor computeOi(GMANSurfaceEnv const& se) const override;
  gman::BSDF bsdf(GMANSurfaceEnv const& se) const override;

private:
  const RtFloat ka;
  const RtFloat kd;
  const RtFloat kt;
};

GMANColor translucent::computeCi(GMANSurfaceEnv const& se) const {
  const auto nf = se.faceforward(se.N, se.I, se.Ng);
  auto lit = se.ambient() * ka;
  lit = lit + se.diffuse(nf) * kd;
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
