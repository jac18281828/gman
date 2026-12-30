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

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring> /* strcmp, memcpy -- libstdc++ does not pull these in
                      * transitively the way libc++ does */
#include <filesystem>
#include <format>
#include <ios>
#include <istream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <streambuf>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

#include <zlib.h>

#include "gmanasciicase.h"
#include "gmandictionary.h"
#include "gmanerror.h"
#include "gmanerrorlocation.h"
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
constexpr auto RibBufferBytes = std::size_t{1} << 16;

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
  const RtBasis* match = nullptr;
  if (gman::equalsIgnoreCase(name, "bezier")) {
    match = &RiBezierBasis;
  } else if (gman::equalsIgnoreCase(name, "b-spline") || gman::equalsIgnoreCase(name, "bspline")) {
    match = &RiBSplineBasis;
  } else if (gman::equalsIgnoreCase(name, "catmull-rom") || gman::equalsIgnoreCase(name, "catmullrom")) {
    match = &RiCatmullRomBasis;
  } else if (gman::equalsIgnoreCase(name, "hermite")) {
    match = &RiHermiteBasis;
  } else if (gman::equalsIgnoreCase(name, "power")) {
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
  if (gman::equalsIgnoreCase(name, "box")) {
    filterfunc = RiBoxFilter;
  } else if (gman::equalsIgnoreCase(name, "triangle")) {
    filterfunc = RiTriangleFilter;
  } else if (gman::equalsIgnoreCase(name, "catmull-rom")) {
    filterfunc = RiCatmullRomFilter;
  } else if (gman::equalsIgnoreCase(name, "sinc")) {
    filterfunc = RiSincFilter;
  } else if (gman::equalsIgnoreCase(name, "gaussian")) {
    filterfunc = RiGaussianFilter;
  } else {
    return false;
  }
  return true;
}

// Heap copy of s, including its null terminator, owned by the returned
// unique_ptr. The RI API takes char*, so a parsed string handed to it needs a
// copy of its own whose address stays put while its owner moves.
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
template <typename Request> void dispatchWithCounts(GMANRenderMan& renderMan, int const* counts, Request&& request) {
  if (auto* impl = dynamic_cast<GMANRenderManImpl*>(&renderMan)) {
    request(*impl, counts);
  } else {
    request(renderMan);
  }
}

void requireColorSampleCount(char const* request, std::size_t length, int count) {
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

// What every other entry of nargs asks for, from first. A negative count asks for none.
std::int64_t tagArgumentsAsked(std::vector<int> const& nargs, std::size_t tagCount, std::size_t first) {
  auto asked = std::int64_t{0};
  for (auto i = std::size_t{0}; i < tagCount; ++i) {
    asked += std::max(nargs[2 * i + first], 0);
  }
  return asked;
}

void requireAtLeast(char const* array, std::size_t length, std::int64_t asked) {
  if (std::cmp_less(length, asked)) {
    throw GMANError(
        RIE_CONSISTENCY, RIE_ERROR,
        std::format("SubdivisionMesh: {} length {} is short of the {} its counts ask for.", array, length, asked)
            .c_str());
  }
}

std::int64_t cornersAsked(std::vector<int> const& nvertices) {
  auto asked = std::int64_t{0};
  for (auto const size : nvertices) {
    asked += std::max(size, 0);
  }
  return asked;
}

void requireSubdivisionCorners(std::vector<int> const& nvertices, std::size_t length) {
  auto const asked = cornersAsked(nvertices);
  if (std::cmp_not_equal(length, asked)) {
    throw GMANError(
        RIE_CONSISTENCY, RIE_ERROR,
        std::format("SubdivisionMesh: vertices length {} does not match nvertices sum {}.", length, asked).c_str());
  }
}

// nargs holds the integer and float counts of each tag in turn.
void requireTagArguments(std::size_t tagCount, std::vector<int> const& nargs, std::size_t integers,
                         std::size_t floats) {
  requireAtLeast("nargs", nargs.size(), static_cast<std::int64_t>(2 * tagCount));
  requireAtLeast("intargs", integers, tagArgumentsAsked(nargs, tagCount, 0));
  requireAtLeast("floatargs", floats, tagArgumentsAsked(nargs, tagCount, 1));
}

// An error that belongs to the token that caused it rather than to the
// request around it.
GMANError errorAtToken(GMANToken const& token, int code, int severity, char const* message) {
  auto error = GMANError(code, severity, message);
  error.setLocation({std::string(), token.getLine()});
  return error;
}

// Completes the location an error leaves the parser with: a token-level error
// has its line and lacks its file; any other error has neither, and takes
// the request's.
void locate(GMANError& error) {
  auto const& published = gman::publishedLocation();
  auto where = error.getLocation();
  if (where.line == 0) {
    where.line = published.line;
  }
  if (where.file.empty()) {
    where.file = published.file;
  }
  error.setLocation(where);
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

struct CloseGzip {
  void operator()(gzFile file) const { gzclose(file); }
};

// The bytes of a RIB file, plain or gzip'd: zlib passes a plain file through.
// A failed read throws, so that it cannot pass for the end of the file.
class RibBuffer : public std::streambuf {
public:
  explicit RibBuffer(std::string const& ribPath)
      : path(ribPath), file(gzopen(ribPath.c_str(), "rb")), buffer(RibBufferBytes) {
    if (!file) {
      throw GMANError(RIE_NOFILE, RIE_ERROR, std::format("GMANRIBParse: cannot open \"{}\"", path).c_str());
    }
  }

protected:
  // No room is kept for putback: the tokenizer puts back only the character it
  // has just read, which is still in the buffer.
  int_type underflow() override {
    auto const count = gzread(file.get(), buffer.data(), static_cast<unsigned>(buffer.size()));
    if (count > 0) {
      setg(buffer.data(), buffer.data(), buffer.data() + count);
      return traits_type::to_int_type(buffer.front());
    }
    // zlib keeps an error that came with bytes, so the bytes before a fault
    // are read before the fault is reported.
    auto status = Z_OK;
    auto const* const message = gzerror(file.get(), &status);
    if (count < 0 || status != Z_OK) {
      throw readError(message);
    }
    return traits_type::eof();
  }

private:
  GMANError readError(std::string_view reason) const {
    // zlib puts the path before most of its messages.
    auto const prefix = path + ": ";
    if (reason.starts_with(prefix)) {
      reason.remove_prefix(prefix.size());
    }
    auto const message = std::format("GMANRIBParse: cannot read \"{}\": {}", path, reason);
    return GMANError(RIE_BADFILE, RIE_ERROR, message.c_str());
  }

  std::string path;
  std::unique_ptr<std::remove_pointer_t<gzFile>, CloseGzip> file;
  std::vector<char> buffer;
};

// A stream over a RibBuffer of its own. Construction reads the first buffer,
// so a path that opens and cannot be read, as a directory does, fails there. A
// failed read leaves the stream as the GMANError that the buffer throws.
class RibStream : public std::istream {
public:
  explicit RibStream(std::string const& path) : std::istream(nullptr), bytes(path) {
    rdbuf(&bytes);
    // badbit alone: eofbit and failbit mark the true end of the file.
    exceptions(std::ios::badbit);
    static_cast<void>(bytes.sgetc());
  }

private:
  RibBuffer bytes;
};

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
    : handlersRegistered(false), renderMan(renderman), ribStream(openRibStream(rib)), ribPath(rib) {
  includeDirs.push_back(dirName(std::string(rib)));
  openArchives.push_back(canonicalOrSelf(std::string(rib)));

  renderMan.RiBegin(name);
};

// default destructor
GMANRIBParse::~GMANRIBParse() { renderMan.RiEnd(); };

bool GMANRIBParse::addHandler(RtToken keyword, RIBHandler handler) {

  // attempt to find keyword
  auto handlerIter = tokenHandlerMap.find(keyword);
  if (handlerIter == tokenHandlerMap.end()) {

    tokenHandlerMap.insert(TokenHandlerMap::value_type(keyword, handler));

    return true;
  }
  return false;
}

void GMANRIBParse::parse() {

  // add all handlers
  if (!handlersRegistered) {
    addHandlers();

    handlersRegistered = true;
  }

  {
    auto const scope = gman::LocationScope(gman::SourceLocation{ribPath, 0});
    parseStream();
  }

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

  requireClosedWorld();
}

void GMANRIBParse::requireClosedWorld() const {
  if (!openWorld) {
    return;
  }
  const auto message = std::format("{} ends inside this world block; add WorldEnd to render the picture.", ribPath);
  auto error = GMANError(RIE_NESTING, RIE_ERROR, message.c_str());
  error.setLocation(*openWorld);
  throw error;
}

void GMANRIBParse::parseStream() {
  try {
    parseStatements();
  } catch (GMANError& error) {
    locate(error);
    throw;
  }
}

void GMANRIBParse::parseStatements() {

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

    gman::publishLine(tok.getLine());

    switch (tok.getType()) {
    case GMANToken::STRING: {
      auto error = GMANError(RIE_SYNTAX, RIE_ERROR, "Unexpected string.");
      GMANHandleError(error);
      break;
    }
    case GMANToken::REAL:
    case GMANToken::LONGINT: {
      auto error = GMANError(RIE_SYNTAX, RIE_ERROR, "Unexpected number.");
      GMANHandleError(error);
      break;
    }
    case GMANToken::RI_VERSION:
      debug("Keyword token: Version");
      nextFloat();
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
      somethingToMake = true;
      renderMan.RiWorldBegin();
      openWorld = gman::publishedLocation();
      break;
    case GMANToken::RI_WORLD_END:
      debug("Keyword token: WorldEnd");
      renderMan.RiWorldEnd();
      openWorld.reset();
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
    case GMANToken::RI_COORD_SYS_TRANSFORM:
      debug("Keyword token: CoordSysTransform");
      parseCoordSysTransform();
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
      debug("Keyword token: SubdivisionMesh");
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
      auto error = errorAtToken(tok, RIE_BADFILE, RIE_WARNING, "Unknown token in ribfile");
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
    auto error = errorAtToken(tok, RIE_BADFILE, RIE_ERROR, "Expecting float token");
    throw(error);
  }

  return real;
}

int GMANRIBParse::nextInt() {
  auto const& tok = nextToken();

  if (tok.getType() != GMANToken::LONGINT) {
    auto error = errorAtToken(tok, RIE_BADFILE, RIE_ERROR, "Expecting int token");
    throw(error);
  }

  return tok.getInt();
}

std::string GMANRIBParse::copyStringToken() {
  auto const& tok = nextToken();

  if (tok.getType() != GMANToken::STRING) {
    auto error = errorAtToken(tok, RIE_BADFILE, RIE_ERROR, "Expecting string token");
    throw(error);
  }

  return tok.getString();
}

void GMANRIBParse::parseOption() {
  const auto name = copyStringToken();

  auto [n, tokens, parms, counts] = parseParameterList("Option");

  renderMan.RiOptionV(name.c_str(), n, tokens, parms);
}

void GMANRIBParse::parseDisplay() {
  const auto name = copyStringToken();
  const auto type = copyStringToken();
  const auto mode = copyStringToken();

  auto [n, tokens, parms, counts] = parseParameterList("Display");

  // RiDisplayV's name parameter is char* rather than const char* for
  // historical reasons; it only reads through it.
  renderMan.RiDisplayV(const_cast<char*>(name.c_str()), type.c_str(), mode.c_str(), n, tokens, parms);
}

void GMANRIBParse::parseFormat() {
  auto xresolution = nextInt();
  auto yresolution = nextInt();
  auto pixelaspectratio = nextFloat();

  renderMan.RiFormat(xresolution, yresolution, pixelaspectratio);
}

void GMANRIBParse::parseProjection() {
  const auto name = copyStringToken();

  auto [n, tokens, parms, counts] = parseParameterList("Projection");

  renderMan.RiProjectionV(name.c_str(), n, tokens, parms);
}

void GMANRIBParse::parseGeometricApproximation() {
  const auto type = copyStringToken();
  auto value = nextFloat();

  renderMan.RiGeometricApproximation(type.c_str(), value);
}

void GMANRIBParse::parseShadingInterpolation() {

  const auto type = copyStringToken();

  renderMan.RiShadingInterpolation(type.c_str());
}

void GMANRIBParse::parseShadingRate() {

  auto size = nextFloat();

  renderMan.RiShadingRate(size);
}

void GMANRIBParse::parseOrientation() {

  const auto orientation = copyStringToken();

  renderMan.RiOrientation(orientation.c_str());
}

void GMANRIBParse::parsePixelSamples() {

  auto xsamples = nextFloat();
  auto ysamples = nextFloat();

  renderMan.RiPixelSamples(xsamples, ysamples);
}

void GMANRIBParse::parsePixelVariance() {

  auto variance = nextFloat();

  renderMan.RiPixelVariance(variance);
}

void GMANRIBParse::parseExposure() {

  auto gain = nextFloat();
  auto gamma = nextFloat();

  renderMan.RiExposure(gain, gamma);
}

void GMANRIBParse::parseQuantize() {

  const auto type = copyStringToken();
  auto one = nextInt();
  auto min = nextInt();
  auto max = nextInt();
  auto amplitude = nextFloat();

  renderMan.RiQuantize(type.c_str(), one, min, max, amplitude);
}

void GMANRIBParse::parseDepthOfField() {

  auto fstop = nextFloat();
  auto focallength = nextFloat();
  auto focaldistance = nextFloat();

  renderMan.RiDepthOfField(fstop, focallength, focaldistance);
}

void GMANRIBParse::parseShutter() {

  auto min = nextFloat();
  auto max = nextFloat();

  renderMan.RiShutter(min, max);
}

void GMANRIBParse::parseHider() {

  const auto type = copyStringToken();

  auto [n, tokens, parms, counts] = parseParameterList("Hider");

  renderMan.RiHiderV(type.c_str(), n, tokens, parms);
}

void GMANRIBParse::parseColorSamples() {
  auto nRGB = parseArray().toRtFloatVector();
  auto RGBn = parseArray().toRtFloatVector();

  requireConsistentColorSamples(nRGB, RGBn);
  requireOneColorSample(nRGB);
  requireFiniteColorSamples(nRGB, "nRGB");
  requireFiniteColorSamples(RGBn, "RGBn");

  renderMan.RiColorSamples(static_cast<int>(nRGB.size() / RgbComponents), nRGB.data(), RGBn.data());
}

void GMANRIBParse::parseCropWindow() {

  auto xmin = nextFloat();
  auto xmax = nextFloat();
  auto ymin = nextFloat();
  auto ymax = nextFloat();

  renderMan.RiCropWindow(xmin, xmax, ymin, ymax);
}

void GMANRIBParse::parseScreenWindow() {

  auto left = nextFloat();
  auto right = nextFloat();
  auto bottom = nextFloat();
  auto top = nextFloat();

  renderMan.RiScreenWindow(left, right, bottom, top);
}

void GMANRIBParse::parseClipping() {

  auto nearDist = nextFloat();
  auto farDist = nextFloat();

  renderMan.RiClipping(nearDist, farDist);
}

void GMANRIBParse::parseDeclare() {

  const auto name = copyStringToken();
  const auto declaration = copyStringToken();

  renderMan.RiDeclare(name.c_str(), declaration.c_str());
}

void GMANRIBParse::parseAttribute() {

  const auto name = copyStringToken();

  auto [n, tokens, parms, counts] = parseParameterList("Attribute");

  renderMan.RiAttributeV(name.c_str(), n, tokens, parms);
}

void GMANRIBParse::parseColor() {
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

void GMANRIBParse::parseOpacity() {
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

void GMANRIBParse::parseLightRequest(std::string const& request,
                                     RtLightHandle (GMANRenderMan::*call)(RtToken, int, RtToken*, RtPointer*)) {
  const auto shadername = copyStringToken();
  auto sequence = nextInt();

  auto [n, tokens, parms, counts] = parseParameterList(request);

  auto handle = (renderMan.*call)(shadername.c_str(), n, tokens, parms);

  lightHandleMap[sequence] = handle;
}

void GMANRIBParse::parseLightSource() { parseLightRequest("LightSource", &GMANRenderMan::RiLightSourceV); }

// Addresses an area light through Illuminate <seq> exactly as any other
// light: the same shader-name, sequence and parameter-list shape, filling
// the same lightHandleMap.
void GMANRIBParse::parseAreaLightSource() { parseLightRequest("AreaLightSource", &GMANRenderMan::RiAreaLightSourceV); }

void GMANRIBParse::parseSurface() {
  const auto shadername = copyStringToken();

  auto [n, tokens, parms, counts] = parseParameterList("Surface");

  renderMan.RiSurfaceV(shadername.c_str(), n, tokens, parms);
}

void GMANRIBParse::parseCoordinateSystem() {

  const auto name = copyStringToken();

  renderMan.RiCoordinateSystem(name.c_str());
}

void GMANRIBParse::parseCoordSysTransform() {

  const auto name = copyStringToken();

  renderMan.RiCoordSysTransform(name.c_str());
}

void GMANRIBParse::parseTransform() {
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

void GMANRIBParse::parseConcatTransform() {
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

void GMANRIBParse::parseTranslate() {
  auto dx = nextFloat();
  auto dy = nextFloat();
  auto dz = nextFloat();

  renderMan.RiTranslate(dx, dy, dz);
}

void GMANRIBParse::parseRotate() {
  auto angle = nextFloat();
  auto dx = nextFloat();
  auto dy = nextFloat();
  auto dz = nextFloat();

  renderMan.RiRotate(angle, dx, dy, dz);
}

void GMANRIBParse::parseScale() {
  auto sx = nextFloat();
  auto sy = nextFloat();
  auto sz = nextFloat();

  renderMan.RiScale(sx, sy, sz);
}

void GMANRIBParse::parseSphere() {
  auto radius = nextFloat();
  auto zmin = nextFloat();
  auto zmax = nextFloat();
  auto thetamax = nextFloat();

  auto [n, tokens, parms, counts] = parseParameterList("Sphere");

  dispatchWithCounts(renderMan, counts, [&](auto& target, auto&&... supplied) {
    target.RiSphereV(radius, zmin, zmax, thetamax, n, tokens, parms, supplied...);
  });
}

void GMANRIBParse::parseCone() {
  auto height = nextFloat();
  auto radius = nextFloat();
  auto thetamax = nextFloat();

  auto [n, tokens, parms, counts] = parseParameterList("Cone");

  dispatchWithCounts(renderMan, counts, [&](auto& target, auto&&... supplied) {
    target.RiConeV(height, radius, thetamax, n, tokens, parms, supplied...);
  });
}

void GMANRIBParse::parseCylinder() {
  auto radius = nextFloat();
  auto zmin = nextFloat();
  auto zmax = nextFloat();
  auto thetamax = nextFloat();

  auto [n, tokens, parms, counts] = parseParameterList("Cylinder");

  dispatchWithCounts(renderMan, counts, [&](auto& target, auto&&... supplied) {
    target.RiCylinderV(radius, zmin, zmax, thetamax, n, tokens, parms, supplied...);
  });
}

void GMANRIBParse::parseSides() {
  auto sides = nextInt();

  renderMan.RiSides(sides);
}

void GMANRIBParse::parseHyperboloid() {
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

void GMANRIBParse::parseParaboloid() {
  auto rmax = nextFloat();
  auto zmin = nextFloat();
  auto zmax = nextFloat();
  auto thetamax = nextFloat();

  auto [n, tokens, parms, counts] = parseParameterList("Paraboloid");

  dispatchWithCounts(renderMan, counts, [&](auto& target, auto&&... supplied) {
    target.RiParaboloidV(rmax, zmin, zmax, thetamax, n, tokens, parms, supplied...);
  });
}

void GMANRIBParse::parseTorus() {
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

void GMANRIBParse::parseDisk() {
  auto height = nextFloat();
  auto radius = nextFloat();
  auto thetamax = nextFloat();

  auto [n, tokens, parms, counts] = parseParameterList("Disk");

  dispatchWithCounts(renderMan, counts, [&](auto& target, auto&&... supplied) {
    target.RiDiskV(height, radius, thetamax, n, tokens, parms, supplied...);
  });
}

void GMANRIBParse::parsePolygon() {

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

void GMANRIBParse::parseGeneralPolygon() {

  auto nvertsVector = parseArray();
  auto nverts = nvertsVector.toRtIntVector();

  auto [n, tokens, parms, counts] = parseParameterList("GeneralPolygon");

  auto nloops = (int)nvertsVector.size();

  dispatchWithCounts(renderMan, counts, [&](auto& target, auto&&... supplied) {
    target.RiGeneralPolygonV(nloops, nverts.data(), n, tokens, parms, supplied...);
  });
}

void GMANRIBParse::parsePoints() {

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

void GMANRIBParse::parsePointsPolygons() {

  auto nvertsVector = parseArray();
  auto nverts = nvertsVector.toRtIntVector();

  auto vertsVector = parseArray();
  auto verts = vertsVector.toRtIntVector();

  auto [n, tokens, parms, counts] = parseParameterList("PointsPolygons");

  auto npolys = (int)nvertsVector.size();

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

void GMANRIBParse::parsePointsGeneralPolygons() {

  auto nloopsVector = parseArray();
  auto nloops = nloopsVector.toRtIntVector();

  auto nvertsVector = parseArray();
  auto nverts = nvertsVector.toRtIntVector();

  auto vertsVector = parseArray();
  auto verts = vertsVector.toRtIntVector();

  auto [n, tokens, parms, counts] = parseParameterList("PointsGeneralPolygons");

  auto npolys = (int)nloopsVector.size();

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

void GMANRIBParse::parseSubdivisionMesh() {
  // SubdivisionMesh scheme nvertices[] vertices[] tags[] nargs[] intargs[] floatargs[] paramlist
  const auto scheme = copyStringToken();
  auto nvertices = parseArray().toRtIntVector();
  auto vertices = parseArray().toRtIntVector();
  auto tags = parseArray().toStringVector();
  auto nargs = parseArray().toRtIntVector();
  auto intargs = parseArray().toRtIntVector();
  auto floatargs = parseArray().toRtFloatVector();

  auto [n, tokens, parms, counts] = parseParameterList("SubdivisionMesh");

  requireSubdivisionCorners(nvertices, vertices.size());
  requireTagArguments(tags.size(), nargs, intargs.size(), floatargs.size());

  auto tagTokens = std::vector<RtToken>();
  for (auto const& tag : tags) {
    tagTokens.push_back(tag.c_str());
  }
  const auto nf = static_cast<int>(nvertices.size());
  const auto ntags = static_cast<int>(tags.size());

  dispatchWithCounts(renderMan, counts, [&](auto& target, auto&&... supplied) {
    target.RiSubdivisionMeshV(scheme.c_str(), nf, nvertices.data(), vertices.data(), ntags, tagTokens.data(),
                              nargs.data(), intargs.data(), floatargs.data(), n, tokens, parms, supplied...);
  });
}

void GMANRIBParse::parsePatch() {

  const auto type = copyStringToken();

  auto [n, tokens, parms, counts] = parseParameterList("Patch");

  dispatchWithCounts(renderMan, counts, [&](auto& target, auto&&... supplied) {
    target.RiPatchV(type.c_str(), n, tokens, parms, supplied...);
  });
}

void GMANRIBParse::parseNuPatch() {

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

void GMANRIBParse::parsePatchMesh() {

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

void GMANRIBParse::parseTextureCoordinates() {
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

void GMANRIBParse::parseReadArchive() {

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
  const auto savedLine = tokenizer.getLine();
  lookAheadToken = GMANToken();

  ribStream = openRibStream(resolved);
  openArchives.push_back(canonicalPath);
  includeDirs.push_back(dirName(canonicalPath));
  tokenizer.resumeAtLine(1);

  try {
    auto const scope = gman::LocationScope(gman::SourceLocation{resolved, 0});
    parseStream();
  } catch (GMANError&) {
    includeDirs.pop_back();
    openArchives.pop_back();
    ribStream = std::move(savedStream);
    lookAheadToken = savedLookAhead;
    tokenizer.resumeAtLine(savedLine);
    throw;
  }

  includeDirs.pop_back();
  openArchives.pop_back();
  ribStream = std::move(savedStream);
  lookAheadToken = savedLookAhead;
  tokenizer.resumeAtLine(savedLine);
}

void GMANRIBParse::parseMotionBegin() {
  auto tokenVector = parseArray();

  auto n = static_cast<int>(tokenVector.size());
  auto times = tokenVector.toRtFloatVector();

  renderMan.RiMotionBeginV(n, times.data());
}

void GMANRIBParse::parseMotionEnd() { renderMan.RiMotionEnd(); }

void GMANRIBParse::parseObjectBegin() {

  auto sequence = nextInt();

  auto handle = renderMan.RiObjectBegin();
  objectHandleMap[sequence] = handle;
}

void GMANRIBParse::parseObjectEnd() { renderMan.RiObjectEnd(); }

void GMANRIBParse::parseObjectInstance() {

  auto sequence = nextInt();

  auto handle = objectHandleMap[sequence];

  renderMan.RiObjectInstance(handle);
}

void GMANRIBParse::parseBasis() {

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

void GMANRIBParse::parseAtmosphere() {

  const auto name = copyStringToken();

  auto [n, tokens, parms, counts] = parseParameterList("Atmosphere");

  renderMan.RiAtmosphereV(name.c_str(), n, tokens, parms);
}

void GMANRIBParse::parseDisplacement() {

  const auto name = copyStringToken();

  auto [n, tokens, parms, counts] = parseParameterList("Displacement");

  renderMan.RiDisplacementV(name.c_str(), n, tokens, parms);
}

void GMANRIBParse::parseImager() {

  const auto name = copyStringToken();

  auto [n, tokens, parms, counts] = parseParameterList("Imager");

  renderMan.RiImagerV(name.c_str(), n, tokens, parms);
}

void GMANRIBParse::parseIlluminate() {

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

void GMANRIBParse::parseCurves() {
  // Curves type ncurves[] wrap paramlist
  (void)copyStringToken(); // type
  auto ncurves = parseArray();
  (void)copyStringToken(); // wrap

  parseParameterList("Curves");
}

void GMANRIBParse::parseBlobby() {
  // Blobby nleaf code[] float[] str[] paramlist
  nextInt(); // nleaf
  auto code = parseArray();
  auto floats = parseArray();
  auto strs = parseArray();

  parseParameterList("Blobby");
}

void GMANRIBParse::parseProcedural() {
  // Procedural procname procargs[] bound[6] -- no trailing paramlist
  (void)copyStringToken(); // procname
  auto procargs = parseArray();
  auto bound = parseArray();
}

void GMANRIBParse::parseSolidBegin() {
  // SolidBegin "type"
  (void)copyStringToken(); // type
}

void GMANRIBParse::parseSolidEnd() {
  // SolidEnd -- no arguments
}

void GMANRIBParse::parseDetail() {
  // Detail [bound(6 floats)]
  auto bound = parseArray();
}

void GMANRIBParse::parseDetailRange() {
  // DetailRange minvis lowtran uptran maxvis
  nextFloat();
  nextFloat();
  nextFloat();
  nextFloat();
}

void GMANRIBParse::parseRelativeDetail() {
  // RelativeDetail relativedetail
  nextFloat();
}

void GMANRIBParse::parseSkew() {
  // Skew angle dx1 dy1 dz1 dx2 dy2 dz2
  for (auto i = 0; i < 7; i++) {
    nextFloat();
  }
}

void GMANRIBParse::parseMatte() {
  // Matte onoff
  nextInt();
}

void GMANRIBParse::parseTrimCurve() {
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

void GMANRIBParse::parseErrorHandler() {
  // ErrorHandler "handler"
  (void)copyStringToken(); // handler
}

void GMANRIBParse::parseArchiveRecord() {
  // ArchiveRecord "type" "text"
  (void)copyStringToken(); // type
  (void)copyStringToken(); // text
}

void GMANRIBParse::parseMakeTexture() {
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
  somethingToMake = true;
  renderMan.RiMakeTextureV(const_cast<char*>(picture.c_str()), const_cast<char*>(texture.c_str()), swrap.c_str(),
                           twrap.c_str(), filterfunc, swidth, twidth, n, tokens, parms);
}

void GMANRIBParse::parseMakeBump() {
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

void GMANRIBParse::parseMakeLatLongEnvironment() {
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
  somethingToMake = true;
  renderMan.RiMakeLatLongEnvironmentV(const_cast<char*>(picture.c_str()), const_cast<char*>(texture.c_str()),
                                      filterfunc, swidth, twidth, n, tokens, parms);
}

void GMANRIBParse::parseMakeCubeFaceEnvironment() {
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

void GMANRIBParse::parseMakeShadow() {
  // MakeShadow picture texture paramlist
  (void)copyStringToken(); // picture
  (void)copyStringToken(); // texture

  parseParameterList("MakeShadow");
}

void GMANRIBParse::parseIfBegin() {
  // IfBegin "expression"
  (void)copyStringToken(); // expression
}

void GMANRIBParse::parseElseIf() {
  // ElseIf "expression"
  (void)copyStringToken(); // expression
}

void GMANRIBParse::parseElse() {
  // Else -- no arguments
}

void GMANRIBParse::parseIfEnd() {
  // IfEnd -- no arguments
}

void GMANRIBParse::parsePixelFilter() {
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

void GMANRIBParse::skipUnknownRequest(const std::string& name) {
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

GMANRIBParse::TokenVector GMANRIBParse::parseArray() {
  auto tok = nextToken(); // '['
  const auto openLine = tok.getLine();

  auto tokens = TokenVector();

  while (true) {
    tok = nextToken();
    if (tok.getType() == GMANToken::RIGHT_BRACKET) {
      break;
    }
    if (tok.getType() == GMANToken::END_OF_FILE) {
      auto error = GMANError(RIE_SYNTAX, RIE_ERROR, "GMANRIBParse: unterminated array (missing ']')");
      error.setLocation({std::string(), openLine});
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
  // parameter declared INTEGER must reach GMANParameterList's (int*) read
  // as RtInt, not as RtFloat bits reinterpreted) or floatStorage for
  // RtFloat, and returns the pointer RI calls read: moving a vector
  // preserves its buffer, so the pointer stays valid once this struct is in
  // the (possibly reallocated) pendingParamValues vector. String values go
  // through pushStrings.
  auto pushValue = [this](auto values) -> RtPointer {
    using T = typename decltype(values)::value_type;
    const auto count = (unsigned int)values.size();
    pendingParamValues.push_back({nullptr, count, {}, {}, {}, {}});
    auto& pending = pendingParamValues.back();
    auto& storage = [&]() -> auto& {
      if constexpr (std::is_same_v<T, int>) {
        return pending.intStorage;
      } else {
        return pending.floatStorage;
      }
    }();
    storage = std::move(values);
    pending.value = (RtPointer)storage.data();
    return pending.value;
  };

  auto pushStrings = [this](std::vector<std::string> strings) -> RtPointer {
    const auto count = (unsigned int)strings.size();
    pendingParamValues.push_back({nullptr, count, {}, {}, std::move(strings), {}});
    auto& pending = pendingParamValues.back();
    for (auto const& text : pending.stringStorage) {
      pending.tokenStorage.push_back(text.c_str());
    }
    pending.value = (RtPointer)pending.tokenStorage.data();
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
        auto value = pushStrings(tokenVector.toStringVector());
        paramMap[key] = {value, count};
      } else if (isDeclaredInteger) {
        auto value = pushValue(tokenVector.toRtIntVector());
        paramMap[key] = {value, count};
      } else {
        auto value = pushValue(tokenVector.toRtFloatVector());
        paramMap[key] = {value, count};
      }
    } else if (lookAhead.getType() == GMANToken::LONGINT) {
      auto token = nextToken();
      auto value = isDeclaredInteger ? pushValue(std::vector<int>{token.getInt()})
                                     : pushValue(std::vector<RtFloat>{(RtFloat)token.getInt()});
      paramMap[key] = {value, 1};
    } else if (lookAhead.getType() == GMANToken::REAL) {
      auto token = nextToken();
      if (isDeclaredInteger) {
        throw(errorAtToken(token, RIE_SYNTAX, RIE_ERROR, "Non-integer in array."));
      }
      auto value = pushValue(std::vector<RtFloat>{token.getReal()});
      paramMap[key] = {value, 1};
    } else {
      // paramMap reads this scalar string back once the whole parameter list
      // has been collected, so pendingParamValues keeps it as parseArray's
      // string arrays are kept.
      literal = LiteralKind::string;
      auto value = pushStrings(std::vector<std::string>{copyStringToken()});
      paramMap[key] = {value, 1};
    }

    if (!declaration) {
      continue;
    }
    const auto reason = contradiction(*declaration, literal, paramMap.at(key).count);
    if (!reason.empty()) {
      throw GMANError(RIE_CONSISTENCY, RIE_ERROR, std::format("{} \"{}\": {}.", request, keyStr, reason).c_str());
    }
  }

  const auto n = (int)paramMap.size();
  auto tokens = std::vector<RtToken>();
  auto parms = std::vector<RtPointer>();
  auto counts = std::vector<int>();
  for (auto const& [name, entry] : paramMap) {
    tokens.push_back(name);
    parms.push_back(entry.value);
    counts.push_back((int)entry.count);
  }
  auto& storedTokens = pendingTokenArrays.emplace_back(std::move(tokens));
  auto& storedParms = pendingParmArrays.emplace_back(std::move(parms));
  auto& storedCounts = pendingCountArrays.emplace_back(std::move(counts));
  return {n, storedTokens.data(), storedParms.data(), storedCounts.data()};
}

void GMANRIBParse::freePendingParams() {
  pendingParamKeys.clear();
  pendingParamValues.clear();
  pendingTokenArrays.clear();
  pendingParmArrays.clear();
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
  return std::make_unique<RibStream>(path);
}

std::vector<std::string> GMANRIBParse::TokenVector::toStringVector() {
  auto strings = std::vector<std::string>();
  strings.reserve(size());
  for (auto const& token : *this) {
    if (token.getType() != GMANToken::STRING) {
      throw(errorAtToken(token, RIE_SYNTAX, RIE_ERROR, "Non-string in array."));
    }
    strings.push_back(token.getString());
  }
  return strings;
}

std::vector<int> GMANRIBParse::TokenVector::toRtIntVector() {
  auto array = std::vector<int>(size());

  for (auto i = 0u; i < size(); i++) {
    auto tok = (*this)[i];
    if (tok.getType() == GMANToken::LONGINT) {
      array[i] = tok.getInt();
    } else {
      throw(errorAtToken(tok, RIE_SYNTAX, RIE_ERROR, "Non-integer in array."));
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
      throw(errorAtToken(tok, RIE_SYNTAX, RIE_ERROR, "Non-number in array."));
    }
  }

  return array;
}
