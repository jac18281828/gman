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
 * The path tracer's Russian roulette survival probability,
 * gman::rouletteSurvival: a path that has lost no light keeps its exact
 * throughput to vertex 64 and gains 1/0.99 at each vertex from there, and a
 * path that has lost light survives with the probability of its throughput.
 */

#include <cmath>
#include <cstdint>
#include <format>

#include "check.h"
#include "gmanpathtracerweights.h"
#include "gmanreal.h"

namespace {

constexpr std::uint32_t kFirstRouletteVertex = 3;
constexpr std::uint32_t kCappedVertex = 64;
constexpr std::uint32_t kCappedVertices = 100;
constexpr double kCap = 0.99;
constexpr double kRelativeTolerance = 1e-5;

// The throughput of a path that starts at 1 and loses nothing, divided by its
// survival probability at each vertex from first up to but excluding end.
gman::Real carried(gman::Real throughput, std::uint32_t first, std::uint32_t end) {
  for (auto k = first; k < end; ++k) {
    throughput /= gman::rouletteSurvival(throughput, k);
  }
  return throughput;
}

void checkLosslessChain() {
  const auto kept = carried(gman::Real{1}, 0, kCappedVertex);
  check(kept == gman::Real{1}, std::format("a lossless throughput is exactly 1 after vertex 63 (got {})", kept));

  const auto gained = carried(kept, kCappedVertex, kCappedVertex + kCappedVertices);
  const auto wanted = std::pow(kCap, -static_cast<double>(kCappedVertices));
  const auto error = std::fabs(static_cast<double>(gained) - wanted) / wanted;
  check(error <= kRelativeTolerance, std::format("{} further vertices scale it by 0.99^-{} = {} (got {})",
                                                 kCappedVertices, kCappedVertices, wanted, gained));
}

void checkGain() {
  const auto gain = gman::Real{2.25f};
  check(gman::rouletteSurvival(gain, 10) == gman::Real{1}, "a throughput of 2.25 survives vertex 10");
  check(gman::rouletteSurvival(gain, kCappedVertex - 1) == gman::Real{1}, "a throughput of 2.25 survives vertex 63");
  check(gman::rouletteSurvival(gain, kCappedVertex) == static_cast<gman::Real>(kCap),
        "a throughput of 2.25 survives vertex 64 with probability 0.99");
}

void checkLoss() {
  for (auto const throughput : {0.0f, 0.04f, 0.5f, 0.95f, 0.97f}) {
    for (auto const k : {kFirstRouletteVertex, kCappedVertex - 1, kCappedVertex, std::uint32_t{200}}) {
      const auto survival = gman::rouletteSurvival(throughput, k);
      check(survival == throughput, std::format("a throughput of {} survives vertex {} with that probability (got {})",
                                                throughput, k, survival));
    }
  }
}

void checkBeforeRoulette() {
  for (auto const throughput : {0.0f, 0.04f, 0.5f, 0.95f, 0.97f, 1.0f, 2.25f}) {
    for (auto k = std::uint32_t{0}; k < kFirstRouletteVertex; ++k) {
      check(gman::rouletteSurvival(throughput, k) == gman::Real{1},
            std::format("a throughput of {} survives vertex {}", throughput, k));
    }
  }
}

} // namespace

int main() {
  checkLosslessChain();
  checkGain();
  checkLoss();
  checkBeforeRoulette();

  return checkSummary("Russian roulette keeps a lossless path's throughput to vertex 64 and ends every path");
}
