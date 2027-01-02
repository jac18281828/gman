/* SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Copyright (c) 2027 John Cairns <john@2ad.com>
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

#include <cstddef>
#include <format>
#include <memory>
#include <optional>
#include <streambuf>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "gmanerror.h"
#include "gmanribread.h"
#include "gmanribtokenize.h"
#include "ri.h"

namespace gman::rib {

namespace {

constexpr auto kMatrixOrder = std::size_t{4};

template <typename T> constexpr char const* kWrongElement = "Non-string in array.";
template <> constexpr char const* kWrongElement<int> = "Non-integer in array.";
template <> constexpr char const* kWrongElement<RtFloat> = "Non-number in array.";

// The token's value as a T, if it holds one.
template <typename T> std::optional<T> valueOf(GMANToken const& token) {
  if constexpr (std::is_same_v<T, std::string>) {
    if (token.getType() == GMANToken::STRING) {
      return token.getString();
    }
  } else {
    if (token.getType() == GMANToken::LONGINT) {
      return static_cast<T>(token.getInt());
    }
    if constexpr (std::is_same_v<T, RtFloat>) {
      if (token.getType() == GMANToken::REAL) {
        return token.getReal();
      }
    }
  }
  return std::nullopt;
}

template <typename T> T readValue(Reader& in, char const* message) {
  auto const& token = in.next();
  if (auto value = valueOf<T>(token)) {
    return std::move(*value);
  }
  throw errorAtLine(token.getLine(), RIE_BADFILE, RIE_ERROR, message);
}

// Hands take each element of the array whose first token, on openLine, is
// already taken.
template <typename Take> void takeElements(Reader& in, int openLine, Take take) {
  while (true) {
    auto const& element = in.next();
    if (element.getType() == GMANToken::RIGHT_BRACKET) {
      return;
    }
    if (element.getType() == GMANToken::END_OF_FILE) {
      throw errorAtLine(openLine, RIE_SYNTAX, RIE_ERROR, "GMANRIBParse: unterminated array (missing ']')");
    }
    take(element);
  }
}

template <typename T> std::vector<T> readElements(Reader& in, int openLine) {
  auto values = std::vector<T>();
  auto firstWrongLine = std::optional<int>();
  takeElements(in, openLine, [&](GMANToken const& element) {
    if (auto value = valueOf<T>(element)) {
      values.push_back(std::move(*value));
    } else if (!firstWrongLine) {
      firstWrongLine = element.getLine();
    }
  });
  if (firstWrongLine) {
    throw errorAtLine(*firstWrongLine, RIE_SYNTAX, RIE_ERROR, kWrongElement<T>);
  }
  return values;
}

} // namespace

GMANError errorAtLine(int line, int code, int severity, char const* message) {
  auto error = GMANError(code, severity, message);
  error.setLocation({std::string(), line});
  return error;
}

Reader::Reader(std::unique_ptr<std::streambuf> characters) : source(std::move(characters)) {}

GMANToken const& Reader::peek() {
  if (!ahead) {
    token = tokenizer.getNext(*source);
    ahead = true;
  }
  return token;
}

GMANToken const& Reader::next() {
  peek();
  ahead = false;
  return token;
}

RtFloat Reader::real() { return readValue<RtFloat>(*this, "Expecting float token"); }

int Reader::integer() { return readValue<int>(*this, "Expecting int token"); }

std::string Reader::string() { return readValue<std::string>(*this, "Expecting string token"); }

std::vector<int> Reader::integers() { return readElements<int>(*this, next().getLine()); }

std::vector<RtFloat> Reader::reals() { return readElements<RtFloat>(*this, next().getLine()); }

std::vector<std::string> Reader::strings() { return readElements<std::string>(*this, next().getLine()); }

void Reader::skipArray() {
  takeElements(*this, next().getLine(), [](GMANToken const&) {});
}

Values Reader::parameterValue(bool integer) {
  const auto type = peek().getType();
  if (type == GMANToken::LEFT_BRACKET) {
    const auto openLine = next().getLine();
    if (peek().getType() == GMANToken::STRING) {
      return readElements<std::string>(*this, openLine);
    }
    if (integer) {
      return readElements<int>(*this, openLine);
    }
    return readElements<RtFloat>(*this, openLine);
  }
  if (type == GMANToken::REAL && integer) {
    throw errorAtLine(next().getLine(), RIE_SYNTAX, RIE_ERROR, kWrongElement<int>);
  }
  if (type == GMANToken::LONGINT && integer) {
    return std::vector<int>{this->integer()};
  }
  if (type == GMANToken::LONGINT || type == GMANToken::REAL) {
    return std::vector<RtFloat>{real()};
  }
  return std::vector<std::string>{string()};
}

Matrix Reader::matrix(std::string_view owner) {
  const auto values = reals();
  if (values.size() != kMatrixOrder * kMatrixOrder) {
    const auto message = std::format("GMANRIBParse: {} matrix must have 16 elements", owner);
    throw GMANError(RIE_CONSISTENCY, RIE_ERROR, message.c_str());
  }
  auto result = Matrix();
  for (auto i = std::size_t{0}; i < values.size(); ++i) {
    result.rows[i / kMatrixOrder][i % kMatrixOrder] = values[i];
  }
  return result;
}

std::vector<RtFloat> Reader::color(std::string_view request, int count) {
  if (peek().getType() == GMANToken::LEFT_BRACKET) {
    auto values = reals();
    if (std::cmp_not_equal(values.size(), count)) {
      const auto message =
          std::format("{}: array length {} does not match the color sample count {}.", request, values.size(), count);
      throw GMANError(RIE_CONSISTENCY, RIE_ERROR, message.c_str());
    }
    return values;
  }
  auto values = std::vector<RtFloat>(count);
  for (auto& value : values) {
    value = real();
  }
  return values;
}

} // namespace gman::rib
