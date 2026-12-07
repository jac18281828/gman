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
 * GMANColor and GMANAlpha's const arithmetic: the channel-wise sum, difference
 * and product, the scalar product on either side and the scalar quotient, each
 * against hand-computed values on three distinct channels, the operands left
 * unchanged, and the sum of a colour with an alpha rejected at compile time.
 */

#include <string>
#include <type_traits>

#include "check.h"
#include "gmancolor.h"
#include "ri.h"

namespace {

template <class A, class B>
concept Addable = requires(A const& a, B const& b) { a + b; };

static_assert(Addable<GMANColor, GMANColor>);
static_assert(Addable<GMANAlpha, GMANAlpha>);
static_assert(!Addable<GMANColor, GMANAlpha>);
static_assert(!Addable<GMANAlpha, GMANColor>);

template <class T> bool channelsAre(T const& c, RtFloat r, RtFloat g, RtFloat b) {
  return c.getRed() == r && c.getGreen() == g && c.getBlue() == b;
}

template <class T> void checkArithmetic(std::string const& name) {
  const T a(RtFloat{1}, RtFloat{2}, RtFloat{4});
  const T b(RtFloat{8}, RtFloat{16}, RtFloat{32});
  constexpr RtFloat s = RtFloat{4};

  check(channelsAre(a + b, 9, 18, 36), name + " sum is channel-wise");
  check(channelsAre(b - a, 7, 14, 28), name + " difference is channel-wise");
  check(channelsAre(a * b, 8, 32, 128), name + " product is channel-wise");
  check(channelsAre(a * s, 4, 8, 16), name + " times a scalar scales every channel");
  check(channelsAre(s * b, 32, 64, 128), name + " scalar times a colour scales every channel");
  check(channelsAre(b / s, 2, 4, 8), name + " quotient divides every channel");
  check(channelsAre(a, 1, 2, 4) && channelsAre(b, 8, 16, 32), name + " operands are left unchanged");
}

} // namespace

int main() {
  checkArithmetic<GMANColor>("GMANColor");
  checkArithmetic<GMANAlpha>("GMANAlpha");
  return checkSummary("color_test: all checks passed");
}
