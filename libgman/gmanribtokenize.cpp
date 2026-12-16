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

#include <cctype>
#include <charconv>
#include <cstdlib>
#include <istream>
#include <limits>
#include <string>
#include <system_error>
#include <type_traits>

#include <math.h>
#include <string.h>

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

  // buffer.c_str() is already a null-terminated view; no need to copy it
  // onto the heap just to strcasecmp against it.
  auto const* tokenChars = buffer.c_str();

  if (!strcmp(tokenChars, "NaN")) {
    return GMANToken((RtFloat)sqrt(-1));
  } else if (!strcasecmp(tokenChars, "display")) {
    return GMANToken(GMANToken::RI_DISPLAY);
  } else if (!strcasecmp(tokenChars, "projection")) {
    return GMANToken(GMANToken::RI_PROJECTION);
  } else if (!strcasecmp(tokenChars, "format")) {
    return GMANToken(GMANToken::RI_FORMAT);
  } else if (!strcasecmp(tokenChars, "identity")) {
    return GMANToken(GMANToken::RI_IDENTITY);
  } else if (!strcasecmp(tokenChars, "rotate")) {
    return GMANToken(GMANToken::RI_ROTATE);
  } else if (!strcasecmp(tokenChars, "translate")) {
    return GMANToken(GMANToken::RI_TRANSLATE);
  } else if (!strcasecmp(tokenChars, "scale")) {
    return GMANToken(GMANToken::RI_SCALE);
  } else if (!strcasecmp(tokenChars, "transform")) {
    return GMANToken(GMANToken::RI_TRANSFORM);
  } else if (!strcasecmp(tokenChars, "concatTransform")) {
    return GMANToken(GMANToken::RI_CONCAT_TRANSFORM);
  } else if (!strcasecmp(tokenChars, "transformBegin")) {
    return GMANToken(GMANToken::RI_TRANSFORM_BEGIN);
  } else if (!strcasecmp(tokenChars, "transformEnd")) {
    return GMANToken(GMANToken::RI_TRANSFORM_END);
  } else if (!strcasecmp(tokenChars, "worldBegin")) {
    return GMANToken(GMANToken::RI_WORLD_BEGIN);
  } else if (!strcasecmp(tokenChars, "worldEnd")) {
    return GMANToken(GMANToken::RI_WORLD_END);
  } else if (!strcasecmp(tokenChars, "frameBegin")) {
    return GMANToken(GMANToken::RI_FRAME_BEGIN);
  } else if (!strcasecmp(tokenChars, "frameEnd")) {
    return GMANToken(GMANToken::RI_FRAME_END);
  } else if (!strcasecmp(tokenChars, "lightSource")) {
    return GMANToken(GMANToken::RI_LIGHT_SOURCE);
  } else if (!strcasecmp(tokenChars, "areaLightSource")) {
    return GMANToken(GMANToken::RI_AREA_LIGHT_SOURCE);
  } else if (!strcasecmp(tokenChars, "attribute")) {
    return GMANToken(GMANToken::RI_ATTRIBUTE);
  } else if (!strcasecmp(tokenChars, "attributeBegin")) {
    return GMANToken(GMANToken::RI_ATTRIBUTE_BEGIN);
  } else if (!strcasecmp(tokenChars, "attributeEnd")) {
    return GMANToken(GMANToken::RI_ATTRIBUTE_END);
  } else if (!strcasecmp(tokenChars, "shadingInterpolation")) {
    return GMANToken(GMANToken::RI_SHADING_INTERPOLATION);
  } else if (!strcasecmp(tokenChars, "surface")) {
    return GMANToken(GMANToken::RI_SURFACE);
  } else if (!strcasecmp(tokenChars, "opacity")) {
    return GMANToken(GMANToken::RI_OPACITY);
  } else if (!strcasecmp(tokenChars, "displacement")) {
    return GMANToken(GMANToken::RI_DISPLACEMENT);
  } else if (!strcasecmp(tokenChars, "declare")) {
    return GMANToken(GMANToken::RI_DECLARE);
  } else if (!strcasecmp(tokenChars, "color")) {
    return GMANToken(GMANToken::RI_COLOR);
  } else if (!strcasecmp(tokenChars, "sphere")) {
    return GMANToken(GMANToken::RI_SPHERE);
  } else if (!strcasecmp(tokenChars, "cone")) {
    return GMANToken(GMANToken::RI_CONE);
  } else if (!strcasecmp(tokenChars, "cylinder")) {
    return GMANToken(GMANToken::RI_CYLINDER);
  } else if (!strcasecmp(tokenChars, "sides")) {
    return GMANToken(GMANToken::RI_SIDES);
  } else if (!strcasecmp(tokenChars, "hyperboloid")) {
    return GMANToken(GMANToken::RI_HYPERBOLOID);
  } else if (!strcasecmp(tokenChars, "paraboloid")) {
    return GMANToken(GMANToken::RI_PARABOLOID);
  } else if (!strcasecmp(tokenChars, "torus")) {
    return GMANToken(GMANToken::RI_TORUS);
  } else if (!strcasecmp(tokenChars, "polygon")) {
    return GMANToken(GMANToken::RI_POLYGON);
  } else if (!strcasecmp(tokenChars, "generalPolygon")) {
    return GMANToken(GMANToken::RI_GENERAL_POLYGON);
  } else if (!strcasecmp(tokenChars, "points")) {
    return GMANToken(GMANToken::RI_POINTS);
  } else if (!strcasecmp(tokenChars, "pointsPolygons")) {
    return GMANToken(GMANToken::RI_POINTS_POLYGONS);
  } else if (!strcasecmp(tokenChars, "pointsGeneralPolygons")) {
    return GMANToken(GMANToken::RI_POINTS_GENERAL_POLYGONS);
  } else if (!strcasecmp(tokenChars, "disk")) {
    return GMANToken(GMANToken::RI_DISK);
  } else if (!strcasecmp(tokenChars, "patch")) {
    return GMANToken(GMANToken::RI_PATCH);
  } else if (!strcasecmp(tokenChars, "patchMesh")) {
    return GMANToken(GMANToken::RI_PATCH_MESH);
  } else if (!strcasecmp(tokenChars, "nuPatch")) {
    return GMANToken(GMANToken::RI_NU_PATCH);
  } else if (!strcasecmp(tokenChars, "objectBegin")) {
    return GMANToken(GMANToken::RI_OBJECT_BEGIN);
  } else if (!strcasecmp(tokenChars, "objectEnd")) {
    return GMANToken(GMANToken::RI_OBJECT_END);
  } else if (!strcasecmp(tokenChars, "objectInstance")) {
    return GMANToken(GMANToken::RI_OBJECT_INSTANCE);
  } else if (!strcasecmp(tokenChars, "shadingRate")) {
    return GMANToken(GMANToken::RI_SHADING_RATE);
  } else if (!strcasecmp(tokenChars, "screenWindow")) {
    return GMANToken(GMANToken::RI_SCREEN_WINDOW);
  } else if (!strcasecmp(tokenChars, "pixelSamples")) {
    return GMANToken(GMANToken::RI_PIXEL_SAMPLES);
  } else if (!strcasecmp(tokenChars, "pixelVariance")) {
    return GMANToken(GMANToken::RI_PIXEL_VARIANCE);
  } else if (!strcasecmp(tokenChars, "depthOfField")) {
    return GMANToken(GMANToken::RI_DEPTH_OF_FIELD);
  } else if (!strcasecmp(tokenChars, "shutter")) {
    return GMANToken(GMANToken::RI_SHUTTER);
  } else if (!strcasecmp(tokenChars, "exposure")) {
    return GMANToken(GMANToken::RI_EXPOSURE);
  } else if (!strcasecmp(tokenChars, "quantize")) {
    return GMANToken(GMANToken::RI_QUANTIZE);
  } else if (!strcasecmp(tokenChars, "colorSamples")) {
    return GMANToken(GMANToken::RI_COLOR_SAMPLES);
  } else if (!strcasecmp(tokenChars, "clipping")) {
    return GMANToken(GMANToken::RI_CLIPPING);
  } else if (!strcasecmp(tokenChars, "cropWindow")) {
    return GMANToken(GMANToken::RI_CROP_WINDOW);
  } else if (!strcasecmp(tokenChars, "hider")) {
    return GMANToken(GMANToken::RI_HIDER);
  } else if (!strcasecmp(tokenChars, "imager")) {
    return GMANToken(GMANToken::RI_IMAGER);
  } else if (!strcasecmp(tokenChars, "atmosphere")) {
    return GMANToken(GMANToken::RI_ATMOSPHERE);
  } else if (!strcasecmp(tokenChars, "illuminate")) {
    return GMANToken(GMANToken::RI_ILLUMINATE);
  } else if (!strcasecmp(tokenChars, "basis")) {
    return GMANToken(GMANToken::RI_BASIS);
  } else if (!strcasecmp(tokenChars, "coordinateSystem")) {
    return GMANToken(GMANToken::RI_COORDINATE_SYSTEM);
  } else if (!strcasecmp(tokenChars, "textureCoordinates")) {
    return GMANToken(GMANToken::RI_TEXTURE_COORDINATES);
  } else if (!strcasecmp(tokenChars, "motionBegin")) {
    return GMANToken(GMANToken::RI_MOTION_BEGIN);
  } else if (!strcasecmp(tokenChars, "motionEnd")) {
    return GMANToken(GMANToken::RI_MOTION_END);
  } else if (!strcasecmp(tokenChars, "orientation")) {
    return GMANToken(GMANToken::RI_ORIENTATION);
  } else if (!strcasecmp(tokenChars, "reverseOrientation")) {
    return GMANToken(GMANToken::RI_REVERSE_ORIENTATION);
  } else if (!strcasecmp(tokenChars, "version")) {
    return GMANToken(GMANToken::RI_VERSION);
  } else if (!strcasecmp(tokenChars, "option")) {
    return GMANToken(GMANToken::RI_OPTION);
  } else if (!strcasecmp(tokenChars, "readArchive")) {
    return GMANToken(GMANToken::RI_READ_ARCHIVE);
  } else if (!strcasecmp(tokenChars, "curves")) {
    return GMANToken(GMANToken::RI_CURVES);
  } else if (!strcasecmp(tokenChars, "blobby")) {
    return GMANToken(GMANToken::RI_BLOBBY);
  } else if (!strcasecmp(tokenChars, "subdivisionMesh")) {
    return GMANToken(GMANToken::RI_SUBDIVISION_MESH);
  } else if (!strcasecmp(tokenChars, "procedural")) {
    return GMANToken(GMANToken::RI_PROCEDURAL);
  } else if (!strcasecmp(tokenChars, "solidBegin")) {
    return GMANToken(GMANToken::RI_SOLID_BEGIN);
  } else if (!strcasecmp(tokenChars, "solidEnd")) {
    return GMANToken(GMANToken::RI_SOLID_END);
  } else if (!strcasecmp(tokenChars, "detail")) {
    return GMANToken(GMANToken::RI_DETAIL);
  } else if (!strcasecmp(tokenChars, "detailRange")) {
    return GMANToken(GMANToken::RI_DETAIL_RANGE);
  } else if (!strcasecmp(tokenChars, "relativeDetail")) {
    return GMANToken(GMANToken::RI_RELATIVE_DETAIL);
  } else if (!strcasecmp(tokenChars, "skew")) {
    return GMANToken(GMANToken::RI_SKEW);
  } else if (!strcasecmp(tokenChars, "matte")) {
    return GMANToken(GMANToken::RI_MATTE);
  } else if (!strcasecmp(tokenChars, "trimCurve")) {
    return GMANToken(GMANToken::RI_TRIM_CURVE);
  } else if (!strcasecmp(tokenChars, "errorHandler")) {
    return GMANToken(GMANToken::RI_ERROR_HANDLER);
  } else if (!strcasecmp(tokenChars, "archiveRecord")) {
    return GMANToken(GMANToken::RI_ARCHIVE_RECORD);
  } else if (!strcasecmp(tokenChars, "makeTexture")) {
    return GMANToken(GMANToken::RI_MAKE_TEXTURE);
  } else if (!strcasecmp(tokenChars, "makeBump")) {
    return GMANToken(GMANToken::RI_MAKE_BUMP);
  } else if (!strcasecmp(tokenChars, "makeLatLongEnvironment")) {
    return GMANToken(GMANToken::RI_MAKE_LAT_LONG_ENVIRONMENT);
  } else if (!strcasecmp(tokenChars, "makeCubeFaceEnvironment")) {
    return GMANToken(GMANToken::RI_MAKE_CUBE_FACE_ENVIRONMENT);
  } else if (!strcasecmp(tokenChars, "makeShadow")) {
    return GMANToken(GMANToken::RI_MAKE_SHADOW);
  } else if (!strcasecmp(tokenChars, "ifBegin")) {
    return GMANToken(GMANToken::RI_IF_BEGIN);
  } else if (!strcasecmp(tokenChars, "elseIf")) {
    return GMANToken(GMANToken::RI_ELSE_IF);
  } else if (!strcasecmp(tokenChars, "else")) {
    return GMANToken(GMANToken::RI_ELSE);
  } else if (!strcasecmp(tokenChars, "ifEnd")) {
    return GMANToken(GMANToken::RI_IF_END);
  } else if (!strcasecmp(tokenChars, "pixelFilter")) {
    return GMANToken(GMANToken::RI_PIXEL_FILTER);
  } else if (!strcasecmp(tokenChars, "geometricApproximation")) {
    return GMANToken(GMANToken::RI_GEOMETRIC_APPROXIMATION);
  } else {
    // A request GMAN does not recognize is not a parse error -- production
    // RIB from any real exporter routinely uses requests this front end
    // does not know. The parser warns once and skips it; see
    // GMANRIBParse::skipUnknownRequest.
    debug("Unrecognized keyword: '{}'", tokenChars);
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
    for (int digits = 1; digits < 3; ++digits) {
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
    // from_chars accepts the "-5" in "+-5", which is no integer.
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
