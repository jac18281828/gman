/* SPDX-License-Identifier: LGPL-2.1-or-later */

#include <cmath>
#include <numbers>

#include "check.h"
#include "gmanbsdf.h"

namespace {

void checkOppositeHemisphere() {
  const auto normal = GMANVector(0.0f, 0.0f, 1.0f);
  const auto wo = normal;
  const auto wi = GMANVector(0.0f, 0.0f, -1.0f);
  auto closure = gman::BSDF(normal);
  closure.addDiffuseTransmission(GMANColor(0.4f, 0.6f, 0.8f));

  const auto value = closure.eval(wo, wi);
  check(std::fabs(value.getRed() - 0.4f * std::numbers::inv_pi_v<RtFloat>) < 1.0e-6f,
        "diffuse transmission evaluates reflectance / pi on the opposite hemisphere");
  check(closure.eval(wo, normal).getRed() == 0.0f, "diffuse transmission evaluates black on the same hemisphere");
  check(std::fabs(closure.pdf(wo, wi) - std::numbers::inv_pi_v<RtFloat>) < 1.0e-6f,
        "normal incidence has the cosine hemisphere density");
  check(closure.rhoD().getRed() == 0.0f, "diffuse transmission does not count as diffuse reflectance");

  const auto draw = closure.sample(wo, 0.5f, 0.25f);
  check(draw.pdf > 0.0f && !draw.isDelta && draw.wi.dot(normal) < 0.0f,
        "the transmission lobe cosine-samples below the normal");
  check(std::fabs(draw.f.getGreen() - 0.6f * std::numbers::inv_pi_v<RtFloat>) < 1.0e-6f,
        "the sampled transmission carries the closure evaluation");
}

void checkFurnaceEnergy() {
  const auto normal = GMANVector(0.0f, 0.0f, 1.0f);
  auto closure = gman::BSDF(normal);
  closure.addLambert(GMANColor(0.35f, 0.5f, 0.2f));
  closure.addDiffuseTransmission(GMANColor(0.65f, 0.5f, 0.8f));

  auto mean = GMANColor();
  for (auto i = std::size_t{0}; i < std::size_t{4096}; ++i) {
    const auto u1 = (static_cast<RtFloat>(i) + 0.5f) / 4096.0f;
    const auto draw = closure.sample(normal, u1, 0.37f);
    const auto cosine = std::fabs(draw.wi.dot(normal));
    mean = mean + draw.f * (cosine / draw.pdf);
  }
  mean = mean / 4096.0f;
  check(std::fabs(mean.getRed() - 1.0f) < 1.0e-3f && std::fabs(mean.getGreen() - 1.0f) < 1.0e-3f &&
            std::fabs(mean.getBlue() - 1.0f) < 1.0e-3f,
        "a white furnace returns unit radiance when diffuse reflection plus transmission equals one");
}

void checkLobeKindValues() {
  check(static_cast<int>(gman::LobeKind::lambert) == 0 && static_cast<int>(gman::LobeKind::ggx) == 1 &&
            static_cast<int>(gman::LobeKind::mirror) == 2 && static_cast<int>(gman::LobeKind::dielectric) == 3 &&
            static_cast<int>(gman::LobeKind::diffuseTransmission) == 4,
        "LobeKind values are lambert 0, ggx 1, mirror 2, dielectric 3 and diffuseTransmission 4");
}

} // namespace

int main() {
  checkLobeKindValues();
  checkOppositeHemisphere();
  checkFurnaceEnergy();
  return checkSummary("diffuse transmission scatters to the far hemisphere and conserves white-furnace energy");
}
