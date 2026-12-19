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
 * The RenderMan Shading Language functions of gmanmath.h, checked at run time
 * against their definitions: radians, atan, mod and round. Floating-point
 * edges follow IEEE 754 and C's Annex F, and a NaN operand gives NaN. DEGTORAD
 * is checked through GMANRadians. GMANMin, GMANMax and GMANClamp are in
 * gmanmathminmax_test.cpp.
 *
 * Inputs whose result the language leaves open, such as a rounding tie or the
 * sign of a zero, run and print their result without asserting it. Defects
 * are pinned in the gmanmath*_test.cpp executables, each a failing test.
 */

#include <array>
#include <cmath>
#include <cstdio>
#include <format>
#include <limits>
#include <numbers>
#include <string>

#include "check.h"
#include "gmanmath.h"

namespace {

constexpr RtFloat kNaN = std::numeric_limits<RtFloat>::quiet_NaN();
constexpr RtFloat kInf = std::numeric_limits<RtFloat>::infinity();
constexpr RtFloat kMax = std::numeric_limits<RtFloat>::max();
constexpr double kTolerance = 1e-6;

template <class... Args> std::string describe(std::string const& name, Args... args) {
  auto text = std::format("{}(", name);
  auto separator = "";
  ((text += std::format("{}{}", separator, args), separator = ", "), ...);
  return text + ")";
}

void expectNear(std::string const& call, double actual, double expected) {
  const auto diff = std::fabs(actual - expected);
  const auto ok = diff <= kTolerance * std::fabs(expected) || diff <= kTolerance;
  check(ok, std::format("{}: expected {} within tolerance, got {}", call, expected, actual));
}

void expectExactly(std::string const& call, double actual, double expected) {
  const auto ok = actual == expected && std::signbit(actual) == std::signbit(expected);
  check(ok, std::format("{}: expected {}, got {}", call, expected, actual));
}

void expectZeroValued(std::string const& call, double actual) {
  check(actual == 0.0, std::format("{}: expected a zero, got {}", call, actual));
}

void expectNaN(std::string const& call, double actual) {
  check(std::isnan(actual), std::format("{}: expected NaN, got {}", call, actual));
}

template <class... Args> void observe(char const* name, RtFloat result, Args... args) {
  std::printf("unspecified: %s -> %s\n", describe(name, args...).c_str(), std::format("{}", result).c_str());
}

void checkRadians() {
  struct Angle {
    RtFloat degrees;
    RtFloat radians;
  };
  const auto angles =
      std::array{Angle{45, std::numbers::pi_v<RtFloat> / 4},   Angle{90, std::numbers::pi_v<RtFloat> / 2},
                 Angle{180, std::numbers::pi_v<RtFloat>},      Angle{360, 2 * std::numbers::pi_v<RtFloat>},
                 Angle{-90, -std::numbers::pi_v<RtFloat> / 2}, Angle{-180, -std::numbers::pi_v<RtFloat>},
                 Angle{1, std::numbers::pi_v<RtFloat> / 180}};
  for (auto const& [degrees, radians] : angles) {
    expectNear(describe("GMANRadians", degrees), GMANRadians(degrees), radians);
  }

  expectExactly(describe("GMANRadians", 0.0f), GMANRadians(0.0f), 0.0);
  expectExactly(describe("GMANRadians", -0.0f), GMANRadians(-0.0f), -0.0);
  expectExactly(describe("GMANRadians", kInf), GMANRadians(kInf), kInf);
  expectExactly(describe("GMANRadians", -kInf), GMANRadians(-kInf), -kInf);
  expectNaN(describe("GMANRadians", kNaN), GMANRadians(kNaN));
}

void checkAtan() {
  constexpr RtFloat angle345 = 0.6435011f;
  struct Quadrant {
    RtFloat y;
    RtFloat x;
    RtFloat expected;
  };
  const auto quadrants = std::array{Quadrant{1, 1, std::numbers::pi_v<RtFloat> / 4},
                                    Quadrant{1, -1, 3 * std::numbers::pi_v<RtFloat> / 4},
                                    Quadrant{-1, -1, -3 * std::numbers::pi_v<RtFloat> / 4},
                                    Quadrant{-1, 1, -std::numbers::pi_v<RtFloat> / 4},
                                    Quadrant{1, 0, std::numbers::pi_v<RtFloat> / 2},
                                    Quadrant{-1, 0, -std::numbers::pi_v<RtFloat> / 2},
                                    Quadrant{0, -1, std::numbers::pi_v<RtFloat>},
                                    Quadrant{-0.0f, -1, -std::numbers::pi_v<RtFloat>},
                                    Quadrant{3, 4, angle345},
                                    Quadrant{3, -4, std::numbers::pi_v<RtFloat> - angle345},
                                    Quadrant{-3, -4, angle345 - std::numbers::pi_v<RtFloat>},
                                    Quadrant{-3, 4, -angle345},
                                    Quadrant{kInf, 1, std::numbers::pi_v<RtFloat> / 2},
                                    Quadrant{-kInf, 1, -std::numbers::pi_v<RtFloat> / 2},
                                    Quadrant{1, -kInf, std::numbers::pi_v<RtFloat>},
                                    Quadrant{-1, -kInf, -std::numbers::pi_v<RtFloat>},
                                    Quadrant{kInf, kInf, std::numbers::pi_v<RtFloat> / 4},
                                    Quadrant{kInf, -kInf, 3 * std::numbers::pi_v<RtFloat> / 4},
                                    Quadrant{0, -0.0f, std::numbers::pi_v<RtFloat>},
                                    Quadrant{-0.0f, -0.0f, -std::numbers::pi_v<RtFloat>}};
  for (auto const& [y, x, expected] : quadrants) {
    expectNear(describe("GMANAtan", y, x), GMANAtan(y, x), expected);
  }

  expectExactly(describe("GMANAtan", 0.0f, 1.0f), GMANAtan(0.0f, 1.0f), 0.0);
  expectExactly(describe("GMANAtan", -0.0f, 1.0f), GMANAtan(-0.0f, 1.0f), -0.0);
  expectExactly(describe("GMANAtan", 0.0f, 0.0f), GMANAtan(0.0f, 0.0f), 0.0);
  expectExactly(describe("GMANAtan", -0.0f, 0.0f), GMANAtan(-0.0f, 0.0f), -0.0);
  expectExactly(describe("GMANAtan", 1.0f, kInf), GMANAtan(1.0f, kInf), 0.0);
  expectExactly(describe("GMANAtan", -1.0f, kInf), GMANAtan(-1.0f, kInf), -0.0);
  expectNaN(describe("GMANAtan", kNaN, 1.0f), GMANAtan(kNaN, 1.0f));
  expectNaN(describe("GMANAtan", 1.0f, kNaN), GMANAtan(1.0f, kNaN));
  expectNaN(describe("GMANAtan", kNaN, kNaN), GMANAtan(kNaN, kNaN));
}

void checkMod() {
  struct Remainder {
    RtFloat a;
    RtFloat b;
    RtFloat expected;
  };
  const auto remainders = std::array{Remainder{5, 3, 2},          Remainder{7.5f, 2, 1.5f},  Remainder{0.5f, 1, 0.5f},
                                     Remainder{2, 5, 2},          Remainder{-1, 3, 2},       Remainder{-5, 3, 1},
                                     Remainder{-7, 3, 2},         Remainder{-0.5f, 2, 1.5f}, Remainder{-7.5f, 2, 0.5f},
                                     Remainder{-0.25f, 1, 0.75f}, Remainder{-2, 5, 3}};
  for (auto const& [a, b, expected] : remainders) {
    expectExactly(describe("GMANMod", a, b), GMANMod(a, b), expected);
  }

  expectZeroValued(describe("GMANMod", 6.0f, 3.0f), GMANMod(6.0f, 3.0f));
  expectZeroValued(describe("GMANMod", 0.0f, 3.0f), GMANMod(0.0f, 3.0f));
  expectZeroValued(describe("GMANMod", 3.0f, 3.0f), GMANMod(3.0f, 3.0f));
  expectZeroValued(describe("GMANMod", 5.0f, -5.0f), GMANMod(5.0f, -5.0f));

  for (RtFloat const zero : {0.0f, -0.0f}) {
    expectNaN(describe("GMANMod", 3.0f, zero), GMANMod(3.0f, zero));
    expectNaN(describe("GMANMod", -3.0f, zero), GMANMod(-3.0f, zero));
    expectNaN(describe("GMANMod", 0.0f, zero), GMANMod(0.0f, zero));
  }

  expectNaN(describe("GMANMod", kNaN, 2.0f), GMANMod(kNaN, 2.0f));
  expectNaN(describe("GMANMod", 2.0f, kNaN), GMANMod(2.0f, kNaN));
  expectNaN(describe("GMANMod", -2.0f, kNaN), GMANMod(-2.0f, kNaN));
  expectNaN(describe("GMANMod", kNaN, kNaN), GMANMod(kNaN, kNaN));

  observe("GMANMod", GMANMod(3, kInf), 3, kInf);
  observe("GMANMod", GMANMod(3, -kInf), 3, -kInf);
  observe("GMANMod", GMANMod(-3, kInf), -3, kInf);
  observe("GMANMod", GMANMod(-3, -kInf), -3, -kInf);
  observe("GMANMod", GMANMod(kInf, 2), kInf, 2);
  observe("GMANMod", GMANMod(-kInf, 2), -kInf, 2);
  observe("GMANMod", GMANMod(kInf, kInf), kInf, kInf);
  observe("GMANMod", GMANMod(-0.0f, 2), -0.0f, 2);
  observe("GMANMod", GMANMod(0.0f, 2), 0.0f, 2);
  observe("GMANMod", GMANMod(4, 2), 4, 2);
}

void checkRound() {
  struct Rounded {
    RtFloat x;
    RtFloat expected;
  };
  const auto rounded = std::array{
      Rounded{1.2f, 1},      Rounded{1.7f, 2},           Rounded{-1.2f, -1},           Rounded{-1.7f, -2},
      Rounded{2.4f, 2},      Rounded{2.6f, 3},           Rounded{-2.6f, -3},           Rounded{0.7f, 1},
      Rounded{-0.7f, -1},    Rounded{0x1.000002p-1f, 1}, Rounded{-0x1.000002p-1f, -1}, Rounded{8388609, 8388609},
      Rounded{1e10f, 1e10f}, Rounded{kMax, kMax},        Rounded{kInf, kInf},          Rounded{-kInf, -kInf}};
  for (auto const& [x, expected] : rounded) {
    expectExactly(describe("GMANRound", x), GMANRound(x), expected);
  }

  expectZeroValued(describe("GMANRound", 0.3f), GMANRound(0.3f));
  expectZeroValued(describe("GMANRound", -0.3f), GMANRound(-0.3f));
  expectZeroValued(describe("GMANRound", 0x1.fffffep-2f), GMANRound(0x1.fffffep-2f));
  expectZeroValued(describe("GMANRound", 0.0f), GMANRound(0.0f));
  expectZeroValued(describe("GMANRound", -0.0f), GMANRound(-0.0f));
  expectNaN(describe("GMANRound", kNaN), GMANRound(kNaN));

  for (RtFloat const tie : {0.5f, -0.5f, 1.5f, -1.5f, 2.5f, -2.5f}) {
    observe("GMANRound", GMANRound(tie), tie);
  }
  observe("GMANRound", GMANRound(-0.3f), -0.3f);
  observe("GMANRound", GMANRound(-0.0f), -0.0f);
}

} // namespace

int main() {
  checkRadians();
  checkAtan();
  checkMod();
  checkRound();
  return checkSummary("gmanmath.h's shading language functions meet their definitions and IEEE edges");
}
