/* SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * Copyright (c) 2026 John Cairns <john@2ad.com>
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

/*
 * The seeded linear congruential generator the planeSide and emitter
 * precision tests share. A seed fixes every draw, so a run is deterministic and
 * a failing case reprints from its seed.
 */

#pragma once

#include <cmath>
#include <cstdint>

#include "gmanreal.h"

namespace seededgenerator {

constexpr std::uint64_t kMultiplier = 6364136223846793005ULL;
constexpr std::uint64_t kIncrement = 1442695040888963407ULL;
constexpr unsigned kDiscardedBits = 11;
constexpr int kUnitBits = 53;

class Generator {
public:
  explicit Generator(std::uint64_t seed) : state(seed) {}

  // An integer from low to high, both included.
  std::int64_t integer(std::int64_t low, std::int64_t high) {
    advance();
    const auto span = static_cast<std::uint64_t>(high - low) + 1;
    return low + static_cast<std::int64_t>((state >> kDiscardedBits) % span);
  }

  // A real from low up to, but not including, high.
  gman::WideReal real(gman::WideReal low, gman::WideReal high) {
    advance();
    return low + (high - low) * std::ldexp(static_cast<gman::WideReal>(state >> kDiscardedBits), -kUnitBits);
  }

private:
  void advance() { state = state * kMultiplier + kIncrement; }

  std::uint64_t state;
};

} // namespace seededgenerator
