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

#pragma once

#include <algorithm>
#include <cstddef>
#include <string_view>

namespace gman {

// The lower-case form of an ASCII letter: 'A' to 'Z' map to 'a' to 'z', and
// every other byte, including each byte at or above 0x80, comes back
// unchanged. The result never depends on the process's locale, unlike
// std::tolower, and equals std::tolower's result under the "C" locale for
// every byte.
constexpr char asciiLower(char c) {
  if (c < 'A' || c > 'Z') {
    return c;
  }
  return static_cast<char>(c + ('a' - 'A'));
}

// Whether a and b have the same length and the same bytes once each is
// folded by asciiLower. Only ASCII letters differ in case: bytes at or above
// 0x80 compare exactly, so UTF-8 text matches only byte for byte.
constexpr bool equalsIgnoreCase(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (auto i = std::size_t{0}; i < a.size(); ++i) {
    if (asciiLower(a[i]) != asciiLower(b[i])) {
      return false;
    }
  }
  return true;
}

// Orders texts by their bytes folded by asciiLower, so that two texts are
// equivalent exactly when equalsIgnoreCase holds for them.
struct LessIgnoreCase {
  constexpr bool operator()(std::string_view a, std::string_view b) const {
    return std::ranges::lexicographical_compare(a, b, {}, asciiLower, asciiLower);
  }
};

} // namespace gman
