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

#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <format>
#include <numbers>
#include <string_view>
#include <utility>

#include "gmanbsdf.h"
#include "gmancolor.h"
#include "gmanerror.h"
#include "gmansampling.h"
#include "gmanvector.h"
#include "ri.h"

namespace gman {

namespace {

constexpr RtFloat kTwoPi = 2.0f * std::numbers::pi_v<RtFloat>;

constexpr RtFloat kMinEta = 0.01f;
constexpr RtFloat kMaxEta = 100.0f;

// A NaN fails both comparisons and maps to 0.
RtFloat clampToUnit(RtFloat value) {
  if (!(value > 0.0f)) {
    return 0.0f;
  }
  return value < 1.0f ? value : 1.0f;
}

// A lobe's weight, each channel clamped to [0, 1], a NaN channel to 0.
GMANColor clampColor(GMANColor const& color) {
  return GMANColor(clampToUnit(color.getRed()), clampToUnit(color.getGreen()), clampToUnit(color.getBlue()));
}

RtFloat channelMean(GMANColor const& color) { return (color.getRed() + color.getGreen() + color.getBlue()) / 3.0f; }

// A NaN, and anything at or below it, fails the comparison and maps to
// BSDF::kMinGGXAlpha; anything above 1 maps to 1.
RtFloat clampAlpha(RtFloat alpha) {
  if (!(alpha > BSDF::kMinGGXAlpha)) {
    return BSDF::kMinGGXAlpha;
  }
  return alpha < 1.0f ? alpha : 1.0f;
}

// A NaN, zero or negative eta fails the comparison and maps to 1, an
// index-matched interface; anything else clamps to [kMinEta, kMaxEta].
RtFloat clampEta(RtFloat eta) {
  if (!(eta > 0.0f)) {
    return 1.0f;
  }
  return std::fmax(kMinEta, std::fmin(eta, kMaxEta));
}

RtFloat flatCoatScale(GMANColor const& diffuse, GMANColor const& specular) {
  auto k = RtFloat{1};
  const auto d = std::array{diffuse.getRed(), diffuse.getGreen(), diffuse.getBlue()};
  const auto s = std::array{specular.getRed(), specular.getGreen(), specular.getBlue()};
  for (auto c = std::size_t{0}; c < d.size(); ++c) {
    if (s[c] > 0.0f) {
      k = std::fmin(k, (1.0f - d[c]) / s[c]);
    }
  }
  return k;
}

// wo and wi lie strictly on one side of the surface.
bool sameSide(RtFloat cosThetaO, RtFloat cosThetaI) { return cosThetaO * cosThetaI > 0.0f; }

// wo and wi lie strictly on opposite sides of the surface.
bool oppositeSide(RtFloat cosThetaO, RtFloat cosThetaI) { return cosThetaO * cosThetaI < 0.0f; }

// The side test of a delta kind: true, since its sample() has tested the draw's side.
bool anySide(RtFloat /*cosThetaO*/, RtFloat /*cosThetaI*/) { return true; }

// shadingNormal flipped to lie on wo's side, so a lobe measures wo's and
// wi's angles, and builds its tangent frame, against a normal wo is above.
GMANVector flipToSide(GMANVector const& shadingNormal, GMANVector const& wo) {
  return shadingNormal.dot(wo) < 0.0f ? -shadingNormal : shadingNormal;
}

// The directions eval and pdf measure: wo's and wi's cosines against the
// normal as built, and both directions in the tangent frame flipped to wo's
// side.
struct DirectionPair {
  RtFloat cosThetaO;
  RtFloat cosThetaI;
  GMANVector woLocal;
  GMANVector wiLocal;
};

DirectionPair directionPair(GMANVector const& normal, GMANVector const& wo, GMANVector const& wi) {
  const auto frame = tangentFrame(flipToSide(normal, wo));
  return {normal.dot(wo), normal.dot(wi), frame.toLocal(wo), frame.toLocal(wi)};
}

// Stores lobe at the next free slot, or throws RIE_LIMIT naming adder when a
// closure already holds kMaxLobes.
void appendLobe(std::array<Lobe, BSDF::kMaxLobes>& lobes, std::size_t& count, Lobe const& lobe,
                std::string_view adder) {
  if (count == BSDF::kMaxLobes) {
    const auto message = std::format("BSDF::{}: a closure holds at most kMaxLobes lobes", adder);
    throw GMANError(RIE_LIMIT, RIE_ERROR, message.c_str());
  }
  lobes[count] = lobe;
  ++count;
}

BSDFSample failedSample() { return {GMANVector(0.0f, 0.0f, 0.0f), kBlack, 0.0f, false, 0}; }

// One lobe's draw. A delta kind reports its own f, pdf and delta flag; any
// other kind supplies the direction alone and the closure reports the rest.
struct LobeDraw {
  BSDFSample report;
  bool closureReports;
};

LobeDraw directionDraw(GMANVector const& wi, std::size_t lobeIndex) {
  return {{wi, kBlack, RtFloat{0}, false, lobeIndex}, true};
}

LobeDraw deltaDraw(BSDFSample const& report) { return {report, false}; }

// The height-correlated Smith Lambda of a direction expressed in the
// lobe's own local frame (+z the flipped normal): tan^2(theta) from the
// local x/y and z components directly, rather than through an explicit
// tangent. At extreme grazing incidence the squared cosine underflows
// before the cosine itself does, sending Lambda to infinity; the GGX lobe's
// eval guards the resulting zero G2.
RtFloat ggxLambda(RtFloat alpha, GMANVector const& local) {
  const auto cosTheta = local.getZ();
  const auto sinTheta2 = local.getX() * local.getX() + local.getY() * local.getY();
  const auto tanTheta2 = sinTheta2 / (cosTheta * cosTheta);
  return 0.5f * (-1.0f + std::sqrt(1.0f + alpha * alpha * tanTheta2));
}

// D(h) and both directions' Lambda, shared by the GGX lobe's eval and pdf. woLocal
// and wiLocal are already known to lie strictly above the local horizon.
struct GGXGeometry {
  RtFloat d;
  RtFloat lambdaO;
  RtFloat lambdaI;
};

GGXGeometry ggxGeometry(RtFloat alpha, GMANVector const& woLocal, GMANVector const& wiLocal) {
  auto h = woLocal + wiLocal;
  h = gman::normalized(h).value_or(h);
  const auto cosThetaH = h.getZ();
  const auto alpha2 = alpha * alpha;
  const auto denom = cosThetaH * cosThetaH * (alpha2 - 1.0f) + 1.0f;
  const auto d = alpha2 * std::numbers::inv_pi_v<RtFloat> / (denom * denom);
  return {d, ggxLambda(alpha, woLocal), ggxLambda(alpha, wiLocal)};
}

RtFloat ggxUnitEval(RtFloat alpha, DirectionPair const& directions) {
  const auto cosThetaO = directions.woLocal.getZ();
  const auto cosThetaI = directions.wiLocal.getZ();
  if (!(cosThetaO > 0.0f) || !(cosThetaI > 0.0f)) {
    return 0.0f;
  }
  const auto g = ggxGeometry(alpha, directions.woLocal, directions.wiLocal);
  const auto g2 = 1.0f / (1.0f + g.lambdaO + g.lambdaI);
  if (!(g2 > 0.0f)) {
    return 0.0f;
  }
  return g.d * g2 / (4.0f * cosThetaO * cosThetaI);
}

// Heitz's sample of GGX's distribution of visible normals ("Sampling the
// GGX Distribution of Visible Normals", JCGT 7(4), 2018), isotropic alpha,
// entirely in woLocal's own frame: stretch wo into the hemisphere the
// distribution is uniform on, sample a disk, and unstretch back.
GMANVector ggxVisibleNormal(GMANVector const& woLocal, RtFloat alpha, RtFloat u1, RtFloat u2) {
  auto vh = GMANVector(alpha * woLocal.getX(), alpha * woLocal.getY(), woLocal.getZ());
  vh = gman::normalized(vh).value_or(vh);

  const auto lengthSq = vh.getX() * vh.getX() + vh.getY() * vh.getY();
  const auto t1 = lengthSq > 0.0f ? GMANVector(-vh.getY(), vh.getX(), 0.0f) * (1.0f / std::sqrt(lengthSq))
                                  : GMANVector(1.0f, 0.0f, 0.0f);
  const auto t2 = vh.cross(t1);

  const auto r = std::sqrt(u1);
  const auto phi = kTwoPi * u2;
  const auto t1Coord = r * std::cos(phi);
  auto t2Coord = r * std::sin(phi);
  const auto s = 0.5f * (1.0f + vh.getZ());
  t2Coord = (1.0f - s) * std::sqrt(std::fmax(0.0f, 1.0f - t1Coord * t1Coord)) + s * t2Coord;

  const auto nz = std::sqrt(std::fmax(0.0f, 1.0f - t1Coord * t1Coord - t2Coord * t2Coord));
  const auto nh = t1 * t1Coord + t2 * t2Coord + vh * nz;

  auto ne = GMANVector(alpha * nh.getX(), alpha * nh.getY(), std::fmax(0.0f, nh.getZ()));
  ne = gman::normalized(ne).value_or(ne);
  return ne;
}

// c / |cosTheta|, the delta draw's f from its branch coefficient c.
GMANColor overAbsCos(GMANColor const& c, RtFloat cosTheta) { return c * (1.0f / std::fabs(cosTheta)); }

// wo reflected about n: invariant to n's sign, so it serves both the
// two-sided mirror lobe and the dielectric's reflection branch.
GMANVector reflectAbout(GMANVector const& n, GMANVector const& wo, RtFloat cosThetaO) {
  return n * (2.0f * cosThetaO) - wo;
}

// The dielectric's per-wo geometry: which side is index 1 and which is
// eta, the normal oriented onto wo's side, and wo's cosine against it.
struct DielectricGeometry {
  RtFloat etaO;
  RtFloat etaI;
  GMANVector nOriented;
  RtFloat cosThetaO;
};

DielectricGeometry dielectricGeometry(GMANVector const& normal, GMANVector const& wo, RtFloat eta) {
  const auto cosWoN = normal.dot(wo);
  const auto entering = cosWoN > 0.0f;
  return {entering ? 1.0f : eta, entering ? eta : 1.0f, entering ? normal : -normal, std::fabs(cosWoN)};
}

// Fresnel's reflectance F and, unless total internal reflection, the
// transmitted cosine, from Snell's law and the exact unpolarized formula.
// Total internal reflection leaves cosThetaT at 0, unused since reflectance
// is 1.
struct FresnelResult {
  RtFloat reflectance;
  RtFloat cosThetaT;
};

FresnelResult dielectricFresnel(RtFloat etaO, RtFloat etaI, RtFloat cosThetaO) {
  const auto sinThetaO2 = std::fmax(0.0f, 1.0f - cosThetaO * cosThetaO);
  const auto ratio = etaO / etaI;
  const auto sinThetaT2 = ratio * ratio * sinThetaO2;
  if (sinThetaT2 >= 1.0f) {
    return {1.0f, 0.0f};
  }
  const auto cosThetaT = std::sqrt(1.0f - sinThetaT2);
  const auto rs = (etaO * cosThetaO - etaI * cosThetaT) / (etaO * cosThetaO + etaI * cosThetaT);
  const auto rp = (etaI * cosThetaO - etaO * cosThetaT) / (etaI * cosThetaO + etaO * cosThetaT);
  return {0.5f * (rs * rs + rp * rp), cosThetaT};
}

// The transmitted direction for wo entering nOriented's side at ratio =
// etaO / etaI, given Snell's own transmitted cosine.
GMANVector refractAbout(GMANVector const& nOriented, GMANVector const& wo, RtFloat ratio, RtFloat cosThetaO,
                        RtFloat cosThetaT) {
  return wo * (-ratio) + nOriented * (ratio * cosThetaO - cosThetaT);
}

// A delta reflection about the normal: the mirror lobe's whole draw, and the
// dielectric's reflection branch, share this fail check and this f = c /
// |cosThetaI| report.
BSDFSample deltaReflect(GMANVector const& normal, GMANVector const& wo, RtFloat cosThetaO, GMANColor const& c,
                        RtFloat pdf, std::size_t lobeIndex) {
  const auto wi = reflectAbout(normal, wo, cosThetaO);
  const auto cosThetaI = normal.dot(wi);
  if (!sameSide(cosThetaO, cosThetaI) || !(std::fabs(cosThetaI) > 0.0f)) {
    return failedSample();
  }
  return {wi, overAbsCos(c, cosThetaI), pdf, true, lobeIndex};
}

// The weight over pi where onSide is true for wo and wi, else black: the f of a
// diffuse lobe, which scatters its weight evenly over its side's hemisphere.
GMANColor weightOverPi(Lobe const& lobe, DirectionPair const& directions, bool (*onSide)(RtFloat, RtFloat)) {
  if (!onSide(directions.cosThetaO, directions.cosThetaI)) {
    return kBlack;
  }
  return GMANColor(lobe.weight.getRed() * std::numbers::inv_pi_v<RtFloat>,
                   lobe.weight.getGreen() * std::numbers::inv_pi_v<RtFloat>,
                   lobe.weight.getBlue() * std::numbers::inv_pi_v<RtFloat>);
}

// |cos(theta_i)| over pi where onSide is true for wo and wi, else 0: the
// density of a cosine-weighted draw onto its side's hemisphere.
RtFloat cosineOverPi(DirectionPair const& directions, bool (*onSide)(RtFloat, RtFloat)) {
  if (!onSide(directions.cosThetaO, directions.cosThetaI)) {
    return 0.0f;
  }
  return std::fabs(directions.cosThetaI) * std::numbers::inv_pi_v<RtFloat>;
}

GMANColor passesAll(Lobe const& /*lobe*/, RtFloat /*cosThetaO*/) { return kWhite; }

// A lobe kind's answers to the closure's questions, one function each. A
// kind with nothing to contribute has black or 0 for each answer. onSide is
// the side wi must lie on relative to wo for a non-delta draw to stand.
// selectionWeight is the lobe's unnormalized probability of being picked,
// given wo's cosine against the normal. beneathFactor is the factor, per
// channel, on the f of every lobe added before this one, given the same
// cosine; white by default.
struct LobeAnswers {
  GMANColor (*eval)(Lobe const& lobe, DirectionPair const& directions);
  RtFloat (*pdf)(Lobe const& lobe, DirectionPair const& directions);
  LobeDraw (*sample)(Lobe const& lobe, GMANVector const& normal, GMANVector const& wo, RtFloat cosThetaO,
                     RtFloat pChosen, std::size_t lobeIndex, RtFloat u1, RtFloat u2);
  GMANColor (*diffuseReflectance)(Lobe const& lobe);
  GMANColor (*thinTransmittance)(Lobe const& lobe, RtFloat cosTheta);
  GMANColor (*diffuseTransmittance)(Lobe const& lobe);
  RtFloat (*selectionWeight)(Lobe const& lobe, RtFloat cosThetaO);
  bool (*onSide)(RtFloat cosThetaO, RtFloat cosThetaI);
  GMANColor (*beneathFactor)(Lobe const& lobe, RtFloat cosThetaO) = passesAll;
};

namespace lambertLobe {

GMANColor eval(Lobe const& lobe, DirectionPair const& directions) { return weightOverPi(lobe, directions, sameSide); }

RtFloat pdf(Lobe const& /*lobe*/, DirectionPair const& directions) { return cosineOverPi(directions, sameSide); }

// A cosine-weighted direction about the normal, mirrored to wo's side.
LobeDraw sample(Lobe const& /*lobe*/, GMANVector const& normal, GMANVector const& /*wo*/, RtFloat cosThetaO,
                RtFloat /*pChosen*/, std::size_t lobeIndex, RtFloat u1, RtFloat u2) {
  auto local = cosineHemisphere(u1, u2);
  if (cosThetaO < 0.0f) {
    local = local.withZ(-local.getZ());
  }
  return directionDraw(tangentFrame(normal).toWorld(local), lobeIndex);
}

GMANColor diffuseReflectance(Lobe const& lobe) { return lobe.weight; }

GMANColor thinTransmittance(Lobe const& /*lobe*/, RtFloat /*cosTheta*/) { return kBlack; }

GMANColor diffuseTransmittance(Lobe const& /*lobe*/) { return kBlack; }

RtFloat selectionWeight(Lobe const& lobe, RtFloat /*cosThetaO*/) { return channelMean(lobe.weight); }

constexpr auto answers = LobeAnswers{
    eval, pdf, sample, diffuseReflectance, thinTransmittance, diffuseTransmittance, selectionWeight, sameSide};

} // namespace lambertLobe

namespace diffuseTransmissionLobe {

GMANColor eval(Lobe const& lobe, DirectionPair const& directions) {
  return weightOverPi(lobe, directions, oppositeSide);
}

RtFloat pdf(Lobe const& /*lobe*/, DirectionPair const& directions) { return cosineOverPi(directions, oppositeSide); }

LobeDraw sample(Lobe const& /*lobe*/, GMANVector const& normal, GMANVector const& wo, RtFloat /*cosThetaO*/,
                RtFloat /*pChosen*/, std::size_t lobeIndex, RtFloat u1, RtFloat u2) {
  auto local = cosineHemisphere(u1, u2);
  local = local.withZ(-local.getZ());
  return directionDraw(tangentFrame(flipToSide(normal, wo)).toWorld(local), lobeIndex);
}

GMANColor diffuseReflectance(Lobe const& /*lobe*/) { return kBlack; }

GMANColor thinTransmittance(Lobe const& /*lobe*/, RtFloat /*cosTheta*/) { return kBlack; }

GMANColor diffuseTransmittance(Lobe const& lobe) { return lobe.weight; }

RtFloat selectionWeight(Lobe const& lobe, RtFloat /*cosThetaO*/) { return channelMean(lobe.weight); }

constexpr auto answers = LobeAnswers{
    eval, pdf, sample, diffuseReflectance, thinTransmittance, diffuseTransmittance, selectionWeight, oppositeSide};

} // namespace diffuseTransmissionLobe

namespace ggxLobe {

GMANColor eval(Lobe const& lobe, DirectionPair const& directions) {
  return lobe.weight * ggxUnitEval(lobe.alpha, directions);
}

RtFloat pdf(Lobe const& lobe, DirectionPair const& directions) {
  const auto cosThetaO = directions.woLocal.getZ();
  const auto cosThetaI = directions.wiLocal.getZ();
  if (!(cosThetaO > 0.0f) || !(cosThetaI > 0.0f)) {
    return 0.0f;
  }
  const auto g = ggxGeometry(lobe.alpha, directions.woLocal, directions.wiLocal);
  const auto g1O = 1.0f / (1.0f + g.lambdaO);
  return g1O * g.d / (4.0f * cosThetaO);
}

// wo reflected about a visible-normal draw made in the frame flipped to wo's
// side, returned in world space; may land below wo's own horizon, which
// BSDF::sample's generic side test catches.
LobeDraw sample(Lobe const& lobe, GMANVector const& normal, GMANVector const& wo, RtFloat /*cosThetaO*/,
                RtFloat /*pChosen*/, std::size_t lobeIndex, RtFloat u1, RtFloat u2) {
  const auto frame = tangentFrame(flipToSide(normal, wo));
  const auto woLocal = frame.toLocal(wo);
  const auto hLocal = ggxVisibleNormal(woLocal, lobe.alpha, u1, u2);
  const auto woDotH = woLocal.dot(hLocal);
  const auto wiLocal = hLocal * (2.0f * woDotH) - woLocal;
  return directionDraw(frame.toWorld(wiLocal), lobeIndex);
}

GMANColor diffuseReflectance(Lobe const& /*lobe*/) { return kBlack; }

GMANColor thinTransmittance(Lobe const& /*lobe*/, RtFloat /*cosTheta*/) { return kBlack; }

GMANColor diffuseTransmittance(Lobe const& /*lobe*/) { return kBlack; }

RtFloat selectionWeight(Lobe const& lobe, RtFloat /*cosThetaO*/) { return channelMean(lobe.weight); }

constexpr auto answers = LobeAnswers{
    eval, pdf, sample, diffuseReflectance, thinTransmittance, diffuseTransmittance, selectionWeight, sameSide};

} // namespace ggxLobe

namespace coatLobe {

RtFloat fresnelReflectance(Lobe const& lobe, RtFloat cosThetaO) {
  return dielectricFresnel(1.0f, lobe.eta, std::fabs(cosThetaO)).reflectance;
}

GMANColor eval(Lobe const& lobe, DirectionPair const& directions) {
  return lobe.weight * (fresnelReflectance(lobe, directions.cosThetaO) * ggxUnitEval(lobe.alpha, directions));
}

GMANColor beneathFactor(Lobe const& lobe, RtFloat cosThetaO) {
  const auto reflectance = fresnelReflectance(lobe, cosThetaO);
  return GMANColor(1.0f - lobe.weight.getRed() * reflectance, 1.0f - lobe.weight.getGreen() * reflectance,
                   1.0f - lobe.weight.getBlue() * reflectance);
}

// A coat is picked in proportion to the mean of its tint times F at wo, the
// share of the light it reflects.
RtFloat selectionWeight(Lobe const& lobe, RtFloat cosThetaO) {
  return ggxLobe::selectionWeight(lobe, cosThetaO) * fresnelReflectance(lobe, cosThetaO);
}

// A coat draws as a GGX lobe of its alpha does, with that lobe's density.
constexpr auto answers = LobeAnswers{eval,
                                     ggxLobe::pdf,
                                     ggxLobe::sample,
                                     ggxLobe::diffuseReflectance,
                                     ggxLobe::thinTransmittance,
                                     ggxLobe::diffuseTransmittance,
                                     selectionWeight,
                                     sameSide,
                                     beneathFactor};

} // namespace coatLobe

namespace mirrorLobe {

// A delta lobe has no density: it answers black to eval and 0 to pdf.
GMANColor eval(Lobe const& /*lobe*/, DirectionPair const& /*directions*/) { return kBlack; }

RtFloat pdf(Lobe const& /*lobe*/, DirectionPair const& /*directions*/) { return 0.0f; }

LobeDraw sample(Lobe const& lobe, GMANVector const& normal, GMANVector const& wo, RtFloat cosThetaO, RtFloat pChosen,
                std::size_t lobeIndex, RtFloat /*u1*/, RtFloat /*u2*/) {
  return deltaDraw(deltaReflect(normal, wo, cosThetaO, lobe.weight, pChosen, lobeIndex));
}

GMANColor diffuseReflectance(Lobe const& /*lobe*/) { return kBlack; }

GMANColor thinTransmittance(Lobe const& /*lobe*/, RtFloat /*cosTheta*/) { return kBlack; }

GMANColor diffuseTransmittance(Lobe const& /*lobe*/) { return kBlack; }

RtFloat selectionWeight(Lobe const& lobe, RtFloat /*cosThetaO*/) { return channelMean(lobe.weight); }

constexpr auto answers = LobeAnswers{
    eval, pdf, sample, diffuseReflectance, thinTransmittance, diffuseTransmittance, selectionWeight, anySide};

} // namespace mirrorLobe

namespace dielectricLobe {

// A delta lobe has no density: it answers black to eval and 0 to pdf.
GMANColor eval(Lobe const& /*lobe*/, DirectionPair const& /*directions*/) { return kBlack; }

RtFloat pdf(Lobe const& /*lobe*/, DirectionPair const& /*directions*/) { return 0.0f; }

// The dielectric's draw: reflects with probability F, sharing deltaReflect,
// or transmits with probability 1 - F along Snell's law, its coefficient
// scaled by the radiance factor (etaO / etaI)^2. A branch whose weight is
// black fails the draw.
LobeDraw sample(Lobe const& lobe, GMANVector const& normal, GMANVector const& wo, RtFloat cosThetaO, RtFloat pChosen,
                std::size_t lobeIndex, RtFloat u1, RtFloat /*u2*/) {
  const auto geo = dielectricGeometry(normal, wo, lobe.eta);
  const auto fresnel = dielectricFresnel(geo.etaO, geo.etaI, geo.cosThetaO);
  if (u1 < fresnel.reflectance) {
    if (isBlack(lobe.weight)) {
      return deltaDraw(failedSample());
    }
    return deltaDraw(deltaReflect(normal, wo, cosThetaO, lobe.weight * fresnel.reflectance,
                                  pChosen * fresnel.reflectance, lobeIndex));
  }
  if (isBlack(lobe.transmitWeight)) {
    return deltaDraw(failedSample());
  }
  const auto ratio = geo.etaO / geo.etaI;
  const auto wi = refractAbout(geo.nOriented, wo, ratio, geo.cosThetaO, fresnel.cosThetaT);
  const auto cosThetaI = normal.dot(wi);
  if (!oppositeSide(cosThetaO, cosThetaI) || !(std::fabs(cosThetaI) > 0.0f)) {
    return deltaDraw(failedSample());
  }
  const auto scale = ratio * ratio;
  const auto transmitted = 1.0f - fresnel.reflectance;
  return deltaDraw(
      {wi, overAbsCos(lobe.transmitWeight * (transmitted * scale), cosThetaI), pChosen * transmitted, true, lobeIndex});
}

GMANColor diffuseReflectance(Lobe const& /*lobe*/) { return kBlack; }

// Fresnel taken as entering from index 1 into the lobe's eta.
GMANColor thinTransmittance(Lobe const& lobe, RtFloat cosTheta) {
  const auto fresnel = dielectricFresnel(1.0f, lobe.eta, cosTheta);
  return lobe.transmitWeight * (1.0f - fresnel.reflectance);
}

GMANColor diffuseTransmittance(Lobe const& /*lobe*/) { return kBlack; }

RtFloat selectionWeight(Lobe const& lobe, RtFloat /*cosThetaO*/) {
  const auto reflect = channelMean(lobe.weight);
  return 0.5f * (reflect + channelMean(lobe.transmitWeight));
}

constexpr auto answers = LobeAnswers{
    eval, pdf, sample, diffuseReflectance, thinTransmittance, diffuseTransmittance, selectionWeight, anySide};

} // namespace dielectricLobe

// The one place a lobe's kind chooses its answers: a kind missing from the
// switch fails the build under -Wswitch.
LobeAnswers const& answersFor(Lobe const& lobe) {
  switch (lobe.kind) {
  case LobeKind::lambert:
    return lambertLobe::answers;
  case LobeKind::diffuseTransmission:
    return diffuseTransmissionLobe::answers;
  case LobeKind::ggx:
    return ggxLobe::answers;
  case LobeKind::mirror:
    return mirrorLobe::answers;
  case LobeKind::dielectric:
    return dielectricLobe::answers;
  case LobeKind::coat:
    return coatLobe::answers;
  }
  std::abort();
}

// The factor on each lobe's f from the lobes added after it: the product of their beneathFactor.
std::array<GMANColor, BSDF::kMaxLobes> beneathFactors(std::array<Lobe, BSDF::kMaxLobes> const& lobes, std::size_t count,
                                                      RtFloat cosThetaO) {
  auto factors = std::array<GMANColor, BSDF::kMaxLobes>();
  auto above = kWhite;
  for (auto i = count; i > 0; --i) {
    factors[i - 1] = above;
    above = above * answersFor(lobes[i - 1]).beneathFactor(lobes[i - 1], cosThetaO);
  }
  return factors;
}

} // namespace

BSDF::BSDF(GMANVector const& shadingNormal) : normal(gman::normalized(shadingNormal).value_or(shadingNormal)) {}

void BSDF::addLambert(GMANColor const& reflectance) {
  const auto weight = clampColor(reflectance);
  appendLobe(lobes, count, {LobeKind::lambert, weight, 0.0f, 0.0f, GMANColor()}, "addLambert");
}

void BSDF::addDiffuseTransmission(GMANColor const& transmittance) {
  const auto weight = clampColor(transmittance);
  appendLobe(lobes, count, {LobeKind::diffuseTransmission, weight, 0.0f, 0.0f, GMANColor()}, "addDiffuseTransmission");
}

void BSDF::addGGX(GMANColor const& reflectance, RtFloat alpha) {
  const auto weight = clampColor(reflectance);
  appendLobe(lobes, count, {LobeKind::ggx, weight, clampAlpha(alpha), 0.0f, GMANColor()}, "addGGX");
}

void BSDF::addMirror(GMANColor const& reflectance) {
  const auto weight = clampColor(reflectance);
  appendLobe(lobes, count, {LobeKind::mirror, weight, 0.0f, 0.0f, GMANColor()}, "addMirror");
}

void BSDF::addCoat(GMANColor const& tint, RtFloat alpha, RtFloat eta) {
  const auto weight = clampColor(tint);
  appendLobe(lobes, count, {LobeKind::coat, weight, clampAlpha(alpha), clampEta(eta), GMANColor()}, "addCoat");
}

void BSDF::addDielectric(GMANColor const& reflectWeight, GMANColor const& transmitWeight, RtFloat eta) {
  const auto clampedReflect = clampColor(reflectWeight);
  const auto clampedTransmit = clampColor(transmitWeight);
  appendLobe(lobes, count, {LobeKind::dielectric, clampedReflect, 0.0f, clampEta(eta), clampedTransmit},
             "addDielectric");
}

void BSDF::addDielectric(GMANColor const& weight, RtFloat eta) { addDielectric(weight, weight, eta); }

BSDF BSDF::withFlatCoats() const {
  auto flat = *this;
  auto beneath = kBlack;
  for (auto i = std::size_t{0}; i < flat.count; ++i) {
    auto& lobe = flat.lobes[i];
    if (lobe.kind == LobeKind::coat) {
      const auto scale = flatCoatScale(clampColor(beneath), lobe.weight);
      lobe = {LobeKind::ggx, clampColor(lobe.weight * scale), lobe.alpha, 0.0f, GMANColor()};
    }
    beneath = beneath + lobe.weight;
  }
  return flat;
}

std::size_t BSDF::lobeCount() const { return count; }

Lobe const& BSDF::lobe(std::size_t index) const {
  assert(index < count);
  return lobes[index];
}

GMANColor BSDF::rhoD() const {
  auto sum = kBlack;
  for (auto i = std::size_t{0}; i < count; ++i) {
    sum = sum + answersFor(lobes[i]).diffuseReflectance(lobes[i]);
  }
  return sum;
}

GMANColor BSDF::eval(GMANVector const& wo, GMANVector const& wi) const {
  const auto directions = directionPair(normal, wo, wi);
  const auto beneath = beneathFactors(lobes, count, directions.cosThetaO);
  auto sum = kBlack;
  for (auto i = std::size_t{0}; i < count; ++i) {
    sum = sum + answersFor(lobes[i]).eval(lobes[i], directions) * beneath[i];
  }
  return sum;
}

RtFloat BSDF::pdf(GMANVector const& wo, GMANVector const& wi) const {
  const auto cosThetaO = normal.dot(wo);
  const auto total = totalSelectionWeight(cosThetaO);
  if (!(total > 0.0f)) {
    return 0.0f;
  }
  const auto directions = directionPair(normal, wo, wi);
  auto mixture = RtFloat{0};
  for (auto i = std::size_t{0}; i < count; ++i) {
    const auto probability = selectionWeight(i, cosThetaO) / total;
    mixture += probability * answersFor(lobes[i]).pdf(lobes[i], directions);
  }
  return mixture;
}

BSDFSample BSDF::sample(GMANVector const& wo, RtFloat u1, RtFloat u2) const {
  const auto cosThetaO = normal.dot(wo);
  const auto total = totalSelectionWeight(cosThetaO);
  if (!(total > 0.0f) || !(std::fabs(cosThetaO) > 0.0f)) {
    return failedSample();
  }
  auto const [chosen, lobeU1] = pickLobe(u1, total, cosThetaO);
  auto const& lobe = lobes[chosen];
  const auto pChosen = selectionWeight(chosen, cosThetaO) / total;
  const auto draw = answersFor(lobe).sample(lobe, normal, wo, cosThetaO, pChosen, chosen, lobeU1, u2);
  if (!draw.closureReports) {
    auto report = draw.report;
    report.f = report.f * beneathFactors(lobes, count, cosThetaO)[chosen];
    return report;
  }
  // A non-delta draw's trailing report: eval and pdf at the drawn wi,
  // failing where wi lands outside the chosen lobe's hemisphere or the
  // density is non-positive.
  auto const& wi = draw.report.wi;
  const auto cosThetaI = normal.dot(wi);
  if (!answersFor(lobe).onSide(cosThetaO, cosThetaI)) {
    return failedSample();
  }
  const auto density = pdf(wo, wi);
  if (!(density > 0.0f)) {
    return failedSample();
  }
  return {wi, eval(wo, wi), density, false, chosen};
}

GMANColor BSDF::shadowTransmittance(GMANVector const& w) const {
  const auto cosTheta = std::fabs(normal.dot(w));
  auto sum = kBlack;
  for (auto i = std::size_t{0}; i < count; ++i) {
    sum = sum + answersFor(lobes[i]).thinTransmittance(lobes[i], cosTheta);
  }
  return sum;
}

GMANColor BSDF::tauD() const {
  auto sum = kBlack;
  for (auto i = std::size_t{0}; i < count; ++i) {
    sum = sum + answersFor(lobes[i]).diffuseTransmittance(lobes[i]);
  }
  return sum;
}

std::pair<std::size_t, RtFloat> BSDF::pickLobe(RtFloat u1, RtFloat total, RtFloat cosThetaO) const {
  const auto target = u1 * total;
  auto chosen = std::size_t{0};
  auto shareStart = RtFloat{0};
  auto shareEnd = RtFloat{0};
  for (auto i = std::size_t{0}; i < count; ++i) {
    const auto share = selectionWeight(i, cosThetaO);
    if (!(share > 0.0f)) {
      continue;
    }
    chosen = i;
    shareStart = shareEnd;
    shareEnd += share;
    if (target < shareEnd) {
      break;
    }
  }
  const auto remapped = (target - shareStart) / selectionWeight(chosen, cosThetaO);
  return {chosen, std::fmin(std::fmax(remapped, 0.0f), std::nextafter(1.0f, 0.0f))};
}

RtFloat BSDF::selectionWeight(std::size_t index, RtFloat cosThetaO) const {
  return answersFor(lobes[index]).selectionWeight(lobes[index], cosThetaO);
}

RtFloat BSDF::totalSelectionWeight(RtFloat cosThetaO) const {
  auto total = RtFloat{0};
  for (auto i = std::size_t{0}; i < count; ++i) {
    total += selectionWeight(i, cosThetaO);
  }
  return total;
}

} // namespace gman
