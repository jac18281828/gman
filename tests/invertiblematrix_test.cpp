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
 * gman::InvertibleMatrix carries a placement and its inverse. `of` holds a
 * value exactly when the matrix inverts, forward() times backward() is the
 * identity, inverse() swaps the halves, and a default pair is the identity.
 * `of` is also empty when the determinant of forward() or of backward() is
 * exactly 0 or non-finite, and determinant() holds forward()'s determinant in
 * WideReal, taken once when the pair is built.
 * Its transformPoint and transformDirection equal the GMANMatrix4 forms on
 * forward(). Its transformNormal applies forward()'s inverse transpose: for
 * tangents t1 and t2 and n = t1 x t2, det(M) * transformNormal(M, n) equals
 * (t1 M) x (t2 M), the identity (aM) x (bM) = det(M) (a x b) M^-T in the
 * row-vector convention. The identity fixes direction, sign and magnitude,
 * and fails if the transpose is dropped under a shear or a rotation. The
 * inverse of a disk placed far off and seen through a rotated camera keeps the
 * disk's normal perpendicular to its plane to 1e-6 radian.
 */

#include <cmath>
#include <cstddef>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

#include "check.h"
#include "geometrycheck.h"
#include "gmaninvertiblematrix.h"
#include "gmanmatrix.h"
#include "gmanmatrix4.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanvector.h"

namespace {

constexpr float kTolerance = 1e-5f;

bool matricesEqual(GMANMatrix4 const& a, GMANMatrix4 const& b) {
  for (auto i = std::size_t{0}; i < 4; ++i)
    for (auto j = std::size_t{0}; j < 4; ++j)
      if (a[i][j] != b[i][j])
        return false;
  return true;
}

bool isIdentity(GMANMatrix4 const& m, float tolerance) {
  for (auto i = std::size_t{0}; i < 4; ++i)
    for (auto j = std::size_t{0}; j < 4; ++j)
      if (std::fabs(m[i][j] - (i == j ? 1.0f : 0.0f)) > tolerance)
        return false;
  return true;
}

bool vectorsEqual(GMANVector const& a, GMANVector const& b) {
  return a.getX() == b.getX() && a.getY() == b.getY() && a.getZ() == b.getZ();
}

bool withinRelative(float actual, float expected) {
  return std::fabs(actual - expected) <= kTolerance * std::fmax(1.0f, std::fabs(expected));
}

GMANMatrix4 nonUniformScale() { return gman::scale<RtFloat>(2.0f, 0.5f, 3.0f); }

GMANMatrix4 shear() {
  const RtFloat sheared[4][4] = {{1, 0, 0.5f, 0}, {0.8f, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
  return GMANMatrix4(sheared);
}

GMANMatrix4 rotationAboutNonAxis() {
  const auto axis = gman::normalized(GMANVector(1.0f, 2.0f, 3.0f)).value();
  return gman::rot<RtFloat>(0.7f, axis.getX(), axis.getY(), axis.getZ());
}

GMANMatrix4 composition() {
  return nonUniformScale() * shear() * rotationAboutNonAxis() * gman::trans<RtFloat>(4.0f, -2.0f, 7.0f);
}

struct NormalCase {
  std::string name;
  GMANMatrix4 matrix;
};

std::vector<NormalCase> normalCases() {
  return {{"scale", nonUniformScale()},
          {"shear", shear()},
          {"rotation", rotationAboutNonAxis()},
          {"composition", composition()}};
}

struct TangentPair {
  std::string name;
  GMANVector t1;
  GMANVector t2;
};

void checkNormalRule(NormalCase const& matrixCase, TangentPair const& pair) {
  const auto placement = gman::InvertibleMatrix::of(matrixCase.matrix);
  const auto label = matrixCase.name + ", " + pair.name + " tangents";
  if (!placement) {
    check(false, "normal rule: " + label + " inverts");
    return;
  }

  const auto det = matrixCase.matrix.determinant();
  const auto n = pair.t1.cross(pair.t2);
  const auto actual = gman::transformNormal(*placement, n) * det;
  const auto expected =
      gman::transformDirection(matrixCase.matrix, pair.t1).cross(gman::transformDirection(matrixCase.matrix, pair.t2));

  const auto agrees = withinRelative(actual.getX(), expected.getX()) &&
                      withinRelative(actual.getY(), expected.getY()) && withinRelative(actual.getZ(), expected.getZ());
  check(agrees, "normal rule: " + label + " det * transformNormal equals the tangents' cross product");
}

void checkOf() {
  const auto singular = gman::scale<RtFloat>(1.0f, 1.0f, 0.0f);
  check(!gman::InvertibleMatrix::of(singular).has_value(), "of: Scale 1 1 0 is empty");

  const auto input = composition();
  const auto placement = gman::InvertibleMatrix::of(input);
  check(placement.has_value() && matricesEqual(placement->forward(), input),
        "of: an invertible matrix keeps its forward half");
}

void checkOfRejectsAnUnusableDeterminant() {
  constexpr RtFloat underflowingScale = std::numeric_limits<RtFloat>::min() * 16;
  const auto underflowing = gman::scale(underflowingScale, underflowingScale, underflowingScale);
  const auto inverse = underflowing.inverted();
  check(inverse.has_value() && std::fabs((*inverse)[0][0] * underflowingScale - 1) <= kTolerance,
        "of: a uniform scale whose determinant rounds to 0 inverts");
  check(!gman::InvertibleMatrix::of(underflowing).has_value(),
        "of: a uniform scale whose determinant rounds to 0 is empty");

  const auto overflowingScale = 2 * std::cbrt(std::numeric_limits<RtFloat>::denorm_min());
  const auto overflowing = gman::scale(overflowingScale, overflowingScale, overflowingScale);
  check(overflowing.determinant() != 0, "of: a uniform scale of a subnormal determinant has a nonzero determinant");
  check(!gman::InvertibleMatrix::of(overflowing).has_value(),
        "of: a uniform scale whose backward determinant overflows is empty");
}

void checkDeterminantIsHeldWide() {
  const auto input = composition();
  const auto placement = gman::InvertibleMatrix::of(input);
  if (!placement) {
    check(false, "determinant: composition inverts");
    return;
  }

  const auto wideForward = gman::Matrix<gman::WideReal, 4>(input).determinant();
  const auto wideBackward = gman::Matrix<gman::WideReal, 4>(placement->backward()).determinant();
  if constexpr (!std::is_same_v<RtFloat, gman::WideReal>) {
    check(static_cast<gman::WideReal>(input.determinant()) != wideForward,
          "determinant: composition's RtFloat and WideReal determinants differ");
  }
  check(placement->determinant() == wideForward, "determinant: the pair holds forward's WideReal determinant");
  check(placement->inverse().determinant() == wideBackward,
        "determinant: inverse() holds backward's WideReal determinant");
  check(gman::InvertibleMatrix().determinant() == 1, "determinant: the default pair's is 1");
  check(!gman::InvertibleMatrix::of(geometrycheck::sequentialMatrix<RtFloat>()).has_value(),
        "of: a rank-2 matrix is empty");
}

void checkProduct() {
  for (auto const& matrixCase : normalCases()) {
    const auto placement = gman::InvertibleMatrix::of(matrixCase.matrix);
    check(placement.has_value() && isIdentity(placement->forward() * placement->backward(), kTolerance),
          "forward() times backward() is the identity: " + matrixCase.name);
  }
}

void checkInverse() {
  const auto input = composition();
  const auto placement = gman::InvertibleMatrix::of(input);
  if (!placement) {
    check(false, "inverse: composition inverts");
    return;
  }

  const auto swapped = placement->inverse();
  check(matricesEqual(swapped.forward(), placement->backward()) &&
            matricesEqual(swapped.backward(), placement->forward()),
        "inverse() swaps the halves");

  const auto restored = swapped.inverse();
  check(matricesEqual(restored.forward(), placement->forward()) &&
            matricesEqual(restored.backward(), placement->backward()),
        "inverse().inverse() equals the original");
}

void checkDefault() {
  const auto identity = gman::InvertibleMatrix();
  check(matricesEqual(identity.forward(), GMANMatrix4()) && matricesEqual(identity.backward(), GMANMatrix4()),
        "the default pair is two identities");
}

void checkPointAndDirection() {
  const auto input = composition();
  const auto placement = gman::InvertibleMatrix::of(input);
  if (!placement) {
    check(false, "point and direction: composition inverts");
    return;
  }

  const auto p = GMANPoint(1.5f, -2.0f, 0.25f);
  const auto viaPair = gman::transformPoint(*placement, p);
  const auto viaMatrix = gman::transformPoint(placement->forward(), p);
  check(viaPair.getX() == viaMatrix.getX() && viaPair.getY() == viaMatrix.getY() && viaPair.getZ() == viaMatrix.getZ(),
        "transformPoint on the pair equals the GMANMatrix4 form on forward()");

  const auto v = GMANVector(0.3f, -1.2f, 0.8f);
  check(vectorsEqual(gman::transformDirection(*placement, v), gman::transformDirection(placement->forward(), v)),
        "transformDirection on the pair equals the GMANMatrix4 form on forward()");
}

void checkNormalRules() {
  const auto pairs =
      std::vector<TangentPair>{{"axis", GMANVector(1.0f, 0.0f, 0.0f), GMANVector(0.0f, 1.0f, 0.0f)},
                               {"generic", GMANVector(0.3f, -1.2f, 0.8f), GMANVector(1.1f, 0.4f, -0.6f)}};
  for (auto const& matrixCase : normalCases())
    for (auto const& pair : pairs)
      checkNormalRule(matrixCase, pair);
}

// The placement of the lamp in tests/rib/lamp_see_through.rib under that scene's camera.
void checkLargePlacementKeepsItsPlane() {
  const RtFloat camera[4][4] = {
      {-0.144f, 0, 0.99f, 0}, {0, 1, 0, 0}, {-0.99f, 0, -0.144f, 0}, {10.544f, -6, 135.933f, 1}};
  const RtFloat lamp[4][4] = {{0, 0, -1, 0}, {1, 0, 0, 0}, {0, -1, 0, 0}, {-40, 3000, 20, 1}};
  const auto placement = gman::InvertibleMatrix::of(GMANMatrix4(lamp) * GMANMatrix4(camera));
  if (!placement) {
    check(false, "large placement: the lamp's placement inverts");
    return;
  }

  const auto tangentX = gman::transformDirection(*placement, GMANVector(1.0f, 0.0f, 0.0f));
  const auto tangentY = gman::transformDirection(*placement, GMANVector(0.0f, 1.0f, 0.0f));
  const auto face = gman::normalized(tangentX.cross(tangentY)).value();
  const auto normal = gman::normalized(gman::transformNormal(*placement, GMANVector(0.0f, 0.0f, 1.0f))).value();
  const auto sine = gman::magnitude(normal.cross(face));
  check(sine <= 1e-6f, std::format("large placement: the normal is off the disk's plane by sine {}", sine));
}

} // namespace

int main() {
  checkOf();
  checkOfRejectsAnUnusableDeterminant();
  checkDeterminantIsHeldWide();
  checkProduct();
  checkInverse();
  checkDefault();
  checkPointAndDirection();
  checkNormalRules();
  checkLargePlacementKeepsItsPlane();
  return checkSummary(
      "gman::InvertibleMatrix pairs a placement with its inverse and transforms normals by the inverse transpose");
}
