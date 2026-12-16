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
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <istream>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>

#include <math.h>

#include "gmanerror.h"
#include "gmanlog.h"
#include "gmanribtokenize.h"
#include "ri.h"

/*
 * RenderMan API gmanribtokenize
 *
 */

// default constructor
GMANRIBTokenize::GMANRIBTokenize() = default;

// default destructor
GMANRIBTokenize::~GMANRIBTokenize() = default;

const GMANToken GMANRIBTokenize::getNext(std::istream& ribFile) {
  consumeWhitespace(ribFile);

  const auto startLine = line;
  auto token = readToken(ribFile);
  token.setLine(startLine);
  return token;
}

bool GMANRIBTokenize::readChar(std::istream& ribFile, char& c) {
  if (!ribFile.get(c)) {
    return false;
  }
  if (c == '\n') {
    ++line;
  }
  return true;
}

void GMANRIBTokenize::unreadChar(std::istream& ribFile, char c) {
  ribFile.putback(c);
  if (c == '\n') {
    --line;
  }
}

const GMANToken GMANRIBTokenize::readToken(std::istream& ribFile) {
  char c;

  if (ribFile.eof()) {
    return GMANToken(GMANToken::END_OF_FILE);
  }

  c = ribFile.peek();

  if (c == '[') {
    ribFile.get(c);
    return GMANToken(GMANToken::LEFT_BRACKET);
  } else if (c == ']') {
    ribFile.get(c);
    return GMANToken(GMANToken::RIGHT_BRACKET);
  } else if (isNumToken(c)) {
    return parseNum(ribFile);
  } else if (isKeyToken(c)) {
    return parseKeyword(ribFile);
  } else if (isStrToken(c)) {
    return parseString(ribFile);
  } else {
    debug("Found character: '{}'", c);
    auto error = GMANError(RIE_BADFILE, RIE_WARNING, "Unknown character in ribfile");
    error.setLocation({std::string(), line});
    throw(error);
  }
  // windows requires a return here, even though the code is unreached
  return GMANToken(GMANToken::UNKNOWN);
}

namespace {

char asciiLower(char c) {
  if (c < 'A' || c > 'Z') {
    return c;
  }
  return static_cast<char>(c - 'A' + 'a');
}

bool sameRequest(std::string_view text, std::string_view name) {
  return std::ranges::equal(text, name, [](char a, char b) { return asciiLower(a) == asciiLower(b); });
}

} // namespace

const GMANToken GMANRIBTokenize::parseKeyword(std::istream& ribFile) {
  char c;

  buffer = "";
  // Loop on get()'s own success, not a prior eof() check: reading the
  // stream's last character does not set eofbit, only the *next* attempt
  // does, and that attempt leaves c untouched on failure. Checking eof()
  // before the read let a failed get() re-test the previous iteration's
  // already-consumed character, duplicating the final character of any
  // token that runs to end of input with no trailing delimiter.
  while (readChar(ribFile, c)) {
    if (!isKeyToken(c)) {
      unreadChar(ribFile, c);
      break;
    }
    buffer += c;
  }

  const auto request = std::string_view(buffer);

  if (request == "NaN") {
    return GMANToken((RtFloat)sqrt(-1));
  } else if (sameRequest(request, "display")) {
    return GMANToken(GMANToken::RI_DISPLAY);
  } else if (sameRequest(request, "projection")) {
    return GMANToken(GMANToken::RI_PROJECTION);
  } else if (sameRequest(request, "format")) {
    return GMANToken(GMANToken::RI_FORMAT);
  } else if (sameRequest(request, "identity")) {
    return GMANToken(GMANToken::RI_IDENTITY);
  } else if (sameRequest(request, "rotate")) {
    return GMANToken(GMANToken::RI_ROTATE);
  } else if (sameRequest(request, "translate")) {
    return GMANToken(GMANToken::RI_TRANSLATE);
  } else if (sameRequest(request, "scale")) {
    return GMANToken(GMANToken::RI_SCALE);
  } else if (sameRequest(request, "transform")) {
    return GMANToken(GMANToken::RI_TRANSFORM);
  } else if (sameRequest(request, "concatTransform")) {
    return GMANToken(GMANToken::RI_CONCAT_TRANSFORM);
  } else if (sameRequest(request, "transformBegin")) {
    return GMANToken(GMANToken::RI_TRANSFORM_BEGIN);
  } else if (sameRequest(request, "transformEnd")) {
    return GMANToken(GMANToken::RI_TRANSFORM_END);
  } else if (sameRequest(request, "worldBegin")) {
    return GMANToken(GMANToken::RI_WORLD_BEGIN);
  } else if (sameRequest(request, "worldEnd")) {
    return GMANToken(GMANToken::RI_WORLD_END);
  } else if (sameRequest(request, "frameBegin")) {
    return GMANToken(GMANToken::RI_FRAME_BEGIN);
  } else if (sameRequest(request, "frameEnd")) {
    return GMANToken(GMANToken::RI_FRAME_END);
  } else if (sameRequest(request, "lightSource")) {
    return GMANToken(GMANToken::RI_LIGHT_SOURCE);
  } else if (sameRequest(request, "areaLightSource")) {
    return GMANToken(GMANToken::RI_AREA_LIGHT_SOURCE);
  } else if (sameRequest(request, "attribute")) {
    return GMANToken(GMANToken::RI_ATTRIBUTE);
  } else if (sameRequest(request, "attributeBegin")) {
    return GMANToken(GMANToken::RI_ATTRIBUTE_BEGIN);
  } else if (sameRequest(request, "attributeEnd")) {
    return GMANToken(GMANToken::RI_ATTRIBUTE_END);
  } else if (sameRequest(request, "shadingInterpolation")) {
    return GMANToken(GMANToken::RI_SHADING_INTERPOLATION);
  } else if (sameRequest(request, "surface")) {
    return GMANToken(GMANToken::RI_SURFACE);
  } else if (sameRequest(request, "opacity")) {
    return GMANToken(GMANToken::RI_OPACITY);
  } else if (sameRequest(request, "displacement")) {
    return GMANToken(GMANToken::RI_DISPLACEMENT);
  } else if (sameRequest(request, "declare")) {
    return GMANToken(GMANToken::RI_DECLARE);
  } else if (sameRequest(request, "color")) {
    return GMANToken(GMANToken::RI_COLOR);
  } else if (sameRequest(request, "sphere")) {
    return GMANToken(GMANToken::RI_SPHERE);
  } else if (sameRequest(request, "cone")) {
    return GMANToken(GMANToken::RI_CONE);
  } else if (sameRequest(request, "cylinder")) {
    return GMANToken(GMANToken::RI_CYLINDER);
  } else if (sameRequest(request, "sides")) {
    return GMANToken(GMANToken::RI_SIDES);
  } else if (sameRequest(request, "hyperboloid")) {
    return GMANToken(GMANToken::RI_HYPERBOLOID);
  } else if (sameRequest(request, "paraboloid")) {
    return GMANToken(GMANToken::RI_PARABOLOID);
  } else if (sameRequest(request, "torus")) {
    return GMANToken(GMANToken::RI_TORUS);
  } else if (sameRequest(request, "polygon")) {
    return GMANToken(GMANToken::RI_POLYGON);
  } else if (sameRequest(request, "generalPolygon")) {
    return GMANToken(GMANToken::RI_GENERAL_POLYGON);
  } else if (sameRequest(request, "points")) {
    return GMANToken(GMANToken::RI_POINTS);
  } else if (sameRequest(request, "pointsPolygons")) {
    return GMANToken(GMANToken::RI_POINTS_POLYGONS);
  } else if (sameRequest(request, "pointsGeneralPolygons")) {
    return GMANToken(GMANToken::RI_POINTS_GENERAL_POLYGONS);
  } else if (sameRequest(request, "disk")) {
    return GMANToken(GMANToken::RI_DISK);
  } else if (sameRequest(request, "patch")) {
    return GMANToken(GMANToken::RI_PATCH);
  } else if (sameRequest(request, "patchMesh")) {
    return GMANToken(GMANToken::RI_PATCH_MESH);
  } else if (sameRequest(request, "nuPatch")) {
    return GMANToken(GMANToken::RI_NU_PATCH);
  } else if (sameRequest(request, "objectBegin")) {
    return GMANToken(GMANToken::RI_OBJECT_BEGIN);
  } else if (sameRequest(request, "objectEnd")) {
    return GMANToken(GMANToken::RI_OBJECT_END);
  } else if (sameRequest(request, "objectInstance")) {
    return GMANToken(GMANToken::RI_OBJECT_INSTANCE);
  } else if (sameRequest(request, "shadingRate")) {
    return GMANToken(GMANToken::RI_SHADING_RATE);
  } else if (sameRequest(request, "screenWindow")) {
    return GMANToken(GMANToken::RI_SCREEN_WINDOW);
  } else if (sameRequest(request, "pixelSamples")) {
    return GMANToken(GMANToken::RI_PIXEL_SAMPLES);
  } else if (sameRequest(request, "pixelVariance")) {
    return GMANToken(GMANToken::RI_PIXEL_VARIANCE);
  } else if (sameRequest(request, "depthOfField")) {
    return GMANToken(GMANToken::RI_DEPTH_OF_FIELD);
  } else if (sameRequest(request, "shutter")) {
    return GMANToken(GMANToken::RI_SHUTTER);
  } else if (sameRequest(request, "exposure")) {
    return GMANToken(GMANToken::RI_EXPOSURE);
  } else if (sameRequest(request, "quantize")) {
    return GMANToken(GMANToken::RI_QUANTIZE);
  } else if (sameRequest(request, "colorSamples")) {
    return GMANToken(GMANToken::RI_COLOR_SAMPLES);
  } else if (sameRequest(request, "clipping")) {
    return GMANToken(GMANToken::RI_CLIPPING);
  } else if (sameRequest(request, "cropWindow")) {
    return GMANToken(GMANToken::RI_CROP_WINDOW);
  } else if (sameRequest(request, "hider")) {
    return GMANToken(GMANToken::RI_HIDER);
  } else if (sameRequest(request, "imager")) {
    return GMANToken(GMANToken::RI_IMAGER);
  } else if (sameRequest(request, "atmosphere")) {
    return GMANToken(GMANToken::RI_ATMOSPHERE);
  } else if (sameRequest(request, "illuminate")) {
    return GMANToken(GMANToken::RI_ILLUMINATE);
  } else if (sameRequest(request, "basis")) {
    return GMANToken(GMANToken::RI_BASIS);
  } else if (sameRequest(request, "coordinateSystem")) {
    return GMANToken(GMANToken::RI_COORDINATE_SYSTEM);
  } else if (sameRequest(request, "textureCoordinates")) {
    return GMANToken(GMANToken::RI_TEXTURE_COORDINATES);
  } else if (sameRequest(request, "motionBegin")) {
    return GMANToken(GMANToken::RI_MOTION_BEGIN);
  } else if (sameRequest(request, "motionEnd")) {
    return GMANToken(GMANToken::RI_MOTION_END);
  } else if (sameRequest(request, "orientation")) {
    return GMANToken(GMANToken::RI_ORIENTATION);
  } else if (sameRequest(request, "reverseOrientation")) {
    return GMANToken(GMANToken::RI_REVERSE_ORIENTATION);
  } else if (sameRequest(request, "version")) {
    return GMANToken(GMANToken::RI_VERSION);
  } else if (sameRequest(request, "option")) {
    return GMANToken(GMANToken::RI_OPTION);
  } else if (sameRequest(request, "readArchive")) {
    return GMANToken(GMANToken::RI_READ_ARCHIVE);
  } else if (sameRequest(request, "curves")) {
    return GMANToken(GMANToken::RI_CURVES);
  } else if (sameRequest(request, "blobby")) {
    return GMANToken(GMANToken::RI_BLOBBY);
  } else if (sameRequest(request, "subdivisionMesh")) {
    return GMANToken(GMANToken::RI_SUBDIVISION_MESH);
  } else if (sameRequest(request, "procedural")) {
    return GMANToken(GMANToken::RI_PROCEDURAL);
  } else if (sameRequest(request, "solidBegin")) {
    return GMANToken(GMANToken::RI_SOLID_BEGIN);
  } else if (sameRequest(request, "solidEnd")) {
    return GMANToken(GMANToken::RI_SOLID_END);
  } else if (sameRequest(request, "detail")) {
    return GMANToken(GMANToken::RI_DETAIL);
  } else if (sameRequest(request, "detailRange")) {
    return GMANToken(GMANToken::RI_DETAIL_RANGE);
  } else if (sameRequest(request, "relativeDetail")) {
    return GMANToken(GMANToken::RI_RELATIVE_DETAIL);
  } else if (sameRequest(request, "skew")) {
    return GMANToken(GMANToken::RI_SKEW);
  } else if (sameRequest(request, "matte")) {
    return GMANToken(GMANToken::RI_MATTE);
  } else if (sameRequest(request, "trimCurve")) {
    return GMANToken(GMANToken::RI_TRIM_CURVE);
  } else if (sameRequest(request, "errorHandler")) {
    return GMANToken(GMANToken::RI_ERROR_HANDLER);
  } else if (sameRequest(request, "archiveRecord")) {
    return GMANToken(GMANToken::RI_ARCHIVE_RECORD);
  } else if (sameRequest(request, "makeTexture")) {
    return GMANToken(GMANToken::RI_MAKE_TEXTURE);
  } else if (sameRequest(request, "makeBump")) {
    return GMANToken(GMANToken::RI_MAKE_BUMP);
  } else if (sameRequest(request, "makeLatLongEnvironment")) {
    return GMANToken(GMANToken::RI_MAKE_LAT_LONG_ENVIRONMENT);
  } else if (sameRequest(request, "makeCubeFaceEnvironment")) {
    return GMANToken(GMANToken::RI_MAKE_CUBE_FACE_ENVIRONMENT);
  } else if (sameRequest(request, "makeShadow")) {
    return GMANToken(GMANToken::RI_MAKE_SHADOW);
  } else if (sameRequest(request, "ifBegin")) {
    return GMANToken(GMANToken::RI_IF_BEGIN);
  } else if (sameRequest(request, "elseIf")) {
    return GMANToken(GMANToken::RI_ELSE_IF);
  } else if (sameRequest(request, "else")) {
    return GMANToken(GMANToken::RI_ELSE);
  } else if (sameRequest(request, "ifEnd")) {
    return GMANToken(GMANToken::RI_IF_END);
  } else if (sameRequest(request, "pixelFilter")) {
    return GMANToken(GMANToken::RI_PIXEL_FILTER);
  } else if (sameRequest(request, "geometricApproximation")) {
    return GMANToken(GMANToken::RI_GEOMETRIC_APPROXIMATION);
  } else {
    // A request GMAN does not recognize is not a parse error -- production
    // RIB from any real exporter routinely uses requests this front end
    // does not know. The parser warns once and skips it; see
    // GMANRIBParse::skipUnknownRequest.
    debug("Unrecognized keyword: '{}'", request);
    return GMANToken(GMANToken::RI_UNKNOWN_REQUEST, buffer);
  }
};

const GMANToken GMANRIBTokenize::parseString(std::istream& ribFile) {
  char c;

  buffer = "";
  ribFile.get(c); // strip opening quote

  // See parseKeyword: loop on get()'s success, not a prior eof() check, so
  // an unterminated string at end of input can't replay its last character.
  while (readChar(ribFile, c)) {
    if (c == '\"') {
      break;
    }
    if (c == '\\') {
      // A backslash with nothing after it is an unterminated escape, not a
      // literal character: stop exactly as an unterminated string does,
      // rather than read past the end looking for one.
      if (!decodeEscape(ribFile)) {
        break;
      }
      continue;
    }
    buffer += c;
  }

  return GMANToken(buffer);
};

bool GMANRIBTokenize::decodeEscape(std::istream& ribFile) {
  char c;

  if (!readChar(ribFile, c)) {
    return false;
  }

  switch (c) {
  case 'n':
    buffer += '\n';
    break;
  case 'r':
    buffer += '\r';
    break;
  case 't':
    buffer += '\t';
    break;
  case 'b':
    buffer += '\b';
    break;
  case 'f':
    buffer += '\f';
    break;
  case '\\':
    buffer += '\\';
    break;
  case '\"':
    buffer += '\"';
    break;
  case '\n':
    // Line continuation: the backslash and the newline both vanish.
    break;
  case '0':
  case '1':
  case '2':
  case '3':
  case '4':
  case '5':
  case '6':
  case '7': {
    // Up to three octal digits, stopping at the first non-octal character
    // or the third digit, whichever comes first. Running out of input
    // while reading a second or third digit stops the run the same way a
    // non-octal character would; the caller's own end-of-input handling
    // then closes the string.
    auto value = c - '0';
    for (auto digits = 1; digits < 3; ++digits) {
      char next;
      if (!readChar(ribFile, next)) {
        break;
      }
      if (next < '0' || next > '7') {
        unreadChar(ribFile, next);
        break;
      }
      value = value * 8 + (next - '0');
    }
    buffer += static_cast<char>(static_cast<unsigned char>(value));
    break;
  }
  default:
    // An unrecognized escape yields the escaped character itself, with no
    // diagnostic: exporters vary, and this tokenizer's job is to stay in
    // step with the quoting, not to validate content.
    buffer += c;
    break;
  }

  return true;
}

namespace {

RtFloat parseReal(char const* text, char** end) {
  if constexpr (std::is_same_v<RtFloat, float>) {
    return strtof(text, end);
  } else {
    return strtod(text, end);
  }
}

enum class IntegerLiteral { Absent, InRange, OutOfRange };

IntegerLiteral parseInteger(std::string const& text, RtInt& value) {
  auto const* first = text.data();
  auto const* const last = first + text.size();
  if (first != last && *first == '+') {
    ++first;
    // from_chars parses the "-5" in "+-5", which is no integer.
    if (first != last && *first == '-') {
      return IntegerLiteral::Absent;
    }
  }
  const auto [end, status] = std::from_chars(first, last, value);
  if (end != last) {
    return IntegerLiteral::Absent;
  }
  if (status == std::errc::result_out_of_range) {
    return IntegerLiteral::OutOfRange;
  }
  return status == std::errc() ? IntegerLiteral::InRange : IntegerLiteral::Absent;
}

} // namespace

const GMANToken GMANRIBTokenize::parseNum(std::istream& ribFile) {
  char c;

  buffer = "";
  // See parseKeyword: loop on get()'s success, not a prior eof() check, so
  // a number that runs to end of input can't replay its last digit.
  while (readChar(ribFile, c)) {
    if (!isNumToken(c)) {
      unreadChar(ribFile, c);
      break;
    }
    buffer += c;
  }

  auto integerValue = RtInt{0};
  const auto integer = parseInteger(buffer, integerValue);
  if (integer == IntegerLiteral::InRange) {
    return GMANToken(integerValue);
  }
  if (integer == IntegerLiteral::OutOfRange) {
    auto error = GMANError(RIE_RANGE, RIE_ERROR,
                           ("RIB integer literal \"" + buffer + "\" exceeds RtInt's range [" +
                            std::to_string(std::numeric_limits<RtInt>::min()) + ", " +
                            std::to_string(std::numeric_limits<RtInt>::max()) + "]")
                               .c_str());
    error.setLocation({std::string(), line});
    throw(error);
  }

  char* floatEndPtr;
  const auto floatValue = parseReal(buffer.c_str(), &floatEndPtr);
  if (floatEndPtr == buffer.c_str()) {
    auto error = GMANError(RIE_BADFILE, RIE_WARNING, "Unparseable number");
    error.setLocation({std::string(), line});
    throw(error);
  }
  return GMANToken(floatValue);
};

void GMANRIBTokenize::consumeWhitespace(std::istream& ribFile) {
  char c;

  while (readChar(ribFile, c)) {
    // A byte read off the stream may be negative on a signed-char
    // platform; std::isspace takes an unsigned char or EOF, nothing else.
    if (std::isspace(static_cast<unsigned char>(c))) {
      continue;
    } else if (c == '#') {
      while (readChar(ribFile, c) && c != '\n') {
      }
    } else {
      unreadChar(ribFile, c);
      break;
    }
  }
}
