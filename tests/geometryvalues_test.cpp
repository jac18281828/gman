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
 * The geometry types are values. Point, Vector, Normal, HPoint and Vector4 each
 * return a copy with one component replaced from withX, withY, withZ and, where
 * the type has a fourth component, withW; the matrix products of Point, Vector
 * and Vector4 are const and apply the formula of their own convention; and the
 * arithmetic of Vector4 applies to a const value. One named check per case,
 * type and instance.
 *
 * Point, Vector, Normal and Vector4 have no setter, no compound assignment, no
 * assignment from a scalar and, for the vectors, no write through operator[];
 * a scalar does not convert to a Point; and Vector4 reaches Vector::cross.
 *
 * The three HPoint checks are a characterization guard of the results that
 * HPoint::operator+= and operator*= give today for a w other than 1: both
 * normalise w first. They are defective.
 */

#include <concepts>
#include <cstddef>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "check.h"
#include "geometrycheck.h"
#include "gmanhpoint.h"
#include "gmanmatrix4.h"
#include "gmannormal.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanvector.h"
#include "gmanvector4.h"
#include "ri.h"

namespace {

using namespace geometrycheck;

template <typename G>
concept HasW = requires(G const& g, ScalarOf<G> v) { g.withW(v); };

template <typename G> constexpr std::size_t componentCount = HasW<G> ? 4 : 3;

template <typename G> G make(std::vector<ScalarOf<G>> const& parts) {
  using T = ScalarOf<G>;
  if constexpr (std::is_constructible_v<G, T, T, T, T>) {
    return G(parts[0], parts[1], parts[2], parts[3]);
  } else {
    return G(parts[0], parts[1], parts[2]);
  }
}

template <typename G> G withComponent(G const& g, std::size_t index, ScalarOf<G> value) {
  if (index == 0) {
    return g.withX(value);
  }
  if (index == 1) {
    return g.withY(value);
  }
  if (index == 2) {
    return g.withZ(value);
  }
  if constexpr (HasW<G>) {
    return g.withW(value);
  } else {
    return g;
  }
}

template <typename G> void checkWithAccessors(std::string const& type) {
  using T = ScalarOf<G>;
  constexpr auto count = componentCount<G>;
  constexpr const char* names[] = {"withX", "withY", "withZ", "withW"};

  const auto all = std::vector<T>{2, 3, 5, 7};
  const auto replacements = std::vector<T>{11, 13, 17, 19};
  const auto original = std::vector<T>(all.begin(), all.begin() + count);
  const auto source = make<G>(all);

  static_assert(std::same_as<decltype(source.withX(T{})), G>);
  static_assert(std::same_as<decltype(source.withY(T{})), G>);
  static_assert(std::same_as<decltype(source.withZ(T{})), G>);
  if constexpr (HasW<G>) {
    static_assert(std::same_as<decltype(source.withW(T{})), G>);
  }

  for (auto i = std::size_t{0}; i < count; ++i) {
    auto want = original;
    want[i] = replacements[i];
    expectExact(member<T>(type, names[i]) + " replaces its component and keeps the others",
                withComponent(source, i, replacements[i]), want);
  }
  expectExact(member<T>(type, "with accessors") + " leave the source as built", source, original);

  auto chained = original;
  chained[0] = replacements[0];
  chained[2] = replacements[2];
  expectExact(member<T>(type, "withX(a).withZ(b)") + " replaces both",
              source.withX(replacements[0]).withZ(replacements[2]), chained);
}

template <typename T> gman::Matrix4<T> distinctMatrix() {
  T entries[4][4];
  for (auto i = std::size_t{0}; i < 4; ++i) {
    for (auto j = std::size_t{0}; j < 4; ++j) {
      entries[i][j] = static_cast<T>(2 * (4 * i + j) + 1) / 8;
    }
  }
  return gman::Matrix4<T>(entries);
}

template <typename T> void checkMatrixProducts() {
  const auto m = distinctMatrix<T>();
  const auto x = T{2};
  const auto y = T{3};
  const auto z = T{5};
  const auto w = T{7};

  const auto rowX = x * m[0][0] + y * m[1][0] + z * m[2][0];
  const auto rowY = x * m[0][1] + y * m[1][1] + z * m[2][1];
  const auto rowZ = x * m[0][2] + y * m[1][2] + z * m[2][2];

  T affineEntries[4][4];
  for (auto i = std::size_t{0}; i < 4; ++i) {
    for (auto j = std::size_t{0}; j < 4; ++j) {
      affineEntries[i][j] = m[i][j];
    }
    affineEntries[i][3] = 0;
  }
  affineEntries[3][3] = 1;
  const auto affine = gman::Matrix4<T>(affineEntries);

  const auto point = gman::Point<T>(x, y, z);
  expectExact(member<T>("Point", "operator*(Matrix4) is the row form with w of 1"), point * affine,
              {rowX + m[3][0], rowY + m[3][1], rowZ + m[3][2]});

  const auto vector = gman::Vector<T>(x, y, z);
  expectExact(member<T>("Vector", "operator*(Matrix4) is the row form with w of 0"), vector * m, {rowX, rowY, rowZ});

  const auto four = gman::Vector4<T>(x, y, z, w);
  expectExact(
      member<T>("Vector4", "operator*(Matrix4) is the row form over four components"), four * m,
      {x * m[0][0] + y * m[1][0] + z * m[2][0] + w * m[3][0], x * m[0][1] + y * m[1][1] + z * m[2][1] + w * m[3][1],
       x * m[0][2] + y * m[1][2] + z * m[2][2] + w * m[3][2], x * m[0][3] + y * m[1][3] + z * m[2][3] + w * m[3][3]});
}

template <typename T> void checkVector4ConstArithmetic() {
  const auto four = gman::Vector4<T>(2, 4, 6, 8);
  expectExact(member<T>("Vector4", "operator*(T) of a const value"), four * T{3}, {6, 12, 18, 24});
  expectExact(member<T>("Vector4", "operator/(T) of a const value"), four / T{2}, {1, 2, 3, 4});
}

template <typename T> void checkHPointKeptOperators() {
  auto added = gman::HPoint<T>(2, 4, 6, 2);
  added += gman::HPoint<T>(10, 20, 40, 3);
  expectExact(member<T>("HPoint", "operator+= normalises w first (characterization of a defect)"), added, {1, 2, 3, 4});

  auto scaled = gman::HPoint<T>(2, 4, 6, 2);
  scaled *= T{4};
  expectExact(member<T>("HPoint", "operator*=(T) normalises w first (characterization of a defect)"), scaled,
              {1, 2, 3, 4});

  const auto source = gman::HPoint<T>(2, 4, 6, 2);
  expectExact(member<T>("HPoint", "operator*(T) normalises w first (characterization of a defect)"), source * T{4},
              {1, 2, 3, 4});
}

template <typename G, typename Operand>
concept CompoundAssignable = requires(G& g, Operand o) { g += o; } || requires(G& g, Operand o) { g -= o; } ||
                             requires(G& g, Operand o) { g *= o; } || requires(G& g, Operand o) { g /= o; };

template <typename G>
concept HasSetter = requires(G& g, ScalarOf<G> v) { g.setX(v); } || requires(G& g, ScalarOf<G> v) { g.setY(v); } ||
                    requires(G& g, ScalarOf<G> v) { g.setZ(v); } || requires(G& g, ScalarOf<G> v) { g.setW(v); };

template <typename G> void checkImmutable(std::string const& type) {
  using T = ScalarOf<G>;
  static_assert(!HasSetter<G>);
  static_assert(!CompoundAssignable<G, T>);
  static_assert(!CompoundAssignable<G, G>);
  static_assert(!CompoundAssignable<G, gman::Matrix4<T>>);
  static_assert(!std::is_assignable_v<G&, T>);
  check(true, member<T>(type, "has no setter, compound assignment or assignment from a scalar"));
}

template <typename G> void checkIndexIsReadOnly(std::string const& type) {
  using T = ScalarOf<G>;
  static_assert(std::same_as<decltype(std::declval<G&>()[std::size_t{}]), T const&>);
  static_assert(!std::is_assignable_v<decltype(std::declval<G&>()[std::size_t{}]), T>);
  check(true, member<T>(type, "operator[] reads and does not write"));
}

template <typename T> void checkPointTakesNoLoneScalar() {
  static_assert(!std::is_convertible_v<T, gman::Point<T>>);
  static_assert(!std::is_constructible_v<gman::Point<T>, T>);
  static_assert(std::is_constructible_v<gman::Point<T>, T, T, T>);
  check(true, member<T>("Point", "does not convert from a scalar"));
}

template <typename T> void checkVector4ReachesVectorCross() {
  static_assert(std::same_as<decltype(std::declval<gman::Vector4<T>&>().cross(std::declval<gman::Vector<T> const&>())),
                             gman::Vector<T>>);
  const auto four = gman::Vector4<T>(1, 0, 0, 5);
  expectExact(member<T>("Vector4", "cross returns the Vector cross product"), four.cross(gman::Vector<T>(0, 1, 0)),
              {0, 0, 1});
}

template <typename T> void runAll() {
  checkImmutable<gman::Point<T>>("Point");
  checkImmutable<gman::Vector<T>>("Vector");
  checkImmutable<gman::Normal<T>>("Normal");
  checkImmutable<gman::Vector4<T>>("Vector4");
  checkIndexIsReadOnly<gman::Vector<T>>("Vector");
  checkIndexIsReadOnly<gman::Normal<T>>("Normal");
  checkIndexIsReadOnly<gman::Vector4<T>>("Vector4");
  checkPointTakesNoLoneScalar<T>();
  checkVector4ReachesVectorCross<T>();
  checkWithAccessors<gman::Point<T>>("Point");
  checkWithAccessors<gman::Vector<T>>("Vector");
  checkWithAccessors<gman::Normal<T>>("Normal");
  checkWithAccessors<gman::HPoint<T>>("HPoint");
  checkWithAccessors<gman::Vector4<T>>("Vector4");
  checkMatrixProducts<T>();
  checkVector4ConstArithmetic<T>();
  checkHPointKeptOperators<T>();
}

} // namespace

int main() {
  runAll<RtFloat>();
  runAll<gman::PartnerReal>();
  return checkSummary("geometryvalues: all checks passed");
}
