/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2001, 2000, 1999  John Cairns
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

#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring> /* strcmp, memcpy -- libstdc++ does not pull these in
                      * transitively the way libc++ does */
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <istream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

#include <zlib.h>

#include "gmandictionary.h"
#include "gmanerror.h"
#include "gmanlog.h"
#include "gmanrenderman.h"
#include "gmanribparse.h"
#include "gmanribtokenize.h"
#include "ri.h"
// the concrete renderer: dispatchWithCounts (below) dynamic_casts to it to
// reach each request's counts-aware overload
#include "gmanrendermanimpl.h"

namespace {

constexpr std::size_t RgbComponents = 3;

namespace fs = std::filesystem;

bool fileExists(const std::string& path) {
  auto ec = std::error_code();
  return fs::exists(path, ec);
}

std::string dirName(const std::string& path) {
  auto p = fs::path(path);
  auto dir = p.parent_path();
  return dir.empty() ? std::string(".") : dir.string();
}

std::string canonicalOrSelf(const std::string& path) {
  auto ec = std::error_code();
  auto canonical = fs::canonical(path, ec);
  return ec ? path : canonical.string();
}

// RiBasis's five standard bases, looked up by RISpec name.
bool basisByName(const std::string& name, RtBasis& basis) {
  auto lower = name;
  for (auto i = std::string::size_type{0}; i < lower.size(); ++i) {
    lower[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(lower[i])));
  }
  const RtBasis* match = nullptr;
  if (lower == "bezier") {
    match = &RiBezierBasis;
  } else if (lower == "b-spline" || lower == "bspline") {
    match = &RiBSplineBasis;
  } else if (lower == "catmull-rom" || lower == "catmullrom") {
    match = &RiCatmullRomBasis;
  } else if (lower == "hermite") {
    match = &RiHermiteBasis;
  } else if (lower == "power") {
    match = &RiPowerBasis;
  }
  if (match == nullptr) {
    return false;
  }
  std::memcpy(basis, *match, sizeof(RtBasis));
  return true;
}

// RiPixelFilter's five standard filters, looked up by RISpec name -- the
// names GMANASCII::RiPixelFilter (libgmanrib/gmanascii.cpp) already writes
// for the reverse direction.
bool filterByName(const std::string& name, RtFilterFunc& filterfunc) {
  auto lower = name;
  for (auto i = std::string::size_type{0}; i < lower.size(); ++i) {
    lower[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(lower[i])));
  }
  if (lower == "box") {
    filterfunc = RiBoxFilter;
  } else if (lower == "triangle") {
    filterfunc = RiTriangleFilter;
  } else if (lower == "catmull-rom") {
    filterfunc = RiCatmullRomFilter;
  } else if (lower == "sinc") {
    filterfunc = RiSincFilter;
  } else if (lower == "gaussian") {
    filterfunc = RiGaussianFilter;
  } else {
    return false;
  }
  return true;
}

// Heap copy of s, including its null terminator. The RI API takes char*,
// so a parsed string handed to it needs its own heap-owned copy; the
// unique_ptr's default deleter is delete[], matching the copy's allocation
// exactly. A caller that needs a raw char* past this function's return
// takes it with .release() and keeps releasing it with delete[] itself.
std::unique_ptr<char[]> duplicateCString(std::string const& s) {
  auto dup = std::make_unique<char[]>(s.size() + 1);
  std::memcpy(dup.get(), s.c_str(), s.size() + 1);
  return dup;
}

// A RIB file is an untrusted caller: the array lengths it actually supplied
// for a request's parameter list ride beside the RI-mandated signature only
// on GMANRenderManImpl, whose parameter list stops the file when an array is
// shorter than its declared size instead of reading past it. request is a
// generic lambda taking the renderer reference and a trailing pack for those
// lengths; the pack holds counts on the GMANRenderManImpl path and is empty
// otherwise, so the same call expression resolves to either overload.
template <typename Request> void dispatchWithCounts(GMANRenderMan& renderMan, RtInt const* counts, Request&& request) {
  if (auto* impl = dynamic_cast<GMANRenderManImpl*>(&renderMan)) {
    request(*impl, counts);
  } else {
    request(renderMan);
  }
}

void requireColorSampleCount(char const* request, std::size_t length, RtInt count) {
  if (length != static_cast<std::size_t>(count)) {
    throw GMANError(
        RIE_CONSISTENCY, RIE_ERROR,
        std::format("{}: array length {} does not match the color sample count {}.", request, length, count).c_str());
  }
}

void requireConsistentColorSamples(std::vector<RtFloat> const& nRGB, std::vector<RtFloat> const& RGBn) {
  if (nRGB.size() != RGBn.size() || nRGB.size() % RgbComponents != 0) {
    throw GMANError(RIE_CONSISTENCY, RIE_ERROR,
                    std::format("ColorSamples: nRGB holds {} values and RGBn holds {}; both must hold the same "
                                "multiple of {}",
                                nRGB.size(), RGBn.size(), RgbComponents)
                        .c_str());
  }
}

void requireOneColorSample(std::vector<RtFloat> const& nRGB) {
  if (nRGB.empty()) {
    throw GMANError(RIE_RANGE, RIE_ERROR, "ColorSamples: nRGB and RGBn are empty; at least one sample is required");
  }
}

void requireFiniteColorSamples(std::vector<RtFloat> const& matrix, char const* name) {
  for (auto i = std::size_t{0}; i < matrix.size(); ++i) {
    if (!std::isfinite(matrix[i])) {
      throw GMANError(RIE_RANGE, RIE_ERROR, std::format("ColorSamples: {} element {} is not finite", name, i).c_str());
    }
  }
}

enum class LiteralKind { empty, string, number };

struct Declaration {
  GMANTokenEntry::TokenType type;
  std::int64_t minimumCount;
};

std::optional<Declaration> declarationOf(GMANDictionary& dictionary, std::string const& token) {
  try {
    const auto id = dictionary.getTokenId(token);
    const auto type = dictionary.getType(id);
    const auto width = static_cast<std::int64_t>(dictionary.getTypeSize(type));
    return Declaration{type, width * dictionary.getQuantity(id)};
  } catch (GMANError&) {
    return std::nullopt;
  }
}

std::string contradiction(Declaration const& declaration, LiteralKind literal, std::int64_t supplied) {
  const auto declaredString = declaration.type == GMANTokenEntry::STRING;
  if (literal == LiteralKind::string && !declaredString) {
    return "a string was supplied for a numeric parameter";
  }
  if (literal == LiteralKind::number && declaredString) {
    return "a number was supplied for a string parameter";
  }
  // The request owns the vertex, varying and uniform counts that size the
  // full array, so the parser can require only one element of the type.
  if (supplied < declaration.minimumCount) {
    return std::format("{} of the {} declared values supplied; the array is shorter than the request requires",
                       supplied, declaration.minimumCount);
  }
  return {};
}

} // namespace

/*
 * Global static data
 *
 */
const int GMANRIBParse::nKeywords = 0;
RtToken* GMANRIBParse::KeywordTable = NULL;

// A RIB that reads itself, directly or through a chain of archives, is a
// hang without a depth cap.
const int GMANRIBParse::maxArchiveDepth = 64;

/*
 * RenderMan API gmanribparse
 *
 */

// default constructor
GMANRIBParse::GMANRIBParse(GMANRenderMan& renderman, char const* rib, RtToken name)
    : handlersRegistered(false), renderMan(renderman), ribStream(openRibStream(rib)) {
  includeDirs.push_back(dirName(std::string(rib)));
  openArchives.push_back(canonicalOrSelf(std::string(rib)));

  renderMan.RiBegin(name);
};

// default destructor
GMANRIBParse::~GMANRIBParse() { renderMan.RiEnd(); };

RtBoolean GMANRIBParse::addHandler(RtToken keyword, RIBHandler handler) {

  // attempt to find keyword
  auto handlerIter = tokenHandlerMap.find(keyword);
  if (handlerIter == tokenHandlerMap.end()) {

    tokenHandlerMap.insert(TokenHandlerMap::value_type(keyword, handler));

    return RI_TRUE;
  }
  return RI_FALSE;
}

RtVoid GMANRIBParse::addDefaultHandlers(RtVoid) {
#if 0
  for(int i=0; i=nKeywords; i++) {
    // ignore return
    (void)addHandler(KeywordTable[i], defaultHandler);
  };
#endif
}

RtVoid GMANRIBParse::parse(RtVoid) {

  // add all handlers
  if (!handlersRegistered) {
    addHandlers();

    // add default handlers
    addDefaultHandlers();

    handlersRegistered = true;
  }

  parseStream();

  // The set of unrecognized request names, each reported once here rather
  // than as a warning per occurrence -- a RIB with 40,000 calls to the
  // same unrecognized request must not produce 40,000 warnings.
  if (!skippedRequests.empty()) {
    auto list = std::string();
    for (auto it = skippedRequests.begin(); it != skippedRequests.end(); ++it) {
      if (!list.empty()) {
        list += ", ";
      }
      list += *it;
    }
    warning("RIB: unrecognized requests skipped: {}", list.c_str());
  }
}

RtVoid GMANRIBParse::parseStream(RtVoid) {

  /* A GMANError thrown out of a request handler -- malformed parameter list,
   * bad token, unreadable archive -- unwinds past the end of the loop body,
   * so releasing the pending parameters there would miss every error path.
   * The guard runs on both. */
  struct PendingParamGuard {
    GMANRIBParse* parser;
    ~PendingParamGuard() { parser->freePendingParams(); }
  };

  while (true) {
    auto const& tok = nextToken();

    if (tok.getType() == GMANToken::END_OF_FILE) {
      break;
    }

    auto guard = PendingParamGuard{this};

    switch (tok.getType()) {
    case GMANToken::STRING:
      debug("String token: \"{}\"", tok.getString().c_str());
      break;
    case GMANToken::REAL:
    case GMANToken::LONGINT: {
      auto error = GMANError(RIE_SYNTAX, RIE_ERROR, "Unexpected number.");
      GMANHandleError(error);
      break;
    }
    case GMANToken::RI_VERSION:
      debug("Keyword token: Version");
      nextFloat();
      // FIXME: Maybe do something
      break;
    case GMANToken::RI_OPTION:
      debug("Keyword token: Option");
      parseOption();
      break;
    case GMANToken::RI_DISPLAY:
      debug("Keyword token: Display");
      parseDisplay();
      break;
    case GMANToken::RI_FORMAT:
      debug("Keyword token: Format");
      parseFormat();
      break;
    case GMANToken::RI_PROJECTION:
      debug("Keyword token: Projection");
      parseProjection();
      break;
    case GMANToken::RI_GEOMETRIC_APPROXIMATION:
      debug("Keyword token: GeometricApproximation");
      parseGeometricApproximation();
      break;
    case GMANToken::RI_SHADING_INTERPOLATION:
      debug("Keyword token: ShadingInterpolation");
      parseShadingInterpolation();
      break;
    case GMANToken::RI_SHADING_RATE:
      debug("Keyword token: ShadingRate");
      parseShadingRate();
      break;
    case GMANToken::RI_ORIENTATION:
      debug("Keyword token: Orientation");
      parseOrientation();
      break;
    case GMANToken::RI_REVERSE_ORIENTATION:
      debug("Keyword token: ReverseOrientation");
      renderMan.RiReverseOrientation();
      break;
    case GMANToken::RI_PIXEL_SAMPLES:
      debug("Keyword token: PixelSamples");
      parsePixelSamples();
      break;
    case GMANToken::RI_PIXEL_VARIANCE:
      debug("Keyword token: PixelVariance");
      parsePixelVariance();
      break;
    case GMANToken::RI_EXPOSURE:
      debug("Keyword token: Exposure");
      parseExposure();
      break;
    case GMANToken::RI_QUANTIZE:
      debug("Keyword token: Quantize");
      parseQuantize();
      break;
    case GMANToken::RI_DEPTH_OF_FIELD:
      debug("Keyword token: DepthOfField");
      parseDepthOfField();
      break;
    case GMANToken::RI_SHUTTER:
      debug("Keyword token: Shutter");
      parseShutter();
      break;
    case GMANToken::RI_HIDER:
      debug("Keyword token: Hider");
      parseHider();
      break;
    case GMANToken::RI_COLOR_SAMPLES:
      debug("Keyword token: ColorSamples");
      parseColorSamples();
      break;
    case GMANToken::RI_CROP_WINDOW:
      debug("Keyword token: CropWindow");
      parseCropWindow();
      break;
    case GMANToken::RI_SCREEN_WINDOW:
      debug("Keyword token: ScreenWindow");
      parseScreenWindow();
      break;
    case GMANToken::RI_CLIPPING:
      debug("Keyword token: Clipping");
      parseClipping();
      break;
    case GMANToken::RI_DECLARE:
      debug("Keyword token: Declare");
      parseDeclare();
      break;
    case GMANToken::RI_ATTRIBUTE:
      debug("Keyword token: Attribute");
      parseAttribute();
      break;
    case GMANToken::RI_WORLD_BEGIN:
      renderMan.RiWorldBegin();
      break;
    case GMANToken::RI_WORLD_END:
      debug("Keyword token: WorldEnd");
      renderMan.RiWorldEnd();
      break;
    case GMANToken::RI_ATTRIBUTE_BEGIN:
      debug("Keyword token: AttributeBegin");
      renderMan.RiAttributeBegin();
      break;
    case GMANToken::RI_ATTRIBUTE_END:
      debug("Keyword token: AttributeEnd");
      renderMan.RiAttributeEnd();
      break;
    case GMANToken::RI_TRANSFORM_BEGIN:
      debug("Keyword token: TransformBegin");
      renderMan.RiTransformBegin();
      break;
    case GMANToken::RI_TRANSFORM_END:
      debug("Keyword token: TransformEnd");
      renderMan.RiTransformEnd();
      break;
    case GMANToken::RI_FRAME_BEGIN:
      debug("Keyword token: FrameBegin");
      renderMan.RiFrameBegin(nextInt());
      break;
    case GMANToken::RI_FRAME_END:
      debug("Keyword token: FrameEnd");
      renderMan.RiFrameEnd();
      break;
    case GMANToken::RI_MOTION_BEGIN:
      debug("Keyword token: MotionBegin");
      parseMotionBegin();
      break;
    case GMANToken::RI_MOTION_END:
      debug("Keyword token: MotionEnd");
      parseMotionEnd();
      break;
    case GMANToken::RI_OBJECT_BEGIN:
      debug("Keyword token: ObjectBegin");
      parseObjectBegin();
      break;
    case GMANToken::RI_OBJECT_END:
      debug("Keyword token: ObjectEnd");
      parseObjectEnd();
      break;
    case GMANToken::RI_COLOR:
      debug("Keyword token: Color");
      parseColor();
      break;
    case GMANToken::RI_OPACITY:
      debug("Keyword token: Opacity");
      parseOpacity();
      break;
    case GMANToken::RI_LIGHT_SOURCE:
      debug("Keyword token: LightSource");
      parseLightSource();
      break;
    case GMANToken::RI_AREA_LIGHT_SOURCE:
      debug("Keyword token: AreaLightSource");
      parseAreaLightSource();
      break;
    case GMANToken::RI_SURFACE:
      debug("Keyword token: Surface");
      parseSurface();
      break;
    case GMANToken::RI_COORDINATE_SYSTEM:
      debug("Keyword token: CoordinateSystem");
      parseCoordinateSystem();
      break;
    case GMANToken::RI_IDENTITY:
      debug("Keyword token: Identity");
      renderMan.RiIdentity();
      break;
    case GMANToken::RI_TRANSFORM:
      debug("Keyword token: Transform");
      parseTransform();
      break;
    case GMANToken::RI_CONCAT_TRANSFORM:
      debug("Keyword token: ConcatTransform");
      parseConcatTransform();
      break;
    case GMANToken::RI_TRANSLATE:
      debug("Keyword token: Translate");
      parseTranslate();
      break;
    case GMANToken::RI_ROTATE:
      debug("Keyword token: Rotate");
      parseRotate();
      break;
    case GMANToken::RI_SCALE:
      debug("Keyword token: Scale");
      parseScale();
      break;
    case GMANToken::RI_SPHERE:
      debug("Keyword token: Sphere");
      parseSphere();
      break;
    case GMANToken::RI_CONE:
      debug("Keyword token: Cone");
      parseCone();
      break;
    case GMANToken::RI_CYLINDER:
      debug("Keyword token: Cylinder");
      parseCylinder();
      break;
    case GMANToken::RI_SIDES:
      debug("Keyword token: Sides");
      parseSides();
      break;
    case GMANToken::RI_HYPERBOLOID:
      debug("Keyword token: Hyperboloid");
      parseHyperboloid();
      break;
    case GMANToken::RI_PARABOLOID:
      debug("Keyword token: Paraboloid");
      parseParaboloid();
      break;
    case GMANToken::RI_TORUS:
      debug("Keyword token: Torus");
      parseTorus();
      break;
    case GMANToken::RI_DISK:
      debug("Keyword token: Disk");
      parseDisk();
      break;
    case GMANToken::RI_POLYGON:
      debug("Keyword token: Polygon");
      parsePolygon();
      break;
    case GMANToken::RI_GENERAL_POLYGON:
      debug("Keyword token: GeneralPolygon");
      parseGeneralPolygon();
      break;
    case GMANToken::RI_POINTS:
      debug("Keyword token: Points");
      parsePoints();
      break;
    case GMANToken::RI_POINTS_POLYGONS:
      debug("Keyword token: PointsPolygons");
      parsePointsPolygons();
      break;
    case GMANToken::RI_POINTS_GENERAL_POLYGONS:
      debug("Keyword token: PointsGeneralPolygons");
      parsePointsGeneralPolygons();
      break;
    case GMANToken::RI_PATCH:
      debug("Keyword token: Patch");
      parsePatch();
      break;
    case GMANToken::RI_NU_PATCH:
      debug("Keyword token: NuPatch");
      parseNuPatch();
      break;
    case GMANToken::RI_PATCH_MESH:
      debug("Keyword token: PatchMesh");
      parsePatchMesh();
      break;
    case GMANToken::RI_TEXTURE_COORDINATES:
      debug("Keyword token: TextureCoordinates");
      parseTextureCoordinates();
      break;
    case GMANToken::RI_READ_ARCHIVE:
      debug("Keyword token: ReadArchive");
      parseReadArchive();
      break;
    case GMANToken::RI_OBJECT_INSTANCE:
      debug("Keyword token: ObjectInstance");
      parseObjectInstance();
      break;
    case GMANToken::RI_BASIS:
      debug("Keyword token: Basis");
      parseBasis();
      break;
    case GMANToken::RI_ATMOSPHERE:
      debug("Keyword token: Atmosphere");
      parseAtmosphere();
      break;
    case GMANToken::RI_DISPLACEMENT:
      debug("Keyword token: Displacement");
      parseDisplacement();
      break;
    case GMANToken::RI_IMAGER:
      debug("Keyword token: Imager");
      parseImager();
      break;
    case GMANToken::RI_ILLUMINATE:
      debug("Keyword token: Illuminate");
      parseIlluminate();
      break;
    case GMANToken::RI_CURVES:
      debug("Keyword token: Curves (parse-only)");
      parseCurves();
      break;
    case GMANToken::RI_BLOBBY:
      debug("Keyword token: Blobby (parse-only)");
      parseBlobby();
      break;
    case GMANToken::RI_SUBDIVISION_MESH:
      debug("Keyword token: SubdivisionMesh (parse-only)");
      parseSubdivisionMesh();
      break;
    case GMANToken::RI_PROCEDURAL:
      debug("Keyword token: Procedural (parse-only)");
      parseProcedural();
      break;
    case GMANToken::RI_SOLID_BEGIN:
      debug("Keyword token: SolidBegin (parse-only)");
      parseSolidBegin();
      break;
    case GMANToken::RI_SOLID_END:
      debug("Keyword token: SolidEnd (parse-only)");
      parseSolidEnd();
      break;
    case GMANToken::RI_DETAIL:
      debug("Keyword token: Detail (parse-only)");
      parseDetail();
      break;
    case GMANToken::RI_DETAIL_RANGE:
      debug("Keyword token: DetailRange (parse-only)");
      parseDetailRange();
      break;
    case GMANToken::RI_RELATIVE_DETAIL:
      debug("Keyword token: RelativeDetail (parse-only)");
      parseRelativeDetail();
      break;
    case GMANToken::RI_SKEW:
      debug("Keyword token: Skew (parse-only)");
      parseSkew();
      break;
    case GMANToken::RI_MATTE:
      debug("Keyword token: Matte (parse-only)");
      parseMatte();
      break;
    case GMANToken::RI_TRIM_CURVE:
      debug("Keyword token: TrimCurve (parse-only)");
      parseTrimCurve();
      break;
    case GMANToken::RI_ERROR_HANDLER:
      debug("Keyword token: ErrorHandler (parse-only)");
      parseErrorHandler();
      break;
    case GMANToken::RI_ARCHIVE_RECORD:
      debug("Keyword token: ArchiveRecord (parse-only)");
      parseArchiveRecord();
      break;
    case GMANToken::RI_MAKE_TEXTURE:
      debug("Keyword token: MakeTexture");
      parseMakeTexture();
      break;
    case GMANToken::RI_MAKE_BUMP:
      debug("Keyword token: MakeBump (parse-only)");
      parseMakeBump();
      break;
    case GMANToken::RI_MAKE_LAT_LONG_ENVIRONMENT:
      debug("Keyword token: MakeLatLongEnvironment");
      parseMakeLatLongEnvironment();
      break;
    case GMANToken::RI_MAKE_CUBE_FACE_ENVIRONMENT:
      debug("Keyword token: MakeCubeFaceEnvironment (parse-only)");
      parseMakeCubeFaceEnvironment();
      break;
    case GMANToken::RI_MAKE_SHADOW:
      debug("Keyword token: MakeShadow (parse-only)");
      parseMakeShadow();
      break;
    case GMANToken::RI_IF_BEGIN:
      debug("Keyword token: IfBegin (parse-only)");
      parseIfBegin();
      break;
    case GMANToken::RI_ELSE_IF:
      debug("Keyword token: ElseIf (parse-only)");
      parseElseIf();
      break;
    case GMANToken::RI_ELSE:
      debug("Keyword token: Else (parse-only)");
      parseElse();
      break;
    case GMANToken::RI_IF_END:
      debug("Keyword token: IfEnd (parse-only)");
      parseIfEnd();
      break;
    case GMANToken::RI_PIXEL_FILTER:
      debug("Keyword token: PixelFilter (parse-only)");
      parsePixelFilter();
      break;
    case GMANToken::RI_UNKNOWN_REQUEST:
      skipUnknownRequest(tok.getString());
      break;
    default:
      debug("Unknown token type: {}", static_cast<int>(tok.getType()));
      auto error = GMANError(RIE_BADFILE, RIE_WARNING, "Unknown token in ribfile");
      throw(error);
      break;
    }

    // Whatever this request's own RiXxxV call needed from its parameter
    // list, it took by the time control returns here -- either copied into
    // a GMANParameterList, or (most Ri*V bodies are still stubs) not at
    // all. PendingParamGuard releases them as the iteration ends, by either
    // path.
  }
}

RtFloat GMANRIBParse::nextFloat() {
  auto const& tok = nextToken();

  RtFloat real;

  if (tok.getType() == GMANToken::REAL) {
    real = tok.getReal();
  } else if (tok.getType() == GMANToken::LONGINT) {
    real = (RtFloat)tok.getInt();
  } else {
    auto error = GMANError(RIE_BADFILE, RIE_ERROR, "Expecting float token");
    throw(error);
  }

  return real;
}

RtInt GMANRIBParse::nextInt() {
  auto const& tok = nextToken();

  if (tok.getType() != GMANToken::LONGINT) {
    auto error = GMANError(RIE_BADFILE, RIE_ERROR, "Expecting int token");
    throw(error);
  }

  return tok.getInt();
}

std::string GMANRIBParse::copyStringToken() {
  auto const& tok = nextToken();

  if (tok.getType() != GMANToken::STRING) {
    auto error = GMANError(RIE_BADFILE, RIE_ERROR, "Expecting string token");
    throw(error);
  }

  return tok.getString();
}

RtVoid GMANRIBParse::parseOption(RtVoid) {
  const auto name = copyStringToken();

  auto [n, tokens, parms, counts] = parseParameterList("Option");

  renderMan.RiOptionV(name.c_str(), n, tokens, parms);
}

RtVoid GMANRIBParse::parseDisplay(RtVoid) {
  const auto name = copyStringToken();
  const auto type = copyStringToken();
  const auto mode = copyStringToken();

  auto [n, tokens, parms, counts] = parseParameterList("Display");

  // RiDisplayV's name parameter is char* rather than const char* for
  // historical reasons; it only reads through it.
  renderMan.RiDisplayV(const_cast<char*>(name.c_str()), type.c_str(), mode.c_str(), n, tokens, parms);
}

RtVoid GMANRIBParse::parseFormat(RtVoid) {
  auto xresolution = nextInt();
  auto yresolution = nextInt();
  auto pixelaspectratio = nextFloat();

  renderMan.RiFormat(xresolution, yresolution, pixelaspectratio);
}

RtVoid GMANRIBParse::parseProjection(RtVoid) {
  const auto name = copyStringToken();

  auto [n, tokens, parms, counts] = parseParameterList("Projection");

  renderMan.RiProjectionV(name.c_str(), n, tokens, parms);
}

RtVoid GMANRIBParse::parseGeometricApproximation(RtVoid) {
  const auto type = copyStringToken();
  auto value = nextFloat();

  renderMan.RiGeometricApproximation(type.c_str(), value);
}

RtVoid GMANRIBParse::parseShadingInterpolation(RtVoid) {

  const auto type = copyStringToken();

  renderMan.RiShadingInterpolation(type.c_str());
}

RtVoid GMANRIBParse::parseShadingRate(RtVoid) {

  auto size = nextFloat();

  renderMan.RiShadingRate(size);
}

RtVoid GMANRIBParse::parseOrientation(RtVoid) {

  const auto orientation = copyStringToken();

  renderMan.RiOrientation(orientation.c_str());
}

RtVoid GMANRIBParse::parsePixelSamples(RtVoid) {

  auto xsamples = nextFloat();
  auto ysamples = nextFloat();

  renderMan.RiPixelSamples(xsamples, ysamples);
}

RtVoid GMANRIBParse::parsePixelVariance(RtVoid) {

  auto variance = nextFloat();

  renderMan.RiPixelVariance(variance);
}

RtVoid GMANRIBParse::parseExposure(RtVoid) {

  auto gain = nextFloat();
  auto gamma = nextFloat();

  renderMan.RiExposure(gain, gamma);
}

RtVoid GMANRIBParse::parseQuantize(RtVoid) {

  const auto type = copyStringToken();
  auto one = nextInt();
  auto min = nextInt();
  auto max = nextInt();
  auto amplitude = nextFloat();

  renderMan.RiQuantize(type.c_str(), one, min, max, amplitude);
}

RtVoid GMANRIBParse::parseDepthOfField(RtVoid) {

  auto fstop = nextFloat();
  auto focallength = nextFloat();
  auto focaldistance = nextFloat();

  renderMan.RiDepthOfField(fstop, focallength, focaldistance);
}

RtVoid GMANRIBParse::parseShutter(RtVoid) {

  auto min = nextFloat();
  auto max = nextFloat();

  renderMan.RiShutter(min, max);
}

RtVoid GMANRIBParse::parseHider(RtVoid) {

  const auto type = copyStringToken();

  auto [n, tokens, parms, counts] = parseParameterList("Hider");

  renderMan.RiHiderV(type.c_str(), n, tokens, parms);
}

RtVoid GMANRIBParse::parseColorSamples(RtVoid) {
  auto nRGB = parseArray().toRtFloatVector();
  auto RGBn = parseArray().toRtFloatVector();

  requireConsistentColorSamples(nRGB, RGBn);
  requireOneColorSample(nRGB);
  requireFiniteColorSamples(nRGB, "nRGB");
  requireFiniteColorSamples(RGBn, "RGBn");

  renderMan.RiColorSamples(static_cast<RtInt>(nRGB.size() / RgbComponents), nRGB.data(), RGBn.data());
}

RtVoid GMANRIBParse::parseCropWindow(RtVoid) {

  auto xmin = nextFloat();
  auto xmax = nextFloat();
  auto ymin = nextFloat();
  auto ymax = nextFloat();

  renderMan.RiCropWindow(xmin, xmax, ymin, ymax);
}

RtVoid GMANRIBParse::parseScreenWindow(RtVoid) {

  auto left = nextFloat();
  auto right = nextFloat();
  auto bottom = nextFloat();
  auto top = nextFloat();

  renderMan.RiScreenWindow(left, right, bottom, top);
}

RtVoid GMANRIBParse::parseClipping(RtVoid) {

  auto nearDist = nextFloat();
  auto farDist = nextFloat();

  renderMan.RiClipping(nearDist, farDist);
}

RtVoid GMANRIBParse::parseDeclare(RtVoid) {

  const auto name = copyStringToken();
  const auto declaration = copyStringToken();

  renderMan.RiDeclare(name.c_str(), declaration.c_str());
}

RtVoid GMANRIBParse::parseAttribute(RtVoid) {

  const auto name = copyStringToken();

  auto [n, tokens, parms, counts] = parseParameterList("Attribute");

  renderMan.RiAttributeV(name.c_str(), n, tokens, parms);
}

RtVoid GMANRIBParse::parseColor(RtVoid) {
  const auto number = renderMan.colorSampleCount();

  auto color = std::vector<RtFloat>(number);
  auto const& lookAhead = peekToken();
  if (lookAhead.getType() == GMANToken::LEFT_BRACKET) {
    auto tokenVector = parseArray();
    requireColorSampleCount("Color", tokenVector.size(), number);
    color = tokenVector.toRtFloatVector();
  } else {
    for (auto i = 0; i < number; i++) {
      color[i] = nextFloat();
    }
  }

  renderMan.RiColor(color.data());
}

RtVoid GMANRIBParse::parseOpacity(RtVoid) {
  const auto number = renderMan.colorSampleCount();

  auto color = std::vector<RtFloat>(number);
  auto const& lookAhead = peekToken();
  if (lookAhead.getType() == GMANToken::LEFT_BRACKET) {
    auto tokenVector = parseArray();
    requireColorSampleCount("Opacity", tokenVector.size(), number);
    color = tokenVector.toRtFloatVector();
  } else {
    for (auto i = 0; i < number; i++) {
      color[i] = nextFloat();
    }
  }

  renderMan.RiOpacity(color.data());
}

RtVoid GMANRIBParse::parseLightRequest(std::string const& request,
                                       RtLightHandle (GMANRenderMan::*call)(RtToken, RtInt, RtToken*, RtPointer*)) {
  const auto shadername = copyStringToken();
  auto sequence = nextInt();

  auto [n, tokens, parms, counts] = parseParameterList(request);

  auto handle = (renderMan.*call)(shadername.c_str(), n, tokens, parms);

  lightHandleMap[sequence] = handle;
}

RtVoid GMANRIBParse::parseLightSource(RtVoid) { parseLightRequest("LightSource", &GMANRenderMan::RiLightSourceV); }

// Addresses an area light through Illuminate <seq> exactly as any other
// light: the same shader-name, sequence and parameter-list shape, filling
// the same lightHandleMap.
RtVoid GMANRIBParse::parseAreaLightSource(RtVoid) {
  parseLightRequest("AreaLightSource", &GMANRenderMan::RiAreaLightSourceV);
}

RtVoid GMANRIBParse::parseSurface(RtVoid) {
  const auto shadername = copyStringToken();

  auto [n, tokens, parms, counts] = parseParameterList("Surface");

  // FIXME: Implement some surface shaders
  renderMan.RiSurfaceV(shadername.c_str(), n, tokens, parms);
}

RtVoid GMANRIBParse::parseCoordinateSystem(RtVoid) {

  const auto name = copyStringToken();

  renderMan.RiCoordinateSystem(name.c_str());
}

RtVoid GMANRIBParse::parseTransform(RtVoid) {
  auto tokenVector = parseArray();
  if (tokenVector.size() != 16) {
    auto error = GMANError(RIE_CONSISTENCY, RIE_ERROR, "GMANRIBParse: Transform matrix must have 16 elements");
    throw error;
  }
  auto values = tokenVector.toRtFloatVector();

  RtMatrix transform;
  for (auto i = 0; i < 4; i++) {
    for (auto j = 0; j < 4; j++) {
      transform[i][j] = values[i * 4 + j];
    }
  }

  renderMan.RiTransform(transform);
}

RtVoid GMANRIBParse::parseConcatTransform(RtVoid) {
  auto tokenVector = parseArray();
  if (tokenVector.size() != 16) {
    auto error = GMANError(RIE_CONSISTENCY, RIE_ERROR, "GMANRIBParse: ConcatTransform matrix must have 16 elements");
    throw error;
  }
  auto values = tokenVector.toRtFloatVector();

  RtMatrix transform;
  for (auto i = 0; i < 4; i++) {
    for (auto j = 0; j < 4; j++) {
      transform[i][j] = values[i * 4 + j];
    }
  }

  renderMan.RiConcatTransform(transform);
}

RtVoid GMANRIBParse::parseTranslate(RtVoid) {
  auto dx = nextFloat();
  auto dy = nextFloat();
  auto dz = nextFloat();

  renderMan.RiTranslate(dx, dy, dz);
}

RtVoid GMANRIBParse::parseRotate(RtVoid) {
  auto angle = nextFloat();
  auto dx = nextFloat();
  auto dy = nextFloat();
  auto dz = nextFloat();

  renderMan.RiRotate(angle, dx, dy, dz);
}

RtVoid GMANRIBParse::parseScale(RtVoid) {
  auto sx = nextFloat();
  auto sy = nextFloat();
  auto sz = nextFloat();

  renderMan.RiScale(sx, sy, sz);
}

RtVoid GMANRIBParse::parseSphere(RtVoid) {
  auto radius = nextFloat();
  auto zmin = nextFloat();
  auto zmax = nextFloat();
  auto thetamax = nextFloat();

  auto [n, tokens, parms, counts] = parseParameterList("Sphere");

  dispatchWithCounts(renderMan, counts, [&](auto& target, auto&&... supplied) {
    target.RiSphereV(radius, zmin, zmax, thetamax, n, tokens, parms, supplied...);
  });
}

RtVoid GMANRIBParse::parseCone(RtVoid) {
  auto height = nextFloat();
  auto radius = nextFloat();
  auto thetamax = nextFloat();

  auto [n, tokens, parms, counts] = parseParameterList("Cone");

  dispatchWithCounts(renderMan, counts, [&](auto& target, auto&&... supplied) {
    target.RiConeV(height, radius, thetamax, n, tokens, parms, supplied...);
  });
}

RtVoid GMANRIBParse::parseCylinder(RtVoid) {
  auto radius = nextFloat();
  auto zmin = nextFloat();
  auto zmax = nextFloat();
  auto thetamax = nextFloat();

  auto [n, tokens, parms, counts] = parseParameterList("Cylinder");

  dispatchWithCounts(renderMan, counts, [&](auto& target, auto&&... supplied) {
    target.RiCylinderV(radius, zmin, zmax, thetamax, n, tokens, parms, supplied...);
  });
}

RtVoid GMANRIBParse::parseSides(RtVoid) {
  auto sides = nextInt();

  renderMan.RiSides(sides);
}

RtVoid GMANRIBParse::parseHyperboloid(RtVoid) {
  RtPoint point1, point2;
  point1[0] = nextFloat();
  point1[1] = nextFloat();
  point1[2] = nextFloat();
  point2[0] = nextFloat();
  point2[1] = nextFloat();
  point2[2] = nextFloat();

  auto thetamax = nextFloat();

  auto [n, tokens, parms, counts] = parseParameterList("Hyperboloid");

  dispatchWithCounts(renderMan, counts, [&](auto& target, auto&&... supplied) {
    target.RiHyperboloidV(point1, point2, thetamax, n, tokens, parms, supplied...);
  });
}

RtVoid GMANRIBParse::parseParaboloid(RtVoid) {
  auto rmax = nextFloat();
  auto zmin = nextFloat();
  auto zmax = nextFloat();
  auto thetamax = nextFloat();

  auto [n, tokens, parms, counts] = parseParameterList("Paraboloid");

  dispatchWithCounts(renderMan, counts, [&](auto& target, auto&&... supplied) {
    target.RiParaboloidV(rmax, zmin, zmax, thetamax, n, tokens, parms, supplied...);
  });
}

RtVoid GMANRIBParse::parseTorus(RtVoid) {
  auto majorradius = nextFloat();
  auto minorradius = nextFloat();
  auto phimin = nextFloat();
  auto phimax = nextFloat();
  auto thetamax = nextFloat();

  auto [n, tokens, parms, counts] = parseParameterList("Torus");

  dispatchWithCounts(renderMan, counts, [&](auto& target, auto&&... supplied) {
    target.RiTorusV(majorradius, minorradius, phimin, phimax, thetamax, n, tokens, parms, supplied...);
  });
}

RtVoid GMANRIBParse::parseDisk(RtVoid) {
  auto height = nextFloat();
  auto radius = nextFloat();
  auto thetamax = nextFloat();

  auto [n, tokens, parms, counts] = parseParameterList("Disk");

  dispatchWithCounts(renderMan, counts, [&](auto& target, auto&&... supplied) {
    target.RiDiskV(height, radius, thetamax, n, tokens, parms, supplied...);
  });
}

RtVoid GMANRIBParse::parsePolygon(RtVoid) {

  auto [n, tokens, parms, counts] = parseParameterList("Polygon");

  // "P" is a VERTEX/POINT array, 3 floats per vertex; nverts is derived from
  // its element count. pendingParamValues records that count per value
  // pointer in parse order, not sorted by key like tokens/parms, so "P"'s
  // entry is found by matching parms[i] rather than by index. No "P" at all,
  // or a count not a multiple of 3, is malformed: leave nverts at 0 and let
  // RiPolygonV's own degenerate-input handling take it from there, the same
  // soft failure this codebase gives other malformed input.
  auto nverts = 0;
  for (auto i = 0; i < n; i++) {
    if (!strcmp(tokens[i], "P")) {
      for (const auto& pending : pendingParamValues) {
        if (pending.value == parms[i]) {
          if (pending.count % 3 == 0) {
            nverts = pending.count / 3;
          }
          break;
        }
      }
      break;
    }
  }

  dispatchWithCounts(renderMan, counts, [&](auto& target, auto&&... supplied) {
    target.RiPolygonV(nverts, n, tokens, parms, supplied...);
  });
}

RtVoid GMANRIBParse::parseGeneralPolygon(RtVoid) {

  auto nvertsVector = parseArray();
  auto nverts = nvertsVector.toRtIntVector();

  auto [n, tokens, parms, counts] = parseParameterList("GeneralPolygon");

  auto nloops = (RtInt)nvertsVector.size();

  dispatchWithCounts(renderMan, counts, [&](auto& target, auto&&... supplied) {
    target.RiGeneralPolygonV(nloops, nverts.data(), n, tokens, parms, supplied...);
  });
}

RtVoid GMANRIBParse::parsePoints(RtVoid) {

  auto [n, tokens, parms, counts] = parseParameterList("Points");

  // "P" is a POINT array, 3 floats per point; npoints is derived from its
  // element count. pendingParamValues records that count per value pointer
  // in parse order, not sorted by key like tokens/parms, so "P"'s entry is
  // found by matching parms[i] rather than by index. No "P" at all, or a
  // count not a multiple of 3, is malformed: leave npoints at 0, the same
  // soft failure this codebase gives other malformed input.
  auto npoints = 0;
  for (auto i = 0; i < n; i++) {
    if (!strcmp(tokens[i], "P")) {
      for (const auto& pending : pendingParamValues) {
        if (pending.value == parms[i]) {
          if (pending.count % 3 == 0) {
            npoints = pending.count / 3;
          }
          break;
        }
      }
      break;
    }
  }

  renderMan.RiPointsV(npoints, n, tokens, parms);
}

RtVoid GMANRIBParse::parsePointsPolygons(RtVoid) {

  auto nvertsVector = parseArray();
  auto nverts = nvertsVector.toRtIntVector();

  auto vertsVector = parseArray();
  auto verts = vertsVector.toRtIntVector();

  auto [n, tokens, parms, counts] = parseParameterList("PointsPolygons");

  auto npolys = (RtInt)nvertsVector.size();

  // The RI signature carries no array length, so a RIB file -- not a
  // trusted caller -- gets its own structural check here: a verts array
  // whose actual length disagrees with nverts' own sum would read past
  // (or short of) its own allocation inside RiPointsPolygonsV, which has
  // no way to know that length either.
  auto expectedVerts = 0LL;
  for (auto i = 0; i < npolys; i++) {
    expectedVerts += nverts[i];
  }
  if ((long long)vertsVector.size() != expectedVerts) {
    throw GMANError(
        RIE_CONSISTENCY, RIE_ERROR,
        std::format("PointsPolygons: verts length {} does not match nverts sum {}.", vertsVector.size(), expectedVerts)
            .c_str());
  }

  dispatchWithCounts(renderMan, counts, [&](auto& target, auto&&... supplied) {
    target.RiPointsPolygonsV(npolys, nverts.data(), verts.data(), n, tokens, parms, supplied...);
  });
}

RtVoid GMANRIBParse::parsePointsGeneralPolygons(RtVoid) {

  auto nloopsVector = parseArray();
  auto nloops = nloopsVector.toRtIntVector();

  auto nvertsVector = parseArray();
  auto nverts = nvertsVector.toRtIntVector();

  auto vertsVector = parseArray();
  auto verts = vertsVector.toRtIntVector();

  auto [n, tokens, parms, counts] = parseParameterList("PointsGeneralPolygons");

  auto npolys = (RtInt)nloopsVector.size();

  // nverts' own required length is nloops' sum, and verts' own required
  // length is nverts' sum -- two structural checks this request carries
  // that PointsPolygons does not, since it has no separate loop count.
  auto expectedNverts = 0LL;
  for (auto i = 0; i < npolys; i++) {
    expectedNverts += nloops[i];
  }
  if ((long long)nvertsVector.size() != expectedNverts) {
    throw GMANError(RIE_CONSISTENCY, RIE_ERROR,
                    std::format("PointsGeneralPolygons: nverts length {} does not match nloops sum {}.",
                                nvertsVector.size(), expectedNverts)
                        .c_str());
  }

  auto expectedVerts = 0LL;
  for (auto i = std::size_t{0}; i < nvertsVector.size(); i++) {
    expectedVerts += nverts[i];
  }
  if ((long long)vertsVector.size() != expectedVerts) {
    throw GMANError(RIE_CONSISTENCY, RIE_ERROR,
                    std::format("PointsGeneralPolygons: verts length {} does not match nverts sum {}.",
                                vertsVector.size(), expectedVerts)
                        .c_str());
  }

  dispatchWithCounts(renderMan, counts, [&](auto& target, auto&&... supplied) {
    target.RiPointsGeneralPolygonsV(npolys, nloops.data(), nverts.data(), verts.data(), n, tokens, parms, supplied...);
  });
}

RtVoid GMANRIBParse::parsePatch(RtVoid) {

  const auto type = copyStringToken();

  auto [n, tokens, parms, counts] = parseParameterList("Patch");

  dispatchWithCounts(renderMan, counts, [&](auto& target, auto&&... supplied) {
    target.RiPatchV(type.c_str(), n, tokens, parms, supplied...);
  });
}

RtVoid GMANRIBParse::parseNuPatch(RtVoid) {

  auto nu = nextInt();
  auto uorder = nextInt();
  auto uknotVector = parseArray();
  auto uknot = uknotVector.toRtFloatVector();
  auto umin = nextFloat();
  auto umax = nextFloat();
  auto nv = nextInt();
  auto vorder = nextInt();
  auto vknotVector = parseArray();
  auto vknot = vknotVector.toRtFloatVector();
  auto vmin = nextFloat();
  auto vmax = nextFloat();

  auto [n, tokens, parms, counts] = parseParameterList("NuPatch");

  // The RI signature carries no knot-array length; a RIB file is not a
  // trusted caller, so a uknot/vknot whose actual length disagrees with
  // the nu+uorder/nv+vorder the request itself declares gets its own
  // check here -- RiNuPatchV has no way to know that length either.
  if ((long long)uknotVector.size() != (long long)nu + uorder) {
    throw GMANError(RIE_CONSISTENCY, RIE_ERROR,
                    std::format("NuPatch: uknot length {} does not match nu + uorder = {}.", uknotVector.size(),
                                (long long)nu + uorder)
                        .c_str());
  }
  if ((long long)vknotVector.size() != (long long)nv + vorder) {
    throw GMANError(RIE_CONSISTENCY, RIE_ERROR,
                    std::format("NuPatch: vknot length {} does not match nv + vorder = {}.", vknotVector.size(),
                                (long long)nv + vorder)
                        .c_str());
  }

  dispatchWithCounts(renderMan, counts, [&](auto& target, auto&&... supplied) {
    target.RiNuPatchV(nu, uorder, uknot.data(), umin, umax, nv, vorder, vknot.data(), vmin, vmax, n, tokens, parms,
                      supplied...);
  });
}

RtVoid GMANRIBParse::parsePatchMesh(RtVoid) {

  const auto type = copyStringToken();
  auto nu = nextInt();
  const auto uwrap = copyStringToken();
  auto nv = nextInt();
  const auto vwrap = copyStringToken();

  auto [n, tokens, parms, counts] = parseParameterList("PatchMesh");

  dispatchWithCounts(renderMan, counts, [&](auto& target, auto&&... supplied) {
    target.RiPatchMeshV(type.c_str(), nu, uwrap.c_str(), nv, vwrap.c_str(), n, tokens, parms, supplied...);
  });
}

RtVoid GMANRIBParse::parseTextureCoordinates(RtVoid) {
  auto s1 = nextFloat();
  auto t1 = nextFloat();
  auto s2 = nextFloat();
  auto t2 = nextFloat();
  auto s3 = nextFloat();
  auto t3 = nextFloat();
  auto s4 = nextFloat();
  auto t4 = nextFloat();

  renderMan.RiTextureCoordinates(s1, t1, s2, t2, s3, t3, s4, t4);
}

RtVoid GMANRIBParse::parseReadArchive(RtVoid) {

  const auto requested = copyStringToken();

  // Resolve relative to the including file first, then fall back to the
  // path as given (relative to the process's working directory). There is
  // no wired RiOption "searchpath" "archive" to consult beyond that --
  // RiOptionV is an unwired stub (gmanrendermanimpl.cpp).
  auto resolved = std::string();
  auto requestedPath = fs::path(requested);
  if (requestedPath.is_absolute()) {
    resolved = requested;
  } else {
    auto candidate = includeDirs.empty() ? requested : includeDirs.back() + "/" + requested;
    resolved = fileExists(candidate) ? candidate : requested;
  }

  if (!fileExists(resolved)) {
    auto error = GMANError(RIE_NOFILE, RIE_ERROR, ("GMANRIBParse: cannot find archive \"" + requested + "\"").c_str());
    throw error;
  }

  const auto canonicalPath = canonicalOrSelf(resolved);

  if (static_cast<int>(openArchives.size()) >= maxArchiveDepth) {
    auto error = GMANError(RIE_LIMIT, RIE_ERROR,
                           "GMANRIBParse: ReadArchive nesting too deep "
                           "(possible cycle)");
    throw error;
  }
  for (auto it = std::vector<std::string>::const_iterator(openArchives.begin()); it != openArchives.end(); ++it) {
    if (*it == canonicalPath) {
      auto error =
          GMANError(RIE_LIMIT, RIE_ERROR, ("GMANRIBParse: ReadArchive cycle at \"" + requested + "\"").c_str());
      throw error;
    }
  }

  auto savedStream = std::move(ribStream);
  const auto savedLookAhead = lookAheadToken;
  lookAheadToken = GMANToken();

  ribStream = openRibStream(resolved);
  openArchives.push_back(canonicalPath);
  includeDirs.push_back(dirName(canonicalPath));

  try {
    parseStream();
  } catch (GMANError&) {
    includeDirs.pop_back();
    openArchives.pop_back();
    ribStream = std::move(savedStream);
    lookAheadToken = savedLookAhead;
    throw;
  }

  includeDirs.pop_back();
  openArchives.pop_back();
  ribStream = std::move(savedStream);
  lookAheadToken = savedLookAhead;
}

RtVoid GMANRIBParse::parseMotionBegin(RtVoid) {
  auto tokenVector = parseArray();

  auto n = static_cast<int>(tokenVector.size());
  auto times = tokenVector.toRtFloatVector();

  renderMan.RiMotionBeginV(n, times.data());
}

RtVoid GMANRIBParse::parseMotionEnd(RtVoid) { renderMan.RiMotionEnd(); }

RtVoid GMANRIBParse::parseObjectBegin(RtVoid) {

  auto sequence = nextInt();

  auto handle = renderMan.RiObjectBegin();
  objectHandleMap[sequence] = handle;
}

RtVoid GMANRIBParse::parseObjectEnd(RtVoid) { renderMan.RiObjectEnd(); }

RtVoid GMANRIBParse::parseObjectInstance(RtVoid) {

  auto sequence = nextInt();

  auto handle = objectHandleMap[sequence];

  renderMan.RiObjectInstance(handle);
}

RtVoid GMANRIBParse::parseBasis(RtVoid) {

  RtBasis ubasis;
  RtBasis vbasis;

  auto const& uLook = peekToken();
  if (uLook.getType() == GMANToken::LEFT_BRACKET) {
    auto tokenVector = parseArray();
    if (tokenVector.size() != 16) {
      auto error = GMANError(RIE_CONSISTENCY, RIE_ERROR, "GMANRIBParse: inline basis matrix must have 16 elements");
      throw error;
    }
    auto values = tokenVector.toRtFloatVector();
    for (auto i = 0; i < 4; i++) {
      for (auto j = 0; j < 4; j++) {
        ubasis[i][j] = values[i * 4 + j];
      }
    }
  } else {
    const auto uname = copyStringToken();
    auto found = basisByName(uname, ubasis);
    if (!found) {
      auto msg = std::string("GMANRIBParse: unknown basis \"") + uname + "\"";
      auto error = GMANError(RIE_BADTOKEN, RIE_ERROR, msg.c_str());
      throw error;
    }
  }
  auto ustep = nextInt();

  auto const& vLook = peekToken();
  if (vLook.getType() == GMANToken::LEFT_BRACKET) {
    auto tokenVector = parseArray();
    if (tokenVector.size() != 16) {
      auto error = GMANError(RIE_CONSISTENCY, RIE_ERROR, "GMANRIBParse: inline basis matrix must have 16 elements");
      throw error;
    }
    auto values = tokenVector.toRtFloatVector();
    for (auto i = 0; i < 4; i++) {
      for (auto j = 0; j < 4; j++) {
        vbasis[i][j] = values[i * 4 + j];
      }
    }
  } else {
    const auto vname = copyStringToken();
    auto found = basisByName(vname, vbasis);
    if (!found) {
      auto msg = std::string("GMANRIBParse: unknown basis \"") + vname + "\"";
      auto error = GMANError(RIE_BADTOKEN, RIE_ERROR, msg.c_str());
      throw error;
    }
  }
  auto vstep = nextInt();

  renderMan.RiBasis(ubasis, ustep, vbasis, vstep);
}

RtVoid GMANRIBParse::parseAtmosphere(RtVoid) {

  const auto name = copyStringToken();

  auto [n, tokens, parms, counts] = parseParameterList("Atmosphere");

  renderMan.RiAtmosphereV(name.c_str(), n, tokens, parms);
}

RtVoid GMANRIBParse::parseDisplacement(RtVoid) {

  const auto name = copyStringToken();

  auto [n, tokens, parms, counts] = parseParameterList("Displacement");

  renderMan.RiDisplacementV(name.c_str(), n, tokens, parms);
}

RtVoid GMANRIBParse::parseImager(RtVoid) {

  const auto name = copyStringToken();

  auto [n, tokens, parms, counts] = parseParameterList("Imager");

  renderMan.RiImagerV(name.c_str(), n, tokens, parms);
}

RtVoid GMANRIBParse::parseIlluminate(RtVoid) {

  auto sequence = nextInt();
  auto onoff = nextInt();

  auto handle = lightHandleMap[sequence];
  renderMan.RiIlluminate(handle, onoff == 0 ? false : true);
}

// **************************************************************
// RISpec 3.2 requests parsed and ignored. Each consumes exactly its own
// grammar so the token stream stays in sync for whatever follows; none
// calls into renderMan, since rendering these is not implemented.
// **************************************************************

RtVoid GMANRIBParse::parseCurves(RtVoid) {
  // Curves type ncurves[] wrap paramlist
  (void)copyStringToken(); // type
  auto ncurves = parseArray();
  (void)copyStringToken(); // wrap

  parseParameterList("Curves");
}

RtVoid GMANRIBParse::parseBlobby(RtVoid) {
  // Blobby nleaf code[] float[] str[] paramlist
  nextInt(); // nleaf
  auto code = parseArray();
  auto floats = parseArray();
  auto strs = parseArray();

  parseParameterList("Blobby");
}

RtVoid GMANRIBParse::parseSubdivisionMesh(RtVoid) {
  // SubdivisionMesh scheme nvertices[] vertices[] tags[] nargs[] intargs[] floatargs[] paramlist
  (void)copyStringToken(); // scheme
  auto nvertices = parseArray();
  auto vertices = parseArray();
  auto tags = parseArray();
  auto nargs = parseArray();
  auto intargs = parseArray();
  auto floatargs = parseArray();

  parseParameterList("SubdivisionMesh");
}

RtVoid GMANRIBParse::parseProcedural(RtVoid) {
  // Procedural procname procargs[] bound[6] -- no trailing paramlist
  (void)copyStringToken(); // procname
  auto procargs = parseArray();
  auto bound = parseArray();
}

RtVoid GMANRIBParse::parseSolidBegin(RtVoid) {
  // SolidBegin "type"
  (void)copyStringToken(); // type
}

RtVoid GMANRIBParse::parseSolidEnd(RtVoid) {
  // SolidEnd -- no arguments
}

RtVoid GMANRIBParse::parseDetail(RtVoid) {
  // Detail [bound(6 floats)]
  auto bound = parseArray();
}

RtVoid GMANRIBParse::parseDetailRange(RtVoid) {
  // DetailRange minvis lowtran uptran maxvis
  nextFloat();
  nextFloat();
  nextFloat();
  nextFloat();
}

RtVoid GMANRIBParse::parseRelativeDetail(RtVoid) {
  // RelativeDetail relativedetail
  nextFloat();
}

RtVoid GMANRIBParse::parseSkew(RtVoid) {
  // Skew angle dx1 dy1 dz1 dx2 dy2 dz2
  for (auto i = 0; i < 7; i++) {
    nextFloat();
  }
}

RtVoid GMANRIBParse::parseMatte(RtVoid) {
  // Matte onoff
  nextInt();
}

RtVoid GMANRIBParse::parseTrimCurve(RtVoid) {
  // TrimCurve nloops ncurves[] order[] knot[] min[] max[] n[] u[] v[] w[]
  nextInt(); // nloops
  auto ncurves = parseArray();
  auto order = parseArray();
  auto knot = parseArray();
  auto minv = parseArray();
  auto maxv = parseArray();
  auto npts = parseArray();
  auto u = parseArray();
  auto v = parseArray();
  auto w = parseArray();
}

RtVoid GMANRIBParse::parseErrorHandler(RtVoid) {
  // ErrorHandler "handler"
  (void)copyStringToken(); // handler
}

RtVoid GMANRIBParse::parseArchiveRecord(RtVoid) {
  // ArchiveRecord "type" "text"
  (void)copyStringToken(); // type
  (void)copyStringToken(); // text
}

RtVoid GMANRIBParse::parseMakeTexture(RtVoid) {
  // MakeTexture picture texture swrap twrap filter swidth twidth paramlist
  const auto picture = copyStringToken();
  const auto texture = copyStringToken();
  const auto swrap = copyStringToken();
  const auto twrap = copyStringToken();
  const auto filterName = copyStringToken();
  auto swidth = nextFloat();
  auto twidth = nextFloat();

  RtFilterFunc filterfunc;
  if (!filterByName(filterName, filterfunc)) {
    auto msg = std::string("GMANRIBParse: unknown pixel filter \"") + filterName + "\"";
    auto error = GMANError(RIE_BADTOKEN, RIE_ERROR, msg.c_str());
    throw error;
  }

  auto [n, tokens, parms, counts] = parseParameterList("MakeTexture");

  // RiMakeTextureV's pic/tex parameters are char* rather than const
  // char* for historical reasons; it only reads through them.
  renderMan.RiMakeTextureV(const_cast<char*>(picture.c_str()), const_cast<char*>(texture.c_str()), swrap.c_str(),
                           twrap.c_str(), filterfunc, swidth, twidth, n, tokens, parms);
}

RtVoid GMANRIBParse::parseMakeBump(RtVoid) {
  // Same grammar as MakeTexture.
  (void)copyStringToken(); // picture
  (void)copyStringToken(); // texture
  (void)copyStringToken(); // swrap
  (void)copyStringToken(); // twrap
  (void)copyStringToken(); // filter
  nextFloat();
  nextFloat();

  parseParameterList("MakeBump");
}

RtVoid GMANRIBParse::parseMakeLatLongEnvironment(RtVoid) {
  // MakeLatLongEnvironment picture texture filter swidth twidth paramlist
  const auto picture = copyStringToken();
  const auto texture = copyStringToken();
  const auto filterName = copyStringToken();
  auto swidth = nextFloat();
  auto twidth = nextFloat();

  RtFilterFunc filterfunc;
  if (!filterByName(filterName, filterfunc)) {
    auto msg = std::string("GMANRIBParse: unknown pixel filter \"") + filterName + "\"";
    auto error = GMANError(RIE_BADTOKEN, RIE_ERROR, msg.c_str());
    throw error;
  }

  auto [n, tokens, parms, counts] = parseParameterList("MakeLatLongEnvironment");

  // RiMakeLatLongEnvironmentV's pic/tex parameters are char* rather than
  // const char* for historical reasons; it only reads through them.
  renderMan.RiMakeLatLongEnvironmentV(const_cast<char*>(picture.c_str()), const_cast<char*>(texture.c_str()),
                                      filterfunc, swidth, twidth, n, tokens, parms);
}

RtVoid GMANRIBParse::parseMakeCubeFaceEnvironment(RtVoid) {
  // MakeCubeFaceEnvironment px nx py ny pz nz texture fov filter swidth twidth paramlist
  (void)copyStringToken(); // px
  (void)copyStringToken(); // nx
  (void)copyStringToken(); // py
  (void)copyStringToken(); // ny
  (void)copyStringToken(); // pz
  (void)copyStringToken(); // nz
  (void)copyStringToken(); // texture
  nextFloat();             // fov
  (void)copyStringToken(); // filter
  nextFloat();
  nextFloat();

  parseParameterList("MakeCubeFaceEnvironment");
}

RtVoid GMANRIBParse::parseMakeShadow(RtVoid) {
  // MakeShadow picture texture paramlist
  (void)copyStringToken(); // picture
  (void)copyStringToken(); // texture

  parseParameterList("MakeShadow");
}

RtVoid GMANRIBParse::parseIfBegin(RtVoid) {
  // IfBegin "expression"
  (void)copyStringToken(); // expression
}

RtVoid GMANRIBParse::parseElseIf(RtVoid) {
  // ElseIf "expression"
  (void)copyStringToken(); // expression
}

RtVoid GMANRIBParse::parseElse(RtVoid) {
  // Else -- no arguments
}

RtVoid GMANRIBParse::parseIfEnd(RtVoid) {
  // IfEnd -- no arguments
}

RtVoid GMANRIBParse::parsePixelFilter(RtVoid) {
  // PixelFilter filterfunc xwidth ywidth -- filterfunc names one of the
  // built-in RtFilterFunc implementations.
  const auto name = copyStringToken();
  auto xwidth = nextFloat();
  auto ywidth = nextFloat();

  RtFilterFunc filterfunc;
  if (!filterByName(name, filterfunc)) {
    auto msg = std::string("GMANRIBParse: unknown pixel filter \"") + name + "\"";
    auto error = GMANError(RIE_BADTOKEN, RIE_ERROR, msg.c_str());
    throw error;
  }

  renderMan.RiPixelFilter(filterfunc, xwidth, ywidth);
}

RtVoid GMANRIBParse::skipUnknownRequest(const std::string& name) {
  if (skippedRequests.insert(name).second) {
    warning("RIB: skipping unrecognized request \"{}\"", name.c_str());
  }

  // Consume everything up to the next request we do recognize, balancing
  // brackets so a parameter list spread across hundreds of lines does not
  // fool this into stopping early.
  auto depth = 0;
  while (true) {
    auto const& tok = peekToken();
    auto type = tok.getType();

    if (type == GMANToken::END_OF_FILE) {
      break;
    }
    if (depth == 0 && type != GMANToken::LEFT_BRACKET && type != GMANToken::STRING && type != GMANToken::REAL &&
        type != GMANToken::LONGINT) {
      break;
    }

    const auto consumed = nextToken();
    if (consumed.getType() == GMANToken::LEFT_BRACKET) {
      ++depth;
    } else if (consumed.getType() == GMANToken::RIGHT_BRACKET) {
      if (depth > 0) {
        --depth;
      }
    }
  }
}

GMANRIBParse::TokenVector GMANRIBParse::parseArray(RtVoid) {
  auto tok = nextToken(); // '['

  auto tokens = TokenVector();

  while (true) {
    tok = nextToken();
    if (tok.getType() == GMANToken::RIGHT_BRACKET) {
      break;
    }
    if (tok.getType() == GMANToken::END_OF_FILE) {
      auto error = GMANError(RIE_SYNTAX, RIE_ERROR, "GMANRIBParse: unterminated array (missing ']')");
      throw error;
    }
    tokens.insert(tokens.end(), tok);
  }

  return tokens;
}

GMANRIBParse::ParsedParameterList GMANRIBParse::parseParameterList(std::string const& request) {
  // The supplied element count travels with its value through the map:
  // paramMap emits in key order, not push order, so a counts array built
  // separately in push order would not line up with tokens/parms below.
  struct ParamValue {
    RtPointer value;
    unsigned int count;
  };
  typedef std::map<RtToken, ParamValue> ParamMap;
  auto paramMap = ParamMap();

  // Stores values in pendingParamValues, through intStorage for RtInt (a
  // parameter declared INTEGER must reach GMANParameterList's (RtInt*) read
  // as RtInt, not as RtFloat bits reinterpreted) or floatStorage for
  // RtFloat, and returns the pointer RI calls read: moving a vector
  // preserves its buffer, so the pointer stays valid once this struct is in
  // the (possibly reallocated) pendingParamValues vector. String values
  // take their own path below.
  auto pushValue = [this](auto values) -> RtPointer {
    using T = typename decltype(values)::value_type;
    const auto count = (unsigned int)values.size();
    pendingParamValues.push_back({nullptr, false, count, {}, {}});
    auto& pending = pendingParamValues.back();
    auto& storage = [&]() -> auto& {
      if constexpr (std::is_same_v<T, RtInt>) {
        return pending.intStorage;
      } else {
        return pending.floatStorage;
      }
    }();
    storage = std::move(values);
    pending.value = (RtPointer)storage.data();
    return pending.value;
  };

  while (true) {
    auto const& tok = peekToken();
    if (tok.getType() != GMANToken::STRING) {
      break;
    }

    // The map key must outlive this loop iteration -- it is read back out
    // once the whole parameter list has been collected -- so it is copied
    // onto the heap rather than kept as a pointer into a token that is
    // about to be destroyed. freePendingParams releases it once the
    // request that owns this parameter list has been dispatched.
    auto keyToken = nextToken();
    auto const& keyStr = keyToken.getString();
    pendingParamKeys.push_back(duplicateCString(keyStr));
    auto* key = pendingParamKeys.back().get();

    // Both sides of the Ri*V boundary must agree on a parameter's type, and
    // the dictionary is the only place that type lives -- resolved once per
    // parameter, ahead of the value, so the array, scalar-integer and
    // scalar-real branches below cannot answer differently for the same
    // key. An undeclared token -- getTokenId throws RIE_BADTOKEN -- falls
    // back to the float path; GMANParameterList already treats an unknown
    // token as "skip this parameter," so the request must not abort here.
    const auto declaration = declarationOf(renderMan.getDictionary(), keyStr);
    const auto isDeclaredInteger = declaration && declaration->type == GMANTokenEntry::INTEGER;
    auto literal = LiteralKind::number;

    auto const& lookAhead = peekToken();
    if (lookAhead.getType() == GMANToken::LEFT_BRACKET) {
      auto tokenVector = parseArray();
      const auto isStringArray = !tokenVector.empty() && tokenVector[0].getType() == GMANToken::STRING;
      const auto count = (unsigned int)tokenVector.size();
      if (tokenVector.empty()) {
        literal = LiteralKind::empty;
      } else if (isStringArray) {
        literal = LiteralKind::string;
      }
      if (isStringArray) {
        auto value = (RtPointer)tokenVector.toRtTokenArray();
        paramMap[key] = {value, count};
        pendingParamValues.push_back({value, true, count, {}, {}});
      } else if (isDeclaredInteger) {
        auto value = pushValue(tokenVector.toRtIntVector());
        paramMap[key] = {value, count};
      } else {
        auto value = pushValue(tokenVector.toRtFloatVector());
        paramMap[key] = {value, count};
      }
    } else if (lookAhead.getType() == GMANToken::LONGINT) {
      auto token = nextToken();
      auto value = isDeclaredInteger ? pushValue(std::vector<RtInt>{token.getInt()})
                                     : pushValue(std::vector<RtFloat>{(RtFloat)token.getInt()});
      paramMap[key] = {value, 1};
    } else if (lookAhead.getType() == GMANToken::REAL) {
      auto token = nextToken();
      if (isDeclaredInteger) {
        throw(GMANError(RIE_SYNTAX, RIE_ERROR, "Non-integer in array."));
      }
      auto value = pushValue(std::vector<RtFloat>{token.getReal()});
      paramMap[key] = {value, 1};
    } else {
      // This scalar string outlives the local, RAII-managed copyStringToken()
      // result -- it is read back out of paramMap once the whole parameter
      // list has been collected -- so it is duplicated onto the heap and
      // registered with pendingParamValues the same way parseArray's string
      // arrays are, rather than kept as a std::string here.
      literal = LiteralKind::string;
      const auto str = copyStringToken();
      auto* dup = duplicateCString(str).release();
      auto* value = new RtToken[1];
      value[0] = dup;
      paramMap[key] = {(RtPointer)value, 1};
      pendingParamValues.push_back({(RtPointer)value, true, 1, {}, {}});
    }

    if (!declaration) {
      continue;
    }
    const auto reason = contradiction(*declaration, literal, paramMap.at(key).count);
    if (!reason.empty()) {
      throw GMANError(RIE_CONSISTENCY, RIE_ERROR, std::format("{} \"{}\": {}.", request, keyStr, reason).c_str());
    }
  }

  const auto n = (RtInt)paramMap.size();
  const auto tokens = new RtToken[n];
  const auto parms = new RtPointer[n];
  const auto counts = new RtInt[n];
  auto cur = paramMap.begin();
  for (auto i = 0u; cur != paramMap.end(); i++, cur++) {
    tokens[i] = cur->first;
    parms[i] = cur->second.value;
    counts[i] = (RtInt)cur->second.count;
  }
  pendingTokenArrays.push_back(tokens);
  pendingParmArrays.push_back(parms);
  pendingCountArrays.push_back(counts);
  return {n, tokens, parms, counts};
}

RtVoid GMANRIBParse::freePendingParams(RtVoid) {
  pendingParamKeys.clear();

  for (auto it = pendingParamValues.begin(); it != pendingParamValues.end(); ++it) {
    if (it->isStringArray) {
      auto* strings = (RtToken*)it->value;
      for (auto i = 0u; i < it->count; i++) {
        delete[] (char*)strings[i];
      }
      delete[] strings;
    }
    // Non-string values live in floatStorage or intStorage, released by
    // its own destructor when pendingParamValues.clear() runs below.
  }
  pendingParamValues.clear();

  for (auto it = pendingTokenArrays.begin(); it != pendingTokenArrays.end(); ++it) {
    delete[] *it;
  }
  pendingTokenArrays.clear();

  for (auto it = pendingParmArrays.begin(); it != pendingParmArrays.end(); ++it) {
    delete[] *it;
  }
  pendingParmArrays.clear();

  for (auto it = pendingCountArrays.begin(); it != pendingCountArrays.end(); ++it) {
    delete[] *it;
  }
  pendingCountArrays.clear();
}

const GMANToken& GMANRIBParse::nextToken() {
  if (lookAheadToken.getType() == GMANToken::UNKNOWN) {
    currentToken = tokenizer.getNext(*ribStream);
  } else {
    currentToken = lookAheadToken;
    lookAheadToken = GMANToken();
  }

  return currentToken;
}

const GMANToken& GMANRIBParse::peekToken() {
  if (lookAheadToken.getType() == GMANToken::UNKNOWN) {
    lookAheadToken = tokenizer.getNext(*ribStream);
  }

  return lookAheadToken;
}

std::unique_ptr<std::istream> GMANRIBParse::openRibStream(const std::string& path) {
  auto probe = std::ifstream(path, std::ios::binary);
  if (!probe) {
    auto error = GMANError(RIE_NOFILE, RIE_ERROR, ("GMANRIBParse: cannot open \"" + path + "\"").c_str());
    throw error;
  }
  unsigned char magic[2] = {0, 0};
  probe.read(reinterpret_cast<char*>(magic), 2);
  probe.close();

  const auto isGzip = (magic[0] == 0x1f) && (magic[1] == 0x8b);
  if (!isGzip) {
    return std::unique_ptr<std::istream>(new std::ifstream(path, std::ios::binary));
  }

  auto gz = gzopen(path.c_str(), "rb");
  if (gz == nullptr) {
    auto error = GMANError(RIE_NOFILE, RIE_ERROR, ("GMANRIBParse: cannot open gzip archive \"" + path + "\"").c_str());
    throw error;
  }

  /* The whole archive is decompressed into memory, so a small file with a
   * large expansion ratio would otherwise dictate how much this process
   * allocates. The cap bounds that: RIB is text, and the largest fixture
   * here (bikeData.rib.gz, ~5,300 lines) expands to well under a megabyte. */
  const auto maxDecompressed = static_cast<std::string::size_type>(512u * 1024u * 1024u);

  auto decompressed = std::string();
  char chunk[65536];
  auto bytesRead = 0;
  while ((bytesRead = gzread(gz, chunk, sizeof(chunk))) > 0) {
    if (decompressed.size() + static_cast<std::string::size_type>(bytesRead) > maxDecompressed) {
      gzclose(gz);
      auto error = GMANError(RIE_BADFILE, RIE_ERROR,
                             ("GMANRIBParse: gzip archive \"" + path + "\" exceeds the decompression limit").c_str());
      throw error;
    }
    decompressed.append(chunk, static_cast<std::string::size_type>(bytesRead));
  }

  auto gzErrNum = Z_OK;
  auto const* gzErrStr = gzerror(gz, &gzErrNum);
  const auto hadError = (bytesRead < 0) || (gzErrNum != Z_OK);
  auto errMsg = hadError && gzErrStr != nullptr ? std::string(gzErrStr) : std::string();
  gzclose(gz);

  if (hadError) {
    auto error = GMANError(RIE_BADFILE, RIE_ERROR,
                           ("GMANRIBParse: gzip decompression failed for \"" + path + "\": " + errMsg).c_str());
    throw error;
  }

  return std::unique_ptr<std::istream>(new std::istringstream(decompressed));
}

RtToken* GMANRIBParse::TokenVector::toRtTokenArray() {
  for (auto i = 0u; i < size(); i++) {
    if ((*this)[i].getType() != GMANToken::STRING) {
      throw(GMANError(RIE_SYNTAX, RIE_ERROR, "Non-string in array."));
    }
  }

  // Every element is a string at this point; each duplicate is held by a
  // unique_ptr until the raw RtToken array is built, so an allocation
  // failure part-way through releases what it already duplicated.
  auto owned = std::vector<std::unique_ptr<char[]>>();
  owned.reserve(size());
  for (auto i = 0u; i < size(); i++) {
    owned.push_back(duplicateCString((*this)[i].getString()));
  }

  auto* array = new RtToken[size()];
  for (auto i = 0u; i < size(); i++) {
    array[i] = owned[i].release();
  }
  return array;
}

std::vector<RtInt> GMANRIBParse::TokenVector::toRtIntVector() {
  auto array = std::vector<RtInt>(size());

  for (auto i = 0u; i < size(); i++) {
    auto tok = (*this)[i];
    if (tok.getType() == GMANToken::LONGINT) {
      array[i] = tok.getInt();
    } else {
      throw(GMANError(RIE_SYNTAX, RIE_ERROR, "Non-integer in array."));
    }
  }

  return array;
}

std::vector<RtFloat> GMANRIBParse::TokenVector::toRtFloatVector() {
  auto array = std::vector<RtFloat>(size());

  for (auto i = 0u; i < size(); i++) {
    auto tok = (*this)[i];
    if (tok.getType() == GMANToken::LONGINT) {
      array[i] = (RtFloat)tok.getInt();
    } else if (tok.getType() == GMANToken::REAL) {
      array[i] = tok.getReal();
    } else {
      throw(GMANError(RIE_SYNTAX, RIE_ERROR, "Non-number in array."));
    }
  }

  return array;
}
