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

#pragma once

#include <cctype>
#include <istream>
#include <string>

#include "ri.h"

// jac 03/31/2002
// win32 doesn't support inner classes in templates
// so I moved these out

/*
 * Token return type populated by tokenizer.
 */
class GMANToken {
public:
  // public types

  typedef enum {
    UNKNOWN,
    STRING,
    REAL,
    LONGINT,
    END_OF_FILE,
    LEFT_BRACKET,
    RIGHT_BRACKET,
    RI_DISPLAY,
    RI_PROJECTION,
    RI_FORMAT,
    RI_IDENTITY,
    RI_ROTATE,
    RI_TRANSLATE,
    RI_SCALE,
    RI_TRANSFORM,
    RI_TRANSFORM_BEGIN,
    RI_TRANSFORM_END,
    RI_CONCAT_TRANSFORM,
    RI_WORLD_BEGIN,
    RI_WORLD_END,
    RI_FRAME_BEGIN,
    RI_FRAME_END,
    RI_LIGHT_SOURCE,
    RI_AREA_LIGHT_SOURCE,
    RI_ATTRIBUTE,
    RI_ATTRIBUTE_BEGIN,
    RI_ATTRIBUTE_END,
    RI_SHADING_INTERPOLATION,
    RI_SURFACE,
    RI_OPACITY,
    RI_DISPLACEMENT,
    RI_DECLARE,
    RI_COLOR,
    RI_SPHERE,
    RI_CONE,
    RI_CYLINDER,
    RI_SIDES,
    RI_HYPERBOLOID,
    RI_PARABOLOID,
    RI_TORUS,
    RI_POLYGON,
    RI_GENERAL_POLYGON,
    RI_POINTS,
    RI_POINTS_POLYGONS,
    RI_POINTS_GENERAL_POLYGONS,
    RI_DISK,
    RI_PATCH,
    RI_PATCH_MESH,
    RI_NU_PATCH,
    RI_OBJECT_BEGIN,
    RI_OBJECT_END,
    RI_OBJECT_INSTANCE,
    RI_SHADING_RATE,
    RI_SCREEN_WINDOW,
    RI_PIXEL_SAMPLES,
    RI_PIXEL_VARIANCE,
    RI_DEPTH_OF_FIELD,
    RI_SHUTTER,
    RI_EXPOSURE,
    RI_CLIPPING,
    RI_CROP_WINDOW,
    RI_HIDER,
    RI_IMAGER,
    RI_ATMOSPHERE,
    RI_ILLUMINATE,
    RI_BASIS,
    RI_COORDINATE_SYSTEM,
    RI_COORD_SYS_TRANSFORM,
    RI_TEXTURE_COORDINATES,
    RI_MOTION_BEGIN,
    RI_MOTION_END,
    RI_ORIENTATION,
    RI_REVERSE_ORIENTATION,
    RI_VERSION,
    RI_OPTION,
    RI_GEOMETRIC_APPROXIMATION,
    RI_READ_ARCHIVE,

    /* A recognized-but-unimplemented request is a parse error. An
     * unrecognized one is not: it comes back as this, carrying its own name,
     * so the parser can warn once and skip it instead of aborting. */
    RI_UNKNOWN_REQUEST,

    /* RISpec 3.2 requests outside GMAN's original 66. Parsed and ignored,
     * SubdivisionMesh excepted. */
    RI_CURVES,
    RI_BLOBBY,
    RI_SUBDIVISION_MESH,
    RI_PROCEDURAL,
    RI_SOLID_BEGIN,
    RI_SOLID_END,
    RI_DETAIL,
    RI_DETAIL_RANGE,
    RI_RELATIVE_DETAIL,
    RI_SKEW,
    RI_MATTE,
    RI_TRIM_CURVE,
    RI_ERROR_HANDLER,
    RI_ARCHIVE_RECORD,
    RI_MAKE_TEXTURE,
    RI_MAKE_BUMP,
    RI_MAKE_LAT_LONG_ENVIRONMENT,
    RI_MAKE_CUBE_FACE_ENVIRONMENT,
    RI_MAKE_SHADOW,
    RI_IF_BEGIN,
    RI_ELSE_IF,
    RI_ELSE,
    RI_IF_END,
    RI_PIXEL_FILTER,
    RI_QUANTIZE,
    RI_COLOR_SAMPLES,

  } TokenType;

private:
  TokenType type;

  /* real and longint were left indeterminate by every constructor that did
   * not set them, so reading the wrong arm of this struct read garbage.
   * gcc flags it under -Werror=maybe-uninitialized. */
  struct TokVals {
    std::string stringVal;
    RtFloat real{};
    int intVal{};
  } value;

  int line{};

public:
  // Empty ctor
  GMANToken() { type = UNKNOWN; }

  // Token ctor
  GMANToken(TokenType t) { type = t; }

  // Token ctor carrying a name -- RI_UNKNOWN_REQUEST's request name
  GMANToken(TokenType t, const std::string& name) {
    type = t;
    value.stringVal = name;
  }

  // string ctor
  GMANToken(char* str) {
    type = STRING;
    value.stringVal = str;
  };

  // string ctor
  GMANToken(const std::string& str) {
    type = STRING;
    value.stringVal = str;
  };

  // float ctor
  GMANToken(RtFloat f) {
    type = REAL;
    value.real = f;
  };

  // int ctor -- the caller has already bounded the value to RtInt's range
  GMANToken(int i) {
    type = LONGINT;
    value.intVal = i;
  };

  TokenType getType() const { return type; };

  operator TokenType() { return getType(); }

  RtToken getRtToken() const { return (RtToken)value.stringVal.c_str(); }

  operator RtToken() { return getRtToken(); }

  const std::string& getString() const { return value.stringVal; }

  operator std::string() { return getString(); }

  RtFloat getReal() const { return value.real; }

  operator RtFloat() { return getReal(); }

  int getInt() const { return value.intVal; }

  operator long() { return getInt(); };

  // The 1-based line of the token's first character, 0 for a token no
  // tokenizer produced.
  int getLine() const { return line; }

  void setLine(int tokenLine) { line = tokenLine; }
};

/*
 * RenderMan API gmanribtokenize
 *
 */

class GMANRIBTokenize {
private:
  std::string buffer;

  // the 1-based line of the next character getNext will read
  int line{1};

  /* private methods */
  // A byte read off the stream may be negative on a signed-char platform;
  // std::isalnum/std::isdigit take an unsigned char or EOF, nothing else.
  bool isKeyToken(char c) const {
    if (std::isalnum(static_cast<unsigned char>(c)))
      return true;
    return false;
  };

  bool isStrToken(char c) const { return (c == '\"'); };

  bool isNumToken(char c) const {
    return (std::isdigit(static_cast<unsigned char>(c)) || (c == '.') || (c == '-') || c == '+' || c == 'e');
  };

  const GMANToken readToken(std::istream& ribFile);

  // Reads and puts back characters through these so every newline the
  // stream yields is counted exactly once.
  bool readChar(std::istream& ribFile, char& c);

  void unreadChar(std::istream& ribFile, char c);

  const GMANToken parseKeyword(std::istream& ribFile);

  const GMANToken parseString(std::istream& ribFile);

  // Consumes the character(s) after a backslash already read by parseString
  // and appends the decoded result to buffer. Returns false only when the
  // backslash itself is the last character in the stream, leaving buffer
  // unchanged so parseString's caller can stop exactly as it does for any
  // other unterminated string.
  bool decodeEscape(std::istream& ribFile);

  const GMANToken parseNum(std::istream& ribFile);

  void consumeWhitespace(std::istream& ribFile);

public:
  GMANRIBTokenize(); // default constructor

  ~GMANRIBTokenize(); // default destructor

  // ribFile is any character stream, not necessarily a file -- ReadArchive
  // and gzip decompression both feed this from an in-memory stream.
  // Each token carries the line of its first character, counting every
  // newline in comments, strings and backslash continuations.
  const GMANToken getNext(std::istream& ribFile);

  // The line of the next character getNext reads, for a caller that suspends
  // this stream to read another and resumes it later.
  int getLine() const { return line; }

  void resumeAtLine(int resumedLine) { line = resumedLine; }
};
