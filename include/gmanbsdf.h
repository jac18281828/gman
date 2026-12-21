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

#include <array>
#include <cstddef>
#include <utility>

#include "gman/export.h"
#include "gmancolor.h"
#include "gmansampling.h"
#include "gmanvector.h"
#include "ri.h"

/*
 * How a surface scatters light at one hit: a closure of lobes a shader
 * returns from bsdf(env) and an integrator evaluates and samples. Every
 * lobe kind lives here; a shader plugin combines lobes and defines none.
 * A shader builds a closure through BSDFBuilder, whose build() returns the
 * BSDF, and an integrator scatters with it through BSDF::toward(wo), which
 * freezes the closure toward one wo as a BSDFView. BSDF's public members,
 * past its two constants, fall under four uses: build a closure, scatter with
 * it, summarize it and inspect it. Lobe lists the fields each lobe kind
 * reads.
 *
 * Directions wo and wi are unit vectors pointing away from the surface, in
 * the space of the normal the closure was built with (camera space for a
 * shader); wo points toward the viewer. f is per unit solid angle and
 * excludes the cosine, and every pdf is per unit solid angle, so
 * f * |cos(theta_i)| / pdf weights a sample. BSDF::eval and BSDF::sample
 * answer f; a BSDFView answers finished: its eval includes the cosine and
 * the terminator factor, and its sample reports the weight.
 *
 * A closure is a fixed-capacity value owning no heap memory: a shader
 * builds one per hit, and no plugin code runs after bsdf() returns.
 *
 * A mirror or dielectric lobe is a delta: for a given wo it scatters into
 * one direction, so it contributes nothing to eval or pdf, which state a
 * density over solid angle. sample() still picks it with probability p_i,
 * the same mixture share a non-delta lobe carries; a draw from it reports
 * isDelta true, pdf equal to the discrete probability of that exact draw
 * and f equal to the draw's coefficient over |cos(theta_i)|, so
 * f * |cos(theta_i)| / pdf still weights the sample. isDelta tells an
 * integrator that pdf is a probability, not a density: it must not feed a
 * delta's pdf to MIS's power heuristic, must give a delta bounce weight 1,
 * and finds eval black at a closure of delta lobes alone, so next-event
 * estimation there contributes nothing.
 */

namespace gman {

enum class LobeKind { lambert, ggx, mirror, dielectric, diffuseTransmission, coat };

// One lobe of a closure: a kind and the fields that kind reads. Every kind
// reads kind.
//   lambert              weight, the lobe's reflectance
//   ggx                  weight, its reflectance; alpha, its width
//   mirror               weight, its reflectance
//   dielectric           weight, the factor on the reflection branch;
//                        transmitWeight, the factor on the transmission
//                        branch and on shadowTransmittance; eta, the
//                        relative index
//   diffuseTransmission  weight, its transmittance
//   coat                 weight, its tint; alpha, its width; eta, the index of
//                        the interface it sits on
// The adders store 0 in alpha and eta, and black in transmitWeight, for each
// kind that does not read them.
struct GMAN_EXPORT Lobe {
  LobeKind kind;
  GMANColor weight;
  RtFloat alpha;
  RtFloat eta;
  GMANColor transmitWeight;
};

// One draw from BSDF::sample. A failed draw reports pdf 0 and black f; its
// other fields carry no meaning.
struct GMAN_EXPORT BSDFSample {
  GMANVector wi;
  GMANColor f;
  RtFloat pdf;
  bool isDelta;
  std::size_t lobeIndex;
};

// One draw from BSDFView::sample: the direction wi, the weight a path's
// throughput is multiplied by, the pdf of the draw, whether the draw is a
// delta, the index of the lobe that drew it and the factor a path multiplies
// its eta scale by. The weight is f * |n_s . wi| *
// gman::bumpShadowing(n_b, n_s, wi) / pdf for every draw, a delta draw's
// included, n_s the closure's shadingNormal() and n_b its baseNormal(). A
// failed draw reports pdf 0 and black weight; its other fields carry no
// meaning.
struct GMAN_EXPORT BSDFDraw {
  GMANVector wi;
  GMANColor weight;
  RtFloat pdf;
  bool isDelta;
  std::size_t lobeIndex;
  RtFloat etaScale;
};

// The result of dielectricFresnel: the reflectance F and the transmitted
// ray's cosine against the normal.
struct GMAN_EXPORT FresnelResult {
  RtFloat reflectance;
  RtFloat cosThetaT;
};

// The unpolarized Fresnel reflectance of a smooth dielectric interface, and
// the cosine of the transmitted ray's angle, for light on the side of index
// etaO meeting a side of index etaI at an angle whose cosine against the
// normal is |cosThetaO|; the sign of cosThetaO does not matter. Snell's law
// gives the transmitted angle, and the s and p amplitudes average to F.
// At unequal indices F is exactly 1 at grazing incidence,
// ((etaO - etaI) / (etaO + etaI))^2 with cosThetaT 1 at normal incidence, and,
// past the critical angle, exactly 1 with cosThetaT 0, total internal
// reflection. Equal indices reflect exactly 0 at every angle and transmit at
// the incident cosine. A cosThetaO a rounding error past 1 reads as normal
// incidence. A NaN cosThetaO yields a NaN reflectance at unequal indices.
GMAN_EXPORT FresnelResult dielectricFresnel(RtFloat etaO, RtFloat etaI, RtFloat cosThetaO);

// A closure holds at most this many lobes.
inline constexpr std::size_t kMaxLobes = 8;

// The direction every lobe kind reads, built once per wo: the normal as
// built, wo, wo's cosine against that normal, the tangent frame flipped to
// wo's side and wo in that frame.
struct GMAN_EXPORT Outgoing {
  GMANVector normal;
  GMANVector wo;
  RtFloat cosThetaO;
  TangentFrame frame;
  GMANVector woLocal;
};

// One lobe's terms at wo, read by eval and by the scaling of a delta draw's
// f: its Fresnel reflectance there, and the factor, per channel, on its own
// f, the product of the beneathFactor of every lobe added after it.
struct GMAN_EXPORT LobeTerms {
  RtFloat fresnel;
  GMANColor beneath;
};

// The closure's mixture of lobes, read by pdf and sample: each lobe's
// unnormalized selection share and their total, built together so the total
// is the sum of the shares.
class GMAN_EXPORT LobeSelection {
public:
  LobeSelection(std::array<Lobe, kMaxLobes> const& lobes, std::size_t count,
                std::array<LobeTerms, kMaxLobes> const& terms);

  RtFloat total() const;

  // The probability of picking lobe index. Precondition: total() > 0.
  RtFloat probability(std::size_t index) const;

  // Picks a lobe by u1 * total against the lobes' shares of [0, total), and
  // remaps u1 into [0, 1) within the chosen lobe's share. Rounding that
  // carries the target past the last share lands on the last lobe with a
  // nonzero share. Precondition: total() > 0.
  std::pair<std::size_t, RtFloat> pick(RtFloat u1) const;

private:
  std::array<RtFloat, kMaxLobes> shares{};
  RtFloat sum{0};
  std::size_t size;
};

// A closure frozen toward one wo, made by BSDF::toward: the view scatters. It
// owns a copy of the closure's lobes and what depends on wo alone, so it
// holds no reference back to its closure and outlives it. Its answers are
// finished, in the units of an integrator: they include the cosine against
// the closure's shadingNormal() and the terminator factor of its
// baseNormal().
class GMAN_EXPORT BSDFView {
public:
  // f(wo, wi) * |n_s . wi| * gman::bumpShadowing(n_b, n_s, wi), f being
  // BSDF::eval(wo, wi), n_s the closure's shadingNormal() and n_b its
  // baseNormal(): the cosine and the terminator factor included, where
  // BSDF::eval returns f alone. Exactly 0 where that product is 0.
  GMANColor eval(GMANVector const& wi) const;

  // BSDF::pdf(wo, wi), bit for bit.
  RtFloat pdf(GMANVector const& wi) const;

  // The draw BSDF::sample(wo, u1, u2) makes: the same wi, pdf, isDelta and
  // lobeIndex, failing exactly where that call fails. The weight is
  // f * |n_s . wi| * gman::bumpShadowing(n_b, n_s, wi) / pdf for every draw,
  // f and pdf being that call's, so a path's throughput multiplies by weight
  // whatever lobe drew. A delta draw's f is its branch coefficient over
  // |n_s . wi| and its pdf the branch's probability: a lone dielectric's
  // reflection branch weighs its reflection weight, not that times F, and its
  // transmission branch weighs transmitWeight * (eta_o / eta_i)^2.
  //
  // etaScale is the factor a path multiplies its eta scale by, the radiance
  // scale Russian roulette weighs the throughput with: for a delta draw from a
  // dielectric lobe whose wo . n_b and wi . n_b differ in sign, eta^2 when
  // wo . n_b is positive and 1 / eta^2 when it is not, eta being the lobe's;
  // 1 for every other draw.
  BSDFDraw sample(RtFloat u1, RtFloat u2) const;

private:
  friend class BSDF;

  BSDFView(std::array<Lobe, kMaxLobes> const& frozenLobes, std::size_t frozenCount, GMANVector const& frozenBaseNormal,
           Outgoing const& frozenOutgoing, TangentFrame const& frozenNormalFrame,
           std::array<LobeTerms, kMaxLobes> const& frozenTerms);

  std::array<Lobe, kMaxLobes> lobes;
  std::size_t count;
  GMANVector base;
  Outgoing outgoing;
  TangentFrame normalFrame;
  std::array<LobeTerms, kMaxLobes> terms;
  LobeSelection selection;
};

// A built closure. BSDF summarizes it and lets a caller inspect it, and
// toward() freezes it toward one wo as a BSDFView. The constructor and adders
// below build one in place, as BSDFBuilder does, and eval, pdf and sample
// scatter for a pair of directions, answering f alone.
class GMAN_EXPORT BSDF {
public:
  static constexpr std::size_t kMaxLobes = gman::kMaxLobes;
  // Below this, GGX is a mirror in effect, the perfect-specular lobe's
  // territory; addGGX raises a lower alpha to it.
  static constexpr RtFloat kMinGGXAlpha = 0.01f;

  // Build a closure: the constructor, then one adder per lobe. A closure
  // holds at most kMaxLobes lobes.

  // Normalizes shadingNormal; every lobe measures its angles against it.
  explicit BSDF(GMANVector const& shadingNormal);

  // A two-sided Lambert lobe: reflectance / pi wherever wo and wi lie
  // strictly on one side of the normal. Each channel of reflectance clamps
  // to [0, 1], a NaN channel to 0, so the lobe creates no energy. Past
  // kMaxLobes, throws GMANError(RIE_LIMIT) and leaves the closure unchanged.
  void addLambert(GMANColor const& reflectance);

  // A diffuse transmission lobe: f = transmittance / pi wherever wo and wi
  // lie strictly on opposite sides of the normal, 0 elsewhere, sampled by
  // cosine on the side opposite wo. Each channel of transmittance clamps to
  // [0, 1], a NaN channel to 0, as addLambert's reflectance does. Past
  // kMaxLobes, throws GMANError(RIE_LIMIT) and the closure is unchanged.
  void addDiffuseTransmission(GMANColor const& transmittance);

  // A two-sided, height-correlated Smith GGX reflection lobe, sampled by
  // visible normals. reflectance clamps as addLambert's does. alpha bounds
  // to [kMinGGXAlpha, 1], a NaN mapped to kMinGGXAlpha. Past kMaxLobes,
  // throws GMANError(RIE_LIMIT) and leaves the closure unchanged.
  void addGGX(GMANColor const& reflectance, RtFloat alpha);

  // A two-sided perfect mirror reflection, wi = 2(wo . n)n - wo, no
  // Fresnel factor. reflectance clamps as addLambert's does. Past
  // kMaxLobes, throws GMANError(RIE_LIMIT) and leaves the closure
  // unchanged.
  void addMirror(GMANColor const& reflectance);

  // A glossy coat over every lobe added before it: a two-sided GGX
  // reflection of width alpha weighted by F, the unpolarized Fresnel
  // reflectance of an interface from index 1 into eta at |wo . n|, n the
  // shadingNormal. f is tint * F * g, g being the f of a GGX lobe of weight 1
  // at the same wo, wi and alpha. At eta 1.5, F is 0.04 facing the surface and
  // 1 at grazing incidence. The coat reflects at most tint * F of the light
  // and lets the rest through to the lobes added before it, so it scales
  // their f by 1 - tint * F per channel in eval and in every draw sample()
  // reports, a delta draw's included. Lobes added after the coat are not
  // scaled. A closure whose lobes beneath the coat reflect and transmit at
  // most 1 therefore returns at most 1. A coat does not enter rhoD, tauD or
  // shadowTransmittance. tint clamps as addLambert's reflectance does, alpha
  // as addGGX's and eta as addDielectric's. Past kMaxLobes, throws
  // GMANError(RIE_LIMIT) and the closure is unchanged.
  void addCoat(GMANColor const& tint, RtFloat alpha, RtFloat eta);

  // A smooth dielectric interface: the closure's normal faces the side of
  // index 1, eta the relative index of the side behind it. Reflects with
  // Fresnel probability F and transmits with 1 - F, both delta branches.
  // reflectWeight scales the reflection branch, a draw's coefficient
  // reflectWeight * F, and transmitWeight the transmission branch, a draw's
  // coefficient transmitWeight * (1 - F) * (eta_o / eta_i)^2, eta_o the
  // index on wo's side and eta_i the index on wi's side, so f * |cos(theta_i)|
  // can exceed transmitWeight: leaving a glass interface of index 1.5 at
  // transmitWeight 1, it reaches 2.16. Each weight clamps as addLambert's
  // reflectance does; eta clamps to [0.01, 100], a NaN, zero or negative eta
  // stored as 1, an index-matched interface that transmits straight through.
  // Past kMaxLobes, throws GMANError(RIE_LIMIT) and leaves the closure
  // unchanged.
  void addDielectric(GMANColor const& reflectWeight, GMANColor const& transmitWeight, RtFloat eta);

  // addDielectric(weight, weight, eta): one weight for both branches.
  void addDielectric(GMANColor const& weight, RtFloat eta);

  // Scatter with a closure, for a renderer that samples: eval and pdf answer
  // for a given wi, sample draws one, and shadingNormal is the normal whose
  // |wi . n| weights a sample.

  // The sum of every lobe's f, each lobe's scaled by 1 - tint * F of every
  // coat added after it: f alone, without the cosine or the terminator
  // factor.
  GMANColor eval(GMANVector const& wo, GMANVector const& wi) const;

  // The mixture sum of p_i * pdf_i, p_i being the probability sample()
  // picks lobe i.
  RtFloat pdf(GMANVector const& wo, GMANVector const& wi) const;

  // Picks lobe i with probability p_i, proportional to the mean of its weight's
  // channels, by u1; a coat's mean is scaled by its F at wo, and a dielectric
  // lobe's share is the mean of its reflection weight's and its transmission
  // weight's channel means, so it is pickable while either weight is nonzero.
  // Remaps u1 into [0, 1) within lobe i's share and draws wi from lobe i with
  // (u1, u2). A non-delta lobe reports f = eval(wo, wi) and pdf = pdf(wo, wi)
  // at that wi. A delta lobe (mirror or dielectric) reports pdf equal to p_i
  // times its branch's own probability, and its coefficient over |cos(theta_i)|
  // as f, with isDelta true; see this header's own comment for what that asks
  // of an integrator. A draw fails for an empty or all-black closure, a wo in
  // the tangent plane, a reflection landing off wo's side, a transmission
  // landing off the far side, a dielectric draw into a branch whose weight is
  // black, or a wi whose cos(theta_i) is 0. A coat draws as a GGX lobe of its
  // alpha does, with a selection weight equal to the mean of its tint's
  // channels times its F at wo. A coat added after a delta lobe scales that
  // draw's f by 1 - tint * F.
  BSDFSample sample(GMANVector const& wo, RtFloat u1, RtFloat u2) const;

  // The normal every lobe measures its angles against, the constructor's
  // argument normalized. An integrator weights a sample by |wi . n| of this
  // normal, not of the geometry's.
  GMANVector const& shadingNormal() const { return normal; }

  // The surface's own normal at the hit, which a bent shadingNormal() is
  // judged against: gman::bumpShadowing's terminator factor and the side a
  // transmission leaves on measure it. The constructor and
  // BSDFBuilder::build() set it to shadingNormal(), so a closure built by
  // hand has a terminator factor of exactly 1; gman::bsdf sets it to the hit's
  // normal, as given.
  GMANVector const& baseNormal() const { return base; }

  // Summarize a closure with answers that need no sampling: the diffuse
  // reflectance a radiosity pass or a guide recording reads, and the
  // transmittances a shadow ray and a radiosity pass use. A coat does not
  // enter any of them, since its F needs a wo and these queries have no wo
  // parameter.

  // The sum of the Lambert lobes' weights alone, unclamped: the closure's
  // diffuse reflectance, with a glossy lobe's and a diffuse transmission
  // lobe's contribution excluded. Each channel is at most 1 when the
  // Lambert weights sum to at most 1 per channel.
  GMANColor rhoD() const;

  // The closure's straight-through thin transmittance along a unit
  // direction w: the sum over its dielectric lobes of transmitWeight *
  // (1 - F), F evaluated as though w always enters from index 1 into that
  // lobe's eta, at |w . shadingNormal|, regardless of which side w arrives
  // from; a dielectric's reflectWeight carries no light through it.
  // A caller attenuates a shadow ray crossing a surface of coverage Os by
  // (1 - Os) + Os * T, T this query. Unclamped; |w . shadingNormal| == 0
  // answers black.
  GMANColor shadowTransmittance(GMANVector const& w) const;

  // The sum of the diffuse transmission lobes' weights alone, unclamped: the
  // fraction of the light arriving on one side that exits the other side
  // diffusely, a dielectric's straight-through transmission excluded. Black
  // when the closure has no diffuse transmission lobe. Each channel is at
  // most 1 when those weights sum to at most 1 per channel. A caller
  // that lets a shadow ray carry that light past a surface of coverage Os
  // attenuates the ray by (1 - Os) + Os * (T + D), T being
  // shadowTransmittance and D this query.
  GMANColor tauD() const;

  // Inspect a closure's lobes, in the order the adders added them.

  std::size_t lobeCount() const;
  // index < lobeCount() is a precondition, checked by assert.
  Lobe const& lobe(std::size_t index) const;

  // A copy of this closure whose baseNormal() is baseNormal, stored as given,
  // unnormalized, since gman::bumpShadowing normalizes its arguments itself.
  // This closure is unchanged.
  BSDF withBaseNormal(GMANVector const& baseNormal) const;

  // The closure frozen toward wo, a unit vector pointing away from the
  // surface: everything that depends on wo alone is computed here, once, and
  // the view scatters with it.
  BSDFView toward(GMANVector const& wo) const;

private:
  friend class BSDFBuilder;

  BSDF(GMANVector const& unitNormal, std::array<Lobe, kMaxLobes> const& built, std::size_t builtCount);

  GMANVector normal;
  GMANVector base;
  std::array<Lobe, kMaxLobes> lobes{};
  std::size_t count = 0;
};

// Builds a closure: the constructor takes the shading normal, each adder
// stores one lobe and build() returns the BSDF. The adders clamp their
// arguments, and refuse a lobe past BSDF::kMaxLobes, exactly as BSDF's own
// adders do. build() is const, so a builder can be reused: a closure already
// built never changes, whatever the builder adds afterward.
class GMAN_EXPORT BSDFBuilder {
public:
  // Normalizes shadingNormal; every lobe measures its angles against it.
  explicit BSDFBuilder(GMANVector const& shadingNormal);

  // Each adder answers as the BSDF adder of its name: the same lobe, the same
  // clamps and, past BSDF::kMaxLobes, GMANError(RIE_LIMIT) with the builder
  // unchanged.
  void addLambert(GMANColor const& reflectance);
  void addDiffuseTransmission(GMANColor const& transmittance);
  void addGGX(GMANColor const& reflectance, RtFloat alpha);
  void addMirror(GMANColor const& reflectance);
  void addCoat(GMANColor const& tint, RtFloat alpha, RtFloat eta);
  void addDielectric(GMANColor const& reflectWeight, GMANColor const& transmitWeight, RtFloat eta);
  void addDielectric(GMANColor const& weight, RtFloat eta);

  // The closure of the lobes added so far, in the order added.
  BSDF build() const;

private:
  GMANVector normal;
  std::array<Lobe, kMaxLobes> lobes{};
  std::size_t count = 0;
};

} // namespace gman
