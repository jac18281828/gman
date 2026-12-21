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
 * gman::CoordinateSystems binds a name to the matrix it was given and to that
 * matrix's inverse, empty for a singular matrix. with returns a new table that
 * replaces a name and leaves the table it was called on unchanged, and find
 * matches a name exactly and case-sensitively.
 */

#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string_view>

#include "check.h"
#include "gmancoordinatesystems.h"
#include "gmaninvertiblematrix.h"
#include "gmanmatrix4.h"
#include "ri.h"

namespace {

using Rows = std::array<std::array<double, 4>, 4>;

constexpr double kAngleAlpha = 0.7;
constexpr double kAngleBeta = -0.4;
constexpr double kAngleObject = 1.1;
constexpr double kAngleWorld = -0.9;

Rows identityRows() {
  auto rows = Rows{};
  for (auto i = std::size_t{0}; i < 4; ++i) {
    rows[i][i] = 1.0;
  }
  return rows;
}

Rows multiply(Rows const& a, Rows const& b) {
  auto product = Rows{};
  for (auto i = std::size_t{0}; i < 4; ++i) {
    for (auto j = std::size_t{0}; j < 4; ++j) {
      for (auto k = std::size_t{0}; k < 4; ++k) {
        product[i][j] += a[i][k] * b[k][j];
      }
    }
  }
  return product;
}

struct Placement {
  Rows forward;
  Rows backward;
};

Placement compose(Placement const& first, Placement const& then) {
  return {multiply(first.forward, then.forward), multiply(then.backward, first.backward)};
}

Rows transposed(Rows const& rows) {
  auto result = Rows{};
  for (auto i = std::size_t{0}; i < 4; ++i) {
    for (auto j = std::size_t{0}; j < 4; ++j) {
      result[i][j] = rows[j][i];
    }
  }
  return result;
}

Placement rotationY(double angle) {
  auto forward = identityRows();
  forward[0][0] = std::cos(angle);
  forward[0][2] = -std::sin(angle);
  forward[2][0] = std::sin(angle);
  forward[2][2] = std::cos(angle);
  return {forward, transposed(forward)};
}

Placement rotationZ(double angle) {
  auto forward = identityRows();
  forward[0][0] = std::cos(angle);
  forward[0][1] = std::sin(angle);
  forward[1][0] = -std::sin(angle);
  forward[1][1] = std::cos(angle);
  return {forward, transposed(forward)};
}

Placement translation(double x, double y, double z) {
  auto forward = identityRows();
  forward[3] = {x, y, z, 1.0};
  auto backward = identityRows();
  backward[3] = {-x, -y, -z, 1.0};
  return {forward, backward};
}

Placement scaling(double x, double y, double z) {
  auto forward = identityRows();
  forward[0][0] = x;
  forward[1][1] = y;
  forward[2][2] = z;
  auto backward = identityRows();
  backward[0][0] = 1.0 / x;
  backward[1][1] = 1.0 / y;
  backward[2][2] = 1.0 / z;
  return {forward, backward};
}

GMANMatrix4 asMatrix(Rows const& rows) {
  RtFloat entries[4][4];
  for (auto i = std::size_t{0}; i < 4; ++i) {
    for (auto j = std::size_t{0}; j < 4; ++j) {
      entries[i][j] = static_cast<RtFloat>(rows[i][j]);
    }
  }
  return GMANMatrix4(entries);
}

bool sameMatrix(GMANMatrix4 const& a, GMANMatrix4 const& b) {
  for (auto i = std::size_t{0}; i < 4; ++i) {
    for (auto j = std::size_t{0}; j < 4; ++j) {
      if (a[i][j] != b[i][j]) {
        return false;
      }
    }
  }
  return true;
}

bool sameMatrix(std::optional<GMANMatrix4> const& a, std::optional<GMANMatrix4> const& b) {
  if (a.has_value() != b.has_value()) {
    return false;
  }
  return !a || sameMatrix(*a, *b);
}

struct Fixture {
  Placement alpha;
  Placement beta;
  Placement object;
  Placement world;
};

Fixture makeFixture() {
  return {compose(compose(scaling(2.0, 1.0, 0.5), rotationY(kAngleAlpha)), translation(0.5, -1.0, 2.0)),
          compose(compose(rotationZ(kAngleBeta), scaling(1.0, 0.5, 1.5)), translation(-2.0, 1.0, 0.25)),
          compose(compose(scaling(0.75, 1.25, 1.0), rotationZ(kAngleObject)), translation(1.0, 2.0, -0.5)),
          compose(rotationY(kAngleWorld), translation(3.0, 0.5, -1.0))};
}

gman::CoordinateSystems tableOf(Fixture const& fixture) {
  return gman::CoordinateSystems()
      .with("alpha", asMatrix(fixture.alpha.forward))
      .with("beta", asMatrix(fixture.beta.forward));
}

void testWithBindsAName() {
  const auto fixture = makeFixture();
  const auto alpha = asMatrix(fixture.alpha.forward);
  const auto beta = asMatrix(fixture.beta.forward);
  const auto empty = gman::CoordinateSystems();
  const auto one = empty.with("alpha", alpha);

  const auto found = one.find("alpha");
  check(found.has_value(), "with: the new table finds the name");
  if (found) {
    check(sameMatrix(found->toCamera, alpha), "with: toCamera is the matrix it was given, exactly");
    check(sameMatrix(found->fromCamera, gman::InvertibleMatrix::inverseOf(alpha)),
          "with: fromCamera is InvertibleMatrix::inverseOf the matrix, exactly");
    check(found->fromCamera.has_value(), "plumbing: the matrix has an inverse");
  }
  check(!empty.find("alpha").has_value(), "with: the table it was called on still lacks the name");

  const auto rebound = one.with("alpha", beta);
  const auto reboundEntry = rebound.find("alpha");
  check(reboundEntry && sameMatrix(reboundEntry->toCamera, beta),
        "with: rebinding a name replaces it in the new table");
  const auto keptEntry = one.find("alpha");
  check(keptEntry && sameMatrix(keptEntry->toCamera, alpha), "with: rebinding leaves the old table's entry exact");
  check(keptEntry && sameMatrix(keptEntry->fromCamera, gman::InvertibleMatrix::inverseOf(alpha)),
        "with: rebinding leaves the old table's inverse exact");

  const auto two = one.with("beta", beta);
  const auto stillAlpha = two.find("alpha");
  const auto newBeta = two.find("beta");
  check(stillAlpha && sameMatrix(stillAlpha->toCamera, alpha), "with: a second name leaves the first");
  check(newBeta && sameMatrix(newBeta->toCamera, beta), "with: a second name is bound beside the first");
  check(!one.find("beta").has_value(), "with: adding a second name leaves the earlier table without it");
}

void testFindMatchesExactly() {
  const auto fixture = makeFixture();
  const auto table = tableOf(fixture);
  check(!table.find("gamma").has_value(), "find: an absent name is empty");
  check(!table.find("Alpha").has_value(), "find: a name differing only in case is empty");
  check(!table.find("").has_value(), "find: the empty name is empty");
  check(!table.find("alph").has_value(), "find: a prefix of a name is empty");
  check(!gman::CoordinateSystems().find("alpha").has_value(), "find: the empty table holds no name");
}

void testSingularMatrixHasNoInverse() {
  const auto flat = asMatrix(scaling(1.0, 1.0, 0.0).forward);
  const auto table = gman::CoordinateSystems().with("flat", flat);
  const auto found = table.find("flat");
  check(found.has_value(), "a singular matrix is still bound");
  if (found) {
    check(sameMatrix(found->toCamera, flat), "a singular matrix keeps its toCamera exactly");
    check(!found->fromCamera.has_value(), "a singular matrix has an empty fromCamera");
  }
}

} // namespace

int main() {
  testWithBindsAName();
  testFindMatchesExactly();
  testSingularMatrixHasNoInverse();
  return checkSummary("coordinate systems bind names to matrices");
}
