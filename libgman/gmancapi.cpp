/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
 *
 * Author: John Cairns <john@2ad.com>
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

#include <exception>
#include <format>
#include <new>
#include <optional>
#include <string>
#include <vector>

#include <stdarg.h>

#include "gman/export.h"
#include "gmancontext.h"
#include "gmanerror.h"
#include "gmanrenderman.h"
#include "ri.h"

namespace {

// An ellipsis Ri* call's optional token/value pairs, owned by value. parms
// is as long as tokens.
struct Arguments {
  std::vector<RtToken> tokens;
  std::vector<RtPointer> parms;

  RtInt n() const { return static_cast<RtInt>(tokens.size()); }
};

// Walks args exactly once, reading RtToken/RtPointer pairs until RI_NULL.
// The caller's va_list is consumed by this single pass; it must not be read
// again. Running out of memory is reported as RIE_NOMEM, naming request, and
// yields no result; nothing is thrown.
std::optional<Arguments> collectArguments(va_list args, char const* request) noexcept {
  auto a = Arguments{};
  try {
    auto t = va_arg(args, RtToken);
    while (t != RI_NULL) {
      a.tokens.push_back(t);
      a.parms.push_back(va_arg(args, RtPointer));
      t = va_arg(args, RtToken);
    }
  } catch (std::bad_alloc const&) {
    const auto message = std::format("{}: out of memory reading its parameter list", request);
    auto error = GMANError(RIE_NOMEM, RIE_ERROR, message.c_str());
    GMANHandleError(error);
    return std::nullopt;
  }
  return a;
}

// Reports the exception being handled, when it is not a GMANError, through
// the error handler, naming request; none may cross the C ABI. Call only from
// a catch block. std::bad_alloc is RIE_NOMEM, anything else RIE_BUG.
void reportException(char const* request) {
  try {
    throw;
  } catch (std::bad_alloc const&) {
    const auto message = std::format("{}: out of memory", request);
    auto error = GMANError(RIE_NOMEM, RIE_ERROR, message.c_str());
    GMANHandleError(error);
  } catch (std::exception const& e) {
    const auto message = std::format("{}: {}", request, e.what());
    auto error = GMANError(RIE_BUG, RIE_SEVERE, message.c_str());
    GMANHandleError(error);
  } catch (...) {
    const auto message = std::format("{}: unknown exception", request);
    auto error = GMANError(RIE_BUG, RIE_SEVERE, message.c_str());
    GMANHandleError(error);
  }
}

} // namespace

// Several RI requests end in an RtFloat before the ellipsis, and RtFloat is
// subject to default argument promotion. Changing those signatures would
// change the published RI C API, so the diagnostic is suppressed rather than
// the interface bent around it. Every current ABI ignores va_start's second
// argument, and C++26 drops it entirely.
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic ignored "-Wvarargs"
#endif

/*
 * RenderMan C API General functions
 *
 */

/* The context handler */
static gman::Context context;

/* Pass all C API functions through the instantiation of
 * the C++ API
 */

// Standard filters are global functions (not provided by C++ object)
// find them in gmanfilters.cpp

// Standard error handlers are global functions (not provided by C++ object)
// find them in gmanerror.cpp

extern "C" RtContextHandle RiGetContext(RtVoid) {
  try {
    return context.getContext();
  } catch (GMANError& error) {
    GMANHandleError(error);
    return nullptr;
  } catch (...) {
    reportException("RiGetContext");
    return nullptr;
  }
};

extern "C" RtVoid RiContext(RtContextHandle ch) {
  try {
    context.switchTo(ch);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiContext");
  }
};

//
extern "C" RtToken RiDeclare(char* name, char* declaration) {
  try {
    return context.current().RiDeclare(name, declaration);
  } catch (GMANError& error) {
    GMANHandleError(error);
    return RI_NULL;
  } catch (...) {
    reportException("RiDeclare");
    return RI_NULL;
  }
};

//
extern "C" RtVoid RiBegin(RtToken name) {
  try {
    context.beginContext(name);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiBegin");
  }
}

//
extern "C" RtVoid RiEnd(RtVoid) {
  try {
    context.current().RiEnd();
    context.removeCurrent();
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiEnd");
  }
}

//
extern "C" RtVoid RiFrameBegin(RtInt frame) {
  try {
    context.current().RiFrameBegin(frame);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiFrameBegin");
  }
};

//
extern "C" RtVoid RiFrameEnd(RtVoid) {
  try {
    context.current().RiFrameEnd();
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiFrameEnd");
  }
};

//
extern "C" RtVoid RiWorldBegin(RtVoid) {
  try {
    context.current().RiWorldBegin();
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiWorldBegin");
  }
};

//
extern "C" RtVoid RiWorldEnd(RtVoid) {
  try {
    context.current().RiWorldEnd();
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiWorldEnd");
  }
};

/* Global Options */
extern "C" RtVoid RiFormat(RtInt xres, RtInt yres, RtFloat aspect) {
  try {
    context.current().RiFormat(xres, yres, aspect);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiFormat");
  }
};

extern "C" RtVoid RiFrameAspectRatio(RtFloat aspect) {
  try {
    context.current().RiFrameAspectRatio(aspect);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiFrameAspectRatio");
  }
};

extern "C" RtVoid RiScreenWindow(RtFloat left, RtFloat right, RtFloat bot, RtFloat top) {
  try {
    context.current().RiScreenWindow(left, right, bot, top);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiScreenWindow");
  }
};

extern "C" RtVoid RiCropWindow(RtFloat xmin, RtFloat xmax, RtFloat ymin, RtFloat ymax) {
  try {
    context.current().RiCropWindow(xmin, xmax, ymin, ymax);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiCropWindow");
  }
};

extern "C" RtVoid RiProjection(RtToken name, ...) {
  va_list args;
  va_start(args, name);
  auto a = collectArguments(args, "RiProjection");
  va_end(args);
  if (!a) {
    return;
  }

  RiProjectionV(name, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiProjectionV(RtToken name, RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiProjectionV(name, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiProjectionV");
  }
};

extern "C" RtVoid RiClipping(RtFloat hither, RtFloat yon) {
  try {
    context.current().RiClipping(hither, yon);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiClipping");
  }
};

extern "C" RtVoid RiDepthOfField(RtFloat fstop, RtFloat focallength, RtFloat focaldistance) {
  try {
    context.current().RiDepthOfField(fstop, focallength, focaldistance);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiDepthOfField");
  }
};

extern "C" RtVoid RiShutter(RtFloat min, RtFloat max) {
  try {
    context.current().RiShutter(min, max);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiShutter");
  }
};

extern "C" RtVoid RiPixelVariance(RtFloat variation) {
  try {
    context.current().RiPixelVariance(variation);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiPixelVariance");
  }
};

extern "C" RtVoid RiPixelSamples(RtFloat xsamples, RtFloat ysamples) {
  try {
    context.current().RiPixelSamples(xsamples, ysamples);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiPixelSamples");
  }
};

extern "C" RtVoid RiPixelFilter(RtFilterFunc filterfunc, RtFloat xwidth, RtFloat ywidth) {
  try {
    context.current().RiPixelFilter(filterfunc, xwidth, ywidth);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiPixelFilter");
  }
};

extern "C" RtVoid RiExposure(RtFloat gain, RtFloat gamma) {
  try {
    context.current().RiExposure(gain, gamma);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiExposure");
  }
};

extern "C" RtVoid RiImager(RtToken name, ...) {
  va_list args;
  va_start(args, name);
  auto a = collectArguments(args, "RiImager");
  va_end(args);
  if (!a) {
    return;
  }

  RiImagerV(name, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiImagerV(RtToken name, RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiImagerV(name, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiImagerV");
  }
};

extern "C" RtVoid RiQuantize(RtToken type, RtInt one, RtInt min, RtInt max, RtFloat ampl) {
  try {
    context.current().RiQuantize(type, one, min, max, ampl);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiQuantize");
  }
};

extern "C" RtVoid RiDisplay(char* name, RtToken type, RtToken mode, ...) {
  va_list args;
  va_start(args, mode);
  auto a = collectArguments(args, "RiDisplay");
  va_end(args);
  if (!a) {
    return;
  }

  RiDisplayV(name, type, mode, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiDisplayV(char* name, RtToken type, RtToken mode, RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiDisplayV(name, type, mode, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiDisplayV");
  }
};

/* Settings for Hidden Surface removal -- If renderer uses it */

extern "C" RtVoid RiHider(RtToken type, ...) {
  va_list args;
  va_start(args, type);
  auto a = collectArguments(args, "RiHider");
  va_end(args);
  if (!a) {
    return;
  }

  RiHiderV(type, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiHiderV(RtToken type, RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiHiderV(type, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiHiderV");
  }
};

extern "C" RtVoid RiColorSamples(RtInt n, RtFloat nRGB[], RtFloat RGBn[]) {
  try {
    context.current().RiColorSamples(n, nRGB, RGBn);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiColorSamples");
  }
};

extern "C" RtVoid RiRelativeDetail(RtFloat relativedetail) {
  try {
    context.current().RiRelativeDetail(relativedetail);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiRelativeDetail");
  }
};

extern "C" RtVoid RiOption(RtToken name, ...) {
  va_list args;
  va_start(args, name);
  auto a = collectArguments(args, "RiOption");
  va_end(args);
  if (!a) {
    return;
  }

  RiOptionV(name, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiOptionV(RtToken name, RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiOptionV(name, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiOptionV");
  }
};

extern "C" RtVoid RiAttributeBegin(RtVoid) {
  try {
    context.current().RiAttributeBegin();
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiAttributeBegin");
  }
};

extern "C" RtVoid RiAttributeEnd(RtVoid) {
  try {
    context.current().RiAttributeEnd();
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiAttributeEnd");
  }
};

/* Attributes */
extern "C" RtVoid RiColor(RtColor color) {
  try {
    context.current().RiColor(color);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiColor");
  }
};

extern "C" RtVoid RiOpacity(RtColor color) {
  try {
    context.current().RiOpacity(color);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiOpacity");
  }
};

extern "C" RtVoid RiTextureCoordinates(RtFloat s1, RtFloat t1, RtFloat s2, RtFloat t2, RtFloat s3, RtFloat t3,
                                       RtFloat s4, RtFloat t4) {
  try {
    context.current().RiTextureCoordinates(s1, t1, s2, t2, s3, t3, s4, t4);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiTextureCoordinates");
  }
};

extern "C" RtLightHandle RiLightSource(RtToken name, ...) {
  va_list args;
  va_start(args, name);
  auto a = collectArguments(args, "RiLightSource");
  va_end(args);
  if (!a) {
    return nullptr;
  }

  return RiLightSourceV(name, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtLightHandle RiLightSourceV(RtToken name, RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    return context.current().RiLightSourceV(name, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
    return nullptr;
  } catch (...) {
    reportException("RiLightSourceV");
    return nullptr;
  }
};

extern "C" RtLightHandle RiAreaLightSource(RtToken name, ...) {
  va_list args;
  va_start(args, name);
  auto a = collectArguments(args, "RiAreaLightSource");
  va_end(args);
  if (!a) {
    return nullptr;
  }

  return RiAreaLightSourceV(name, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtLightHandle RiAreaLightSourceV(RtToken name, RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    return context.current().RiAreaLightSourceV(name, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
    return nullptr;
  } catch (...) {
    reportException("RiAreaLightSourceV");
    return nullptr;
  }
};

extern "C" GMAN_EXPORT RtVoid RiIlluminate(RtLightHandle light, RtBoolean onoff) {
  try {
    context.current().RiIlluminate(light, onoff);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiIlluminate");
  }
};
extern "C" RtVoid RiSurface(RtToken name, ...) {
  va_list args;
  va_start(args, name);
  auto a = collectArguments(args, "RiSurface");
  va_end(args);
  if (!a) {
    return;
  }

  RiSurfaceV(name, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiSurfaceV(RtToken name, RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiSurfaceV(name, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiSurfaceV");
  }
};

extern "C" RtVoid RiAtmosphere(RtToken name, ...) {
  va_list args;
  va_start(args, name);
  auto a = collectArguments(args, "RiAtmosphere");
  va_end(args);
  if (!a) {
    return;
  }

  RiAtmosphereV(name, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiAtmosphereV(RtToken name, RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiAtmosphereV(name, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiAtmosphereV");
  }
};

extern "C" RtVoid RiInterior(RtToken name, ...) {
  va_list args;
  va_start(args, name);
  auto a = collectArguments(args, "RiInterior");
  va_end(args);
  if (!a) {
    return;
  }

  RiInteriorV(name, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiInteriorV(RtToken name, RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiInteriorV(name, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiInteriorV");
  }
};

extern "C" RtVoid RiExterior(RtToken name, ...) {
  va_list args;
  va_start(args, name);
  auto a = collectArguments(args, "RiExterior");
  va_end(args);
  if (!a) {
    return;
  }

  RiExteriorV(name, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiExteriorV(RtToken name, RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiExteriorV(name, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiExteriorV");
  }
};

extern "C" RtVoid RiShadingRate(RtFloat size) {
  try {
    context.current().RiShadingRate(size);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiShadingRate");
  }
};

extern "C" RtVoid RiShadingInterpolation(RtToken type) {
  try {
    context.current().RiShadingInterpolation(type);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiShadingInterpolation");
  }
};

extern "C" RtVoid RiMatte(RtBoolean onoff) {
  try {
    context.current().RiMatte(onoff);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiMatte");
  }
};

extern "C" RtVoid RiBound(RtBound b) {
  try {
    context.current().RiBound(b);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiBound");
  }
};

extern "C" RtVoid RiDetail(RtBound b) {
  try {
    context.current().RiDetail(b);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiDetail");
  }
};

extern "C" RtVoid RiDetailRange(RtFloat minvis, RtFloat lowtran, RtFloat uptran, RtFloat maxvis) {
  try {
    context.current().RiDetailRange(minvis, lowtran, uptran, maxvis);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiDetailRange");
  }
};

extern "C" RtVoid RiGeometricApproximation(RtToken type, RtFloat value) {
  try {
    context.current().RiGeometricApproximation(type, value);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiGeometricApproximation");
  }
};

extern "C" RtVoid RiOrientation(RtToken orientation) {
  try {
    context.current().RiOrientation(orientation);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiOrientation");
  }
};

extern "C" RtVoid RiReverseOrientation(RtVoid) {
  try {
    context.current().RiReverseOrientation();
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiReverseOrientation");
  }
};

extern "C" RtVoid RiSides(RtInt sides) {
  try {
    context.current().RiSides(sides);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiSides");
  }
};

/* Transformations */
extern "C" RtVoid RiIdentity(RtVoid) {
  try {
    context.current().RiIdentity();
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiIdentity");
  }
};

extern "C" RtVoid RiTransform(RtMatrix transform) {
  try {
    context.current().RiTransform(transform);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiTransform");
  }
};

extern "C" RtVoid RiConcatTransform(RtMatrix transform) {
  try {
    context.current().RiConcatTransform(transform);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiConcatTransform");
  }
};

extern "C" RtVoid RiPerspective(RtFloat fov) {
  try {
    context.current().RiPerspective(fov);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiPerspective");
  }
};

extern "C" RtVoid RiTranslate(RtFloat dx, RtFloat dy, RtFloat dz) {
  try {
    context.current().RiTranslate(dx, dy, dz);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiTranslate");
  }
};

extern "C" RtVoid RiRotate(RtFloat angle, RtFloat dx, RtFloat dy, RtFloat dz) {
  try {
    context.current().RiRotate(angle, dx, dy, dz);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiRotate");
  }
};

extern "C" RtVoid RiScale(RtFloat sx, RtFloat sy, RtFloat sz) {
  try {
    context.current().RiScale(sx, sy, sz);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiScale");
  }
};

extern "C" RtVoid RiSkew(RtFloat angle, RtFloat dx1, RtFloat dy1, RtFloat dz1, RtFloat dx2, RtFloat dy2, RtFloat dz2) {

  try {
    context.current().RiSkew(angle, dx1, dy1, dz1, dx2, dy2, dz2);

  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiSkew");
  }
};

extern "C" RtVoid RiDeformation(RtToken name, ...) {
  va_list args;
  va_start(args, name);
  auto a = collectArguments(args, "RiDeformation");
  va_end(args);
  if (!a) {
    return;
  }

  RiDeformationV(name, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiDeformationV(RtToken name, RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiDeformationV(name, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiDeformationV");
  }
};

extern "C" RtVoid RiDisplacement(RtToken name, ...) {
  va_list args;
  va_start(args, name);
  auto a = collectArguments(args, "RiDisplacement");
  va_end(args);
  if (!a) {
    return;
  }

  RiDisplacementV(name, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiDisplacementV(RtToken name, RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiDisplacementV(name, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiDisplacementV");
  }
};

extern "C" RtVoid RiCoordinateSystem(RtToken space) {
  try {
    context.current().RiCoordinateSystem(space); /* The final frontier */
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiCoordinateSystem");
  }
};

extern "C" RtVoid RiCoordSysTransform(RtToken space) {
  try {
    context.current().RiCoordSysTransform(space);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiCoordSysTransform");
  }
};

/* Spatial transformation of a list of points */
extern "C" RtPoint* RiTransformPoints(RtToken fromspace, RtToken tospace, RtInt n, RtPoint points[]) {
  try {
    return context.current().RiTransformPoints(fromspace, tospace, n, points);
  } catch (GMANError& error) {
    GMANHandleError(error);
    return nullptr;
  } catch (...) {
    reportException("RiTransformPoints");
    return nullptr;
  }
};

extern "C" RtVoid RiTransformBegin(RtVoid) {
  try {
    context.current().RiTransformBegin();
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiTransformBegin");
  }
};

extern "C" GMAN_EXPORT RtVoid RiTransformEnd(RtVoid) {
  try {
    context.current().RiTransformEnd();
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiTransformEnd");
  }
};

extern "C" RtVoid RiAttribute(RtToken name, ...) {
  va_list args;
  va_start(args, name);
  auto a = collectArguments(args, "RiAttribute");
  va_end(args);
  if (!a) {
    return;
  }

  RiAttributeV(name, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiAttributeV(RtToken name, RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiAttributeV(name, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiAttributeV");
  }
};

/* Primitives */
extern "C" RtVoid RiPolygon(RtInt nverts, ...) {
  va_list args;
  va_start(args, nverts);
  auto a = collectArguments(args, "RiPolygon");
  va_end(args);
  if (!a) {
    return;
  }

  RiPolygonV(nverts, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiPolygonV(RtInt nverts, RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiPolygonV(nverts, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiPolygonV");
  }
};

extern "C" RtVoid RiGeneralPolygon(RtInt nloops, RtInt nverts[], ...) {
  va_list args;
  va_start(args, nverts);
  auto a = collectArguments(args, "RiGeneralPolygon");
  va_end(args);
  if (!a) {
    return;
  }

  RiGeneralPolygonV(nloops, nverts, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiGeneralPolygonV(RtInt nloops, RtInt nverts[], RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiGeneralPolygonV(nloops, nverts, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiGeneralPolygonV");
  }
};

extern "C" RtVoid RiPointsPolygons(RtInt npolys, RtInt nverts[], RtInt verts[], ...) {
  va_list args;
  va_start(args, verts);
  auto a = collectArguments(args, "RiPointsPolygons");
  va_end(args);
  if (!a) {
    return;
  }

  RiPointsPolygonsV(npolys, nverts, verts, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiPointsPolygonsV(RtInt npolys, RtInt nverts[], RtInt verts[], RtInt n, RtToken tokens[],
                                    RtPointer parms[]) {
  try {
    context.current().RiPointsPolygonsV(npolys, nverts, verts, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiPointsPolygonsV");
  }
};

extern "C" RtVoid RiPointsGeneralPolygons(RtInt npolys, RtInt nloops[], RtInt nverts[], RtInt verts[], ...) {
  va_list args;
  va_start(args, verts);
  auto a = collectArguments(args, "RiPointsGeneralPolygons");
  va_end(args);
  if (!a) {
    return;
  }

  RiPointsGeneralPolygonsV(npolys, nloops, nverts, verts, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiPointsGeneralPolygonsV(RtInt npolys, RtInt nloops[], RtInt nverts[], RtInt verts[], RtInt n,
                                           RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiPointsGeneralPolygonsV(npolys, nloops, nverts, verts, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiPointsGeneralPolygonsV");
  }
};

extern "C" RtVoid RiBasis(RtBasis ubasis, RtInt ustep, RtBasis vbasis, RtInt vstep) {
  try {
    context.current().RiBasis(ubasis, ustep, vbasis, vstep);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiBasis");
  }
};

extern "C" RtVoid RiPatch(RtToken type, ...) {
  va_list args;
  va_start(args, type);
  auto a = collectArguments(args, "RiPatch");
  va_end(args);
  if (!a) {
    return;
  }

  RiPatchV(type, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiPatchV(RtToken type, RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiPatchV(type, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiPatchV");
  }
};

extern "C" RtVoid RiPatchMesh(RtToken type, RtInt nu, RtToken uwrap, RtInt nv, RtToken vwrap, ...) {
  va_list args;
  va_start(args, vwrap);
  auto a = collectArguments(args, "RiPatchMesh");
  va_end(args);
  if (!a) {
    return;
  }

  RiPatchMeshV(type, nu, uwrap, nv, vwrap, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiPatchMeshV(RtToken type, RtInt nu, RtToken uwrap, RtInt nv, RtToken vwrap, RtInt n,
                               RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiPatchMeshV(type, nu, uwrap, nv, vwrap, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiPatchMeshV");
  }
};

extern "C" RtVoid RiNuPatch(RtInt nu, RtInt uorder, RtFloat uknot[], RtFloat umin, RtFloat umax, RtInt nv, RtInt vorder,
                            RtFloat vknot[], RtFloat vmin, RtFloat vmax, ...) {
  va_list args;
  va_start(args, vmax);
  auto a = collectArguments(args, "RiNuPatch");
  va_end(args);
  if (!a) {
    return;
  }

  RiNuPatchV(nu, uorder, uknot, umin, umax, nv, vorder, vknot, vmin, vmax, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiNuPatchV(RtInt nu, RtInt uorder, RtFloat uknot[], RtFloat umin, RtFloat umax, RtInt nv,
                             RtInt vorder, RtFloat vknot[], RtFloat vmin, RtFloat vmax, RtInt n, RtToken tokens[],
                             RtPointer parms[]) {
  try {
    context.current().RiNuPatchV(nu, uorder, uknot, umin, umax, nv, vorder, vknot, vmin, vmax, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiNuPatchV");
  }
};

extern "C" RtVoid RiTrimCurve(RtInt nloops, RtInt ncurves[], RtInt order[], RtFloat knot[], RtFloat min[],
                              RtFloat max[], RtInt n[], RtFloat u[], RtFloat v[], RtFloat w[]) {
  try {
    context.current().RiTrimCurve(nloops, ncurves, order, knot, min, max, n, u, v, w);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiTrimCurve");
  }
};

/* Whew! */
/* Whew!  -- lots of typing here !! */
/* Whew! */

extern "C" RtVoid RiSphere(RtFloat radius, RtFloat zmin, RtFloat zmax, RtFloat tmax, ...) {
  va_list args;
  va_start(args, tmax);
  auto a = collectArguments(args, "RiSphere");
  va_end(args);
  if (!a) {
    return;
  }

  RiSphereV(radius, zmin, zmax, tmax, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiSphereV(RtFloat radius, RtFloat zmin, RtFloat zmax, RtFloat tmax, RtInt n, RtToken tokens[],
                            RtPointer parms[]) {

  try {
    context.current().RiSphereV(radius, zmin, zmax, tmax, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiSphereV");
  }
};

extern "C" RtVoid RiCone(RtFloat height, RtFloat radius, RtFloat tmax, ...) {
  va_list args;
  va_start(args, tmax);
  auto a = collectArguments(args, "RiCone");
  va_end(args);
  if (!a) {
    return;
  }

  RiConeV(height, radius, tmax, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiConeV(RtFloat height, RtFloat radius, RtFloat tmax, RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiConeV(height, radius, tmax, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiConeV");
  }
};

extern "C" RtVoid RiCylinder(RtFloat radius, RtFloat zmin, RtFloat zmax, RtFloat tmax, ...) {
  va_list args;
  va_start(args, tmax);
  auto a = collectArguments(args, "RiCylinder");
  va_end(args);
  if (!a) {
    return;
  }

  RiCylinderV(radius, zmin, zmax, tmax, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiCylinderV(RtFloat radius, RtFloat zmin, RtFloat zmax, RtFloat tmax, RtInt n, RtToken tokens[],
                              RtPointer parms[]) {
  try {
    context.current().RiCylinderV(radius, zmin, zmax, tmax, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiCylinderV");
  }
};

extern "C" RtVoid RiHyperboloid(RtPoint point1, RtPoint point2, RtFloat tmax, ...) {
  va_list args;
  va_start(args, tmax);
  auto a = collectArguments(args, "RiHyperboloid");
  va_end(args);
  if (!a) {
    return;
  }

  RiHyperboloidV(point1, point2, tmax, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiHyperboloidV(RtPoint point1, RtPoint point2, RtFloat tmax, RtInt n, RtToken tokens[],
                                 RtPointer parms[]) {
  try {
    context.current().RiHyperboloidV(point1, point2, tmax, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiHyperboloidV");
  }
};

extern "C" RtVoid RiParaboloid(RtFloat rmax, RtFloat zmin, RtFloat zmax, RtFloat tmax, ...) {
  va_list args;
  va_start(args, tmax);
  auto a = collectArguments(args, "RiParaboloid");
  va_end(args);
  if (!a) {
    return;
  }

  RiParaboloidV(rmax, zmin, zmax, tmax, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiParaboloidV(RtFloat rmax, RtFloat zmin, RtFloat zmax, RtFloat tmax, RtInt n, RtToken tokens[],
                                RtPointer parms[]) {
  try {
    context.current().RiParaboloidV(rmax, zmin, zmax, tmax, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiParaboloidV");
  }
};

extern "C" RtVoid RiDisk(RtFloat height, RtFloat radius, RtFloat tmax, ...) {
  va_list args;
  va_start(args, tmax);
  auto a = collectArguments(args, "RiDisk");
  va_end(args);
  if (!a) {
    return;
  }

  RiDiskV(height, radius, tmax, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiDiskV(RtFloat height, RtFloat radius, RtFloat tmax, RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiDiskV(height, radius, tmax, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiDiskV");
  }
};

extern "C" RtVoid RiTorus(RtFloat majrad, RtFloat minrad, RtFloat phimin, RtFloat phimax, RtFloat tmax, ...) {
  va_list args;
  va_start(args, tmax);
  auto a = collectArguments(args, "RiTorus");
  va_end(args);
  if (!a) {
    return;
  }

  RiTorusV(majrad, minrad, phimin, phimax, tmax, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiTorusV(RtFloat majrad, RtFloat minrad, RtFloat phimin, RtFloat phimax, RtFloat tmax, RtInt n,
                           RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiTorusV(majrad, minrad, phimin, phimax, tmax, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiTorusV");
  }
};

extern "C" RtVoid RiBlobby(RtInt nleaf, RtInt ncode, RtInt code[], RtInt nflt, RtFloat flt[], RtInt nstr, RtToken str[],
                           ...) {
  va_list args;
  va_start(args, str);
  auto a = collectArguments(args, "RiBlobby");
  va_end(args);
  if (!a) {
    return;
  }

  RiBlobbyV(nleaf, ncode, code, nflt, flt, nstr, str, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiBlobbyV(RtInt nleaf, RtInt ncode, RtInt code[], RtInt nflt, RtFloat flt[], RtInt nstr,
                            RtToken str[], RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiBlobbyV(nleaf, ncode, code, nflt, flt, nstr, str, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiBlobbyV");
  }
}

extern "C" RtVoid RiPoints(RtInt npoints, ...) {
  va_list args;
  va_start(args, npoints);
  auto a = collectArguments(args, "RiPoints");
  va_end(args);
  if (!a) {
    return;
  }

  RiPointsV(npoints, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiPointsV(RtInt npoints, RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiPointsV(npoints, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiPointsV");
  }
}

extern "C" RtVoid RiCurves(RtToken type, RtInt ncurves, RtInt nvertices[], RtToken wrap, ...) {
  va_list args;
  va_start(args, wrap);
  auto a = collectArguments(args, "RiCurves");
  va_end(args);
  if (!a) {
    return;
  }

  RiCurvesV(type, ncurves, nvertices, wrap, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiCurvesV(RtToken type, RtInt ncurves, RtInt nvertices[], RtToken wrap, RtInt n, RtToken tokens[],
                            RtPointer parms[]) {
  try {
    context.current().RiCurvesV(type, ncurves, nvertices, wrap, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiCurvesV");
  }
}

extern "C" RtVoid RiSubdivisionMesh(RtToken mask, RtInt nf, RtInt nverts[], RtInt verts[], RtInt ntags, RtToken tags[],
                                    RtInt numargs[], RtInt intargs[], RtFloat floatargs[], ...) {
  va_list args;
  va_start(args, floatargs);
  auto a = collectArguments(args, "RiSubdivisionMesh");
  va_end(args);
  if (!a) {
    return;
  }

  RiSubdivisionMeshV(mask, nf, nverts, verts, ntags, tags, numargs, intargs, floatargs, a->n(), a->tokens.data(),
                     a->parms.data());
};

extern "C" RtVoid RiSubdivisionMeshV(RtToken mask, RtInt nf, RtInt nverts[], RtInt verts[], RtInt ntags, RtToken tags[],
                                     RtInt numargs[], RtInt intargs[], RtFloat floatargs[], RtInt n, RtToken tokens[],
                                     RtPointer parms[]) {
  try {
    context.current().RiSubdivisionMeshV(mask, nf, nverts, verts, ntags, tags, numargs, intargs, floatargs, n, tokens,
                                         parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiSubdivisionMeshV");
  }
}

extern "C" RtVoid RiProcedural(RtPointer data, RtBound bound, RtVoid (*subdivfunc)(RtPointer, RtFloat),
                               RtVoid (*freefunc)(RtPointer)) {
  try {
    context.current().RiProcedural(data, bound, subdivfunc, freefunc);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiProcedural");
  }
}
extern "C" RtVoid RiGeometry(RtToken type, ...) {
  va_list args;
  va_start(args, type);
  auto a = collectArguments(args, "RiGeometry");
  va_end(args);
  if (!a) {
    return;
  }

  RiGeometryV(type, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiGeometryV(RtToken type, RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiGeometryV(type, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiGeometryV");
  }
};

/* Solid */
extern "C" RtVoid RiSolidBegin(RtToken operation) {
  try {
    context.current().RiSolidBegin(operation);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiSolidBegin");
  }
};

extern "C" RtVoid RiSolidEnd(RtVoid) {
  try {
    context.current().RiSolidEnd();
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiSolidEnd");
  }
};

/* Retained geometry */
extern "C" RtObjectHandle RiObjectBegin(RtVoid) {
  try {
    return context.current().RiObjectBegin();
  } catch (GMANError& error) {
    GMANHandleError(error);
    return nullptr;
  } catch (...) {
    reportException("RiObjectBegin");
    return nullptr;
  }
};

extern "C" RtVoid RiObjectEnd(RtVoid) {
  try {
    context.current().RiObjectEnd();
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiObjectEnd");
  }
};

extern "C" RtVoid RiObjectInstance(RtObjectHandle handle) {
  try {
    context.current().RiObjectInstance(handle);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiObjectInstance");
  }
};

/* Motion */
extern "C" RtVoid RiMotionBegin(RtInt n, ...) {
  try {
    auto times = std::vector<RtFloat>(n);

    va_list args;
    va_start(args, n);
    for (auto i = 0; i < n; i++) {
      // some compilers promote RtFloat to double for va_arg
      // therefore ask for double and not RtFloat
      times[i] = va_arg(args, double);
    }
    va_end(args);

    RiMotionBeginV(n, times.data());
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiMotionBegin");
  }
};

extern "C" RtVoid RiMotionBeginV(RtInt n, RtFloat times[]) {
  try {
    context.current().RiMotionBeginV(n, times);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiMotionBeginV");
  }
};

extern "C" RtVoid RiMotionEnd(RtVoid) {
  try {
    context.current().RiMotionEnd();
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiMotionEnd");
  }
};

/* Texture */
extern "C" RtVoid RiMakeTexture(char* pic, char* tex, RtToken swrap, RtToken twrap, RtFilterFunc filterfunc,
                                RtFloat swidth, RtFloat twidth, ...) {
  va_list args;
  va_start(args, twidth);
  auto a = collectArguments(args, "RiMakeTexture");
  va_end(args);
  if (!a) {
    return;
  }

  RiMakeTextureV(pic, tex, swrap, twrap, filterfunc, swidth, twidth, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiMakeTextureV(char* pic, char* tex, RtToken swrap, RtToken twrap, RtFilterFunc filterfunc,
                                 RtFloat swidth, RtFloat twidth, RtInt n, RtToken tokens[], RtPointer parms[]) {

  try {
    context.current().RiMakeTextureV(pic, tex, swrap, twrap, filterfunc, swidth, twidth, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiMakeTextureV");
  }
};

extern "C" RtVoid RiMakeBump(char* pic, char* tex, RtToken swrap, RtToken twrap, RtFilterFunc filterfunc,
                             RtFloat swidth, RtFloat twidth, ...) {
  va_list args;
  va_start(args, twidth);
  auto a = collectArguments(args, "RiMakeBump");
  va_end(args);
  if (!a) {
    return;
  }

  RiMakeBumpV(pic, tex, swrap, twrap, filterfunc, swidth, twidth, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiMakeBumpV(char* pic, char* tex, RtToken swrap, RtToken twrap, RtFilterFunc filterfunc,
                              RtFloat swidth, RtFloat twidth, RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiMakeBumpV(pic, tex, swrap, twrap, filterfunc, swidth, twidth, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiMakeBumpV");
  }
};

extern "C" RtVoid RiMakeLatLongEnvironment(char* pic, char* tex, RtFilterFunc filterfunc, RtFloat swidth,
                                           RtFloat twidth, ...) {
  va_list args;
  va_start(args, twidth);
  auto a = collectArguments(args, "RiMakeLatLongEnvironment");
  va_end(args);
  if (!a) {
    return;
  }

  RiMakeLatLongEnvironmentV(pic, tex, filterfunc, swidth, twidth, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiMakeLatLongEnvironmentV(char* pic, char* tex, RtFilterFunc filterfunc, RtFloat swidth,
                                            RtFloat twidth, RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiMakeLatLongEnvironmentV(pic, tex, filterfunc, swidth, twidth, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiMakeLatLongEnvironmentV");
  }
};

extern "C" RtVoid RiMakeCubeFaceEnvironment(char* px, char* nx, char* py, char* ny, char* pz, char* nz, char* tex,
                                            RtFloat fov, RtFilterFunc filterfunc, RtFloat swidth, RtFloat ywidth, ...) {
  va_list args;
  va_start(args, ywidth);
  auto a = collectArguments(args, "RiMakeCubeFaceEnvironment");
  va_end(args);
  if (!a) {
    return;
  }

  RiMakeCubeFaceEnvironmentV(px, nx, py, ny, pz, nz, tex, fov, filterfunc, swidth, ywidth, a->n(), a->tokens.data(),
                             a->parms.data());
};

extern "C" RtVoid RiMakeCubeFaceEnvironmentV(char* px, char* nx, char* py, char* ny, char* pz, char* nz, char* tex,
                                             RtFloat fov, RtFilterFunc filterfunc, RtFloat swidth, RtFloat ywidth,
                                             RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiMakeCubeFaceEnvironmentV(px, nx, py, ny, pz, nz, tex, fov, filterfunc, swidth, ywidth, n,
                                                 tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiMakeCubeFaceEnvironmentV");
  }
};

extern "C" RtVoid RiMakeShadow(char* pic, char* tex, ...) {
  va_list args;
  va_start(args, tex);
  auto a = collectArguments(args, "RiMakeShadow");
  va_end(args);
  if (!a) {
    return;
  }

  RiMakeShadowV(pic, tex, a->n(), a->tokens.data(), a->parms.data());
};

extern "C" RtVoid RiMakeShadowV(char* pic, char* tex, RtInt n, RtToken tokens[], RtPointer parms[]) {
  try {
    context.current().RiMakeShadowV(pic, tex, n, tokens, parms);
  } catch (GMANError& error) {
    GMANHandleError(error);
  } catch (...) {
    reportException("RiMakeShadowV");
  }
};

/* Error handler */
extern "C" RtVoid RiErrorHandler(RtErrorHandler handler) { GMANErrorHandler = handler; }

/* Whew! */

/* ... cheesh, glad to be finished typing this module ...
 * ... talk about repetition
 */
