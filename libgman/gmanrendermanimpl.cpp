/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
 *
 * Author: John Cairns <john@2ad.com>
 */

/*
 * LJL -- Added calls to graphic state manager
 */

/*
 * JAC -- REMOVED THEM!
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

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "gmanbasis.h"
#include "gmancolor.h"
#include "gmancoordinatesystems.h"
#include "gmandefaults.h"
#include "gmandictionary.h"
#include "gmanerror.h"
#include "gmanfiledrivers.h"
#include "gmangraphicstate.h"
#include "gmanimagerpass.h"
#include "gmaninlineparse.h"
#include "gmanlightsourcemgr.h"
#include "gmanloadable.h"
#include "gmanloadablerenderer.h"
#include "gmanlog.h"
#include "gmanmath.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanoutput.h"
#include "gmanowned.h"
#include "gmanparameterlist.h"
#include "gmanpixelsamples.h"
#include "gmanpoint.h"
#include "gmanpolygonmesh.h"
#include "gmanpolygonmeshfactory.h"
#include "gmanreal.h"
#include "gmanrenderer.h"
#include "gmanrendermanimpl.h"
#include "gmanshading.h"
#include "gmansubdivisionmesh.h"
#include "gmantexture.h"
#include "gmantrimcurve.h"
#include "gmanvector.h"
#include "gmanviewingsystem.h"
#include "gmanviewingsysteminputs.h"
#include "gmanworld.h"
#include "ri.h"

namespace {

// The severity of the RIE_MATH report for a Rotate axis with no direction and for a Skew axis with no direction or
// parallel to the other Skew axis. The request is ignored.
constexpr int kDegenerateAxisSeverity = RIE_ERROR;

// Option "render" "string indirect" ["<name>"]'s declaration token, type
// included: RiOptionV matches it literally, so a scene without it
// triggers no GMANParameterList construction.
constexpr char const* kIndirectPassToken = "string indirect";

// Option "radiosity" "float elementsize" ["<size>"]'s declaration
// token, matched the same literal way beside kIndirectPassToken.
constexpr char const* kElementSizeToken = "float elementsize";

// Option "pathtracer" "integer samples" ["<n>"]'s declaration token, matched
// the same literal way beside kIndirectPassToken and kElementSizeToken.
constexpr char const* kSamplesToken = "integer samples";

// The RIE_MATH report passed to the error handler for an ignored request. The message names request, gives reason
// and says the request is ignored.
void reportIgnoredDegenerateAxis(std::string_view request, std::string_view reason) {
  const auto message = std::format("{}: {}; the request is ignored.", request, reason);
  auto error = GMANError(RIE_MATH, kDegenerateAxisSeverity, message.c_str());
  GMANHandleError(error);
}

void reportUnnamableCoordinateSystem(std::string_view reason) {
  const auto message = std::format("CoordinateSystem: {}; the request is ignored.", reason);
  auto error = GMANError(RIE_BADTOKEN, RIE_WARNING, message.c_str());
  GMANHandleError(error);
}

GMANMatrix4 namedCoordinateSystem(char const* name, std::optional<GMANMatrix4> const& world,
                                  gman::CoordinateSystems const* systems) {
  if (name == nullptr) {
    throw GMANError(RIE_BADTOKEN, RIE_ERROR, "CoordSysTransform: no coordinate system name");
  }
  if (std::string_view(name) == "camera") {
    return GMANMatrix4();
  }
  if (std::string_view(name) == "world" && world) {
    return *world;
  }
  if (systems != nullptr) {
    if (const auto system = systems->find(name)) {
      return system->toCamera;
    }
  }
  throw GMANError(RIE_BADTOKEN, RIE_ERROR,
                  std::format("CoordSysTransform: unknown coordinate system \"{}\"", name).c_str());
}

// The matrix of Skew's unit axes, or empty when gman::skew throws RIE_MATH for them. Any other error propagates.
std::optional<GMANMatrix4> skewOrNone(gman::Real angle, GMANVector const& a, GMANVector const& b) {
  try {
    return gman::skew(angle, a, b);
  } catch (GMANError const& error) {
    if (error.getCode() != RIE_MATH) {
      throw;
    }
    return std::nullopt;
  }
}

// Scans an Option's (token, parm) pairs for the exact declaration token
// and, on a match, wraps that one pair in a GMANParameterList. Returns
// false and does not modify matched when the token is absent.
bool matchOptionToken(GMANDictionary& dictionary, int n, RtToken tokens[], RtPointer parms[], char const* token,
                      GMANParameterList& matched) {
  for (auto i = 0; i < n; ++i) {
    if (std::string(tokens[i]) == token) {
      matched = GMANParameterList(dictionary, 1, &tokens[i], &parms[i]);
      return true;
    }
  }
  return false;
}

// Option "render" "string indirect" ["<name>"]: stores the name, ignoring
// a parameter list lacking that exact token.
void handleRenderOption(GMANDictionary& dictionary, int n, RtToken tokens[], RtPointer parms[], GMANOptions& options) {
  auto p = GMANParameterList();
  if (!matchOptionToken(dictionary, n, tokens, parms, kIndirectPassToken, p)) {
    return;
  }
  auto const* const value = (std::string const*)p.getPointer(dictionary.getTokenId(kIndirectPassToken));
  if (value != nullptr) {
    options.setIndirectPass(value[0]);
  }
}

// Option "radiosity" "float elementsize" ["<size>"]: stores a finite,
// positive size; a value failing that test logs one warning and changes
// nothing.
void handleRadiosityOption(GMANDictionary& dictionary, int n, RtToken tokens[], RtPointer parms[],
                           GMANOptions& options) {
  auto p = GMANParameterList();
  if (!matchOptionToken(dictionary, n, tokens, parms, kElementSizeToken, p)) {
    return;
  }
  auto const* const value = p.floatData(dictionary.getTokenId(kElementSizeToken));
  if (value == nullptr) {
    return;
  }
  if (!std::isfinite(value[0]) || value[0] <= 0) {
    warning("Option \"radiosity\" \"float elementsize\": {} is not finite and positive; ignored.", value[0]);
    return;
  }
  options.setRadiosityElementSize(value[0]);
}

// Option "pathtracer" "integer samples" ["<n>"]: stores a count of at least
// 1; a lower value logs one warning naming samples and the value and
// changes nothing.
void handlePathtracerOption(GMANDictionary& dictionary, int n, RtToken tokens[], RtPointer parms[],
                            GMANOptions& options) {
  auto p = GMANParameterList();
  if (!matchOptionToken(dictionary, n, tokens, parms, kSamplesToken, p)) {
    return;
  }
  auto const* const value = (int const*)p.getPointer(dictionary.getTokenId(kSamplesToken));
  if (value == nullptr) {
    return;
  }
  if (value[0] < 1) {
    warning("Option \"pathtracer\" \"integer samples\": {} is below 1; ignored.", value[0]);
    return;
  }
  options.setPathtracerSamples(value[0]);
}

// The zlib level a Display's parameter list sets for a file with `extension`:
// the "integer compressionlevel" of a PNG, and the default level for every
// other driver, which uses none.
int displayCompressionLevel(std::string const& extension, GMANParameterList const& display) {
  if (extension == "png") {
    return gman::pngCompressionLevel(display);
  }
  return gman::kDefaultPngCompressionLevel;
}

// True for the three pairs that the typed handlers above process: "indirect"
// under "render", "elementsize" under "radiosity" and "samples" under
// "pathtracer", whatever type the token declares.
bool isTypedOption(std::string const& option, std::string const& identifier) {
  return (option == "render" && identifier == "indirect") || (option == "radiosity" && identifier == "elementsize") ||
         (option == "pathtracer" && identifier == "samples");
}

// The token's name without class, type or quantity.
std::string optionParameterIdentifier(std::string const& token) {
  auto parse = gman::InlineParse();
  parse.parse(token);
  return parse.isInline() ? parse.getIdentifier() : token;
}

// Copies the declared number of elements out of the caller's array into a
// value of the declared storage type.
GMANOptions::NamedOptionValue copyOptionValue(GMANDictionary& dictionary, GMANTokenId id, RtPointer parm) {
  const auto count = static_cast<std::size_t>(dictionary.allocSize(id, 1, 1, 1, 1));
  switch (dictionary.getType(id)) {
  case GMANTokenEntry::STRING: {
    auto const* const source = static_cast<char const* const*>(parm);
    auto strings = std::vector<std::string>();
    strings.reserve(count);
    for (auto i = std::size_t{0}; i < count; ++i) {
      strings.emplace_back(source[i] != nullptr ? source[i] : "");
    }
    return strings;
  }
  case GMANTokenEntry::INTEGER: {
    auto const* const source = static_cast<int const*>(parm);
    return std::vector<int>(source, source + count);
  }
  default: {
    auto const* const source = static_cast<RtFloat const*>(parm);
    return std::vector<gman::Real>(source, source + count);
  }
  }
}

// Stores every (token, parm) pair under the Option name except the pairs the
// typed handlers process. A pair whose token the dictionary cannot resolve,
// or whose value is null, is dropped without a report.
void storeNamedOptions(GMANDictionary& dictionary, std::string const& option, int n, RtToken tokens[],
                       RtPointer parms[], GMANOptions& options) {
  for (auto i = 0; i < n; ++i) {
    if (parms[i] == nullptr) {
      continue;
    }
    try {
      const auto identifier = optionParameterIdentifier(tokens[i]);
      if (isTypedOption(option, identifier)) {
        continue;
      }
      const auto id = dictionary.getTokenId(tokens[i]);
      options.setNamedOption(option, identifier, copyOptionValue(dictionary, id, parms[i]));
    } catch (GMANError&) {
      continue;
    }
  }
}

void requireRgbColorSamples(GMANOptions const& options, char const* request) {
  const auto samples = options.getColorSamples().getNumber();
  if (samples == kDefaultColorSamples) {
    return;
  }
  throw GMANError(RIE_UNIMPLEMENT, RIE_ERROR,
                  std::format("{} with {} color samples is unsupported: GMAN shades in {}-component RGB.", request,
                              samples, kDefaultColorSamples)
                      .c_str());
}

std::optional<GMANOutput::DisplayMode> displayModeNamed(std::string const& token) {
  if (token == RI_RGB) {
    return GMANOutput::RGB;
  }
  if (token == RI_RGBA) {
    return GMANOutput::RGBA;
  }
  if (token == RI_RGBAZ) {
    return GMANOutput::RGBAZ;
  }
  if (token == RI_A) {
    return GMANOutput::A;
  }
  if (token == RI_AZ) {
    return GMANOutput::AZ;
  }
  if (token == RI_Z) {
    return GMANOutput::Z;
  }
  return std::nullopt;
}

// count clamped into [0, INT_MAX]: a count too large for RtInt reaches the
// parameter list as INT_MAX, which its sizing rejects when a parameter
// depends on it.
int saturatedCount(std::int64_t count) { return static_cast<int>(std::clamp<std::int64_t>(count, 0, INT_MAX)); }

std::string filterName(RtFilterFunc filter) {
  if (filter == RiBoxFilter) {
    return "box";
  }
  if (filter == RiTriangleFilter) {
    return "triangle";
  }
  if (filter == RiCatmullRomFilter) {
    return "catmull-rom";
  }
  if (filter == RiGaussianFilter) {
    return "gaussian";
  }
  if (filter == RiSincFilter) {
    return "sinc";
  }
  return "custom";
}

void logWorldAndSettings(GMANWorld const& world, GMANOptions const& options) {
  verbose("World end: {} primitives", std::ranges::distance(world));
  auto const format = options.getFormat();
  auto const& samples = options.getPixelSamples();
  auto const& filter = options.getPixelFilter();
  verbose("Settings: Format {}x{} aspect {}, PixelSamples {}x{}, PixelVariance {}, PixelFilter {} {}x{}", format.xres,
          format.yres, format.pixelAspectRatio, samples.xsamples, samples.ysamples, options.getPixelVariance(),
          filterName(filter.filterfunc), filter.xwidth, filter.ywidth);
}

} // namespace

/*
 * RenderMan API RiRenderMan
 *
 */

// default constructor
GMANRenderManImpl::GMANRenderManImpl() : GMANGraphicState() { primitiveFactory = NULL; };

// default destructor
GMANRenderManImpl::~GMANRenderManImpl() = default;

// declare shading language variable
RtToken GMANRenderManImpl::RiDeclare(const char* name, const char* declaration) {
  auto ip = gman::InlineParse();
  auto a = std::string(name);
  auto b = std::string(declaration);

  b += " ";
  b += a;
  ip.parse(b);
  dictionary.addToken(ip.getIdentifier(), ip.getClass(), ip.getType(), ip.getQuantity(), false);
  return const_cast<char*>(name);
}

/* RenderMan state machine */

// begin new renderman rendering instance
RtVoid GMANRenderManImpl::RiBegin(RtToken name) {
  noRendererReported = false;
  releaseRenderer();
  imageStart = std::chrono::steady_clock::now();

  if (name == NULL) {
    name = "gmanzbuffer";
  }
  rendererName = name;

  //
  // Load the renderer from a shared object by name
  const auto objectName = gman::pluginFileName(name);
  renderer = std::make_unique<GMANLoadableRenderer>(objectName.c_str());
  primitiveFactory = renderer->getPrimitiveFactory();

  if (defaultIndirectPass) {
    getOptions().setIndirectPass(*defaultIndirectPass);
  }
  if (defaultProgress) {
    getOptions().setNamedOption("statistics", "progress", std::vector<RtInt>{1});
  }
}

RtVoid GMANRenderManImpl::RiEnd(RtVoid) {
  noRendererReported = false;
  releaseRenderer();
}

void GMANRenderManImpl::releaseRenderer() {
  currentWorld = gman::WorldBuilder();
  renderer.reset();
  // primitiveFactory belongs to renderer, not to this object; deleting it
  // invalidates it too.
  primitiveFactory = NULL;
  viewingSystem.reset();
}

void GMANRenderManImpl::reportNoRendererOnce() {
  if (noRendererReported) {
    return;
  }
  noRendererReported = true;
  throw GMANError(RIE_NOTSTARTED, RIE_SEVERE, "No renderer loaded.");
}

void GMANRenderManImpl::setBitDepth(gman::BitDepth depth) { bitDepth = depth; }

void GMANRenderManImpl::setDefaultIndirectPass(std::string const& name) { defaultIndirectPass = name; }

void GMANRenderManImpl::setDefaultProgress(bool progress) { defaultProgress = progress; }

RtVoid GMANRenderManImpl::RiFrameBegin(RtInt /*frame*/) { enterMode(F); }

RtVoid GMANRenderManImpl::RiFrameEnd(RtVoid) { leaveMode(F); }

RtVoid GMANRenderManImpl::RiWorldBegin(RtVoid) {
  enterMode(W);
  coordinateSystemsBeforeWorld = getOptions().getCoordinateSystems();
  // RiProjection is legal only before RiWorldBegin, so the CTM at this point
  // *is* the world-to-camera transform, and nothing after this point is camera
  // setup. RenderMan's camera looks down +z (left-handed), and gman::prjPersp
  // relies on that to give w=z its sign.
  const auto worldToCamera = getTransform().interpolate(0.0);
  worldToCameraAtBegin = worldToCamera;
  currentWorld = gman::WorldBuilder();
  forgetWarningsOnce();
  textures.clear();

  auto ri = getOptions().getRasterInfo();

  if (auto const mode = displayModeNamed(getOptions().getDisplay().mode)) {
    gman::displayChannels(*mode);
  }

  // Built locally and only handed to the `output` member once every
  // fallible step below (including viewing-system construction, which can
  // throw on a singular worldToCamera) has succeeded, so a GMANError
  // unwinding through here can't leak the driver.
  auto newOutput = std::unique_ptr<GMANOutput>();

  if (getOptions().getDisplay().type == "file") {
    auto startExt = getOptions().getDisplay().name.rfind(".");
    auto ext = std::string();
    if (startExt != std::string::npos) {
      ext = getOptions().getDisplay().name.substr(startExt + 1);
    }
    debug("Displaying to file with extension, {}.", ext.c_str());

    // Throws RIE_BADFILE for a known but disabled driver's extension, or
    // an unrecognized one, so newOutput is non-null from here on.
    newOutput =
        gman::makeFileOutput(ext, getOptions().getDisplay().name.c_str(),
                             ri.rxmax - ri.rxmin + 1, // if the user use RiCropWindow
                             ri.rymax - ri.rymin + 1, displayCompressionLevel(ext, getOptions().getDisplay().pl));

    // Stops a request the driver cannot store here, before the frame renders.
    gman::checkQuantize(*newOutput, gman::quantizeRequest(*newOutput, getOptions(), bitDepth));
  }

  // The inputs from which both this renderer and the z-buffer polygon dicer
  // (GMANRasterPrimitiveFactory) build a viewing system, so a triangle's
  // raster-space size matches what renders. dictionary is the one that
  // RiProjectionV resolved the projection's parameter list through, so a
  // redeclared "fov" still resolves here. The warning is issued once per
  // RiWorldBegin, before either projection branch.
  const auto vsi = gman::resolveViewingSystemInputs(getOptions(), dictionary);
  if (vsi.fovDefaulted) {
    warning("FOV not set, defaulting to 90.0.");
  }

  viewingSystem = gman::makeViewingSystem(vsi, worldToCamera);

  // The only route from the shading path to camera-to-world (AGENTS.md's
  // "Handedness and matrix convention"): the inverse that GMANViewingSystem
  // computes, recorded once here, not inverted again downstream. optionsStack
  // is not pushed on entering World (GMANGraphicState::enterMode), so every
  // getRS* call for a primitive declared in this world block uses the
  // GMANOptions that this call sets.
  getOptions().setCameraToWorld(viewingSystem->getCameraToWorld());

  output = std::move(newOutput);
}

void GMANRenderManImpl::abandonWorld() {
  output.reset();
  leaveMode(W);
  getOptions().setCoordinateSystems(std::move(coordinateSystemsBeforeWorld));
  worldToCameraAtBegin.reset();
}

void GMANRenderManImpl::renderAndSave(GMANWorld const& world, GMANOutput::DisplayMode dMode) {
  auto const& exposure = getOptions().getExposure();
  logWorldAndSettings(world, getOptions());
  renderer->render(world, output.get(), viewingSystem.get(), getOptions(), getAttributes());

  // The Quantize request for colour serves every mode: no driver writes
  // depth, so no driver uses a "z" request stored by RiQuantize.
  if (auto const* const imager = getOptions().getImager()) {
    gman::runImager(*output, *imager, getOptions());
    output->save(dMode, 1.0f, 1.0f, gman::quantizeRequest(*output, getOptions(), bitDepth));
  } else {
    output->save(dMode, exposure.gain, exposure.gamma, gman::quantizeRequest(*output, getOptions(), bitDepth));
  }
  reportImage();
}

void GMANRenderManImpl::reportImage() {
  auto const finished = std::chrono::steady_clock::now();
  auto const elapsed = std::chrono::duration<gman::Real>(finished - imageStart);
  info("wrote {} ({}, {:.1f} s)", getOptions().getDisplay().name, rendererName, elapsed.count());
  imageStart = finished;
}

RtVoid GMANRenderManImpl::RiWorldEnd(RtVoid) {
  const auto world = std::move(currentWorld).freeze();
  if (!renderer) {
    abandonWorld();
    reportNoRendererOnce();
    return;
  }

  // Every renderer uses pixel (0, 0) as its background, so it needs a
  // frame buffer with at least one pixel. With no Display, or a framebuffer
  // one, RiWorldBegin builds no output; report that, and a 0x0 output,
  // instead of handing it to the renderer.
  if (output == nullptr || output->getWidth() == 0 || output->getHeight() == 0) {
    abandonWorld();
    throw GMANError(RIE_ILLSTATE, RIE_ERROR, "No display output to render into.");
  }

  auto const dMode = displayModeNamed(getOptions().getDisplay().mode);
  if (!dMode) {
    abandonWorld();
    throw GMANError(RIE_ILLSTATE, RIE_ERROR, "Invalid token passed for display mode.");
  }

  try {
    renderAndSave(world, *dMode);
  } catch (...) {
    abandonWorld();
    throw;
  }

  abandonWorld();
}

// create a new object
RtObjectHandle GMANRenderManImpl::RiObjectBegin(RtVoid) {
  enterMode(O);
  return (RtObjectHandle)0;
}

// commit the most recently created object
RtVoid GMANRenderManImpl::RiObjectEnd(RtVoid) { leaveMode(O); }

RtVoid GMANRenderManImpl::RiObjectInstance(RtObjectHandle /*handle*/) {
  if (!allowed(cmdObjectInstance)) {
    return;
  }
}

RtVoid GMANRenderManImpl::RiAttributeBegin(RtVoid) { enterMode(A); }
RtVoid GMANRenderManImpl::RiAttributeEnd(RtVoid) { leaveMode(A); }

RtVoid GMANRenderManImpl::RiTransformBegin(RtVoid) { enterMode(T); }
RtVoid GMANRenderManImpl::RiTransformEnd(RtVoid) { leaveMode(T); }

RtVoid GMANRenderManImpl::RiSolidBegin(RtToken /*operation*/) { enterMode(S); }
RtVoid GMANRenderManImpl::RiSolidEnd(RtVoid) { leaveMode(S); }

RtVoid GMANRenderManImpl::RiMotionBeginV(RtInt n, RtFloat times[]) { enterMotion(n, times); }
RtVoid GMANRenderManImpl::RiMotionEnd(RtVoid) { leaveMode(M); }

// **************************************************************
// ******* ******* ******* CAMERA OPTIONS ******* ******* *******
// **************************************************************
RtVoid GMANRenderManImpl::RiFormat(RtInt xres, RtInt yres, RtFloat aspect) {
  if (!allowed(cmdFormat)) {
    return;
  }
  if (!std::isfinite(aspect)) {
    warning("Format pixel aspect ratio {} must be finite; ignored.", aspect);
    return;
  }
  getOptions().setFormat(xres, yres, aspect);
}
RtVoid GMANRenderManImpl::RiFrameAspectRatio(RtFloat aspect) {
  if (!allowed(cmdFrameAspectRatio)) {
    return;
  }
  if (!std::isfinite(aspect)) {
    warning("FrameAspectRatio {} must be finite; ignored.", aspect);
    return;
  }
  if (aspect <= 0) {
    warning("FrameAspectRatio {} must be positive; ignored.", aspect);
    return;
  }
  getOptions().setFrameAspectRatio(aspect);
}
RtVoid GMANRenderManImpl::RiScreenWindow(RtFloat left, RtFloat right, RtFloat bottom, RtFloat top) {
  if (!allowed(cmdScreenWindow)) {
    return;
  }
  getOptions().setScreenWindow(left, right, bottom, top);
}
RtVoid GMANRenderManImpl::RiCropWindow(RtFloat xmin, RtFloat xmax, RtFloat ymin, RtFloat ymax) {
  if (!allowed(cmdCropWindow)) {
    return;
  }
  getOptions().setCropWindow(xmin, xmax, ymin, ymax);
}
RtVoid GMANRenderManImpl::RiProjectionV(RtToken name, RtInt n, RtToken tokens[], RtPointer parms[]) {
  if (!allowed(cmdProjection)) {
    return;
  }
  auto p = GMANParameterList(dictionary, n, tokens, parms);
  getOptions().setProjection(name, p);
}
RtVoid GMANRenderManImpl::RiClipping(RtFloat hither, RtFloat yon) {
  if (!allowed(cmdClipping)) {
    return;
  }
  getOptions().setClipping(hither, yon);
}
RtVoid GMANRenderManImpl::RiDepthOfField(RtFloat fstop, RtFloat focallength, RtFloat focaldistance) {
  if (!allowed(cmdDepthOfField)) {
    return;
  }
  getOptions().setDepthOfField(fstop, focallength, focaldistance);
}
RtVoid GMANRenderManImpl::RiShutter(RtFloat min, RtFloat max) {
  if (!allowed(cmdShutter)) {
    return;
  }
  getOptions().setShutter(min, max);
}

// ***************************************************************
// ******* ******* ******* DISPLAY OPTIONS ******* ******* *******
// ***************************************************************
RtVoid GMANRenderManImpl::RiPixelVariance(RtFloat variation) {
  if (!allowed(cmdPixelVariance)) {
    return;
  }
  getOptions().setPixelVariance(variation);
}
RtVoid GMANRenderManImpl::RiPixelSamples(RtFloat xsamples, RtFloat ysamples) {
  if (!allowed(cmdPixelSamples)) {
    return;
  }

  // A RIB-supplied count has no defense against a fractional value or an
  // enormous allocation. Round to the nearest integer sample count and clamp
  // to [1, kMaxPixelSamples], which is 16 per axis, a reasonable engineering
  // limit for this renderer's scale.
  xsamples = GMANRound(xsamples);
  ysamples = GMANRound(ysamples);
  if (xsamples < 1.0 || xsamples > gman::kMaxPixelSamples) {
    warning("PixelSamples xsamples {:.0f} out of [1,{:.0f}], clamping.", xsamples, gman::kMaxPixelSamples);
  }
  if (ysamples < 1.0 || ysamples > gman::kMaxPixelSamples) {
    warning("PixelSamples ysamples {:.0f} out of [1,{:.0f}], clamping.", ysamples, gman::kMaxPixelSamples);
  }
  getOptions().setPixelSamples(xsamples, ysamples);
}
RtVoid GMANRenderManImpl::RiPixelFilter(RtFilterFunc filterfunc, RtFloat xwidth, RtFloat ywidth) {
  if (!allowed(cmdPixelFilter)) {
    return;
  }

  if (!std::isfinite(xwidth) || !std::isfinite(ywidth)) {
    warning("PixelFilter widths {} and {} must be finite; ignored.", xwidth, ywidth);
    return;
  }

  // The resolve's support box (GMANSampleBuffer::resolve) tests the offset of
  // each sample from the pixel center against half the filter width. A width
  // below 1/xsamples can place every legal sample offset outside that box, so
  // weightSum stays zero and the pixel has its default-constructed (black)
  // value, with no error and no diagnostic. This happens only at even sample
  // counts: odd counts always have a centre sample at offset 0, which is
  // always in support. A width of 1.0 is the narrowest that is guaranteed to
  // cover at least one full pixel of sample offsets regardless of sample
  // count, so any width below it is floored, not just a non-positive one.
  const auto kMinFilterWidth = RtFloat{1.0};
  if (xwidth < kMinFilterWidth) {
    warning("PixelFilter xwidth {:.3f} is non-positive or too narrow, "
            "clamping to {:.1f}.",
            xwidth, kMinFilterWidth);
    xwidth = kMinFilterWidth;
  }
  if (ywidth < kMinFilterWidth) {
    warning("PixelFilter ywidth {:.3f} is non-positive or too narrow, "
            "clamping to {:.1f}.",
            ywidth, kMinFilterWidth);
    ywidth = kMinFilterWidth;
  }
  getOptions().setPixelFilter(filterfunc, xwidth, ywidth);
}
RtVoid GMANRenderManImpl::RiExposure(RtFloat gain, RtFloat gamma) {
  if (!allowed(cmdExposure)) {
    return;
  }
  if (!std::isfinite(gain) || !std::isfinite(gamma)) {
    warning("Exposure gain {} and gamma {} must be finite; ignored.", gain, gamma);
    return;
  }
  getOptions().setExposure(gain, gamma);
}
RtVoid GMANRenderManImpl::RiImagerV(RtToken name, RtInt n, RtToken tokens[], RtPointer parms[]) {
  if (!allowed(cmdImager)) {
    return;
  }
  auto p = GMANParameterList(dictionary, n, tokens, parms);
  getOptions().setImager(name, p, textures);
}
RtVoid GMANRenderManImpl::RiQuantize(RtToken type, RtInt one, RtInt min, RtInt max, RtFloat ampl) {
  if (!allowed(cmdQuantize)) {
    return;
  }
  // strcmp, not pointer equality: a token parsed out of the RIB is a
  // different pointer from the RI_RGBA/RI_Z globals, which only a C API
  // caller passes. RiGeometricApproximation compares the same kind of token
  // with strcmp.
  if (strcmp(type, RI_RGBA) == 0) {
    getOptions().setColorQuantize(one, min, max, ampl);
    return;
  } else if (strcmp(type, RI_Z) == 0) {
    getOptions().setDepthQuantize(one, min, max, ampl);
    return;
  }
  auto error = GMANError(RIE_UNIMPLEMENT, RIE_WARNING, "Unknown quantizer type");
  throw error;
}
RtVoid GMANRenderManImpl::RiDisplayV(char* name, RtToken type, RtToken mode, RtInt n, RtToken tokens[],
                                     RtPointer parms[]) {
  if (!allowed(cmdDisplay)) {
    return;
  }

  // RISpec: a name with no leading '+' replaces the display set; one
  // with a leading '+' adds to it. GMAN renders through a single active
  // display (see AGENTS.md's RIB support table) rather than a real set,
  // so "add" means "keep whichever of the two can actually write
  // output" instead of accumulating displays.
  auto nm = std::string(name);
  auto add = !nm.empty() && nm[0] == '+';
  if (add) {
    nm.erase(0, 1);
  }

  auto haveDisplay = !getOptions().getDisplay().type.empty();
  auto replaces = !add || !haveDisplay;
  auto upgrades = add && haveDisplay && getOptions().getDisplay().type != "file" && std::string(type) == "file";

  if (!replaces && !upgrades) {
    return; // keep the currently active display
  }

  auto p = GMANParameterList(dictionary, n, tokens, parms);
  getOptions().setDisplay(nm, type, mode, p);
}

// ******************************************************************
// ******* ******* ******* ADDITIONAL OPTIONS ******* ******* *******
// ******************************************************************
RtVoid GMANRenderManImpl::RiHiderV(RtToken type, RtInt n, RtToken tokens[], RtPointer parms[]) {
  if (!allowed(cmdHider)) {
    return;
  }
  auto p = GMANParameterList(dictionary, n, tokens, parms);
  getOptions().setHider(type, p);
}
RtVoid GMANRenderManImpl::RiColorSamples(RtInt n, RtFloat nRGB[], RtFloat RGBn[]) {
  if (!allowed(cmdColorSamples)) {
    return;
  }
  if (n < 1) {
    throw GMANError(RIE_RANGE, RIE_ERROR, std::format("ColorSamples needs at least one sample, got {}.", n).c_str());
  }
  getOptions().setColorSamples(n, nRGB, RGBn);
}
int GMANRenderManImpl::colorSampleCount() const { return getOptions().getColorSamples().getNumber(); }
RtVoid GMANRenderManImpl::RiRelativeDetail(RtFloat relativedetail) {
  if (!allowed(cmdRelativeDetail)) {
    return;
  }
  getOptions().setRelativeDetail(relativedetail);
}
// Option "render" "string indirect" ["<name>"], Option "radiosity" "float
// elementsize" ["<size>"] and Option "pathtracer" "integer samples" ["<n>"]
// set their typed options, each only when it carries its exact token. Every
// other pair under any name, those three names included, is copied into the
// options' named store, keyed by Option name and parameter identifier.
// GMANOptions::getNamedOption returns the stored value. A token the
// dictionary cannot resolve is dropped silently. The request is accepted in
// every mode.
RtVoid GMANRenderManImpl::RiOptionV(RtToken name, RtInt n, RtToken tokens[], RtPointer parms[]) {
  const auto optionName = std::string(name);
  if (optionName == "render") {
    handleRenderOption(dictionary, n, tokens, parms, getOptions());
  } else if (optionName == "radiosity") {
    handleRadiosityOption(dictionary, n, tokens, parms, getOptions());
  } else if (optionName == "pathtracer") {
    handlePathtracerOption(dictionary, n, tokens, parms, getOptions());
  }
  storeNamedOptions(dictionary, optionName, n, tokens, parms, getOptions());
}

// ******************************************************************
// ******* ******* ******* SHADING ATTRIBUTES ******* ******* *******
// ******************************************************************
RtVoid GMANRenderManImpl::RiColor(RtColor color) {
  if (!allowed(cmdColor)) {
    return;
  }
  requireRgbColorSamples(getOptions(), "Color");
  getAttributes().setColor(color);
}
RtVoid GMANRenderManImpl::RiOpacity(RtColor color) {
  if (!allowed(cmdOpacity)) {
    return;
  }
  requireRgbColorSamples(getOptions(), "Opacity");
  getAttributes().setOpacity(color);
}
RtVoid GMANRenderManImpl::RiTextureCoordinates(RtFloat s1, RtFloat t1, RtFloat s2, RtFloat t2, RtFloat s3, RtFloat t3,
                                               RtFloat s4, RtFloat t4) {
  if (!allowed(cmdTextureCoordinates)) {
    return;
  }
  getAttributes().setTextureCoordinates(s1, t1, s2, t2, s3, t3, s4, t4);
}
namespace {

// GMANParameterList::floatData returns NULL for a token this parameter
// list doesn't carry. Every light parameter here is optional, so probing
// for one is routine. The try/catch covers a token the dictionary has not
// declared at all, which makes getTokenId throw.
gman::Real* tryGetPointer(GMANDictionary& dictionary, GMANParameterList& pl, RtToken token) {
  try {
    return pl.floatData(dictionary.getTokenId(token));
  } catch (GMANError&) {
    return NULL;
  }
}

// "intensity" (RtFloat) and "lightcolor" (RtColor), the two parameters common
// to the three built-in light types.
void readCommonLightParams(GMANDictionary& dictionary, GMANParameterList& pl, gman::Real& intensity, GMANColor& color) {
  auto* ip = tryGetPointer(dictionary, pl, RI_INTENSITY);
  if (ip) {
    intensity = ip[0];
  }
  auto* cp = tryGetPointer(dictionary, pl, RI_LIGHTCOLOR);
  if (cp) {
    color = GMANColor(cp[0], cp[1], cp[2]);
  }
}

// The draw common to RiLightSourceV and RiAreaLightSourceV: lightcolor times
// intensity, each defaulting to white and 1 where absent.
GMANColor readLightCl(GMANDictionary& dictionary, GMANParameterList& pl) {
  auto intensity = gman::Real{1.0};
  auto color = gman::kWhite;
  readCommonLightParams(dictionary, pl, intensity, color);
  return GMANColor(color.getRed() * intensity, color.getGreen() * intensity, color.getBlue() * intensity);
}

// "from" and "to" (RtPoint), defaulting to the RISpec values from (0,0,0) and
// to (0,0,1), so a distantlight or pointlight with no explicit position or
// direction still has a sensible one.
void readFromTo(GMANDictionary& dictionary, GMANParameterList& pl, GMANPoint& from, GMANPoint& to) {
  auto* fp = tryGetPointer(dictionary, pl, RI_FROM);
  if (fp) {
    from = GMANPoint(fp[0], fp[1], fp[2]);
  }
  auto* tp = tryGetPointer(dictionary, pl, RI_TO);
  if (tp) {
    to = GMANPoint(tp[0], tp[1], tp[2]);
  }
}

// "coneangle"/"conedeltaangle"/"beamdistribution" (RtFloat), all optional;
// the caller passes in the RISpec defaults to fall back on.
void readSpotConeParams(GMANDictionary& dictionary, GMANParameterList& pl, gman::Real& coneAngle,
                        gman::Real& coneDeltaAngle, gman::Real& beamDistribution) {
  auto* cap = tryGetPointer(dictionary, pl, RI_CONEANGLE);
  if (cap) {
    coneAngle = cap[0];
  }
  auto* cdap = tryGetPointer(dictionary, pl, RI_CONEDELTAANGLE);
  if (cdap) {
    coneDeltaAngle = cdap[0];
  }
  auto* bdp = tryGetPointer(dictionary, pl, RI_BEAMDISTRIBUTION);
  if (bdp) {
    beamDistribution = bdp[0];
  }
}

} // namespace

RtLightHandle GMANRenderManImpl::RiLightSourceV(RtToken name, RtInt n, RtToken tokens[], RtPointer parms[]) {
  if (!allowed(cmdLightSource)) {
    return (RtLightHandle)0;
  }
  auto paramList = GMANParameterList(dictionary, n, tokens, parms);

  // Captured at declaration time, by the mechanism every primitive uses
  // (RiSphereV and the others): the position and direction of the light are
  // transformed by the CTM in effect, giving camera space like every other
  // quantity that shading math uses. A light is a point or a direction, not a
  // solid, so no inverse transpose is needed here. That correction is for
  // surface normals only.
  auto transform = GMANTransform(getTransform());

  auto lightName = std::string(name);
  auto cl = readLightCl(dictionary, paramList);

  auto type = GMANLightType();
  auto position = GMANPoint(0.0, 0.0, 0.0);
  auto direction = GMANVector(0.0, 0.0, 1.0);
  auto coneAngle = gman::Real{0.0};
  auto coneDeltaAngle = gman::Real{0.0};
  auto beamDistribution = gman::Real{0.0};

  if (lightName == "ambientlight") {
    type = GMAN_LIGHT_AMBIENT;
  } else if (lightName == "distantlight") {
    type = GMAN_LIGHT_DISTANT;
    auto from = GMANPoint(0.0, 0.0, 0.0);
    auto to = GMANPoint(0.0, 0.0, 1.0);
    readFromTo(dictionary, paramList, from, to);
    auto camFrom = transform.apply(from);
    auto camTo = transform.apply(to);
    direction = GMANVector(camFrom, camTo);
    direction = gman::normalized(direction).value_or(direction);
  } else if (lightName == "pointlight") {
    type = GMAN_LIGHT_POINT;
    auto from = GMANPoint(0.0, 0.0, 0.0);
    auto to = GMANPoint(0.0, 0.0, 1.0);
    readFromTo(dictionary, paramList, from, to);
    position = transform.apply(from);
  } else if (lightName == "spotlight") {
    type = GMAN_LIGHT_SPOT;
    auto from = GMANPoint(0.0, 0.0, 0.0);
    auto to = GMANPoint(0.0, 0.0, 1.0);
    readFromTo(dictionary, paramList, from, to);
    position = transform.apply(from);
    auto camTo = transform.apply(to);
    direction = GMANVector(position, camTo);
    direction = gman::normalized(direction).value_or(direction);

    // RISpec defaults: 30 degrees, 5 degrees and 2, stored in radians. The
    // RISpec takes "coneangle" in radians, so a scene's "coneangle" [30] means
    // 30 radians, not 30 degrees.
    coneAngle = (gman::Real)0.5235987756;
    coneDeltaAngle = (gman::Real)0.0872664626;
    beamDistribution = (gman::Real)2.0;
    readSpotConeParams(dictionary, paramList, coneAngle, coneDeltaAngle, beamDistribution);
  } else if (lightName == "domelight") {
    type = GMAN_LIGHT_DOME;
  } else {
    warning("Unknown light shader '{}'; ignoring RiLightSource.", lightName.c_str());
    return (RtLightHandle)0;
  }

  auto light = gman::make<GMANLight>(type, cl, position, direction, coneAngle, coneDeltaAngle, beamDistribution);
  auto handle = gmanLightSourceMgr().add(std::move(light));

  // Per the RISpec: a light is active in the current graphics state as soon
  // as it is declared, as if RiIlluminate(handle, RI_TRUE) had just been
  // called. Without this, GMANAttributes::lightList would lack the handle and
  // no light that this call creates would reach a shader. RiIlluminate needs
  // an explicit call only to turn a light back on after
  // RiIlluminate(handle, RI_FALSE) turned it off, or to bring an outer-scope
  // light into a nested attribute block.
  getAttributes().setIlluminate(handle, RI_TRUE);

  return handle;
}
RtLightHandle GMANRenderManImpl::RiAreaLightSourceV(RtToken name, RtInt n, RtToken tokens[], RtPointer parms[]) {
  if (!allowed(cmdAreaLightSource)) {
    return (RtLightHandle)0;
  }
  auto paramList = GMANParameterList(dictionary, n, tokens, parms);

  // Case-sensitive, like RiLightSourceV's five built-in names and unlike
  // the AreaLightSource request keyword itself.
  auto lightName = std::string(name);
  if (lightName != "arealight") {
    warning("Unknown area light shader '{}'; ignoring RiAreaLightSource.", lightName.c_str());
    return (RtLightHandle)0;
  }

  auto cl = readLightCl(dictionary, paramList);

  // No position, direction or cone parameters: a sphere or disk emitter's
  // placement comes from its geometry, so this light's position and direction
  // stay at the GMANLight defaults and are unused.
  auto light = gman::make<GMANLight>(GMAN_LIGHT_AREA, cl, GMANPoint(0.0, 0.0, 0.0), GMANVector(0.0, 0.0, 1.0));
  auto handle = gmanLightSourceMgr().add(std::move(light));

  // Active as soon as it is declared, as the handle of RiLightSourceV is.
  // getAttributes().getLightList() supplies the scoping of RiIlluminate and
  // of AttributeBegin and AttributeEnd.
  getAttributes().setIlluminate(handle, RI_TRUE);
  getAttributes().setAreaLight(handle);

  return handle;
}
RtVoid GMANRenderManImpl::RiIlluminate(RtLightHandle light, RtBoolean onoff) {
  if (!allowed(cmdIlluminate)) {
    return;
  }
  getAttributes().setIlluminate(light, onoff);
}
RtVoid GMANRenderManImpl::RiSurfaceV(RtToken name, RtInt n, RtToken tokens[], RtPointer parms[]) {
  if (!allowed(cmdSurface)) {
    return;
  }
  auto p = GMANParameterList(dictionary, n, tokens, parms);
  getAttributes().setSurface(name, p, textures, getTransform());
}
RtVoid GMANRenderManImpl::RiAtmosphereV(RtToken name, RtInt n, RtToken tokens[], RtPointer parms[]) {
  if (!allowed(cmdAtmosphere)) {
    return;
  }
  auto p = GMANParameterList(dictionary, n, tokens, parms);
  getAttributes().setAtmosphere(name, p, textures);
}
RtVoid GMANRenderManImpl::RiInteriorV(RtToken name, RtInt n, RtToken tokens[], RtPointer parms[]) {
  if (!allowed(cmdInterior)) {
    return;
  }
  auto p = GMANParameterList(dictionary, n, tokens, parms);
  getAttributes().setInterior(name, p, textures);
}
RtVoid GMANRenderManImpl::RiExteriorV(RtToken name, RtInt n, RtToken tokens[], RtPointer parms[]) {
  if (!allowed(cmdExterior)) {
    return;
  }
  auto p = GMANParameterList(dictionary, n, tokens, parms);
  getAttributes().setExterior(name, p, textures);
}
RtVoid GMANRenderManImpl::RiShadingRate(RtFloat size) {
  if (!allowed(cmdShadingRate)) {
    return;
  }
  getAttributes().setShadingRate(size);
}
RtVoid GMANRenderManImpl::RiShadingInterpolation(RtToken type) {
  if (!allowed(cmdShadingInterpolation)) {
    return;
  }
  if (strcmp(type, RI_CONSTANT) && strcmp(type, RI_SMOOTH)) {
    auto error = GMANError(RIE_UNIMPLEMENT, RIE_WARNING, "Unknown shading interpolation type");
    throw error;
  }
  getAttributes().setShadingInterpolation(type);
}
RtVoid GMANRenderManImpl::RiMatte(RtBoolean onoff) {
  if (!allowed(cmdMatte)) {
    return;
  }
  getAttributes().setMatte(onoff);
}

// *******************************************************************
// ******* ******* ******* GEOMETRY ATTRIBUTES ******* ******* *******
// *******************************************************************
RtVoid GMANRenderManImpl::RiBound(RtBound b) {
  if (!allowed(cmdBound)) {
    return;
  }
  getAttributes().setBound(b);
}
RtVoid GMANRenderManImpl::RiDetail(RtBound d) {
  if (!allowed(cmdDetail)) {
    return;
  }
  getAttributes().setDetail(d);
}
RtVoid GMANRenderManImpl::RiDetailRange(RtFloat minvis, RtFloat lowtran, RtFloat uptran, RtFloat maxvis) {
  if (!allowed(cmdDetailRange)) {
    return;
  }
  getAttributes().setDetailRange(minvis, lowtran, uptran, maxvis);
}
RtVoid GMANRenderManImpl::RiGeometricApproximation(RtToken type, RtFloat value) {
  if (!allowed(cmdGeometricApproximation)) {
    return;
  }
  // strcmp, not pointer equality: a token parsed out of the RIB is a
  // different pointer from the RI_FLATNESS global, which only a C API caller
  // passes. RiShadingInterpolation and RiOrientation compare the same kind
  // of token with strcmp.
  if (strcmp(type, RI_FLATNESS)) {
    auto error = GMANError(RIE_UNIMPLEMENT, RIE_WARNING, "Unknown geometric approximation type");
    throw error;
  }
  getAttributes().setGeometricApproximation(type, value);
}
RtVoid GMANRenderManImpl::RiBasis(RtBasis ubasis, RtInt ustep, RtBasis vbasis, RtInt vstep) {
  if (!allowed(cmdBasis)) {
    return;
  }
  getAttributes().setUVBasis(ubasis, ustep, vbasis, vstep);
}
RtVoid GMANRenderManImpl::RiTrimCurve(RtInt nloops, RtInt ncurves[], RtInt order[], RtFloat knot[], RtFloat min[],
                                      RtFloat max[], RtInt n[], RtFloat u[], RtFloat v[], RtFloat w[]) {
  if (!allowed(cmdTrimCurve)) {
    return;
  }
  auto tc = GMANTrimCurve(nloops, ncurves, order, knot, min, max, n, u, v, w);
  getAttributes().setTrimCurves(tc);
}
RtVoid GMANRenderManImpl::RiOrientation(RtToken o) {
  if (!allowed(cmdOrientation)) {
    return;
  }
  if (strcmp(o, RI_INSIDE) && strcmp(o, RI_OUTSIDE) && strcmp(o, RI_LH) && strcmp(o, RI_RH)) {
    auto error = GMANError(RIE_UNIMPLEMENT, RIE_WARNING, "Unknown orientation type");
    throw error;
  }
  getAttributes().setOrientation(o);
}

RtVoid GMANRenderManImpl::RiReverseOrientation(RtVoid) {
  if (!allowed(cmdReverseOrientation)) {
    return;
  }
  getAttributes().toggleOrientation();
}

RtVoid GMANRenderManImpl::RiSides(RtInt sides) {
  if (!allowed(cmdSides)) {
    return;
  }
  getAttributes().setSides(sides);
}
RtVoid GMANRenderManImpl::RiDisplacementV(RtToken name, RtInt n, RtToken tokens[], RtPointer parms[]) {
  if (!allowed(cmdDisplacement)) {
    return;
  }
  auto p = GMANParameterList(dictionary, n, tokens, parms);
  getAttributes().setDisplacement(name, p, textures, getTransform());
}

// ***************************************************************
// ******* ******* ******* TRANSFORMATIONS ******* ******* *******
// ***************************************************************
RtVoid GMANRenderManImpl::RiIdentity(RtVoid) {
  if (!allowed(cmdIdentity)) {
    return;
  }
  auto m = GMANMatrix4();
  setTransform(m);
}
RtVoid GMANRenderManImpl::RiTransform(RtMatrix transform) {
  if (!allowed(cmdTransform)) {
    return;
  }
  auto m = GMANMatrix4(transform);
  setTransform(m);
}
RtVoid GMANRenderManImpl::RiConcatTransform(RtMatrix transform) {
  if (!allowed(cmdConcatTransform)) {
    return;
  }
  auto m = GMANMatrix4(transform);
  buildTransform(m);
}
RtVoid GMANRenderManImpl::RiPerspective(RtFloat fov) {
  if (!allowed(cmdPerspective)) {
    return;
  }
  buildTransform(gman::persp<gman::Real>(fov));
}
RtVoid GMANRenderManImpl::RiTranslate(RtFloat dx, RtFloat dy, RtFloat dz) {
  if (!allowed(cmdTranslate)) {
    return;
  }
  buildTransform(gman::trans<gman::Real>(dx, dy, dz));
}
RtVoid GMANRenderManImpl::RiRotate(RtFloat angle, RtFloat dx, RtFloat dy, RtFloat dz) {
  if (!allowed(cmdRotate)) {
    return;
  }
  const auto axis = gman::normalized(GMANVector(dx, dy, dz));
  if (!axis) {
    reportIgnoredDegenerateAxis("Rotate", "the axis has no direction");
    return;
  }
  buildTransform(gman::rot<gman::Real>(angle * kDegToRad, axis->getX(), axis->getY(), axis->getZ()));
}
RtVoid GMANRenderManImpl::RiScale(RtFloat sx, RtFloat sy, RtFloat sz) {
  if (!allowed(cmdScale)) {
    return;
  }
  buildTransform(gman::scale<gman::Real>(sx, sy, sz));
}
RtVoid GMANRenderManImpl::RiSkew(RtFloat angle, RtFloat dx1, RtFloat dy1, RtFloat dz1, RtFloat dx2, RtFloat dy2,
                                 RtFloat dz2) {
  if (!allowed(cmdSkew)) {
    return;
  }
  const auto a = gman::normalized(GMANVector(dx1, dy1, dz1));
  const auto b = gman::normalized(GMANVector(dx2, dy2, dz2));
  if (!a || !b) {
    reportIgnoredDegenerateAxis("Skew", "an axis has no direction");
    return;
  }
  const auto matrix = skewOrNone(angle, *a, *b);
  if (!matrix) {
    reportIgnoredDegenerateAxis("Skew", "the axes are parallel");
    return;
  }
  buildTransform(*matrix);
}
RtVoid GMANRenderManImpl::RiDeformationV(RtToken /*name*/, RtInt /*n*/, RtToken /*tokens*/[], RtPointer /*parms*/[]) {}
RtVoid GMANRenderManImpl::RiCoordinateSystem(RtToken space) {
  if (!allowed(cmdCoordinateSystem)) {
    return;
  }
  if (space == nullptr || *space == '\0') {
    reportUnnamableCoordinateSystem("a null or empty name");
    return;
  }
  if (gman::builtInSpace(space)) {
    reportUnnamableCoordinateSystem(std::format("\"{}\" already names a built-in space", space));
    return;
  }
  auto systems = getOptions().getCoordinateSystems();
  if (!systems) {
    systems = std::make_shared<gman::CoordinateSystems const>();
  }
  const auto toCamera = getTransform().interpolate(0.0);
  getOptions().setCoordinateSystems(std::make_shared<gman::CoordinateSystems const>(systems->with(space, toCamera)));
}
RtVoid GMANRenderManImpl::RiCoordSysTransform(RtToken space) {
  if (!allowed(cmdCoordSysTransform)) {
    return;
  }
  auto matrix = namedCoordinateSystem(space, worldToCameraAtBegin, getOptions().getCoordinateSystems().get());
  setTransform(matrix);
}

RtPoint* GMANRenderManImpl::RiTransformPoints(RtToken /*fromspace*/, RtToken /*tospace*/, RtInt /*n*/,
                                              RtPoint /*points*/[]) {
  if (!allowed(cmdTransformPoints)) {
    return nullptr;
  }
  return (RtPoint*)0;
}

// AttributeV
RtVoid GMANRenderManImpl::RiAttributeV(RtToken /*name*/, RtInt /*n*/, RtToken /*tokens*/[], RtPointer /*parms*/[]) {}

// **********************************************************
// ******* ******* ******* PRIMITIVES ******* ******* *******
// **********************************************************
RtVoid GMANRenderManImpl::RiPolygonV(RtInt nverts, RtInt n, RtToken tokens[], RtPointer parms[]) {
  RiPolygonV(nverts, n, tokens, parms, NULL);
}
RtVoid GMANRenderManImpl::RiPolygonV(RtInt nverts, RtInt n, RtToken tokens[], RtPointer parms[], RtInt const* counts) {
  if (!allowed(cmdPolygon)) {
    return;
  }
  if (!renderer) {
    reportNoRendererOnce();
    return;
  }

  const auto mesh = gman::polygonMesh(nverts, dictionary, n, tokens, parms, counts);
  if (!mesh) {
    return;
  }

  auto transform = GMANTransform(getTransform());

  currentWorld.add(primitiveFactory->getRSPolygonMesh(*mesh, getOptions(), getAttributes(), transform));
}
RtVoid GMANRenderManImpl::RiGeneralPolygonV(RtInt nloops, RtInt nverts[], RtInt n, RtToken tokens[],
                                            RtPointer parms[]) {
  RiGeneralPolygonV(nloops, nverts, n, tokens, parms, NULL);
}
RtVoid GMANRenderManImpl::RiGeneralPolygonV(RtInt nloops, RtInt nverts[], RtInt n, RtToken tokens[], RtPointer parms[],
                                            const RtInt* counts) {
  if (!allowed(cmdGeneralPolygon)) {
    return;
  }
  if (!renderer) {
    reportNoRendererOnce();
    return;
  }

  const auto mesh = gman::generalPolygonMesh(nloops, nverts, dictionary, n, tokens, parms, counts);
  if (!mesh) {
    return;
  }

  auto transform = GMANTransform(getTransform());

  currentWorld.add(primitiveFactory->getRSPolygonMesh(*mesh, getOptions(), getAttributes(), transform));
}
RtVoid GMANRenderManImpl::RiPointsPolygonsV(RtInt npolys, RtInt nverts[], RtInt verts[], RtInt n, RtToken tokens[],
                                            RtPointer parms[]) {
  RiPointsPolygonsV(npolys, nverts, verts, n, tokens, parms, NULL);
}
RtVoid GMANRenderManImpl::RiPointsPolygonsV(RtInt npolys, RtInt nverts[], RtInt verts[], RtInt n, RtToken tokens[],
                                            RtPointer parms[], RtInt const* counts) {
  if (!allowed(cmdPointsPolygons)) {
    return;
  }
  if (!renderer) {
    reportNoRendererOnce();
    return;
  }

  const auto mesh = gman::pointsPolygonsMesh(npolys, nverts, verts, dictionary, n, tokens, parms, counts);
  if (!mesh) {
    return;
  }

  auto transform = GMANTransform(getTransform());

  currentWorld.add(primitiveFactory->getRSPolygonMesh(*mesh, getOptions(), getAttributes(), transform));
}
RtVoid GMANRenderManImpl::RiPointsGeneralPolygonsV(RtInt npolys, RtInt nloops[], RtInt nverts[], RtInt verts[], RtInt n,
                                                   RtToken tokens[], RtPointer parms[]) {
  RiPointsGeneralPolygonsV(npolys, nloops, nverts, verts, n, tokens, parms, NULL);
}
RtVoid GMANRenderManImpl::RiPointsGeneralPolygonsV(RtInt npolys, RtInt nloops[], RtInt nverts[], RtInt verts[], RtInt n,
                                                   RtToken tokens[], RtPointer parms[], RtInt const* counts) {
  if (!allowed(cmdPointsGeneralPolygons)) {
    return;
  }
  if (!renderer) {
    reportNoRendererOnce();
    return;
  }

  const auto mesh =
      gman::pointsGeneralPolygonsMesh(npolys, nloops, nverts, verts, dictionary, n, tokens, parms, counts);
  if (!mesh) {
    return;
  }

  auto transform = GMANTransform(getTransform());

  currentWorld.add(primitiveFactory->getRSPolygonMesh(*mesh, getOptions(), getAttributes(), transform));
}
RtVoid GMANRenderManImpl::RiPatchV(RtToken type, RtInt n, RtToken tokens[], RtPointer parms[]) {
  RiPatchV(type, n, tokens, parms, NULL);
}
RtVoid GMANRenderManImpl::RiPatchV(RtToken type, RtInt n, RtToken tokens[], RtPointer parms[], const RtInt* counts) {
  if (!allowed(cmdPatch)) {
    return;
  }
  if (!renderer) {
    reportNoRendererOnce();
    return;
  }

  // A bicubic patch has sixteen vertex-class "P" values, not four. Sizing
  // every type as bilinear's four truncates "P" and reads past it. An
  // unrecognized type gets the conservative floor and is rejected by the
  // fallback of getRSPatch.
  auto vertex = (strcmp(type, RI_BICUBIC) == 0) ? 16 : 4;
  auto paramList = GMANParameterList(dictionary, n, tokens, parms, vertex, 4, 1, 1, counts);

  auto transform = GMANTransform(getTransform());

  currentWorld.add(primitiveFactory->getRSPatch(type, paramList, getOptions(), getAttributes(), transform));
}
RtVoid GMANRenderManImpl::RiPatchMeshV(RtToken type, RtInt nu, RtToken uwrap, RtInt nv, RtToken vwrap, RtInt n,
                                       RtToken tokens[], RtPointer parms[]) {
  RiPatchMeshV(type, nu, uwrap, nv, vwrap, n, tokens, parms, NULL);
}
RtVoid GMANRenderManImpl::RiPatchMeshV(RtToken type, RtInt nu, RtToken uwrap, RtInt nv, RtToken vwrap, RtInt n,
                                       RtToken tokens[], RtPointer parms[], const RtInt* counts) {
  if (!allowed(cmdPatchMesh)) {
    return;
  }
  if (!renderer) {
    reportNoRendererOnce();
    return;
  }

  auto uPeriodic = strcmp(uwrap, RI_PERIODIC) == 0;
  auto vPeriodic = strcmp(vwrap, RI_PERIODIC) == 0;
  auto bicubicType = strcmp(type, RI_BICUBIC) == 0;

  // The RISpec fixes the step of a bilinear patch at 1. The step of a bicubic
  // patch comes from the current basis, which RiBasis sets and getRSPatchMesh
  // resolves the same way. nupatches and nvpatches equal the sub-patch count
  // that the evaluator iterates over. getRSPatchMesh rejects an nu or nv that
  // its arithmetic cannot align to the current basis step, but that check
  // covers nu and nv alone. The parameter list below checks that the
  // RIB-supplied "P" array holds nu*nv points, and stops the file with
  // RIE_CONSISTENCY when it holds fewer. Clamping a negative count to zero
  // here only keeps this sizing arithmetic from going negative.
  auto uStep = RtInt{1};
  auto vStep = RtInt{1};
  if (bicubicType) {
    auto basis = getAttributes().getUVBasis();
    uStep = basis.getUStep();
    vStep = basis.getVStep();
    // nupatches/nvpatches divide by uStep/vStep below; neither RiBasis nor
    // the RIB parser rejects a zero (or negative) step, and the step<1 checks
    // of getRSPatchMesh run after this division, too late to guard it.
    if (uStep < 1 || vStep < 1) {
      warning("PatchMesh \"bicubic\": basis step must be >= 1 (uStep={} "
              "vStep={}); ignoring.",
              uStep, vStep);
      return;
    }
  }

  // The counts below run in 64 bits and reach the parameter list saturated
  // at INT_MAX rather than wrapped, so the list's sizing rejects any
  // parameter a mesh too large to count sizes.
  const auto u = static_cast<std::int64_t>(nu);
  const auto v = static_cast<std::int64_t>(nv);
  auto nupatches =
      static_cast<std::int64_t>(bicubicType ? (uPeriodic ? u / uStep : 1 + (u - 4) / uStep) : (uPeriodic ? u : u - 1));
  auto nvpatches =
      static_cast<std::int64_t>(bicubicType ? (vPeriodic ? v / vStep : 1 + (v - 4) / vStep) : (vPeriodic ? v : v - 1));
  if (nupatches < 0) {
    nupatches = 0;
  }
  if (nvpatches < 0) {
    nvpatches = 0;
  }

  // Vertex count is nu*nv for both types; varying is per-axis corner
  // count (patches+1 on a nonperiodic axis, patches on a periodic one,
  // wrapping the last strip back to row/column 0), multiplied; uniform is
  // the patch count outright.
  const auto uVarying = static_cast<std::int64_t>(uPeriodic ? nupatches : nupatches + 1);
  const auto vVarying = static_cast<std::int64_t>(vPeriodic ? nvpatches : nvpatches + 1);

  const auto vertex = saturatedCount(u * v);
  const auto varying = saturatedCount(uVarying * vVarying);
  const auto uniform = saturatedCount(nupatches * nvpatches);

  auto paramList = GMANParameterList(dictionary, n, tokens, parms, vertex, varying, uniform, 1, counts);

  auto transform = GMANTransform(getTransform());

  currentWorld.add(primitiveFactory->getRSPatchMesh(type, nu, uwrap, nv, vwrap, paramList, getOptions(),
                                                    getAttributes(), transform));
}
namespace {

// The predicates that validateNuPatch applies to both its u and v axes. Each
// axis has a separate, full warning literal, so the text a violation prints
// always names the axis that failed. Only the test itself is common to both
// axes.
bool nuPatchOrderValid(int n, int order) { return order >= 1 && n >= order; }

// Index of the first knot less than its predecessor, or -1 when the
// length-(n+order) array is non-decreasing throughout.
int firstDecreasingKnot(int n, int order, RtFloat const* knot) {
  for (auto i = 1; i < n + order; i++) {
    if (knot[i] < knot[i - 1]) {
      return i;
    }
  }
  return -1;
}

bool nuPatchRangeNonEmpty(gman::Real min, gman::Real max) { return min < max; }
bool nuPatchRangeAboveFloor(gman::Real min, RtFloat const* knot, int order) { return min >= knot[order - 1]; }
bool nuPatchRangeBelowCeiling(gman::Real max, RtFloat const* knot, int n) { return max <= knot[n]; }

// RiSpec 3.2's RiNuPatch rules, checked once before the parameter list is
// built: order positive and no greater than its point count, non-decreasing
// knots, both range rules and nu*nv*4 (the float count of the "Pw" case)
// fitting in RtInt. On the first violation it warns once, naming the rule and
// its values, and returns false. The caller then returns without adding
// anything, as RiPatchMeshV does when it ignores a patch.
// The first violated rule determines the one warning, so the sequence below
// (order, overflow, knots, range, each axis checked in turn) is part of the
// contract and may not be reordered.
bool validateNuPatch(int nu, int uorder, RtFloat const* uknot, gman::Real umin, gman::Real umax, int nv, int vorder,
                     RtFloat const* vknot, gman::Real vmin, gman::Real vmax) {
  if (!nuPatchOrderValid(nu, uorder)) {
    warning("NuPatch: nu={} uorder={} violates nu >= uorder >= 1; "
            "ignoring.",
            nu, uorder);
    return false;
  }
  if (!nuPatchOrderValid(nv, vorder)) {
    warning("NuPatch: nv={} vorder={} violates nv >= vorder >= 1; "
            "ignoring.",
            nv, vorder);
    return false;
  }
  if ((long long)nu * (long long)nv * 4 > (long long)INT_MAX) {
    warning("NuPatch: nu={} nv={}, times 4 overflows RtInt; ignoring.", nu, nv);
    return false;
  }
  auto uBadKnot = firstDecreasingKnot(nu, uorder, uknot);
  if (uBadKnot >= 0) {
    warning("NuPatch: uknot[{}]={} is less than uknot[{}]={}, not "
            "non-decreasing; ignoring.",
            uBadKnot, uknot[uBadKnot], uBadKnot - 1, uknot[uBadKnot - 1]);
    return false;
  }
  auto vBadKnot = firstDecreasingKnot(nv, vorder, vknot);
  if (vBadKnot >= 0) {
    warning("NuPatch: vknot[{}]={} is less than vknot[{}]={}, not "
            "non-decreasing; ignoring.",
            vBadKnot, vknot[vBadKnot], vBadKnot - 1, vknot[vBadKnot - 1]);
    return false;
  }
  if (!nuPatchRangeNonEmpty(umin, umax)) {
    warning("NuPatch: umin={} umax={} violates umin < umax; ignoring.", umin, umax);
    return false;
  }
  if (!nuPatchRangeAboveFloor(umin, uknot, uorder)) {
    warning("NuPatch: umin={} is less than uknot[uorder-1]={}; ignoring.", umin, uknot[uorder - 1]);
    return false;
  }
  if (!nuPatchRangeBelowCeiling(umax, uknot, nu)) {
    warning("NuPatch: umax={} exceeds uknot[nu]={}; ignoring.", umax, uknot[nu]);
    return false;
  }
  if (!nuPatchRangeNonEmpty(vmin, vmax)) {
    warning("NuPatch: vmin={} vmax={} violates vmin < vmax; ignoring.", vmin, vmax);
    return false;
  }
  if (!nuPatchRangeAboveFloor(vmin, vknot, vorder)) {
    warning("NuPatch: vmin={} is less than vknot[vorder-1]={}; ignoring.", vmin, vknot[vorder - 1]);
    return false;
  }
  if (!nuPatchRangeBelowCeiling(vmax, vknot, nv)) {
    warning("NuPatch: vmax={} exceeds vknot[nv]={}; ignoring.", vmax, vknot[nv]);
    return false;
  }
  return true;
}

} // namespace

RtVoid GMANRenderManImpl::RiNuPatchV(RtInt nu, RtInt uorder, RtFloat uknot[], RtFloat umin, RtFloat umax, RtInt nv,
                                     RtInt vorder, RtFloat vknot[], RtFloat vmin, RtFloat vmax, RtInt n,
                                     RtToken tokens[], RtPointer parms[]) {
  RiNuPatchV(nu, uorder, uknot, umin, umax, nv, vorder, vknot, vmin, vmax, n, tokens, parms, NULL);
}
RtVoid GMANRenderManImpl::RiNuPatchV(RtInt nu, RtInt uorder, RtFloat uknot[], RtFloat umin, RtFloat umax, RtInt nv,
                                     RtInt vorder, RtFloat vknot[], RtFloat vmin, RtFloat vmax, RtInt n,
                                     RtToken tokens[], RtPointer parms[], RtInt const* counts) {
  if (!allowed(cmdNuPatch)) {
    return;
  }
  if (!renderer) {
    reportNoRendererOnce();
    return;
  }

  if (!validateNuPatch(nu, uorder, uknot, umin, umax, nv, vorder, vknot, vmin, vmax)) {
    return;
  }

  // RiSpec's NuPatch sizing: vertex nu*nv; with nusegments = nu-uorder+1
  // and nvsegments = nv-vorder+1, varying (nusegments+1)*(nvsegments+1),
  // uniform nusegments*nvsegments, facevarying 1.
  const auto nusegments = std::int64_t{nu} - uorder + 1;
  const auto nvsegments = std::int64_t{nv} - vorder + 1;
  const auto vertex = saturatedCount(std::int64_t{nu} * nv);
  const auto varying = saturatedCount((nusegments + 1) * (nvsegments + 1));
  const auto uniform = saturatedCount(nusegments * nvsegments);

  auto paramList = GMANParameterList(dictionary, n, tokens, parms, vertex, varying, uniform, 1, counts);

  // A non-positive "Pw" weight is not itself an RISpec rule; it closes the
  // 0/0 a zero weight would otherwise hand the evaluator's rational
  // division. "Pw" exists only when the parameter list accepted its
  // vertex*4 size, a shorter supplied "Pw" having stopped the file, so this
  // loop is memory-safe.
  auto* pw = paramList.floatData(dictionary.getTokenId(RI_PW));
  if (pw) {
    for (auto i = 0; i < vertex; i++) {
      auto w = pw[4 * i + 3];
      if (w <= 0) {
        warning("NuPatch: control point {} has non-positive \"Pw\" weight "
                "{}; ignoring.",
                i, w);
        return;
      }
    }
  }

  auto transform = GMANTransform(getTransform());

  currentWorld.add(primitiveFactory->getRSNuPatch(nu, uorder, uknot, umin, umax, nv, vorder, vknot, vmin, vmax,
                                                  paramList, getOptions(), getAttributes(), transform));
}

RtVoid GMANRenderManImpl::RiSphereV(RtFloat radius, RtFloat zmin, RtFloat zmax, RtFloat tmax, RtInt n, RtToken tokens[],
                                    RtPointer parms[]) {
  RiSphereV(radius, zmin, zmax, tmax, n, tokens, parms, NULL);
}
RtVoid GMANRenderManImpl::RiSphereV(RtFloat radius, RtFloat zmin, RtFloat zmax, RtFloat tmax, RtInt n, RtToken tokens[],
                                    RtPointer parms[], RtInt const* counts) {
  if (!allowed(cmdSphere)) {
    return;
  }
  if (!renderer) {
    reportNoRendererOnce();
    return;
  }
  auto paramList = GMANParameterList(dictionary, n, tokens, parms, 4, 4, 1, 1, counts);

  auto transform = GMANTransform(getTransform());

  currentWorld.add(
      primitiveFactory->getRSSphere(radius, zmin, zmax, tmax, paramList, getOptions(), getAttributes(), transform));
}
RtVoid GMANRenderManImpl::RiConeV(RtFloat height, RtFloat radius, RtFloat tmax, RtInt n, RtToken tokens[],
                                  RtPointer parms[]) {
  RiConeV(height, radius, tmax, n, tokens, parms, NULL);
}
RtVoid GMANRenderManImpl::RiConeV(RtFloat height, RtFloat radius, RtFloat tmax, RtInt n, RtToken tokens[],
                                  RtPointer parms[], RtInt const* counts) {
  if (!allowed(cmdCone)) {
    return;
  }
  if (!renderer) {
    reportNoRendererOnce();
    return;
  }
  auto paramList = GMANParameterList(dictionary, n, tokens, parms, 4, 4, 1, 1, counts);

  auto transform = GMANTransform(getTransform());

  currentWorld.add(
      primitiveFactory->getRSCone(height, radius, tmax, paramList, getOptions(), getAttributes(), transform));
}
RtVoid GMANRenderManImpl::RiCylinderV(RtFloat radius, RtFloat zmin, RtFloat zmax, RtFloat tmax, RtInt n,
                                      RtToken tokens[], RtPointer parms[]) {
  RiCylinderV(radius, zmin, zmax, tmax, n, tokens, parms, NULL);
}
RtVoid GMANRenderManImpl::RiCylinderV(RtFloat radius, RtFloat zmin, RtFloat zmax, RtFloat tmax, RtInt n,
                                      RtToken tokens[], RtPointer parms[], RtInt const* counts) {
  if (!allowed(cmdCylinder)) {
    return;
  }
  if (!renderer) {
    reportNoRendererOnce();
    return;
  }
  auto paramList = GMANParameterList(dictionary, n, tokens, parms, 4, 4, 1, 1, counts);

  auto transform = GMANTransform(getTransform());

  currentWorld.add(
      primitiveFactory->getRSCylinder(radius, zmin, zmax, tmax, paramList, getOptions(), getAttributes(), transform));
}
RtVoid GMANRenderManImpl::RiHyperboloidV(RtPoint point1, RtPoint point2, RtFloat tmax, RtInt n, RtToken tokens[],
                                         RtPointer parms[]) {
  RiHyperboloidV(point1, point2, tmax, n, tokens, parms, NULL);
}
RtVoid GMANRenderManImpl::RiHyperboloidV(RtPoint point1, RtPoint point2, RtFloat tmax, RtInt n, RtToken tokens[],
                                         RtPointer parms[], RtInt const* counts) {
  if (!allowed(cmdHyperboloid)) {
    return;
  }
  if (!renderer) {
    reportNoRendererOnce();
    return;
  }
  auto paramList = GMANParameterList(dictionary, n, tokens, parms, 4, 4, 1, 1, counts);

  auto transform = GMANTransform(getTransform());

  currentWorld.add(
      primitiveFactory->getRSHyperboloid(point1, point2, tmax, paramList, getOptions(), getAttributes(), transform));
}
RtVoid GMANRenderManImpl::RiParaboloidV(RtFloat rmax, RtFloat zmin, RtFloat zmax, RtFloat tmax, RtInt n,
                                        RtToken tokens[], RtPointer parms[]) {
  RiParaboloidV(rmax, zmin, zmax, tmax, n, tokens, parms, NULL);
}
RtVoid GMANRenderManImpl::RiParaboloidV(RtFloat rmax, RtFloat zmin, RtFloat zmax, RtFloat tmax, RtInt n,
                                        RtToken tokens[], RtPointer parms[], RtInt const* counts) {
  if (!allowed(cmdParaboloid)) {
    return;
  }
  if (!renderer) {
    reportNoRendererOnce();
    return;
  }
  auto paramList = GMANParameterList(dictionary, n, tokens, parms, 4, 4, 1, 1, counts);

  auto transform = GMANTransform(getTransform());

  currentWorld.add(
      primitiveFactory->getRSParaboloid(rmax, zmin, zmax, tmax, paramList, getOptions(), getAttributes(), transform));
}
RtVoid GMANRenderManImpl::RiDiskV(RtFloat height, RtFloat radius, RtFloat tmax, RtInt n, RtToken tokens[],
                                  RtPointer parms[]) {
  RiDiskV(height, radius, tmax, n, tokens, parms, NULL);
}
RtVoid GMANRenderManImpl::RiDiskV(RtFloat height, RtFloat radius, RtFloat tmax, RtInt n, RtToken tokens[],
                                  RtPointer parms[], RtInt const* counts) {
  if (!allowed(cmdDisk)) {
    return;
  }
  if (!renderer) {
    reportNoRendererOnce();
    return;
  }
  auto paramList = GMANParameterList(dictionary, n, tokens, parms, 4, 4, 1, 1, counts);

  auto transform = GMANTransform(getTransform());

  currentWorld.add(
      primitiveFactory->getRSDisk(height, radius, tmax, paramList, getOptions(), getAttributes(), transform));
}
RtVoid GMANRenderManImpl::RiTorusV(RtFloat majrad, RtFloat minrad, RtFloat phimin, RtFloat phimax, RtFloat tmax,
                                   RtInt n, RtToken tokens[], RtPointer parms[]) {
  RiTorusV(majrad, minrad, phimin, phimax, tmax, n, tokens, parms, NULL);
}
RtVoid GMANRenderManImpl::RiTorusV(RtFloat majrad, RtFloat minrad, RtFloat phimin, RtFloat phimax, RtFloat tmax,
                                   RtInt n, RtToken tokens[], RtPointer parms[], RtInt const* counts) {
  if (!allowed(cmdTorus)) {
    return;
  }
  if (!renderer) {
    reportNoRendererOnce();
    return;
  }
  auto paramList = GMANParameterList(dictionary, n, tokens, parms, 4, 4, 1, 1, counts);

  auto transform = GMANTransform(getTransform());

  currentWorld.add(primitiveFactory->getRSTorus(majrad, minrad, phimin, phimax, tmax, paramList, getOptions(),
                                                getAttributes(), transform));
}

RtVoid GMANRenderManImpl::RiBlobbyV(RtInt /*nleaf*/, RtInt /*ncode*/, RtInt /*code*/[], RtInt /*nflt*/,
                                    RtFloat /*flt*/[], RtInt /*nstr*/, RtToken /*str*/[], RtInt /*n*/,
                                    RtToken /*tokens*/[], RtPointer /*parms*/[]) {
  if (!allowed(cmdBlobby)) {
    return;
  }
}
RtVoid GMANRenderManImpl::RiPointsV(RtInt /*npoints*/, RtInt /*n*/, RtToken /*tokens*/[], RtPointer /*parms*/[]) {
  if (!allowed(cmdPoints)) {
    return;
  }
}
RtVoid GMANRenderManImpl::RiCurvesV(RtToken /*type*/, RtInt /*ncurves*/, RtInt /*nvertices*/[], RtToken /*wrap*/,
                                    RtInt /*n*/, RtToken /*tokens*/[], RtPointer /*parms*/[]) {
  if (!allowed(cmdCurves)) {
    return;
  }
}
RtVoid GMANRenderManImpl::RiSubdivisionMeshV(RtToken mask, RtInt nf, RtInt nverts[], RtInt verts[], RtInt ntags,
                                             RtToken tags[], RtInt numargs[], RtInt intargs[], RtFloat floatargs[],
                                             RtInt n, RtToken tokens[], RtPointer parms[]) {
  RiSubdivisionMeshV(mask, nf, nverts, verts, ntags, tags, numargs, intargs, floatargs, n, tokens, parms, NULL);
}
RtVoid GMANRenderManImpl::RiSubdivisionMeshV(RtToken mask, RtInt nf, RtInt nverts[], RtInt verts[], RtInt ntags,
                                             RtToken tags[], RtInt numargs[], RtInt intargs[], RtFloat floatargs[],
                                             RtInt n, RtToken tokens[], RtPointer parms[], RtInt const* counts) {
  if (!allowed(cmdSubdivisionMesh)) {
    return;
  }
  if (!renderer) {
    reportNoRendererOnce();
    return;
  }

  const auto request = gman::SubdivisionRequest{mask,    nf,        nverts, verts,  ntags, tags,  numargs,
                                                intargs, floatargs, n,      tokens, parms, counts};
  const auto camera = gman::resolveViewingSystemInputs(getOptions(), dictionary);
  auto transform = GMANTransform(getTransform());

  const auto mesh = gman::subdivisionMesh(request, dictionary, camera, transform);
  if (!mesh) {
    return;
  }
  if (gman::appearanceOf(getAttributes()).areaLight != nullptr) {
    warning("SubdivisionMesh: this lamp has {} triangles. The ray tracer and the path tracer read them all for each "
            "light sample, so its light is slow there.",
            mesh->faceCount());
  }

  currentWorld.add(primitiveFactory->getRSPolygonMesh(*mesh, getOptions(), getAttributes(), transform));
}

RtVoid GMANRenderManImpl::RiProcedural(RtPointer /*data*/, RtBound /*bound*/,
                                       RtVoid (* /*subdivfunc*/)(RtPointer, RtFloat),
                                       RtVoid (* /*freefunc*/)(RtPointer)) {
  if (!allowed(cmdProcedural)) {
    return;
  }
}
RtVoid GMANRenderManImpl::RiGeometryV(RtToken /*type*/, RtInt /*n*/, RtToken /*tokens*/[], RtPointer /*parms*/[]) {
  if (!allowed(cmdGeometry)) {
    return;
  }
}

// ****************************************************
// ******* ******* ******* MISC ******* ******* *******
// ****************************************************
RtVoid GMANRenderManImpl::RiMakeTextureV(char* pic, char* tex, RtToken swrap, RtToken twrap,
                                         RtFilterFunc /*filterfunc*/, RtFloat /*swidth*/, RtFloat /*twidth*/,
                                         RtInt /*n*/, RtToken /*tokens*/[], RtPointer /*parms*/[]) {
  if (!allowed(cmdMakeTexture)) {
    return;
  }
  gman::makeTexture(pic, tex, swrap, twrap, textures);
}
RtVoid GMANRenderManImpl::RiMakeBumpV(char* /*pic*/, char* /*tex*/, RtToken /*swrap*/, RtToken /*twrap*/,
                                      RtFilterFunc /*filterfunc*/, RtFloat /*swidth*/, RtFloat /*twidth*/, RtInt /*n*/,
                                      RtToken /*tokens*/[], RtPointer /*parms*/[]) {
  if (!allowed(cmdMakeBump)) {
    return;
  }
}
RtVoid GMANRenderManImpl::RiMakeLatLongEnvironmentV(char* pic, char* tex, RtFilterFunc /*filterfunc*/,
                                                    RtFloat /*swidth*/, RtFloat /*twidth*/, RtInt /*n*/,
                                                    RtToken /*tokens*/[], RtPointer /*parms*/[]) {
  if (!allowed(cmdMakeLatLongEnvironment)) {
    return;
  }
  gman::makeLatLongEnvironment(pic, tex, textures);
}
RtVoid GMANRenderManImpl::RiMakeCubeFaceEnvironmentV(char* /*px*/, char* /*nx*/, char* /*py*/, char* /*ny*/,
                                                     char* /*pz*/, char* /*nz*/, char* /*tex*/, RtFloat /*fov*/,
                                                     RtFilterFunc /*filterfunc*/, RtFloat /*swidth*/,
                                                     RtFloat /*ywidth*/, RtInt /*n*/, RtToken /*tokens*/[],
                                                     RtPointer /*parms*/[]) {
  if (!allowed(cmdMakeCubeFaceEnvironment)) {
    return;
  }
}
RtVoid GMANRenderManImpl::RiMakeShadowV(char* /*pic*/, char* /*tex*/, RtInt /*n*/, RtToken /*tokens*/[],
                                        RtPointer /*parms*/[]) {
  if (!allowed(cmdMakeShadow)) {
    return;
  }
}

// ******************************************************************
// ******* ******* ******* ERROR HANDLER ******* ******* *******
// ******************************************************************

// Present on the interface and absent from this class until phase 0. It
// installs the handler GMANHandleError dispatches through.
RtVoid GMANRenderManImpl::RiErrorHandler(RtErrorHandler handler) { GMANErrorHandler = handler; }
