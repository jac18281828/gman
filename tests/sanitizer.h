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
 * AddressSanitizer detection for tests that count allocations. Under ASan the
 * sanitizer's allocator interposes, so a test's replacement operator new never
 * sees the library's own allocations; such a check is skipped, not reported as
 * a false pass.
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

inline void skipAddressSanitized(std::string const& what) { std::printf("skip: %s (ASan-built)\n", what.c_str()); }

// check(holds, what) in a plain build, a skip line in an ASan build. The
// caller computes `holds` either way.
inline void checkUnlessAddressSanitized(bool holds, std::string const& what) {
#if GMAN_ADDRESS_SANITIZED
  (void)holds;
  skipAddressSanitized(what);
#else
  check(holds, what);
#endif
}
