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
#include "gmanshadingnormal.h"
#include "gmanslapi.h"
#include "gmanvector.h"
#include "ri.h"

namespace gman {

FresnelResult dielectricFresnel(RtFloat etaO, RtFloat etaI, RtFloat cosThetaO) {
  const auto cosine = std::fabs(cosThetaO);
  if (etaO == etaI) {
    return {RtFloat{0}, cosine};
  }
  const auto sinThetaO2 = std::fmax(0.0f, 1.0f - cosine * cosine);
  const auto ratio = etaO / etaI;
  const auto sinThetaT2 = ratio * ratio * sinThetaO2;
  if (sinThetaT2 >= 1.0f) {
    return {1.0f, 0.0f};
  }
  const auto cosThetaT = std::sqrt(1.0f - sinThetaT2);
  const auto rs = (etaO * cosine - etaI * cosThetaT) / (etaO * cosine + etaI * cosThetaT);
  const auto rp = (etaI * cosine - etaO * cosThetaT) / (etaI * cosine + etaO * cosThetaT);
  return {0.5f * (rs * rs + rp * rp), cosThetaT};
}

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

Outgoing outgoingOf(GMANVector const& normal, GMANVector const& wo) {
  const auto frame = tangentFrame(flipToSide(normal, wo));
  return {normal, wo, normal.dot(wo), frame, frame.toLocal(wo)};
}

DirectionPair directionPair(Outgoing const& outgoing, GMANVector const& wi) {
  return {outgoing.cosThetaO, outgoing.normal.dot(wi), outgoing.woLocal, outgoing.frame.toLocal(wi)};
}

// Stores lobe at the next free slot, or throws RIE_LIMIT naming adder when a
// closure already holds kMaxLobes.
void appendLobe(std::array<Lobe, BSDF::kMaxLobes>& lobes, std::size_t& count, Lobe const& lobe,
                std::string_view adder) {
  if (count == BSDF::kMaxLobes) {
    const auto message = std::format("{}: a closure holds at most kMaxLobes lobes", adder);
    throw GMANError(RIE_LIMIT, RIE_ERROR, message.c_str());
  }
  lobes[count] = lobe;
  ++count;
}

GMANVector unitOrSelf(GMANVector const& v) { return gman::normalized(v).value_or(v); }

Lobe clampedLambert(GMANColor const& reflectance) {
  return {LobeKind::lambert, clampColor(reflectance), RtFloat{0}, RtFloat{0}, GMANColor()};
}

Lobe clampedDiffuseTransmission(GMANColor const& transmittance) {
  return {LobeKind::diffuseTransmission, clampColor(transmittance), RtFloat{0}, RtFloat{0}, GMANColor()};
}

Lobe clampedGGX(GMANColor const& reflectance, RtFloat alpha) {
  return {LobeKind::ggx, clampColor(reflectance), clampAlpha(alpha), RtFloat{0}, GMANColor()};
}

Lobe clampedMirror(GMANColor const& reflectance) {
  return {LobeKind::mirror, clampColor(reflectance), RtFloat{0}, RtFloat{0}, GMANColor()};
}

Lobe clampedCoat(GMANColor const& tint, RtFloat alpha, RtFloat eta) {
  return {LobeKind::coat, clampColor(tint), clampAlpha(alpha), clampEta(eta), GMANColor()};
}

Lobe clampedDielectric(GMANColor const& reflectWeight, GMANColor const& transmitWeight, RtFloat eta) {
  return {LobeKind::dielectric, clampColor(reflectWeight), RtFloat{0}, clampEta(eta), clampColor(transmitWeight)};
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

// A delta reflection about the normal: the mirror lobe's whole draw, and the
// dielectric's reflection branch, share this fail check and this f = c /
// |cosThetaI| report.
BSDFSample deltaReflect(GMANVector const& normal, GMANVector const& wo, RtFloat cosThetaO, GMANColor const& c,
                        RtFloat pdf, std::size_t lobeIndex) {
  const auto wi = GMANReflect(-wo, normal);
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

GMANColor passesAll(Lobe const& /*lobe*/, RtFloat /*fresnel*/) { return kWhite; }

RtFloat noFresnel(Lobe const& /*lobe*/, RtFloat /*cosThetaO*/) { return 0.0f; }

RtFloat unitEtaSquared(Lobe const& /*lobe*/) { return RtFloat{1}; }

// A lobe kind's answers to the closure's questions, one function each. A
// kind with nothing to contribute has black or 0 for each answer. onSide is
// the side wi must lie on relative to wo for a non-delta draw to stand.
// fresnel is the lobe's Fresnel reflectance at wo's cosine against the normal,
// 0 by default. selectionWeight is the lobe's unnormalized probability of being
// picked, given its fresnel. beneathFactor is the factor, per channel, on the f
// of every lobe added before this one, given the same fresnel; white by default.
// etaSquared is the square of the lobe's relative index, the radiance scale of
// a transmission through it; 1 by default. sample takes the tangent frame of
// the normal as built beside the Outgoing, for a kind that draws about the
// normal rather than about wo's side.
struct LobeAnswers {
  GMANColor (*eval)(Lobe const& lobe, DirectionPair const& directions, RtFloat fresnel);
  RtFloat (*pdf)(Lobe const& lobe, DirectionPair const& directions);
  LobeDraw (*sample)(Lobe const& lobe, Outgoing const& outgoing, TangentFrame const& normalFrame, RtFloat pChosen,
                     std::size_t lobeIndex, RtFloat u1, RtFloat u2);
  GMANColor (*diffuseReflectance)(Lobe const& lobe);
  GMANColor (*thinTransmittance)(Lobe const& lobe, RtFloat cosTheta);
  GMANColor (*diffuseTransmittance)(Lobe const& lobe);
  RtFloat (*selectionWeight)(Lobe const& lobe, RtFloat fresnel);
  bool (*onSide)(RtFloat cosThetaO, RtFloat cosThetaI);
  GMANColor (*beneathFactor)(Lobe const& lobe, RtFloat fresnel) = passesAll;
  RtFloat (*fresnel)(Lobe const& lobe, RtFloat cosThetaO) = noFresnel;
  RtFloat (*etaSquared)(Lobe const& lobe) = unitEtaSquared;
};

namespace lambertLobe {

GMANColor eval(Lobe const& lobe, DirectionPair const& directions, RtFloat /*fresnel*/) {
  return weightOverPi(lobe, directions, sameSide);
}

RtFloat pdf(Lobe const& /*lobe*/, DirectionPair const& directions) { return cosineOverPi(directions, sameSide); }

// A cosine-weighted direction about the normal, mirrored to wo's side.
LobeDraw sample(Lobe const& /*lobe*/, Outgoing const& outgoing, TangentFrame const& normalFrame, RtFloat /*pChosen*/,
                std::size_t lobeIndex, RtFloat u1, RtFloat u2) {
  auto local = cosineHemisphere(u1, u2);
  if (outgoing.cosThetaO < 0.0f) {
    local = local.withZ(-local.getZ());
  }
  return directionDraw(normalFrame.toWorld(local), lobeIndex);
}

GMANColor diffuseReflectance(Lobe const& lobe) { return lobe.weight; }

GMANColor thinTransmittance(Lobe const& /*lobe*/, RtFloat /*cosTheta*/) { return kBlack; }

GMANColor diffuseTransmittance(Lobe const& /*lobe*/) { return kBlack; }

RtFloat selectionWeight(Lobe const& lobe, RtFloat /*fresnel*/) { return channelMean(lobe.weight); }

constexpr auto answers = LobeAnswers{
    eval, pdf, sample, diffuseReflectance, thinTransmittance, diffuseTransmittance, selectionWeight, sameSide};

} // namespace lambertLobe

namespace diffuseTransmissionLobe {

GMANColor eval(Lobe const& lobe, DirectionPair const& directions, RtFloat /*fresnel*/) {
  return weightOverPi(lobe, directions, oppositeSide);
}

RtFloat pdf(Lobe const& /*lobe*/, DirectionPair const& directions) { return cosineOverPi(directions, oppositeSide); }

LobeDraw sample(Lobe const& /*lobe*/, Outgoing const& outgoing, TangentFrame const& /*normalFrame*/,
                RtFloat /*pChosen*/, std::size_t lobeIndex, RtFloat u1, RtFloat u2) {
  auto local = cosineHemisphere(u1, u2);
  local = local.withZ(-local.getZ());
  return directionDraw(outgoing.frame.toWorld(local), lobeIndex);
}

GMANColor diffuseReflectance(Lobe const& /*lobe*/) { return kBlack; }

GMANColor thinTransmittance(Lobe const& /*lobe*/, RtFloat /*cosTheta*/) { return kBlack; }

GMANColor diffuseTransmittance(Lobe const& lobe) { return lobe.weight; }

RtFloat selectionWeight(Lobe const& lobe, RtFloat /*fresnel*/) { return channelMean(lobe.weight); }

constexpr auto answers = LobeAnswers{
    eval, pdf, sample, diffuseReflectance, thinTransmittance, diffuseTransmittance, selectionWeight, oppositeSide};

} // namespace diffuseTransmissionLobe

namespace ggxLobe {

GMANColor eval(Lobe const& lobe, DirectionPair const& directions, RtFloat /*fresnel*/) {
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
LobeDraw sample(Lobe const& lobe, Outgoing const& outgoing, TangentFrame const& /*normalFrame*/, RtFloat /*pChosen*/,
                std::size_t lobeIndex, RtFloat u1, RtFloat u2) {
  const auto hLocal = ggxVisibleNormal(outgoing.woLocal, lobe.alpha, u1, u2);
  const auto woDotH = outgoing.woLocal.dot(hLocal);
  const auto wiLocal = hLocal * (2.0f * woDotH) - outgoing.woLocal;
  return directionDraw(outgoing.frame.toWorld(wiLocal), lobeIndex);
}

GMANColor diffuseReflectance(Lobe const& /*lobe*/) { return kBlack; }

GMANColor thinTransmittance(Lobe const& /*lobe*/, RtFloat /*cosTheta*/) { return kBlack; }

GMANColor diffuseTransmittance(Lobe const& /*lobe*/) { return kBlack; }

RtFloat selectionWeight(Lobe const& lobe, RtFloat /*fresnel*/) { return channelMean(lobe.weight); }

constexpr auto answers = LobeAnswers{
    eval, pdf, sample, diffuseReflectance, thinTransmittance, diffuseTransmittance, selectionWeight, sameSide};

} // namespace ggxLobe

namespace coatLobe {

RtFloat fresnelReflectance(Lobe const& lobe, RtFloat cosThetaO) {
  return dielectricFresnel(1.0f, lobe.eta, std::fabs(cosThetaO)).reflectance;
}

GMANColor eval(Lobe const& lobe, DirectionPair const& directions, RtFloat fresnel) {
  return lobe.weight * (fresnel * ggxUnitEval(lobe.alpha, directions));
}

GMANColor beneathFactor(Lobe const& lobe, RtFloat fresnel) {
  return GMANColor(1.0f - lobe.weight.getRed() * fresnel, 1.0f - lobe.weight.getGreen() * fresnel,
                   1.0f - lobe.weight.getBlue() * fresnel);
}

// A coat is picked in proportion to the mean of its tint times F at wo, the
// share of the light it reflects.
RtFloat selectionWeight(Lobe const& lobe, RtFloat fresnel) { return ggxLobe::selectionWeight(lobe, fresnel) * fresnel; }

// A coat draws as a GGX lobe of its alpha does, with that lobe's density.
constexpr auto answers = LobeAnswers{eval,
                                     ggxLobe::pdf,
                                     ggxLobe::sample,
                                     ggxLobe::diffuseReflectance,
                                     ggxLobe::thinTransmittance,
                                     ggxLobe::diffuseTransmittance,
                                     selectionWeight,
                                     sameSide,
                                     beneathFactor,
                                     fresnelReflectance};

} // namespace coatLobe

namespace mirrorLobe {

// A delta lobe has no density: it answers black to eval and 0 to pdf.
GMANColor eval(Lobe const& /*lobe*/, DirectionPair const& /*directions*/, RtFloat /*fresnel*/) { return kBlack; }

RtFloat pdf(Lobe const& /*lobe*/, DirectionPair const& /*directions*/) { return 0.0f; }

LobeDraw sample(Lobe const& lobe, Outgoing const& outgoing, TangentFrame const& /*normalFrame*/, RtFloat pChosen,
                std::size_t lobeIndex, RtFloat /*u1*/, RtFloat /*u2*/) {
  return deltaDraw(deltaReflect(outgoing.normal, outgoing.wo, outgoing.cosThetaO, lobe.weight, pChosen, lobeIndex));
}

GMANColor diffuseReflectance(Lobe const& /*lobe*/) { return kBlack; }

GMANColor thinTransmittance(Lobe const& /*lobe*/, RtFloat /*cosTheta*/) { return kBlack; }

GMANColor diffuseTransmittance(Lobe const& /*lobe*/) { return kBlack; }

RtFloat selectionWeight(Lobe const& lobe, RtFloat /*fresnel*/) { return channelMean(lobe.weight); }

constexpr auto answers = LobeAnswers{
    eval, pdf, sample, diffuseReflectance, thinTransmittance, diffuseTransmittance, selectionWeight, anySide};

} // namespace mirrorLobe

namespace dielectricLobe {

// A delta lobe has no density: it answers black to eval and 0 to pdf.
GMANColor eval(Lobe const& /*lobe*/, DirectionPair const& /*directions*/, RtFloat /*fresnel*/) { return kBlack; }

RtFloat pdf(Lobe const& /*lobe*/, DirectionPair const& /*directions*/) { return 0.0f; }

// The dielectric's draw: reflects with probability F, sharing deltaReflect,
// or transmits with probability 1 - F along Snell's law, its coefficient
// scaled by the radiance factor (etaO / etaI)^2. A branch whose weight is
// black fails the draw.
LobeDraw sample(Lobe const& lobe, Outgoing const& outgoing, TangentFrame const& /*normalFrame*/, RtFloat pChosen,
                std::size_t lobeIndex, RtFloat u1, RtFloat /*u2*/) {
  auto const& normal = outgoing.normal;
  auto const& wo = outgoing.wo;
  const auto geo = dielectricGeometry(normal, wo, lobe.eta);
  const auto fresnel = dielectricFresnel(geo.etaO, geo.etaI, geo.cosThetaO);
  if (u1 < fresnel.reflectance) {
    if (isBlack(lobe.weight)) {
      return deltaDraw(failedSample());
    }
    return deltaDraw(deltaReflect(normal, wo, outgoing.cosThetaO, lobe.weight * fresnel.reflectance,
                                  pChosen * fresnel.reflectance, lobeIndex));
  }
  if (isBlack(lobe.transmitWeight)) {
    return deltaDraw(failedSample());
  }
  const auto ratio = geo.etaO / geo.etaI;
  const auto wi = GMANRefract(-wo, geo.nOriented, ratio);
  const auto cosThetaI = normal.dot(wi);
  if (!oppositeSide(outgoing.cosThetaO, cosThetaI) || !(std::fabs(cosThetaI) > 0.0f)) {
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

// A dielectric is picked in proportion to the mean of its reflection and transmission weights.
RtFloat selectionWeight(Lobe const& lobe, RtFloat /*fresnel*/) {
  const auto reflect = channelMean(lobe.weight);
  return 0.5f * (reflect + channelMean(lobe.transmitWeight));
}

RtFloat etaSquared(Lobe const& lobe) { return lobe.eta * lobe.eta; }

constexpr auto answers = LobeAnswers{
    eval,    pdf,       sample,    diffuseReflectance, thinTransmittance, diffuseTransmittance, selectionWeight,
    anySide, passesAll, noFresnel, etaSquared};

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

// The terms of lobes[0, count), index for index with lobes.
std::array<LobeTerms, BSDF::kMaxLobes> lobeTermsOf(std::array<Lobe, BSDF::kMaxLobes> const& lobes, std::size_t count,
                                                   Outgoing const& outgoing) {
  auto terms = std::array<LobeTerms, BSDF::kMaxLobes>{};
  for (auto i = std::size_t{0}; i < count; ++i) {
    terms[i].fresnel = answersFor(lobes[i]).fresnel(lobes[i], outgoing.cosThetaO);
  }
  // Each lobe's factor is the product of the beneathFactor of the lobes added after it.
  auto above = kWhite;
  for (auto i = count; i > 0; --i) {
    terms[i - 1].beneath = above;
    above = above * answersFor(lobes[i - 1]).beneathFactor(lobes[i - 1], terms[i - 1].fresnel);
  }
  return terms;
}

GMANColor evalLobes(std::array<Lobe, BSDF::kMaxLobes> const& lobes, std::size_t count,
                    std::array<LobeTerms, BSDF::kMaxLobes> const& terms, DirectionPair const& directions) {
  auto sum = kBlack;
  for (auto i = std::size_t{0}; i < count; ++i) {
    sum = sum + answersFor(lobes[i]).eval(lobes[i], directions, terms[i].fresnel) * terms[i].beneath;
  }
  return sum;
}

RtFloat pdfLobes(std::array<Lobe, BSDF::kMaxLobes> const& lobes, std::size_t count, LobeSelection const& selection,
                 DirectionPair const& directions) {
  auto mixture = RtFloat{0};
  for (auto i = std::size_t{0}; i < count; ++i) {
    const auto probability = selection.probability(i);
    mixture += probability * answersFor(lobes[i]).pdf(lobes[i], directions);
  }
  return mixture;
}

RtFloat pdfOf(std::array<Lobe, BSDF::kMaxLobes> const& lobes, std::size_t count, LobeSelection const& selection,
              Outgoing const& outgoing, GMANVector const& wi) {
  if (!(selection.total() > 0.0f)) {
    return 0.0f;
  }
  return pdfLobes(lobes, count, selection, directionPair(outgoing, wi));
}

BSDFSample sampleOf(std::array<Lobe, BSDF::kMaxLobes> const& lobes, std::size_t count, Outgoing const& outgoing,
                    TangentFrame const& normalFrame, std::array<LobeTerms, BSDF::kMaxLobes> const& terms,
                    LobeSelection const& selection, RtFloat u1, RtFloat u2) {
  if (!(selection.total() > 0.0f) || !(std::fabs(outgoing.cosThetaO) > 0.0f)) {
    return failedSample();
  }
  auto const [chosen, lobeU1] = selection.pick(u1);
  auto const& lobe = lobes[chosen];
  const auto pChosen = selection.probability(chosen);
  const auto draw = answersFor(lobe).sample(lobe, outgoing, normalFrame, pChosen, chosen, lobeU1, u2);
  if (!draw.closureReports) {
    auto report = draw.report;
    report.f = report.f * terms[chosen].beneath;
    return report;
  }
  // A non-delta draw's trailing report: eval and pdf at the drawn wi,
  // failing where wi lands outside the chosen lobe's hemisphere or the
  // density is non-positive.
  auto const& wi = draw.report.wi;
  const auto directions = directionPair(outgoing, wi);
  if (!answersFor(lobe).onSide(directions.cosThetaO, directions.cosThetaI)) {
    return failedSample();
  }
  const auto density = pdfLobes(lobes, count, selection, directions);
  if (!(density > 0.0f)) {
    return failedSample();
  }
  return {wi, evalLobes(lobes, count, terms, directions), density, false, chosen};
}

BSDFDraw failedDraw() {
  return {GMANVector(RtFloat{0}, RtFloat{0}, RtFloat{0}), kBlack, RtFloat{0}, false, 0, RtFloat{1}};
}

RtFloat etaScaleOf(Lobe const& lobe, bool isDelta, GMANVector const& base, GMANVector const& wo, GMANVector const& wi) {
  if (!isDelta) {
    return RtFloat{1};
  }
  const auto woDotBase = wo.dot(base);
  const auto wiDotBase = wi.dot(base);
  if ((woDotBase > RtFloat{0}) == (wiDotBase > RtFloat{0})) {
    return RtFloat{1};
  }
  const auto etaSquared = answersFor(lobe).etaSquared(lobe);
  if (woDotBase > RtFloat{0}) {
    return etaSquared;
  }
  return RtFloat{1} / etaSquared;
}

} // namespace

LobeSelection::LobeSelection(std::array<Lobe, BSDF::kMaxLobes> const& lobes, std::size_t count,
                             std::array<LobeTerms, BSDF::kMaxLobes> const& terms)
    : size(count) {
  for (auto i = std::size_t{0}; i < count; ++i) {
    shares[i] = answersFor(lobes[i]).selectionWeight(lobes[i], terms[i].fresnel);
    sum += shares[i];
  }
}

RtFloat LobeSelection::total() const { return sum; }

RtFloat LobeSelection::probability(std::size_t index) const { return shares[index] / sum; }

std::pair<std::size_t, RtFloat> LobeSelection::pick(RtFloat u1) const {
  const auto target = u1 * sum;
  auto chosen = std::size_t{0};
  auto shareStart = RtFloat{0};
  auto shareEnd = RtFloat{0};
  for (auto i = std::size_t{0}; i < size; ++i) {
    const auto share = shares[i];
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
  const auto remapped = (target - shareStart) / shares[chosen];
  return {chosen, std::fmin(std::fmax(remapped, 0.0f), std::nextafter(1.0f, 0.0f))};
}

BSDF::BSDF(GMANVector const& shadingNormal) : normal(unitOrSelf(shadingNormal)), base(normal) {}

BSDF::BSDF(GMANVector const& unitNormal, std::array<Lobe, kMaxLobes> const& built, std::size_t builtCount)
    : normal(unitNormal), base(unitNormal), lobes(built), count(builtCount) {}

void BSDF::addLambert(GMANColor const& reflectance) {
  appendLobe(lobes, count, clampedLambert(reflectance), "BSDF::addLambert");
}

void BSDF::addDiffuseTransmission(GMANColor const& transmittance) {
  appendLobe(lobes, count, clampedDiffuseTransmission(transmittance), "BSDF::addDiffuseTransmission");
}

void BSDF::addGGX(GMANColor const& reflectance, RtFloat alpha) {
  appendLobe(lobes, count, clampedGGX(reflectance, alpha), "BSDF::addGGX");
}

void BSDF::addMirror(GMANColor const& reflectance) {
  appendLobe(lobes, count, clampedMirror(reflectance), "BSDF::addMirror");
}

void BSDF::addCoat(GMANColor const& tint, RtFloat alpha, RtFloat eta) {
  appendLobe(lobes, count, clampedCoat(tint, alpha, eta), "BSDF::addCoat");
}

void BSDF::addDielectric(GMANColor const& reflectWeight, GMANColor const& transmitWeight, RtFloat eta) {
  appendLobe(lobes, count, clampedDielectric(reflectWeight, transmitWeight, eta), "BSDF::addDielectric");
}

void BSDF::addDielectric(GMANColor const& weight, RtFloat eta) { addDielectric(weight, weight, eta); }

BSDFBuilder::BSDFBuilder(GMANVector const& shadingNormal) : normal(unitOrSelf(shadingNormal)) {}

void BSDFBuilder::addLambert(GMANColor const& reflectance) {
  appendLobe(lobes, count, clampedLambert(reflectance), "BSDFBuilder::addLambert");
}

void BSDFBuilder::addDiffuseTransmission(GMANColor const& transmittance) {
  appendLobe(lobes, count, clampedDiffuseTransmission(transmittance), "BSDFBuilder::addDiffuseTransmission");
}

void BSDFBuilder::addGGX(GMANColor const& reflectance, RtFloat alpha) {
  appendLobe(lobes, count, clampedGGX(reflectance, alpha), "BSDFBuilder::addGGX");
}

void BSDFBuilder::addMirror(GMANColor const& reflectance) {
  appendLobe(lobes, count, clampedMirror(reflectance), "BSDFBuilder::addMirror");
}

void BSDFBuilder::addCoat(GMANColor const& tint, RtFloat alpha, RtFloat eta) {
  appendLobe(lobes, count, clampedCoat(tint, alpha, eta), "BSDFBuilder::addCoat");
}

void BSDFBuilder::addDielectric(GMANColor const& reflectWeight, GMANColor const& transmitWeight, RtFloat eta) {
  appendLobe(lobes, count, clampedDielectric(reflectWeight, transmitWeight, eta), "BSDFBuilder::addDielectric");
}

void BSDFBuilder::addDielectric(GMANColor const& weight, RtFloat eta) { addDielectric(weight, weight, eta); }

BSDF BSDFBuilder::build() const { return BSDF(normal, lobes, count); }

BSDF BSDF::withBaseNormal(GMANVector const& baseNormal) const {
  auto stamped = *this;
  stamped.base = baseNormal;
  return stamped;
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
  const auto outgoing = outgoingOf(normal, wo);
  const auto terms = lobeTermsOf(lobes, count, outgoing);
  return evalLobes(lobes, count, terms, directionPair(outgoing, wi));
}

RtFloat BSDF::pdf(GMANVector const& wo, GMANVector const& wi) const {
  const auto outgoing = outgoingOf(normal, wo);
  const auto terms = lobeTermsOf(lobes, count, outgoing);
  return pdfOf(lobes, count, LobeSelection(lobes, count, terms), outgoing, wi);
}

BSDFSample BSDF::sample(GMANVector const& wo, RtFloat u1, RtFloat u2) const {
  const auto outgoing = outgoingOf(normal, wo);
  const auto terms = lobeTermsOf(lobes, count, outgoing);
  return sampleOf(lobes, count, outgoing, tangentFrame(normal), terms, LobeSelection(lobes, count, terms), u1, u2);
}

BSDFView BSDF::toward(GMANVector const& wo) const {
  const auto outgoing = outgoingOf(normal, wo);
  return BSDFView(lobes, count, base, outgoing, tangentFrame(normal), lobeTermsOf(lobes, count, outgoing));
}

BSDFView::BSDFView(std::array<Lobe, BSDF::kMaxLobes> const& frozenLobes, std::size_t frozenCount,
                   GMANVector const& frozenBaseNormal, Outgoing const& frozenOutgoing,
                   TangentFrame const& frozenNormalFrame, std::array<LobeTerms, BSDF::kMaxLobes> const& frozenTerms)
    : lobes(frozenLobes), count(frozenCount), base(frozenBaseNormal), outgoing(frozenOutgoing),
      normalFrame(frozenNormalFrame), terms(frozenTerms), selection(frozenLobes, frozenCount, frozenTerms) {}

GMANColor BSDFView::eval(GMANVector const& wi) const {
  const auto directions = directionPair(outgoing, wi);
  const auto f = evalLobes(lobes, count, terms, directions);
  return (f * bumpShadowing(base, outgoing.normal, wi)) * std::fabs(directions.cosThetaI);
}

RtFloat BSDFView::pdf(GMANVector const& wi) const { return pdfOf(lobes, count, selection, outgoing, wi); }

BSDFDraw BSDFView::sample(RtFloat u1, RtFloat u2) const {
  const auto drawn = sampleOf(lobes, count, outgoing, normalFrame, terms, selection, u1, u2);
  if (!(drawn.pdf > RtFloat{0})) {
    return failedDraw();
  }
  const auto cosThetaI = std::fabs(outgoing.normal.dot(drawn.wi));
  const auto f = drawn.f * bumpShadowing(base, outgoing.normal, drawn.wi);
  const auto etaScale = etaScaleOf(lobes[drawn.lobeIndex], drawn.isDelta, base, outgoing.wo, drawn.wi);
  return {drawn.wi, f * (cosThetaI / drawn.pdf), drawn.pdf, drawn.isDelta, drawn.lobeIndex, etaScale};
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

} // namespace gman
