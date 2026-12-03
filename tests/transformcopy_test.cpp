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
 * A GMANTransform owns its matrix storage and copies it deep: a copy of a
 * one-matrix or a moving transform, built by constructor or by assignment,
 * interpolates to its source's matrices at the sample times and between them,
 * and concatenating onto the copy leaves the source unchanged. concat
 * answers, at every time, the product of its two operands' matrices at that
 * time, in each of its four sample-count cases (one by one, one by moving,
 * moving by one, moving by moving). The matrices are integer-valued and the
 * probe times dyadic, so every comparison is exact.
 */

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "check.h"
#include "gmanmatrix4.h"
#include "gmantransform.h"
#include "maketransform.h"
#include "ri.h"

namespace {

GMANMatrix4 const kShift = gman::trans(RtFloat{1}, RtFloat{2}, RtFloat{3});
GMANMatrix4 const kStretch = gman::scale(RtFloat{2}, RtFloat{3}, RtFloat{4});
GMANMatrix4 const kPlace = gman::trans(RtFloat{5}, RtFloat{0}, RtFloat{-1});
GMANMatrix4 const kWiden = gman::scale(RtFloat{1}, RtFloat{5}, RtFloat{2});

std::vector<RtFloat> const kProbeTimes = {-1.0, 0.0, 0.5, 1.0, 1.5, 2.0, 2.5, 3.0, 4.0, 5.0};
std::vector<RtFloat> const kEarlyTimes = {0.0, 2.0};
std::vector<RtFloat> const kLateTimes = {2.0, 4.0};

bool sameMatrix(GMANMatrix4 const& a, GMANMatrix4 const& b) {
  for (auto i = std::size_t{0}; i < 4; i++) {
    for (auto j = std::size_t{0}; j < 4; j++) {
      if (a[i][j] != b[i][j]) {
        return false;
      }
    }
  }
  return true;
}

bool sameMatrices(std::vector<GMANMatrix4> const& a, std::vector<GMANMatrix4> const& b) {
  if (a.size() != b.size()) {
    return false;
  }
  for (auto i = std::size_t{0}; i < a.size(); i++) {
    if (!sameMatrix(a[i], b[i])) {
      return false;
    }
  }
  return true;
}

std::vector<GMANMatrix4> sampled(GMANTransform const& transform) {
  auto matrices = std::vector<GMANMatrix4>();
  for (auto const time : kProbeTimes) {
    matrices.push_back(transform.interpolate(time));
  }
  return matrices;
}

std::vector<GMANMatrix4> products(std::vector<GMANMatrix4> const& left, std::vector<GMANMatrix4> const& right) {
  auto matrices = std::vector<GMANMatrix4>();
  for (auto i = std::size_t{0}; i < left.size(); i++) {
    matrices.push_back(left[i] * right[i]);
  }
  return matrices;
}

GMANMatrix4 blend(GMANMatrix4 const& from, GMANMatrix4 const& to, RtFloat weight) {
  return to * weight + from * (RtFloat{1} - weight);
}

GMANTransform movingTransform(std::vector<RtFloat> times, GMANMatrix4 const& first, GMANMatrix4 const& second) {
  auto storage = GMANMovingMatrix(std::move(times));
  storage.get(0) = first;
  storage.get(1) = second;
  return GMANTransform(storage);
}

std::vector<GMANMatrix4> earlySamples() {
  return {kShift,
          kShift,
          blend(kShift, kStretch, RtFloat{0.25}),
          blend(kShift, kStretch, RtFloat{0.5}),
          blend(kShift, kStretch, RtFloat{0.75}),
          kStretch,
          kStretch,
          kStretch,
          kStretch,
          kStretch};
}

void testCopyOfOneMatrix() {
  auto const source = makeTransform(kShift * kStretch);
  auto const expected = std::vector<GMANMatrix4>(kProbeTimes.size(), kShift * kStretch);

  auto const constructed = GMANTransform(source);
  check(sameMatrices(sampled(constructed), expected), "a copy of a one-matrix transform holds its matrix");
  check(!constructed.isMoving(), "a copy of a one-matrix transform does not move");

  auto assigned = makeTransform(kWiden);
  assigned = source;
  check(sameMatrices(sampled(assigned), expected), "an assigned one-matrix transform holds its source's matrix");
  check(!assigned.isMoving(), "an assigned one-matrix transform does not move");
}

void testCopyOfMovingTransform() {
  auto const source = movingTransform(kEarlyTimes, kShift, kStretch);
  check(sameMatrices(sampled(source), earlySamples()), "a moving transform interpolates its two samples");

  auto const constructed = GMANTransform(source);
  check(sameMatrices(sampled(constructed), earlySamples()),
        "a copy of a moving transform interpolates to its source's matrices at and between the sample times");
  check(constructed.isMoving(), "a copy of a moving transform moves");

  auto assigned = makeTransform(kWiden);
  assigned = source;
  check(sameMatrices(sampled(assigned), earlySamples()),
        "an assigned moving transform interpolates to its source's matrices at and between the sample times");
  check(assigned.isMoving(), "an assigned moving transform moves");

  auto replaced = movingTransform(kLateTimes, kPlace, kWiden);
  replaced = source;
  check(sameMatrices(sampled(replaced), earlySamples()),
        "a moving transform assigned over a moving transform takes its source's samples");

  auto& alias = replaced;
  replaced = alias;
  check(sameMatrices(sampled(replaced), earlySamples()), "a transform assigned to itself keeps its samples");
}

void testStorageConstructorCopiesDeep() {
  auto storage = GMANMovingMatrix(kEarlyTimes);
  storage.get(0) = kShift;
  storage.get(1) = kStretch;
  auto const transform = GMANTransform(storage);
  storage.get(0) = kWiden;
  storage.get(1) = kPlace;
  check(sameMatrices(sampled(transform), earlySamples()), "a transform built from storage shares none with it");
}

void testConcatOnCopyLeavesSourceUnchanged() {
  auto const oneSource = makeTransform(kPlace);
  auto const movingSource = movingTransform(kEarlyTimes, kShift, kStretch);
  auto const oneBefore = sampled(oneSource);
  auto const movingBefore = sampled(movingSource);
  auto operand = movingTransform(kLateTimes, kPlace, kWiden);

  auto oneCopy = oneSource;
  oneCopy.concat(operand);
  check(sameMatrices(sampled(oneSource), oneBefore), "concat on a copy of a one-matrix transform leaves its source");
  check(sameMatrices(sampled(oneCopy), products(oneBefore, sampled(operand))),
        "concat on the copy of a one-matrix transform changes the copy");

  auto movingCopy = movingSource;
  movingCopy.concat(operand);
  check(sameMatrices(sampled(movingSource), movingBefore), "concat on a copy of a moving transform leaves its source");
  check(sameMatrices(sampled(movingCopy), products(movingBefore, sampled(operand))),
        "concat on the copy of a moving transform changes the copy");

  auto assigned = makeTransform(kWiden);
  assigned = movingSource;
  assigned.concat(operand);
  check(sameMatrices(sampled(movingSource), movingBefore), "concat on an assigned transform leaves its source");
}

void testConcatCase(std::string const& name, GMANTransform const& left, GMANTransform const& right, bool moving) {
  auto const leftBefore = sampled(left);
  auto const rightBefore = sampled(right);
  auto result = left;
  auto operand = right;
  result.concat(operand);
  check(sameMatrices(sampled(result), products(leftBefore, rightBefore)),
        name + ": the result is the product of the operands at every time");
  check(result.isMoving() == moving, name + ": the result moves exactly when an operand moves");
  check(sameMatrices(sampled(operand), rightBefore), name + ": the operand is unchanged");
  check(sameMatrices(sampled(left), leftBefore), name + ": the left transform is unchanged");
}

void testConcatCases() {
  auto const oneLeft = makeTransform(kShift * kStretch);
  auto const oneRight = makeTransform(kPlace * kWiden);
  auto const movingLeft = movingTransform(kEarlyTimes, kShift, kStretch);
  auto const movingRight = movingTransform(kLateTimes, kPlace, kWiden);

  testConcatCase("one by one", oneLeft, oneRight, false);
  testConcatCase("one by moving", oneLeft, movingRight, true);
  testConcatCase("moving by one", movingLeft, oneRight, true);
  testConcatCase("moving by moving", movingLeft, movingRight, true);
}

void testConcatKeepsOperandOrder() {
  auto leftThenRight = makeTransform(kShift);
  auto right = makeTransform(kStretch);
  leftThenRight.concat(right);
  auto rightThenLeft = makeTransform(kStretch);
  auto left = makeTransform(kShift);
  rightThenLeft.concat(left);
  check(sameMatrix(leftThenRight.interpolate(0), kShift * kStretch), "concat multiplies the receiver by the operand");
  check(sameMatrix(rightThenLeft.interpolate(0), kStretch * kShift), "concat multiplies in operand order");
  check(!sameMatrix(leftThenRight.interpolate(0), rightThenLeft.interpolate(0)),
        "the two operand orders yield different matrices");
}

} // namespace

int main() {
  testCopyOfOneMatrix();
  testCopyOfMovingTransform();
  testStorageConstructorCopiesDeep();
  testConcatOnCopyLeavesSourceUnchanged();
  testConcatCases();
  testConcatKeepsOperandOrder();

  return checkSummary("transformcopy holds");
}
