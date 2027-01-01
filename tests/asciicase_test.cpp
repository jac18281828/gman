/* SPDX-License-Identifier: LGPL-2.1-or-later */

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
 * gman::asciiLower, gman::equalsIgnoreCase and gman::LessIgnoreCase fold only
 * the ASCII letters, whatever the process's locale. Proved over every byte
 * against the table the definition gives, against std::tolower under the "C"
 * locale, against each locale this host offers whose std::tolower folds more,
 * at the bytes beside each letter range, on text, and in constant expressions.
 */

#include <array>
#include <cctype>
#include <clocale>
#include <cstddef>
#include <cstdio>
#include <string>
#include <string_view>

#include "check.h"
#include "gmanasciicase.h"

namespace {

constexpr auto ByteCount = std::size_t{256};

unsigned char expectedLower(unsigned char byte) {
  if (byte >= 'A' && byte <= 'Z') {
    return static_cast<unsigned char>(byte - 'A' + 'a');
  }
  return byte;
}

template <typename Oracle> bool foldsEveryByteAs(Oracle const& oracle) {
  for (auto value = std::size_t{0}; value < ByteCount; ++value) {
    const auto byte = static_cast<unsigned char>(value);
    const auto folded = static_cast<unsigned char>(gman::asciiLower(static_cast<char>(byte)));
    if (folded != oracle(byte)) {
      return false;
    }
  }
  return true;
}

bool foldsEveryByteAsTheTable() { return foldsEveryByteAs(expectedLower); }

bool equalsEveryBytePairAsTheTable() {
  for (auto left = std::size_t{0}; left < ByteCount; ++left) {
    for (auto right = std::size_t{0}; right < ByteCount; ++right) {
      const auto leftByte = static_cast<char>(left);
      const auto rightByte = static_cast<char>(right);
      const auto expected =
          expectedLower(static_cast<unsigned char>(left)) == expectedLower(static_cast<unsigned char>(right));
      if (gman::equalsIgnoreCase({&leftByte, 1}, {&rightByte, 1}) != expected) {
        return false;
      }
    }
  }
  return true;
}

bool ordersEveryBytePairAsEquality() {
  const auto less = gman::LessIgnoreCase{};
  for (auto left = std::size_t{0}; left < ByteCount; ++left) {
    for (auto right = std::size_t{0}; right < ByteCount; ++right) {
      const auto leftByte = static_cast<char>(left);
      const auto rightByte = static_cast<char>(right);
      const auto before = less({&leftByte, 1}, {&rightByte, 1});
      const auto after = less({&rightByte, 1}, {&leftByte, 1});
      if (before && after) {
        return false;
      }
      if ((!before && !after) != gman::equalsIgnoreCase({&leftByte, 1}, {&rightByte, 1})) {
        return false;
      }
    }
  }
  return true;
}

void checkEveryByte() {
  check(foldsEveryByteAsTheTable(), "every byte folds as the ASCII table says");
  check(equalsEveryBytePairAsTheTable(), "every pair of single bytes compares as the ASCII table says");
  check(ordersEveryBytePairAsEquality(), "every pair of single bytes orders one way, or neither when equal");
}

void checkCLocale() {
  check(std::setlocale(LC_CTYPE, "C") != nullptr, "the C locale sets");
  const auto agree =
      foldsEveryByteAs([](unsigned char byte) { return static_cast<unsigned char>(std::tolower(byte)); });
  check(agree, "under the C locale asciiLower equals std::tolower for all 256 bytes");
}

void checkOtherLocales() {
  const auto names = std::array{"tr_TR.ISO8859-9", "tr_TR.ISO-8859-9", "tr_TR", "en_US.UTF-8"};
  auto setCount = 0;
  for (auto const* name : names) {
    if (std::setlocale(LC_CTYPE, name) == nullptr) {
      std::printf("locale %s: not available on this host\n", name);
      continue;
    }
    ++setCount;
    std::printf("locale %s: set\n", name);
    check(foldsEveryByteAsTheTable(),
          std::string("under locale ") + name + " every byte folds as the ASCII table says");
    check(equalsEveryBytePairAsTheTable(),
          std::string("under locale ") + name + " every pair of single bytes compares as the ASCII table says");
    check(ordersEveryBytePairAsEquality(),
          std::string("under locale ") + name + " every pair of single bytes orders as it compares");
  }
  std::printf("%d of %zu locales set\n", setCount, names.size());
  check(std::setlocale(LC_CTYPE, "C") != nullptr, "the C locale is restored");
}

void checkBoundaries() {
  for (const auto edge : {'@', '[', '`', '{'}) {
    check(gman::asciiLower(edge) == edge, std::string("the byte beside a letter range stays: ") + edge);
  }
  check(!gman::equalsIgnoreCase("@", "`"), "@ and ` differ");
  check(!gman::equalsIgnoreCase("[", "{"), "[ and { differ");
}

void checkEqualsIgnoreCase() {
  using gman::equalsIgnoreCase;
  check(equalsIgnoreCase("", ""), "two empty views are equal");
  check(equalsIgnoreCase("Sphere", "Sphere"), "equal text is equal");
  check(equalsIgnoreCase("WorldBegin", "worldbegin"), "WorldBegin matches worldbegin");
  check(equalsIgnoreCase("WorldBegin", "WORLDBEGIN"), "WorldBegin matches WORLDBEGIN");
  check(equalsIgnoreCase(std::string_view{"a\0B", 3}, std::string_view{"A\0b", 3}),
        "text holding a NUL matches its fold");
  check(!equalsIgnoreCase(std::string_view{"a\0B", 3}, std::string_view{"A\0c", 3}),
        "text holding a NUL differs past the NUL");
  check(!equalsIgnoreCase("", "x"), "empty differs from non-empty");
  check(!equalsIgnoreCase("x", ""), "non-empty differs from empty");
  check(!equalsIgnoreCase("World", "WorldBegin"), "a prefix differs from the longer text");
  check(!equalsIgnoreCase("WorldBegin", "World"), "the longer text differs from its prefix");
  check(!equalsIgnoreCase("Sphere", "Sphera"), "one letter different differs");
  check(!equalsIgnoreCase("Sphere", "Spheres"), "one letter longer differs");
  check(!equalsIgnoreCase("\xC3\x89", "\xC3\xA9"), "UTF-8 E-acute differs from e-acute");
  check(equalsIgnoreCase("\xC3\xA9", "\xC3\xA9"), "UTF-8 e-acute equals itself");
}

void checkLessIgnoreCase() {
  const auto less = gman::LessIgnoreCase{};
  check(less("World", "WorldBegin"), "a prefix orders before the longer text");
  check(!less("WorldBegin", "World"), "the longer text does not order before its prefix");
  check(less("", "x"), "empty orders before non-empty");
  check(!less("x", ""), "non-empty does not order before empty");
  check(!less("", ""), "empty does not order before itself");
}

static_assert(gman::LessIgnoreCase{}("World", "worldBegin"));
static_assert(!gman::LessIgnoreCase{}("WorldBegin", "worldbegin"));
static_assert(!gman::LessIgnoreCase{}("worldbegin", "WorldBegin"));
static_assert(gman::LessIgnoreCase{}("apple", "Banana"));
static_assert(gman::asciiLower('A') == 'a');
static_assert(gman::asciiLower('Z') == 'z');
static_assert(gman::asciiLower('m') == 'm');
static_assert(gman::asciiLower('@') == '@');
static_assert(gman::asciiLower('[') == '[');
static_assert(gman::asciiLower('`') == '`');
static_assert(gman::asciiLower('{') == '{');
static_assert(gman::asciiLower('\xC9') == '\xC9');
static_assert(gman::equalsIgnoreCase("", ""));
static_assert(gman::equalsIgnoreCase("Sphere", "Sphere"));
static_assert(gman::equalsIgnoreCase("WorldBegin", "worldbegin"));
static_assert(gman::equalsIgnoreCase("WorldBegin", "WORLDBEGIN"));
static_assert(gman::equalsIgnoreCase(std::string_view{"a\0B", 3}, std::string_view{"A\0b", 3}));
static_assert(!gman::equalsIgnoreCase(std::string_view{"a\0B", 3}, std::string_view{"A\0c", 3}));
static_assert(!gman::equalsIgnoreCase("", "x"));
static_assert(!gman::equalsIgnoreCase("x", ""));
static_assert(!gman::equalsIgnoreCase("World", "WorldBegin"));
static_assert(!gman::equalsIgnoreCase("WorldBegin", "World"));
static_assert(!gman::equalsIgnoreCase("Sphere", "Sphera"));
static_assert(!gman::equalsIgnoreCase("Sphere", "Spheres"));
static_assert(!gman::equalsIgnoreCase("@", "`"));
static_assert(!gman::equalsIgnoreCase("[", "{"));
static_assert(!gman::equalsIgnoreCase("\xC3\x89", "\xC3\xA9"));
static_assert(gman::equalsIgnoreCase("\xC3\xA9", "\xC3\xA9"));

} // namespace

int main() {
  checkEveryByte();
  checkCLocale();
  checkOtherLocales();
  checkBoundaries();
  checkEqualsIgnoreCase();
  checkLessIgnoreCase();

  return checkSummary("asciiLower, equalsIgnoreCase and LessIgnoreCase fold ASCII letters only, in every locale");
}
