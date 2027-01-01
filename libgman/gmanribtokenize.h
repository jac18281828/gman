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
    // a request's name or any other bare word, in the author's spelling
    WORD,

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

  // Token ctor carrying its text -- a WORD's spelling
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

  // ribFile is any character stream, not necessarily a file.
  // Each token carries the line of its first character, counting every
  // newline in comments, strings and backslash continuations.
  const GMANToken getNext(std::istream& ribFile);

  // The line of the next character getNext reads, for a caller that suspends
  // this stream to read another and resumes it later.
  int getLine() const { return line; }

  void resumeAtLine(int resumedLine) { line = resumedLine; }
};
