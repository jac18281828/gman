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
 * The seeded linear congruential generator the emitter precision and shadow
 * start tests share. A seed fixes every draw, so a run is deterministic and a
 * failing case reprints from its seed.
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

  // A real from low to high.
  gman::WideReal real(gman::WideReal low, gman::WideReal high) {
    advance();
    return low + (high - low) * std::ldexp(static_cast<gman::WideReal>(state >> kDiscardedBits), -kUnitBits);
  }

private:
  void advance() { state = state * kMultiplier + kIncrement; }

  std::uint64_t state;
};

} // namespace seededgenerator
