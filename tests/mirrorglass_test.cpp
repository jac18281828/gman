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
 * Mirror and glass, loaded exactly as defaultSurfaceShader() loads
 * matte -- a real .so, not mirror.cpp/glass.cpp compiled
 * directly into this binary, since both define extern "C"
 * GMANGetLoadableInfo/GMANLoadShader at global scope and linking both would
 * be a duplicate-symbol error.
 *
 * Every hand-computed reflected/refracted direction below is worked out
 * independently -- the reflect/refract formulas re-derived inline, not by
 * calling GMANReflect/GMANRefract/GMANSurfaceEnv::reflect/refract again --
 * so a shared sign bug in both the shader and this test cannot cancel out
 * (see the "swap reflect's sign" mutation below).
 *
 * A vertex env, with no tracer, surfaceMagnitude 0 and dPdu zero, is what a
 * renderer that traces no rays shades: glass shows what stands behind it and
 * mirror reads as shinymetal.
 */

#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <string>

#include "check.h"
#include "gmanbsdf.h"
#include "gmandictionary.h"
#include "gmanlightsourcemgr.h"
#include "gmanloadable.h"
#include "gmanloadableshader.h"
#include "gmanparameterlist.h"
#include "gmanshaderenvironment.h"
#include "gmanshading.h"
#include "gmansurfaceshader.h"
#include "gmantexture.h"
#include "gmantrace.h"
#include "gmanvector.h"
#include "ri.h"

namespace {

constexpr RtFloat kTol = (RtFloat)1.0e-4;
constexpr RtFloat kDegToRad = (RtFloat)(std::numbers::pi / 180.0);
constexpr RtFloat kGlassIor = 1.5f;

struct GlassSettings {
  RtFloat eta;
  RtFloat kr;
  RtFloat kt;
};

struct ClampCase {
  RtFloat input;
  RtFloat expected;
};

const auto kNaN = std::nanf("");
const auto kInfinity = std::numeric_limits<RtFloat>::infinity();

const ClampCase kScaleCases[] = {{2.0f, 1.0f}, {-1.0f, 0.0f}, {kNaN, 0.0f}};
const ClampCase kEtaCases[] = {{0.0f, kGlassIor},      {-2.0f, kGlassIor}, {kNaN, kGlassIor},
                               {kInfinity, kGlassIor}, {1000.0f, 100.0f},  {0.001f, 0.01f}};

GlassSettings const kDefaultSettings = {kGlassIor, 1.0f, 1.0f};

// The unpolarized Fresnel reflectance from outside a dielectric of index
// kGlassIor, at degrees of incidence.
RtFloat handReflectance(RtFloat degrees) {
  const auto radians = static_cast<double>(degrees) * std::numbers::pi / 180.0;
  const auto index = static_cast<double>(kGlassIor);
  const auto cosI = std::cos(radians);
  const auto sinT = std::sin(radians) / index;
  const auto cosT = std::sqrt(1.0 - sinT * sinT);
  const auto perpendicular = (cosI - index * cosT) / (cosI + index * cosT);
  const auto parallel = (index * cosI - cosT) / (index * cosI + cosT);
  return static_cast<RtFloat>((perpendicular * perpendicular + parallel * parallel) / 2.0);
}

// The direction degrees from +z toward +x.
GMANVector tilted(RtFloat degrees) {
  const auto radians = degrees * kDegToRad;
  return GMANVector(std::sin(radians), 0.0f, std::cos(radians));
}

GMANLight ambientLight(GMANColor const& colour) {
  return GMANLight(GMAN_LIGHT_AMBIENT, colour, GMANPoint(), GMANVector());
}

// A distant light arriving from towardLight.
GMANLight distantLight(GMANVector const& towardLight, GMANColor const& colour) {
  return GMANLight(GMAN_LIGHT_DISTANT, colour, GMANPoint(), -towardLight);
}

bool near(RtFloat a, RtFloat b, RtFloat tol) { return std::fabs(a - b) <= tol; }

bool vectorNear(GMANVector const& a, GMANVector const& b, RtFloat tol) {
  return near(a.getX(), b.getX(), tol) && near(a.getY(), b.getY(), tol) && near(a.getZ(), b.getZ(), tol);
}

bool colorNear(GMANColor const& a, GMANColor const& b, RtFloat tol) {
  return near(a.getRed(), b.getRed(), tol) && near(a.getGreen(), b.getGreen(), tol) &&
         near(a.getBlue(), b.getBlue(), tol);
}

bool colorExactly(GMANColor const& a, GMANColor const& b) {
  return a.getRed() == b.getRed() && a.getGreen() == b.getGreen() && a.getBlue() == b.getBlue();
}

GMANVector obliqueDirection(RtFloat degrees) {
  const auto radians = degrees * kDegToRad;
  return GMANVector(std::sin(radians), (RtFloat)0.0, -std::cos(radians));
}

// The reflect/refract formulas, re-derived here rather than reached
// through GMANReflect/GMANRefract -- see this file's own header comment.
GMANVector handReflect(GMANVector const& i, GMANVector const& n) {
  const auto c = i.dot(n);
  return GMANVector(i.getX() - n.getX() * 2.0f * c, i.getY() - n.getY() * 2.0f * c, i.getZ() - n.getZ() * 2.0f * c);
}

GMANVector handRefract(GMANVector const& i, GMANVector const& n, RtFloat eta) {
  const auto c = i.dot(n);
  const auto k = 1.0f - eta * eta * (1.0f - c * c);
  if (k < 0.0f) {
    return GMANVector(0.0f, 0.0f, 0.0f);
  }
  const auto factor = eta * c + std::sqrt(k);
  return GMANVector(i.getX() * eta - n.getX() * factor, i.getY() * eta - n.getY() * factor,
                    i.getZ() * eta - n.getZ() * factor);
}

// The faceforward formula, re-derived independently for the same reason.
GMANVector handFaceforward(GMANVector const& n, GMANVector const& i, GMANVector const& nr) {
  return (nr.dot(i) < 0.0f) ? n : GMANVector(-n.getX(), -n.getY(), -n.getZ());
}

GMANParameterList krParams(RtFloat kr) {
  static auto dictionary = GMANDictionary();
  RtToken tokens[1] = {RI_KR};
  RtPointer parms[1] = {&kr};
  return GMANParameterList(dictionary, 1, tokens, parms);
}

// Surface "glass" "float eta" [eta] "Kr" [kr] "float Kt" [kt]'s own parameter list.
GMANParameterList glassParams(GlassSettings const& settings) {
  static auto dictionary = GMANDictionary();
  auto eta = settings.eta;
  auto kr = settings.kr;
  auto kt = settings.kt;
  RtToken tokens[3] = {"float eta", RI_KR, "float Kt"};
  RtPointer parms[3] = {&eta, &kr, &kt};
  return GMANParameterList(dictionary, 3, tokens, parms);
}

// Records its own last P/R/Ng and weight and always returns a fixed colour.
class FixedAnswerTracer : public gman::Tracer {
public:
  explicit FixedAnswerTracer(GMANColor answer) : answer_(answer) {}
  GMANColor trace(GMANPoint const& P, GMANVector const& R, GMANVector const& Ng, RtFloat /*surfaceMagnitude*/,
                  GMANColor const& weight) const override {
    lastP_ = P;
    lastR_ = R;
    lastNg_ = Ng;
    lastWeight_ = weight;
    ++callCount_;
    return answer_;
  }
  int callCount() const { return callCount_; }
  GMANVector const& lastR() const { return lastR_; }
  GMANColor const& lastWeight() const { return lastWeight_; }

private:
  GMANColor answer_;
  mutable int callCount_ = 0;
  mutable GMANPoint lastP_;
  mutable GMANVector lastR_;
  mutable GMANVector lastNg_;
  mutable GMANColor lastWeight_;
};

// Records two distinct calls' own P/R/Ng and weight and answers a distinct fixed
// colour for each, by call order -- glass's own trace(Rr) then trace(Rt).
class TwoAnswerTracer : public gman::Tracer {
public:
  struct Record {
    GMANPoint P;
    GMANVector R;
    GMANVector Ng;
    GMANColor weight;
  };

  TwoAnswerTracer(GMANColor first, GMANColor second) : first_(first), second_(second) {}

  GMANColor trace(GMANPoint const& P, GMANVector const& R, GMANVector const& Ng, RtFloat /*surfaceMagnitude*/,
                  GMANColor const& weight) const override {
    auto& record = (callCount_ == 0) ? recordFirst_ : recordSecond_;
    record.P = P;
    record.R = R;
    record.Ng = Ng;
    record.weight = weight;
    const auto answer = (callCount_ == 0) ? first_ : second_;
    ++callCount_;
    return answer;
  }

  int callCount() const { return callCount_; }
  Record const& recordFirst() const { return recordFirst_; }
  Record const& recordSecond() const { return recordSecond_; }

private:
  GMANColor first_;
  GMANColor second_;
  mutable int callCount_ = 0;
  mutable Record recordFirst_;
  mutable Record recordSecond_;
};

// Bound only to the outer gman::shade call in checkMirrorReentrant: its
// one trace() call recurses once more through gman::shade with the inner
// Appearance, terminating at terminatingTracer -- a second, non-recursing
// Tracer.
class ReenteringMirrorTracer : public gman::Tracer {
public:
  ReenteringMirrorTracer(gman::Appearance const& innerAppearance, gman::SurfacePoint const& innerPoint,
                         GMANMatrix4 const& cameraToWorld, gman::Tracer const& terminatingTracer)
      : innerAppearance_(innerAppearance), innerPoint_(innerPoint), cameraToWorld_(cameraToWorld),
        terminatingTracer_(terminatingTracer) {}

  GMANColor trace(GMANPoint const& /*P*/, GMANVector const& /*R*/, GMANVector const& /*Ng*/,
                  RtFloat /*surfaceMagnitude*/, GMANColor const& /*weight*/) const override {
    const auto inner = gman::shade(innerAppearance_, innerPoint_, cameraToWorld_, nullptr, &terminatingTracer_);
    return inner.Ci;
  }

private:
  gman::Appearance const& innerAppearance_;
  gman::SurfacePoint const& innerPoint_;
  GMANMatrix4 const& cameraToWorld_;
  gman::Tracer const& terminatingTracer_;
};

// Bound only to the outer gman::shade call in checkGlassReentrant: both of
// its two trace() calls (Rr then Rt) recurse into their own inner
// SurfacePoint and their own terminating Tracer.
class ReenteringGlassTracer : public gman::Tracer {
public:
  ReenteringGlassTracer(gman::Appearance const& innerAppearance, gman::SurfacePoint const& innerPointA,
                        gman::Tracer const& terminatingA, gman::SurfacePoint const& innerPointB,
                        gman::Tracer const& terminatingB, GMANMatrix4 const& cameraToWorld)
      : innerAppearance_(innerAppearance), innerPointA_(innerPointA), terminatingA_(terminatingA),
        innerPointB_(innerPointB), terminatingB_(terminatingB), cameraToWorld_(cameraToWorld) {}

  GMANColor trace(GMANPoint const& /*P*/, GMANVector const& /*R*/, GMANVector const& /*Ng*/,
                  RtFloat /*surfaceMagnitude*/, GMANColor const& /*weight*/) const override {
    if (callCount_ == 0) {
      ++callCount_;
      return gman::shade(innerAppearance_, innerPointA_, cameraToWorld_, nullptr, &terminatingA_).Ci;
    }
    ++callCount_;
    return gman::shade(innerAppearance_, innerPointB_, cameraToWorld_, nullptr, &terminatingB_).Ci;
  }

  int callCount() const { return callCount_; }

private:
  gman::Appearance const& innerAppearance_;
  gman::SurfacePoint const& innerPointA_;
  gman::Tracer const& terminatingA_;
  gman::SurfacePoint const& innerPointB_;
  gman::Tracer const& terminatingB_;
  GMANMatrix4 const& cameraToWorld_;
  mutable int callCount_ = 0;
};

// Check D.1: mirror's Ci at a non-normal incidence equals Os*Cs*Kr times
// the recording tracer's return, for the hand-computed reflected
// direction, at Kr's default (1) and at a non-default value -- two
// instances, one per Kr, since Kr binds once, at construction.
void checkMirrorCi(std::string const& mirrorPath) {
  auto se = GMANSurfaceEnv();
  se.Os = GMANColor(1.0f, 1.0f, 1.0f);
  se.Cs = GMANColor(0.4f, 0.6f, 0.8f);
  se.P = GMANPoint(0.0f, 0.0f, 0.0f);
  se.N = GMANNormal(0.0f, 0.0f, 1.0f);
  se.Ng = GMANNormal(0.0f, 0.0f, 1.0f);
  se.I = obliqueDirection(25.0f);

  auto tracer = FixedAnswerTracer(GMANColor(0.2f, 0.3f, 0.4f));
  se.tracer = &tracer;

  const auto n = GMANVector(se.N.getX(), se.N.getY(), se.N.getZ());
  const auto ng = GMANVector(se.Ng.getX(), se.Ng.getY(), se.Ng.getZ());
  const auto nf = handFaceforward(n, se.I, ng);
  const auto expectedR = handReflect(se.I, nf);

  auto textures = gman::TextureRegistry();
  auto defaultLoader = GMANLoadableShader(mirrorPath.c_str(), GMANParameterList(), textures);
  const auto ciDefault = defaultLoader.getSurface()->computeCi(se);
  const auto wantDefault =
      GMANColor(se.Os.getRed() * se.Cs.getRed() * 1.0f * 0.2f, se.Os.getGreen() * se.Cs.getGreen() * 1.0f * 0.3f,
                se.Os.getBlue() * se.Cs.getBlue() * 1.0f * 0.4f);
  check(colorNear(ciDefault, wantDefault, kTol), "D.1: mirror's Ci at default Kr equals Os*Cs*Kr*trace()");
  check(tracer.callCount() == 1, "D.1: mirror calls trace() exactly once");
  check(vectorNear(tracer.lastR(), expectedR, kTol), "D.1: mirror traces the hand-computed reflected direction");

  const auto nonDefaultKr = RtFloat{0.4f};
  auto nonDefaultLoader = GMANLoadableShader(mirrorPath.c_str(), krParams(nonDefaultKr), textures);
  const auto ciNonDefault = nonDefaultLoader.getSurface()->computeCi(se);
  const auto wantNonDefault = GMANColor(se.Os.getRed() * se.Cs.getRed() * nonDefaultKr * 0.2f,
                                        se.Os.getGreen() * se.Cs.getGreen() * nonDefaultKr * 0.3f,
                                        se.Os.getBlue() * se.Cs.getBlue() * nonDefaultKr * 0.4f);
  check(colorNear(ciNonDefault, wantNonDefault, kTol), "D.1: mirror's Ci at a non-default Kr equals Os*Cs*Kr*trace()");
}

// Check D.2: glass's Ci, entering and exiting, both with hand-computed
// expected directions, both scaled by Os alone (no Cs factor).
void checkGlassCi(std::string const& glassPath) {
  auto textures = gman::TextureRegistry();
  auto loader = GMANLoadableShader(glassPath.c_str(), GMANParameterList(), textures);
  auto const* glassShader = loader.getSurface();

  const auto N = GMANNormal(0.0f, 0.0f, 1.0f);
  const auto Ng = GMANNormal(0.0f, 0.0f, 1.0f);
  const auto n = GMANVector(0.0f, 0.0f, 1.0f);
  const auto ng = GMANVector(0.0f, 0.0f, 1.0f);
  const auto ior = RtFloat{1.5f};

  // ---- entering: Ng . I < 0, eta = 1/ior, Nf == N ----
  {
    auto se = GMANSurfaceEnv();
    se.Os = GMANColor(1.0f, 1.0f, 1.0f);
    se.P = GMANPoint(0.0f, 0.0f, 0.0f);
    se.N = N;
    se.Ng = Ng;
    se.I = obliqueDirection(20.0f); // (sin20, 0, -cos20): Ng.I < 0

    auto tracer = TwoAnswerTracer(GMANColor(0.3f, 0.4f, 0.5f), GMANColor(0.6f, 0.1f, 0.2f));
    se.tracer = &tracer;

    const auto eta = 1.0f / ior;
    const auto nf = handFaceforward(n, se.I, ng);
    const auto rr = handReflect(se.I, nf);
    const auto rt = handRefract(se.I, nf, eta);
    auto kr = RtFloat{0};
    auto kt = RtFloat{0};
    se.fresnel(se.I, nf, eta, kr, kt);

    const auto ci = glassShader->computeCi(se);
    const auto want = GMANColor(se.Os.getRed() * (kr * 0.3f + kt * 0.6f), se.Os.getGreen() * (kr * 0.4f + kt * 0.1f),
                                se.Os.getBlue() * (kr * 0.5f + kt * 0.2f));
    check(colorNear(ci, want, kTol), "D.2 entering: glass's Ci equals Os*(kr*trace(Rr) + kt*trace(Rt))");
    check(vectorNear(tracer.recordFirst().R, rr, kTol), "D.2 entering: glass traces the hand-computed Rr first");
    check(vectorNear(tracer.recordSecond().R, rt, kTol), "D.2 entering: glass traces the hand-computed Rt second");
  }

  // ---- exiting: Ng . I >= 0, eta = ior, Nf == -N -- catches a shader
  // that always uses raw N, or one that always uses eta = 1/ior ----
  {
    auto se = GMANSurfaceEnv();
    se.Os = GMANColor(1.0f, 1.0f, 1.0f);
    se.P = GMANPoint(0.0f, 0.0f, 0.0f);
    se.N = N;
    se.Ng = Ng;
    const auto radians = 20.0f * kDegToRad;
    se.I = GMANVector(std::sin(radians), 0.0f, std::cos(radians)); // Ng.I >= 0

    auto tracer = TwoAnswerTracer(GMANColor(0.3f, 0.4f, 0.5f), GMANColor(0.6f, 0.1f, 0.2f));
    se.tracer = &tracer;

    const auto eta = ior;
    const auto nf = handFaceforward(n, se.I, ng); // == -n here
    const auto rr = handReflect(se.I, nf);
    const auto rt = handRefract(se.I, nf, eta);
    auto kr = RtFloat{0};
    auto kt = RtFloat{0};
    se.fresnel(se.I, nf, eta, kr, kt);

    const auto ci = glassShader->computeCi(se);
    const auto want = GMANColor(se.Os.getRed() * (kr * 0.3f + kt * 0.6f), se.Os.getGreen() * (kr * 0.4f + kt * 0.1f),
                                se.Os.getBlue() * (kr * 0.5f + kt * 0.2f));
    check(colorNear(ci, want, kTol), "D.2 exiting: glass's Ci equals Os*(kr*trace(Rr) + kt*trace(Rt))");
    check(vectorNear(tracer.recordFirst().R, rr, kTol), "D.2 exiting: glass traces the hand-computed Rr first");
    check(vectorNear(tracer.recordSecond().R, rt, kTol), "D.2 exiting: glass traces the hand-computed Rt second");
  }
}

// A surface point with N = Ng = +z and a ray degrees off Ng, entering
// (Ng . I < 0) or exiting, for the parameter checks below.
GMANSurfaceEnv glassEnv(RtFloat degrees, bool entering) {
  auto se = GMANSurfaceEnv();
  se.Os = GMANColor(1.0f, 1.0f, 1.0f);
  se.P = GMANPoint(0.0f, 0.0f, 0.0f);
  se.N = GMANNormal(0.0f, 0.0f, 1.0f);
  se.Ng = GMANNormal(0.0f, 0.0f, 1.0f);
  if (entering) {
    se.I = obliqueDirection(degrees);
    return se;
  }
  const auto radians = degrees * kDegToRad;
  se.I = GMANVector(std::sin(radians), 0.0f, std::cos(radians));
  return se;
}

// Check D.1b: each ray's weight is the factor on its colour, with Os clamped to
// [0, 1], channel by channel: Os*Cs*Kr for mirror, Os*Kr*kr and Os*Kt*kt for
// glass's reflected and refracted rays.
void checkTraceWeights(std::string const& mirrorPath, std::string const& glassPath) {
  const auto os = GMANColor(2.0f, 0.6f, 0.3f);
  const auto clamped = GMANColor(1.0f, 0.6f, 0.3f);
  const auto cs = GMANColor(0.4f, 0.6f, 0.8f);
  const auto mirrorKr = RtFloat{0.4f};
  auto textures = gman::TextureRegistry();

  auto se = glassEnv(20.0f, true);
  se.Os = os;
  se.Cs = cs;
  auto mirrorTracer = FixedAnswerTracer(GMANColor(0.2f, 0.3f, 0.4f));
  se.tracer = &mirrorTracer;
  auto mirrorLoader = GMANLoadableShader(mirrorPath.c_str(), krParams(mirrorKr), textures);
  mirrorLoader.getSurface()->computeCi(se);
  check(colorNear(mirrorTracer.lastWeight(), clamped * cs * mirrorKr, kTol), "D.1b: mirror's ray weighs Os*Cs*Kr");

  const auto settings = GlassSettings{kGlassIor, 0.3f, 0.6f};
  auto glassTracer = TwoAnswerTracer(GMANColor(0.3f, 0.4f, 0.5f), GMANColor(0.6f, 0.1f, 0.2f));
  se.tracer = &glassTracer;
  auto kr = RtFloat{0};
  auto kt = RtFloat{0};
  const auto nf = GMANVector(0.0f, 0.0f, 1.0f);
  se.fresnel(se.I, nf, 1.0f / kGlassIor, kr, kt);
  auto glassLoader = GMANLoadableShader(glassPath.c_str(), glassParams(settings), textures);
  glassLoader.getSurface()->computeCi(se);
  check(colorNear(glassTracer.recordFirst().weight, clamped * (settings.kr * kr), kTol),
        "D.1b: glass's reflected ray weighs Os*Kr*kr");
  check(colorNear(glassTracer.recordSecond().weight, clamped * (settings.kt * kt), kTol),
        "D.1b: glass's refracted ray weighs Os*Kt*kt");
}

// Check D.2b: glass loaded with given computes Ci as
// Os * (Kr * kr * trace(Rr) + Kt * kt * trace(Rt)) with the sanitized
// wanted settings, tracing the hand-computed Rr and Rt at wanted's eta, and
// its bsdf's lobe carries the same three values: one sanitized eta, Kr and
// Kt feed both renderers.
void checkGlassSettings(std::string const& glassPath, GlassSettings const& given, GlassSettings const& wanted,
                        bool entering, std::string const& name) {
  auto textures = gman::TextureRegistry();
  auto loader = GMANLoadableShader(glassPath.c_str(), glassParams(given), textures);
  auto const* glassShader = loader.getSurface();

  auto se = glassEnv(20.0f, entering);
  auto tracer = TwoAnswerTracer(GMANColor(0.3f, 0.4f, 0.5f), GMANColor(0.6f, 0.1f, 0.2f));
  se.tracer = &tracer;

  const auto n = GMANVector(0.0f, 0.0f, 1.0f);
  const auto nf = handFaceforward(n, se.I, n);
  const auto enteringEta = 1.0f / wanted.eta;
  const auto eta = entering ? enteringEta : wanted.eta;
  const auto rr = handReflect(se.I, nf);
  const auto rt = handRefract(se.I, nf, eta);
  auto kr = RtFloat{0};
  auto kt = RtFloat{0};
  se.fresnel(se.I, nf, eta, kr, kt);

  const auto ci = glassShader->computeCi(se);
  const auto want =
      GMANColor(wanted.kr * kr * 0.3f + wanted.kt * kt * 0.6f, wanted.kr * kr * 0.4f + wanted.kt * kt * 0.1f,
                wanted.kr * kr * 0.5f + wanted.kt * kt * 0.2f);
  check(colorNear(ci, want, kTol), name + ": Ci equals Os*(Kr*kr*trace(Rr) + Kt*kt*trace(Rt))");
  check(vectorNear(tracer.recordFirst().R, rr, kTol), name + ": glass traces the hand-computed Rr first");
  check(vectorNear(tracer.recordSecond().R, rt, kTol), name + ": glass traces the hand-computed Rt second");

  const auto closure = glassShader->bsdf(se);
  check(closure.lobeCount() == 1 && closure.lobe(0).eta == wanted.eta &&
            colorExactly(closure.lobe(0).weight, GMANColor(wanted.kr, wanted.kr, wanted.kr)) &&
            colorExactly(closure.lobe(0).transmitWeight, GMANColor(wanted.kt, wanted.kt, wanted.kt)),
        name + ": bsdf's lobe carries the eta, Kr and Kt computeCi used");
}

// Check D.2c: Kr 0.3, Kt 0.6 and eta 1.33 weight and bend both rays, entering
// and exiting; naming the defaults changes nothing; Kr, Kt and eta out of
// range reach computeCi and bsdf clamped, each the same value.
void checkGlassParameters(std::string const& glassPath) {
  const auto tinted = GlassSettings{1.33f, 0.3f, 0.6f};
  checkGlassSettings(glassPath, tinted, tinted, true, "D.2c entering, Kr 0.3 Kt 0.6 eta 1.33");
  checkGlassSettings(glassPath, tinted, tinted, false, "D.2c exiting, Kr 0.3 Kt 0.6 eta 1.33");
  checkGlassSettings(glassPath, kDefaultSettings, kDefaultSettings, true, "D.2c entering, defaults named");

  auto textures = gman::TextureRegistry();
  auto unnamed = GMANLoadableShader(glassPath.c_str(), GMANParameterList(), textures);
  auto named = GMANLoadableShader(glassPath.c_str(), glassParams(kDefaultSettings), textures);
  auto se = glassEnv(20.0f, true);
  auto unnamedTracer = TwoAnswerTracer(GMANColor(0.3f, 0.4f, 0.5f), GMANColor(0.6f, 0.1f, 0.2f));
  se.tracer = &unnamedTracer;
  const auto unnamedCi = unnamed.getSurface()->computeCi(se);
  auto namedTracer = TwoAnswerTracer(GMANColor(0.3f, 0.4f, 0.5f), GMANColor(0.6f, 0.1f, 0.2f));
  se.tracer = &namedTracer;
  const auto namedCi = named.getSurface()->computeCi(se);
  check(colorExactly(unnamedCi, namedCi), "D.2c: Kr 1, Kt 1 and eta 1.5 named give the unnamed Ci, exactly");

  for (auto const& scale : kScaleCases) {
    const auto input = std::to_string(scale.input);
    checkGlassSettings(glassPath, {kGlassIor, scale.input, 1.0f}, {kGlassIor, scale.expected, 1.0f}, true,
                       "D.2c entering, Kr " + input);
    checkGlassSettings(glassPath, {kGlassIor, 1.0f, scale.input}, {kGlassIor, 1.0f, scale.expected}, true,
                       "D.2c entering, Kt " + input);
  }

  for (auto const& eta : kEtaCases) {
    const auto input = std::to_string(eta.input);
    checkGlassSettings(glassPath, {eta.input, 1.0f, 1.0f}, {eta.expected, 1.0f, 1.0f}, true,
                       "D.2c entering, eta " + input);
    checkGlassSettings(glassPath, {eta.input, 1.0f, 1.0f}, {eta.expected, 1.0f, 1.0f}, false,
                       "D.2c exiting, eta " + input);
  }
}

// Check D.3b: at a TIR angle Kr scales the reflected term and Kt leaves Ci
// unchanged.
void checkGlassTIRParameters(std::string const& glassPath) {
  const auto traced = GMANColor(0.3f, 0.4f, 0.5f);
  const auto ciAt = [&](GlassSettings const& settings) {
    auto textures = gman::TextureRegistry();
    auto loader = GMANLoadableShader(glassPath.c_str(), glassParams(settings), textures);
    auto se = glassEnv(60.0f, false);
    auto tracer = TwoAnswerTracer(traced, GMANColor(0.6f, 0.1f, 0.2f));
    se.tracer = &tracer;
    return loader.getSurface()->computeCi(se);
  };

  const auto scaled = ciAt({kGlassIor, 0.3f, 0.6f});
  const auto want = GMANColor(0.3f * traced.getRed(), 0.3f * traced.getGreen(), 0.3f * traced.getBlue());
  check(colorNear(scaled, want, kTol), "D.3b: at TIR Kr 0.3 scales the reflected term, Kt 0.6 leaves it alone");
  check(colorNear(ciAt({kGlassIor, 0.3f, 1.0f}), scaled, kTol) &&
            colorNear(ciAt({kGlassIor, 0.3f, 0.0f}), scaled, kTol),
        "D.3b: at TIR Kt 0, 0.6 and 1 give the same Ci");
}

// Check D.3: glass at a TIR angle matches the reflection-only prediction
// (kr == 1), with no NaN or Inf anywhere in Ci.
void checkGlassTIR(std::string const& glassPath) {
  auto textures = gman::TextureRegistry();
  auto loader = GMANLoadableShader(glassPath.c_str(), GMANParameterList(), textures);
  auto const* glassShader = loader.getSurface();

  auto se = GMANSurfaceEnv();
  se.Os = GMANColor(1.0f, 1.0f, 1.0f);
  se.P = GMANPoint(0.0f, 0.0f, 0.0f);
  se.N = GMANNormal(0.0f, 0.0f, 1.0f);
  se.Ng = GMANNormal(0.0f, 0.0f, 1.0f);
  const auto radians = 60.0f * kDegToRad;                        // past asin(1/1.5) =~ 41.81 degrees
  se.I = GMANVector(std::sin(radians), 0.0f, std::cos(radians)); // exiting

  auto tracer = TwoAnswerTracer(GMANColor(0.3f, 0.4f, 0.5f), GMANColor(0.6f, 0.1f, 0.2f));
  se.tracer = &tracer;

  const auto ci = glassShader->computeCi(se);
  const auto want = GMANColor(0.3f, 0.4f, 0.5f); // Os * (1 * traced(Rr) + 0 * traced(Rt))
  check(colorNear(ci, want, kTol), "D.3: glass at TIR matches the reflection-only prediction");
  check(std::isfinite(ci.getRed()) && std::isfinite(ci.getGreen()) && std::isfinite(ci.getBlue()),
        "D.3: glass at TIR produces no NaN or Inf in Ci");
}

// Check D.4: both shaders' computeOi returns Os. The env's I and N are zero, so
// the untraced glass reads a grazing view, where F is 1 and Oi is Os.
void checkComputeOiUnchanged(std::string const& mirrorPath, std::string const& glassPath) {
  auto se = GMANSurfaceEnv();
  se.Os = GMANColor(0.3f, 0.6f, 0.9f);

  auto textures = gman::TextureRegistry();
  auto mirrorLoader = GMANLoadableShader(mirrorPath.c_str(), GMANParameterList(), textures);
  const auto mirrorOi = mirrorLoader.getSurface()->computeOi(se);
  check(colorExactly(mirrorOi, se.Os), "D.4: mirror's computeOi returns Os unchanged");

  auto glassLoader = GMANLoadableShader(glassPath.c_str(), GMANParameterList(), textures);
  const auto glassOi = glassLoader.getSurface()->computeOi(se);
  check(colorExactly(glassOi, se.Os), "D.4: glass's computeOi returns Os unchanged");
}

// Check D.5 (mirror): re-entrant shading through two distinct instances
// stays correct. The outer call's Ci uses the outer Kr (1), not the
// inner's (0.25): each instance's own Kr comes from its own construction,
// so nothing left to rebind can leak between them.
void checkMirrorReentrant(std::string const& mirrorPath) {
  const auto outerCs = GMANColor(0.5f, 0.25f, 0.125f);
  const auto innerCs = GMANColor(0.25f, 0.5f, 0.125f);
  const auto terminatingAnswer = GMANColor(0.5f, 0.25f, 0.5f);

  auto point = gman::SurfacePoint();
  point.P = GMANPoint(0.0f, 0.0f, 0.0f);
  point.N = GMANNormal(0.0f, 0.0f, 1.0f);
  point.Ng = GMANNormal(0.0f, 0.0f, 1.0f);
  point.I = GMANVector(0.0f, 0.0f, -1.0f);
  point.E = GMANPoint(0.0f, 0.0f, 5.0f);

  auto textures = gman::TextureRegistry();
  const auto outerLoader = std::make_shared<GMANLoadableShader>(mirrorPath.c_str(), krParams(1.0f), textures);
  const auto innerLoader = std::make_shared<GMANLoadableShader>(mirrorPath.c_str(), krParams(0.25f), textures);

  auto outerAppearance = gman::Appearance();
  outerAppearance.shader = std::shared_ptr<GMANSurfaceShader const>(outerLoader, outerLoader->getSurface());
  outerAppearance.Cs = outerCs;
  outerAppearance.Os = GMANColor(1.0f, 1.0f, 1.0f);

  auto innerAppearance = gman::Appearance();
  innerAppearance.shader = std::shared_ptr<GMANSurfaceShader const>(innerLoader, innerLoader->getSurface());
  innerAppearance.Cs = innerCs;
  innerAppearance.Os = GMANColor(1.0f, 1.0f, 1.0f);

  auto terminatingTracer = FixedAnswerTracer(terminatingAnswer);
  const auto cameraToWorld = GMANMatrix4();
  auto reenteringTracer = ReenteringMirrorTracer(innerAppearance, point, cameraToWorld, terminatingTracer);

  const auto outer = gman::shade(outerAppearance, point, cameraToWorld, nullptr, &reenteringTracer);

  // inner Ci = innerOs * innerCs * innerKr(0.25) * terminatingAnswer
  const auto innerCi = GMANColor(innerCs.getRed() * 0.25f * terminatingAnswer.getRed(),
                                 innerCs.getGreen() * 0.25f * terminatingAnswer.getGreen(),
                                 innerCs.getBlue() * 0.25f * terminatingAnswer.getBlue());
  // outer Ci = outerOs * outerCs * outerKr(1) * innerCi
  const auto wantOuterCi =
      GMANColor(outerCs.getRed() * 1.0f * innerCi.getRed(), outerCs.getGreen() * 1.0f * innerCi.getGreen(),
                outerCs.getBlue() * 1.0f * innerCi.getBlue());

  check(colorExactly(outer.Ci, wantOuterCi),
        "D.5 mirror: the outer call's Ci uses the outer Kr, not the inner's, exactly");
}

// Check D.5 (glass): re-entrant shading through one shared instance stays
// correct, both of the outer call's trace() calls recursing into their
// own inner SurfacePoint and their own terminating colour. Inner and outer
// share one instance, so this proves nothing about per-instance parameters
// the way checkMirrorReentrant's two instances do; grazing incidence at the
// outer call pins kr = 1, kt = 0 exactly, so the predicted composite is
// exactly representable.
//
// This pins only the reflected branch's own contribution to the outer
// Ci: kt == 0 makes branch B's own composite value vanish from it
// regardless of what that value is, so callCount() == 2 is this check's
// only evidence branch B's own recursion ran at all, not that its
// result combined correctly. checkMirrorReentrant and the callCount()
// == 2 assertion below are what stand in for that; a genuinely oblique
// outer angle, with both kr and kt nonzero and a tolerance instead of
// an exact match, would pin it directly.
void checkGlassReentrant(std::string const& glassPath) {
  const auto answerA = GMANColor(0.5f, 0.25f, 0.75f);     // branch A: Rr
  const auto answerB = GMANColor(0.125f, 0.625f, 0.375f); // branch B: Rt

  auto innerPointA = gman::SurfacePoint();
  innerPointA.P = GMANPoint(0.0f, 0.0f, 0.0f);
  innerPointA.N = GMANNormal(0.0f, 0.0f, 1.0f);
  innerPointA.Ng = GMANNormal(0.0f, 0.0f, 1.0f);
  innerPointA.I = GMANVector(0.0f, 0.0f, -1.0f);
  innerPointA.E = GMANPoint(0.0f, 0.0f, 5.0f);

  auto innerPointB = innerPointA;

  auto textures = gman::TextureRegistry();
  const auto loader = std::make_shared<GMANLoadableShader>(glassPath.c_str(), GMANParameterList(), textures);
  const auto glassShader = std::shared_ptr<GMANSurfaceShader const>(loader, loader->getSurface());

  auto innerAppearance = gman::Appearance();
  innerAppearance.shader = glassShader;
  innerAppearance.Os = GMANColor(1.0f, 1.0f, 1.0f);

  auto terminatingA = FixedAnswerTracer(answerA);
  auto terminatingB = FixedAnswerTracer(answerB);
  const auto cameraToWorld = GMANMatrix4();
  auto reenteringTracer =
      ReenteringGlassTracer(innerAppearance, innerPointA, terminatingA, innerPointB, terminatingB, cameraToWorld);

  auto outerAppearance = gman::Appearance();
  outerAppearance.shader = glassShader;
  outerAppearance.Os = GMANColor(1.0f, 1.0f, 1.0f);

  auto outerPoint = gman::SurfacePoint();
  outerPoint.P = GMANPoint(0.0f, 0.0f, 0.0f);
  outerPoint.N = GMANNormal(0.0f, 0.0f, 1.0f);
  outerPoint.Ng = GMANNormal(0.0f, 0.0f, 1.0f);
  outerPoint.I = GMANVector(1.0f, 0.0f, 0.0f); // grazing: Ng.I == 0
  outerPoint.E = GMANPoint(0.0f, 0.0f, 5.0f);

  const auto outer = gman::shade(outerAppearance, outerPoint, cameraToWorld, nullptr, &reenteringTracer);

  // Each inner glass call's own kr_inner + kt_inner == 1 exactly, and both
  // of its own trace() calls answer the same fixed colour regardless of
  // direction, so inner Ci == Os_inner * answer exactly, independent of
  // the inner call's own fresnel split. The outer call's own kr == 1,
  // kt == 0 (grazing), so only branch A's answer survives.
  const auto wantOuterCi = answerA;
  check(colorExactly(outer.Ci, wantOuterCi),
        "D.5 glass: the outer call's Ci combines its own kr/kt with both recursive results correctly");
  check(reenteringTracer.callCount() == 2, "D.5 glass: both of the outer call's trace() calls recursed");
}

// A vertex env with N = Ng = normal, seen along incident, of white Os and Cs.
GMANSurfaceEnv vertexEnv(GMANVector const& normal, GMANVector const& incident) {
  auto se = GMANSurfaceEnv();
  se.Os = GMANColor(1.0f, 1.0f, 1.0f);
  se.Cs = GMANColor(1.0f, 1.0f, 1.0f);
  se.P = GMANPoint(0.0f, 0.0f, 0.0f);
  se.N = GMANNormal(normal.getX(), normal.getY(), normal.getZ());
  se.Ng = se.N;
  se.I = incident;
  return se;
}

// Without a tracer glass passes Kt * (1 - F) of what stands behind it, F taken
// from outside on either side of the surface.
void checkUntracedGlassOpacity(std::string const& glassPath) {
  auto textures = gman::TextureRegistry();
  auto plain = GMANLoadableShader(glassPath.c_str(), GMANParameterList(), textures);
  auto const settings = GlassSettings{kGlassIor, 0.5f, 0.6f};
  auto scaled = GMANLoadableShader(glassPath.c_str(), glassParams(settings), textures);
  check(near(handReflectance(0.0f), 0.04f, kTol), "untraced: the head-on reflectance at index 1.5 is 0.04");

  for (const auto entering : {true, false}) {
    for (const auto degrees : {0.0f, 60.0f}) {
      const auto side = std::string(entering ? "outside" : "inside") + " at " + std::to_string(degrees);
      const auto reflectance = handReflectance(degrees);

      auto se = glassEnv(degrees, entering);
      const auto oi = plain.getSurface()->computeOi(se);
      check(colorNear(oi, GMANColor(reflectance, reflectance, reflectance), kTol),
            "untraced " + side + ": clear glass's Oi is F");

      se.Os = GMANColor(0.8f, 0.5f, 0.25f);
      const auto passed = settings.kt * (1.0f - reflectance);
      check(colorNear(scaled.getSurface()->computeOi(se), se.Os * (1.0f - passed), kTol),
            "untraced " + side + ": Oi is Os*(1 - Kt*(1 - F))");
    }
  }
}

// Under ambient light alone the colour is Os * Kr * F * ambient, and light of
// at most 1 leaves it at or below Oi.
void checkUntracedGlassAmbient(std::string const& glassPath) {
  const auto white = ambientLight(GMANColor(1.0f, 1.0f, 1.0f));
  const auto tint = GMANColor(0.9f, 0.6f, 0.3f);
  const auto tinted = ambientLight(tint);
  const auto os = GMANColor(0.8f, 0.5f, 0.25f);
  auto textures = gman::TextureRegistry();
  auto plain = GMANLoadableShader(glassPath.c_str(), GMANParameterList(), textures);
  auto const settings = GlassSettings{kGlassIor, 0.5f, 0.6f};
  auto scaled = GMANLoadableShader(glassPath.c_str(), glassParams(settings), textures);

  for (const auto entering : {true, false}) {
    for (const auto degrees : {0.0f, 30.0f, 60.0f, 80.0f, 89.0f}) {
      const auto side = std::string(entering ? "outside" : "inside") + " at " + std::to_string(degrees);
      const auto reflectance = handReflectance(degrees);

      auto se = glassEnv(degrees, entering);
      se.lights = {&white};
      const auto ci = plain.getSurface()->computeCi(se);
      const auto oi = plain.getSurface()->computeOi(se);
      check(colorNear(ci, GMANColor(reflectance, reflectance, reflectance), kTol),
            "untraced " + side + ": Ci is F under ambient light of 1");
      check(ci.getRed() <= oi.getRed() + kTol && ci.getGreen() <= oi.getGreen() + kTol &&
                ci.getBlue() <= oi.getBlue() + kTol,
            "untraced " + side + ": Ci stays at or below Oi");

      se.Os = os;
      se.lights = {&tinted};
      check(colorNear(scaled.getSurface()->computeCi(se), os * tint * (settings.kr * reflectance), kTol),
            "untraced " + side + ": Ci is Os*Kr*F*ambient");
    }
  }
}

// Under a distant light the outside face shows Os * Kr * Cl * (N . H)^100, H
// the bisector of light and view, and the inside face shows nothing.
void checkUntracedGlassHighlight(std::string const& glassPath) {
  const auto cl = GMANColor(0.9f, 0.7f, 0.5f);
  const auto os = GMANColor(0.8f, 0.5f, 0.25f);
  const auto light = distantLight(tilted(40.0f), cl);
  const auto incident = GMANVector(0.0f, 0.0f, -1.0f);
  const auto bisector = RtFloat{20.0f};
  const auto offPeak = std::pow(std::cos(5.0f * kDegToRad), 100.0f);
  check(near(offPeak, 0.683f, 1.0e-3f), "untraced: 5 degrees off the peak is 0.683 of it");

  auto textures = gman::TextureRegistry();
  for (const auto kr : {1.0f, 0.3f}) {
    auto loader = GMANLoadableShader(glassPath.c_str(), glassParams({kGlassIor, kr, 1.0f}), textures);
    const auto ciAt = [&](RtFloat degrees) {
      auto se = vertexEnv(tilted(degrees), incident);
      se.Os = os;
      se.lights = {&light};
      return loader.getSurface()->computeCi(se);
    };
    const auto name = "untraced highlight, Kr " + std::to_string(kr);
    const auto peak = os * cl * kr;
    check(colorNear(ciAt(bisector), peak, kTol), name + ": Os*Kr*Cl where the normal bisects light and view");
    check(colorNear(ciAt(bisector - 5.0f), peak * offPeak, kTol), name + ": Os*Kr*Cl*(N.H)^100 to one side");
    check(colorNear(ciAt(bisector + 5.0f), peak * offPeak, kTol), name + ": Os*Kr*Cl*(N.H)^100 to the other");
  }

  const auto behind = GMANVector(tilted(40.0f).getX(), 0.0f, -tilted(40.0f).getZ());
  const auto behindLight = distantLight(behind, cl);
  auto se = vertexEnv(GMANVector(-tilted(bisector).getX(), 0.0f, tilted(bisector).getZ()), -incident);
  se.lights = {&behindLight};
  const auto faced = GMANVector(tilted(bisector).getX(), 0.0f, -tilted(bisector).getZ());
  check(se.specular(faced, -se.I, 0.01f).getRed() > 0.5f, "untraced: the light bisects at the inside face's normal");
  auto loader = GMANLoadableShader(glassPath.c_str(), GMANParameterList(), textures);
  check(colorExactly(loader.getSurface()->computeCi(se), GMANColor(0.0f, 0.0f, 0.0f)),
        "untraced highlight: black where Ng . I > 0");
}

// Without a tracer mirror is shinymetal without a map, times Kr, and as opaque
// as Os.
void checkUntracedMirror(std::string const& mirrorPath, std::string const& shinymetalPath) {
  const auto ambient = ambientLight(GMANColor(0.2f, 0.3f, 0.4f));
  const auto distant = distantLight(tilted(45.0f), GMANColor(0.9f, 0.8f, 0.7f));
  auto textures = gman::TextureRegistry();
  auto shinymetal = GMANLoadableShader(shinymetalPath.c_str(), GMANParameterList(), textures);

  auto se = vertexEnv(tilted(0.0f), obliqueDirection(25.0f));
  se.Os = GMANColor(0.8f, 0.5f, 0.25f);
  se.Cs = GMANColor(0.4f, 0.6f, 0.8f);
  se.lights = {&ambient, &distant};
  const auto metal = shinymetal.getSurface()->computeCi(se);
  check(metal.getRed() > 0.0f && metal.getGreen() > 0.0f && metal.getBlue() > 0.0f, "untraced: shinymetal is lit");

  for (const auto kr : {1.0f, 0.4f}) {
    auto loader = GMANLoadableShader(mirrorPath.c_str(), krParams(kr), textures);
    const auto name = "untraced mirror, Kr " + std::to_string(kr);
    check(colorNear(loader.getSurface()->computeCi(se), metal * kr, kTol), name + ": Ci is Kr times shinymetal's");
    check(colorExactly(loader.getSurface()->computeOi(se), se.Os), name + ": Oi is Os");
  }
}

// A positive surfaceMagnitude, or a nonzero dPdu, marks a ray hit: with no
// tracer bound both shaders stay black and as opaque as Os.
void checkHitWithoutTracer(std::string const& mirrorPath, std::string const& glassPath) {
  const auto ambient = ambientLight(GMANColor(0.2f, 0.3f, 0.4f));
  const auto distant = distantLight(tilted(45.0f), GMANColor(0.9f, 0.8f, 0.7f));
  auto textures = gman::TextureRegistry();
  auto mirrorLoader = GMANLoadableShader(mirrorPath.c_str(), GMANParameterList(), textures);
  auto glassLoader = GMANLoadableShader(glassPath.c_str(), GMANParameterList(), textures);

  auto withMagnitude = vertexEnv(tilted(0.0f), obliqueDirection(25.0f));
  withMagnitude.surfaceMagnitude = 1.0f;
  auto withDerivative = vertexEnv(tilted(0.0f), obliqueDirection(25.0f));
  withDerivative.dPdu = GMANVector(1.0f, 0.0f, 0.0f);

  for (auto* se : {&withMagnitude, &withDerivative}) {
    se->Os = GMANColor(0.8f, 0.5f, 0.25f);
    se->lights = {&ambient, &distant};
    const auto name = std::string(se == &withMagnitude ? "a hit with a magnitude" : "a hit with a dPdu");
    for (auto const* shader : {mirrorLoader.getSurface(), glassLoader.getSurface()}) {
      const auto label = name + (shader == mirrorLoader.getSurface() ? ", mirror" : ", glass");
      check(colorExactly(shader->computeCi(*se), GMANColor(0.0f, 0.0f, 0.0f)), label + ": Ci is black");
      check(colorExactly(shader->computeOi(*se), se->Os), label + ": Oi is Os");
    }
  }
}

} // namespace

int main() {
  const auto mirrorPath = gman::pluginFileName("mirror");
  const auto glassPath = gman::pluginFileName("glass");

  checkMirrorCi(mirrorPath);
  checkTraceWeights(mirrorPath, glassPath);
  checkGlassCi(glassPath);
  checkGlassParameters(glassPath);
  checkGlassTIR(glassPath);
  checkGlassTIRParameters(glassPath);
  checkComputeOiUnchanged(mirrorPath, glassPath);
  checkMirrorReentrant(mirrorPath);
  checkGlassReentrant(glassPath);
  checkUntracedGlassOpacity(glassPath);
  checkUntracedGlassAmbient(glassPath);
  checkUntracedGlassHighlight(glassPath);
  checkUntracedMirror(mirrorPath, gman::pluginFileName("shinymetal"));
  checkHitWithoutTracer(mirrorPath, glassPath);

  return checkSummary("mirror and glass: Ci and Oi match the hand-computed predictions "
                      "and re-entrant shading through their own instances stays correct");
}
