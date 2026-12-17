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
 * gman::quantizedBitsPerSample is 8 for a Quantize max of 255 or below and 16
 * above it. Direct unit test against the header function.
 */

#include "check.h"
#include "gmanoutputnarrow.h"

namespace {

constexpr int kEightBits = 8;

constexpr int kSixteenBits = 16;

static_assert(gman::quantizedBitsPerSample(255) == kEightBits);
static_assert(gman::quantizedBitsPerSample(256) == kSixteenBits);

void checkEightBitMaxima() {
  check(gman::quantizedBitsPerSample(0) == kEightBits, "max 0 writes 8 bits");
  check(gman::quantizedBitsPerSample(1) == kEightBits, "max 1 writes 8 bits");
  check(gman::quantizedBitsPerSample(255) == kEightBits, "max 255 writes 8 bits");
}

void checkSixteenBitMaxima() {
  check(gman::quantizedBitsPerSample(256) == kSixteenBits, "max 256 writes 16 bits");
  check(gman::quantizedBitsPerSample(65535) == kSixteenBits, "max 65535 writes 16 bits");
}

} // namespace

int main() {
  checkEightBitMaxima();
  checkSixteenBitMaxima();

  return checkSummary("quantizedbits holds");
}
