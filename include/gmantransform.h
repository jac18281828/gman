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
#pragma once

#include <vector>

#include "gman/export.h"
#include "gmanmatrix4.h"
#include "gmanowned.h"
#include "gmanpoint.h"
#include "gmanreal.h"
#include "gmanvector4.h"

class GMANMatrixStorage {
public:
  virtual ~GMANMatrixStorage();

  virtual GMANMatrix4 interpolate(gman::Real tm) = 0;
  virtual int getSamplesQuantity() = 0;
};

class GMANOneMatrix : public GMANMatrixStorage {
private:
  GMANMatrix4 mx;

public:
  GMANOneMatrix(GMANMatrix4 const& m);

  GMANMatrix4 interpolate(gman::Real tm);
  int getSamplesQuantity();
};

class GMANMovingMatrix : public GMANMatrixStorage {
private:
  std::vector<gman::Real> times;
  std::vector<GMANMatrix4> storage;

public:
  explicit GMANMovingMatrix(std::vector<gman::Real> tms);

  GMANMatrix4 interpolate(gman::Real tm);
  int getSamplesQuantity();
  GMANMatrix4& get(int nb);
  gman::Real getTime(int n);
};

class GMAN_EXPORT GMANTransform {
private:
  gman::Owned<GMANMatrixStorage> storage;

  void copy(GMANTransform const& t);

public:
  GMANTransform();
  GMANTransform(GMANMatrixStorage& m);
  GMANTransform(GMANTransform const& t);
  ~GMANTransform();
  GMANTransform const& operator=(GMANTransform const& t);

  GMANMatrix4 interpolate(gman::Real tm) const;
  void concat(GMANTransform& t);
  bool isMoving() const;

  GMANPoint apply(const GMANPoint& p) const;
  // Homogeneous overload: carries w through unnormalized, for callers
  // (e.g. normal transforms) that need the raw matrix product rather
  // than a perspective-divided point.
  GMANVector4 apply(const GMANVector4& p) const;
};
