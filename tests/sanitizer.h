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
 * Detection of the builds in which a test's replacement operator new cannot
 * see a library's allocations, for tests that count them. Under
 * AddressSanitizer the sanitizer's allocator interposes. A Windows DLL
 * allocates through its own C runtime; CMake defines GMAN_ALLOCATOR_NOT_SHARED
 * for the tests that count allocations there. A counting check in either build
 * is skipped, with its reason printed, and never reported as a false pass.
 *
 * GMAN_ADDRESS_SANITIZED is 1 in an ASan build and 0 otherwise.
 * GMAN_ALLOCATION_COUNTS_SKIPPED is 1 where counting checks skip.
 */

#pragma once

#include <cstdio>
#include <string>

#include "check.h"

#if defined(__SANITIZE_ADDRESS__)
#define GMAN_ADDRESS_SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define GMAN_ADDRESS_SANITIZED 1
#endif
#endif
#ifndef GMAN_ADDRESS_SANITIZED
#define GMAN_ADDRESS_SANITIZED 0
#endif

#if GMAN_ADDRESS_SANITIZED || defined(GMAN_ALLOCATOR_NOT_SHARED)
#define GMAN_ALLOCATION_COUNTS_SKIPPED 1
#else
#define GMAN_ALLOCATION_COUNTS_SKIPPED 0
#endif

inline void skipAllocationCount(std::string const& what) {
#if GMAN_ADDRESS_SANITIZED
  std::printf("skip: %s (ASan-built)\n", what.c_str());
#else
  std::printf("skip: %s (a DLL allocates through its own C runtime)\n", what.c_str());
#endif
}

// check(holds, what) where a replacement operator new sees the library's
// allocations, a skip line elsewhere. The caller computes `holds` either way.
inline void checkAllocationCount(bool holds, std::string const& what) {
#if GMAN_ALLOCATION_COUNTS_SKIPPED
  (void)holds;
  skipAllocationCount(what);
#else
  check(holds, what);
#endif
}
