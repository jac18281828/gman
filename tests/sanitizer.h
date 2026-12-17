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
 * Detection of the builds in which a replacement operator new in a test
 * executable is not called for a library's allocations, for the tests whose
 * checks compare allocation counts. Under AddressSanitizer the sanitizer's
 * allocator interposes. A Windows DLL allocates through a C runtime that
 * differs from the test executable's; CMake defines GMAN_ALLOCATOR_NOT_SHARED
 * for those tests there. In either build checkAllocationCount prints a skip
 * line with its reason and reports no pass.
 *
 * GMAN_ADDRESS_SANITIZED is 1 in an ASan build and 0 otherwise.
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

// Runs check(holds, what) where the test's replacement operator new is called
// for the library's allocations and prints a skip line elsewhere. The caller
// computes `holds` in every build.
inline void checkAllocationCount(bool holds, std::string const& what) {
#if GMAN_ADDRESS_SANITIZED
  (void)holds;
  std::printf("skip: %s (ASan-built)\n", what.c_str());
#elif defined(GMAN_ALLOCATOR_NOT_SHARED)
  (void)holds;
  std::printf("skip: %s (a DLL and the test executable use different C runtimes)\n", what.c_str());
#else
  check(holds, what);
#endif
}
