/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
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

#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

#include "gmanplaneside.h"
#include "gmanreal.h"
#include "gmanvector.h"

#ifdef _MSC_VER
#define GMAN_NOINLINE __declspec(noinline)
#else
#define GMAN_NOINLINE [[gnu::noinline]]
#endif

namespace gman {

namespace {

constexpr WideReal kHalfUlp = std::numeric_limits<WideReal>::epsilon() / 2.0;
constexpr WideReal kFilterErrorBound = (7.0 + 56.0 * kHalfUlp) * kHalfUlp;
constexpr WideReal kWindowLimit = 0x1p339;
constexpr WideReal kWindowUnit = 0x1p-358;
constexpr WideReal kWindowUnitFrom = 0x1p-306;

struct Rounded {
  WideReal value;
  WideReal error;
};

Rounded twoSum(WideReal a, WideReal b) {
  const auto value = a + b;
  const auto bVirtual = value - a;
  const auto aVirtual = value - bVirtual;
  return {value, (a - aVirtual) + (b - bVirtual)};
}

Rounded twoDifference(WideReal a, WideReal b) {
  const auto value = a - b;
  const auto bVirtual = a - value;
  const auto aVirtual = value + bVirtual;
  return {value, (a - aVirtual) + (bVirtual - b)};
}

Rounded twoProduct(WideReal a, WideReal b) {
  const auto value = a * b;
  return {value, std::fma(a, b, -value)};
}

template <std::size_t Capacity> struct Expansion {
  std::array<WideReal, Capacity> terms{};
  std::size_t size = 0;

  void append(WideReal term) { terms[size++] = term; }
};

template <std::size_t Capacity> void growBy(Expansion<Capacity>& expansion, WideReal term) {
  const auto count = expansion.size;
  auto carry = term;
  auto kept = std::size_t{0};
  for (auto i = std::size_t{0}; i < count; ++i) {
    const auto step = twoSum(carry, expansion.terms[i]);
    carry = step.value;
    if (step.error != 0.0) {
      expansion.terms[kept++] = step.error;
    }
  }
  if (carry != 0.0 || kept == 0) {
    expansion.terms[kept++] = carry;
  }
  expansion.size = kept;
}

template <std::size_t N, std::size_t M> Expansion<N + M> sum(Expansion<N> const& e, Expansion<M> const& f) {
  auto result = Expansion<N + M>{};
  for (auto i = std::size_t{0}; i < e.size; ++i) {
    result.append(e.terms[i]);
  }
  for (auto j = std::size_t{0}; j < f.size; ++j) {
    growBy(result, f.terms[j]);
  }
  return result;
}

template <std::size_t N> Expansion<N> negated(Expansion<N> e) {
  for (auto i = std::size_t{0}; i < e.size; ++i) {
    e.terms[i] = -e.terms[i];
  }
  return e;
}

template <std::size_t N> Expansion<2 * N> scaled(Expansion<N> const& e, WideReal factor) {
  auto result = Expansion<2 * N>{};
  const auto first = twoProduct(e.terms[0], factor);
  if (first.error != 0.0) {
    result.append(first.error);
  }
  auto carry = first.value;
  for (auto i = std::size_t{1}; i < e.size; ++i) {
    const auto product = twoProduct(e.terms[i], factor);
    const auto lower = twoSum(carry, product.error);
    if (lower.error != 0.0) {
      result.append(lower.error);
    }
    const auto upper = twoSum(product.value, lower.value);
    if (upper.error != 0.0) {
      result.append(upper.error);
    }
    carry = upper.value;
  }
  if (carry != 0.0 || result.size == 0) {
    result.append(carry);
  }
  return result;
}

template <std::size_t N, std::size_t M> Expansion<2 * N * M> product(Expansion<N> const& e, Expansion<M> const& f) {
  auto result = Expansion<2 * N * M>{};
  for (auto j = std::size_t{0}; j < f.size; ++j) {
    const auto partial = scaled(e, f.terms[j]);
    for (auto i = std::size_t{0}; i < partial.size; ++i) {
      growBy(result, partial.terms[i]);
    }
  }
  return result;
}

Expansion<2> difference(WideReal a, WideReal b) {
  const auto rounded = twoDifference(a, b);
  auto result = Expansion<2>{};
  if (rounded.error != 0.0) {
    result.append(rounded.error);
  }
  result.append(rounded.value);
  return result;
}

Expansion<16> crossTerm(Expansion<2> const& p, Expansion<2> const& q, Expansion<2> const& r, Expansion<2> const& s) {
  return sum(product(p, q), negated(product(r, s)));
}

// Out of line: inlined into a caller, the expansion arithmetic would compile
// under the caller's contraction setting, and link-time optimisation could
// fuse a product into the sum that follows it, which would make the exact path
// inexact. Out of line it stays under this file's GMAN_NO_CONTRACT_OPTION.
GMAN_NOINLINE int exactSide(Vector<WideReal> const& a, Vector<WideReal> const& b, Vector<WideReal> const& c,
                            Vector<WideReal> const& p) {
  const auto ux = difference(b.getX(), a.getX());
  const auto uy = difference(b.getY(), a.getY());
  const auto uz = difference(b.getZ(), a.getZ());
  const auto vx = difference(c.getX(), a.getX());
  const auto vy = difference(c.getY(), a.getY());
  const auto vz = difference(c.getZ(), a.getZ());
  const auto wx = difference(p.getX(), a.getX());
  const auto wy = difference(p.getY(), a.getY());
  const auto wz = difference(p.getZ(), a.getZ());
  const auto determinant = sum(sum(product(ux, crossTerm(vy, wz, vz, wy)), product(uy, crossTerm(vz, wx, vx, wz))),
                               product(uz, crossTerm(vx, wy, vy, wx)));
  const auto leading = determinant.terms[determinant.size - 1];
  if (leading > 0.0) {
    return 1;
  }
  return leading < 0.0 ? -1 : 0;
}

bool insideWindow(WideReal x) {
  const auto magnitude = std::fabs(x);
  if (magnitude >= kWindowUnitFrom) {
    return magnitude < kWindowLimit;
  }
  return std::fmod(magnitude, kWindowUnit) == 0.0;
}

bool insideWindow(Vector<WideReal> const& v) {
  return insideWindow(v.getX()) && insideWindow(v.getY()) && insideWindow(v.getZ());
}

} // namespace

int planeSide(Vector<WideReal> const& a, Vector<WideReal> const& b, Vector<WideReal> const& c,
              Vector<WideReal> const& p) {
  if (!insideWindow(a) || !insideWindow(b) || !insideWindow(c) || !insideWindow(p)) {
    return 0;
  }
  const auto ux = b.getX() - a.getX();
  const auto uy = b.getY() - a.getY();
  const auto uz = b.getZ() - a.getZ();
  const auto vx = c.getX() - a.getX();
  const auto vy = c.getY() - a.getY();
  const auto vz = c.getZ() - a.getZ();
  const auto wx = p.getX() - a.getX();
  const auto wy = p.getY() - a.getY();
  const auto wz = p.getZ() - a.getZ();

  const auto vxwy = vx * wy;
  const auto wxvy = wx * vy;
  const auto wxuy = wx * uy;
  const auto uxwy = ux * wy;
  const auto uxvy = ux * vy;
  const auto vxuy = vx * uy;

  const auto determinant = uz * (vxwy - wxvy) + vz * (wxuy - uxwy) + wz * (uxvy - vxuy);
  const auto permanent = (std::fabs(vxwy) + std::fabs(wxvy)) * std::fabs(uz) +
                         (std::fabs(wxuy) + std::fabs(uxwy)) * std::fabs(vz) +
                         (std::fabs(uxvy) + std::fabs(vxuy)) * std::fabs(wz);
  const auto errorBound = kFilterErrorBound * permanent;
  if (determinant > errorBound) {
    return 1;
  }
  if (-determinant > errorBound) {
    return -1;
  }
  return exactSide(a, b, c, p);
}

} // namespace gman
