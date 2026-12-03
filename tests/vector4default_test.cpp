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
 * A default-constructed Vector4 has w equal to 0, as its x, y and z are 0.
 * The test default-initialises the object in storage filled with 0xff bytes,
 * where an uninitialised w reads as NaN, so a constructor that loses w's
 * initialiser fails deterministically. Default-initialisation, with no
 * parentheses or braces, keeps a defaulted constructor from passing through
 * value-initialisation's zero fill.
 */

#include <cstddef>
#include <cstring>
#include <new>

#include "check.h"
#include "geometrycheck.h"
#include "gmanreal.h"
#include "gmanvector4.h"
#include "ri.h"

namespace {

using namespace geometrycheck;

template <typename T> void testDefaultConstructorZeroes() {
  alignas(gman::Vector4<T>) std::byte storage[sizeof(gman::Vector4<T>)];
  std::memset(storage, 0xff, sizeof(storage));
  auto* const v = new (storage) gman::Vector4<T>;
  expectExact(member<T>("Vector4", "Vector4() initialises w to 0"), v->getW(), 0);
  expectExact(member<T>("Vector4", "Vector4() initialises x to 0"), v->getX(), 0);
  expectExact(member<T>("Vector4", "Vector4() initialises y to 0"), v->getY(), 0);
  expectExact(member<T>("Vector4", "Vector4() initialises z to 0"), v->getZ(), 0);
  v->~Vector4();
}

} // namespace

int main() {
  testDefaultConstructorZeroes<RtFloat>();
  testDefaultConstructorZeroes<gman::PartnerReal>();
  return checkSummary("vector4default: all checks passed");
}
