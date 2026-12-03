/* SPDX-License-Identifier: LGPL-2.1-or-later */

/*---------------------------------------------------------
  Copyright (C) Lionel Joseph Lacour 2000, 2001
  November 2000  First release
  ---------------------------------------------------------
  A wrapper class for GMANMatrix4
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
  This class make possible, concatenation of moving transforms.
  It can handle any number of time samples, and times can be different in
  each Motion Block.
  It also perfectly concatenate on any transform as well.

  So you can have:

  --- any number of transforms here ---
  MotionBlock 3   0.1 0.2 0.3
  transforms
  EndBlock

  MotionBlock 8   25 27 28 32 56 75 88 99
  transforms
  EndBlock
  --- again some transforms here ---

  (again some Motion Block ...)

  an object.
  This object then will have a transform that handle all this!


 . When you want to render an object, retrieve its transform,
  and then call:

  interpolate( any time )

  and you will get the right GMANMatrix4, that's all:)


  -------------------------------------------------------------
  PS: I use matrix interpolation. I think it's a better choice
  although rotations may look like lines, without enough time samples.
  Anyway, this is not a problem, since samples are not limited.
*/

#include <cstddef>
#include <utility>
#include <vector>

#include "gmanlog.h"
#include "gmanmatrix4.h"
#include "gmanowned.h"
#include "gmanpoint.h"
#include "gmantransform.h"
#include "gmanvector4.h"
#include "ri.h"

// MATRIX STORAGE
GMANMatrixStorage::~GMANMatrixStorage() = default;

// ONE MATRIX
GMANOneMatrix::GMANOneMatrix(GMANMatrix4 const& m) { mx = m; }
GMANMatrix4 GMANOneMatrix::interpolate(RtFloat /*tm*/) { return mx; }
RtInt GMANOneMatrix::getSamplesQuantity() { return 1; }

// MOVING MATRIX
GMANMovingMatrix::GMANMovingMatrix(std::vector<RtFloat> tms) : times(std::move(tms)), storage(times.size()) {}
GMANMatrix4& GMANMovingMatrix::get(RtInt nb) { return storage[nb]; }
GMANMatrix4 GMANMovingMatrix::interpolate(RtFloat time) {
  auto temp = GMANMatrix4();
  auto result = GMANMatrix4();
  if (time <= times[0]) {
    return (storage[0]);
  }
  if (time >= times[times.size() - 1]) {
    return (storage[times.size() - 1]);
  }

  std::size_t i;
  for (i = 1; i < times.size(); i++) {
    if (time <= times[i])
      break;
  }
  auto t1 = times[i - 1];
  auto t2 = times[i];
  auto n = ((time - t1) / (t2 - t1));
  temp = storage[i - 1];
  result = storage[i];
  return (result * (n) + temp * (1 - n));
}
RtInt GMANMovingMatrix::getSamplesQuantity() { return (RtInt)times.size(); }

RtFloat GMANMovingMatrix::getTime(RtInt t) { return times[t]; }

// GMAN TRANSFORM ---
RtVoid GMANTransform::copy(GMANTransform const& t) {
  auto* om = dynamic_cast<GMANOneMatrix*>(t.storage.get());
  auto* mm = dynamic_cast<GMANMovingMatrix*>(t.storage.get());
  if (om) {
    storage = gman::make<GMANOneMatrix>(*om);
  } else if (mm) {
    storage = gman::make<GMANMovingMatrix>(*mm);
  }
}
GMANTransform::GMANTransform() {
  auto a = GMANMatrix4();
  storage = gman::make<GMANOneMatrix>(a);
}

GMANTransform::GMANTransform(GMANMatrixStorage& m) {
  auto* om = dynamic_cast<GMANOneMatrix*>(&m);
  auto* mm = dynamic_cast<GMANMovingMatrix*>(&m);
  if (om) {
    storage = gman::make<GMANOneMatrix>(*om);
  } else if (mm) {
    storage = gman::make<GMANMovingMatrix>(*mm);
  }
}

GMANTransform::GMANTransform(GMANTransform const& t) { copy(t); }

GMANTransform::~GMANTransform() = default;
GMANTransform const& GMANTransform::operator=(GMANTransform const& t) {
  if (this != &t) {
    copy(t);
  }
  return *this;
}
GMANMatrix4 GMANTransform::interpolate(RtFloat tm) const { return storage->interpolate(tm); }
RtVoid GMANTransform::concat(GMANTransform& t) {
  RtInt a, b;
  auto m = GMANMatrix4();
  a = storage->getSamplesQuantity();
  b = t.storage->getSamplesQuantity();

  if (a == 1 && b == 1) { // =======
    // FIXME: Change transform in place instead of replacing
    m = interpolate(0);
    m = m * t.storage->interpolate(0);
    storage = gman::make<GMANOneMatrix>(m);
  } else if (a == 1 && b > 1) { // =======
    auto* t1 = dynamic_cast<GMANMovingMatrix*>(t.storage.get());
    auto mm = gman::make<GMANMovingMatrix>(*t1);
    m = interpolate(0);
    for (auto i = 0; i < mm->getSamplesQuantity(); i++) {
      mm->get(i) = m * t1->get(i);
    }
    storage = std::move(mm);
  } else if (b == 1 && a > 1) { // =======
    auto* t1 = dynamic_cast<GMANMovingMatrix*>(storage.get());
    m = t.storage->interpolate(0);
    for (auto i = 0; i < t1->getSamplesQuantity(); i++) {
      t1->get(i) = t1->get(i) * m;
    }
  } else if (a > 1 && b > 1) { // =======
    GMANMovingMatrix *t1, *t2;
    t1 = dynamic_cast<GMANMovingMatrix*>(storage.get());
    t2 = dynamic_cast<GMANMovingMatrix*>(t.storage.get());

    auto tm = std::vector<RtFloat>();
    tm.reserve((std::size_t)t1->getSamplesQuantity() + (std::size_t)t2->getSamplesQuantity());
    for (auto i = 0; i < t1->getSamplesQuantity(); i++)
      tm.push_back(t1->getTime(i));
    for (auto i = 0; i < t2->getSamplesQuantity(); i++)
      tm.push_back(t2->getTime(i));

    auto mm = gman::make<GMANMovingMatrix>(tm);
    for (auto j = 0; j < mm->getSamplesQuantity(); j++) {
      mm->get(j) = t1->interpolate(mm->getTime(j)) * t2->interpolate(mm->getTime(j));
    }
    storage = std::move(mm);
  }
}

bool GMANTransform::isMoving() const {
  if (storage->getSamplesQuantity() == 1) {
    return false;
  } else
    return true;
}

GMANPoint GMANTransform::apply(const GMANPoint& p) const {
  static bool warned1 = false;
  if (isMoving() && !warned1) {
    debug("GMANTransform::apply is not frame sensitive");
    warned1 = true;
  }

  auto matrix = storage->interpolate(0.0);
  RtFloat src[] = {p.getX(), p.getY(), p.getZ()};
  RtFloat dest[3];
  matrix.p3m(1, src, dest);
  return GMANPoint(dest[0], dest[1], dest[2]);
}

GMANVector4 GMANTransform::apply(const GMANVector4& p) const {
  auto matrix = storage->interpolate(0.0);
  RtFloat src[] = {p.getX(), p.getY(), p.getZ(), p.getW()};
  RtFloat dest[4];
  matrix.p4m(1, src, dest);
  return GMANVector4(dest[0], dest[1], dest[2], dest[3]);
}
