/* SPDX-License-Identifier: LGPL-2.1-or-later */

/* This is part of GMAN, a RenderMan-compatible renderer.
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

#pragma once

#include <chrono>
#include <string>
#include <string_view>

#include "gman/export.h"
#include "gmanoptions.h"

namespace gman {

GMAN_EXPORT bool progressRequested(GMANOptions const& options);

GMAN_EXPORT std::string formatDuration(std::chrono::seconds duration);

std::string progressLine(std::string_view name, std::string_view noun, int done, int total,
                         std::chrono::seconds elapsed);

// Reports one loop's progress on stderr, at every log level: the caller asks progressRequested first. A loop that ends
// within 2 seconds writes nothing. A longer one writes a line as the percent done passes a multiple of 25, at least 2
// seconds after the start and the line before and with a second or more left, then a line at 100%. After 10 seconds
// without passing a multiple, the multiples are of 5, and later of 1. LOGLVL_DEBUG writes a line at each new whole
// percent. One RowProgress counts at a time.
class GMAN_EXPORT RowProgress {
public:
  RowProgress(std::string name, std::string noun, int total);

  void operator()(int done);

private:
  std::string name;
  std::string noun;
  int total;
  int lastPercent = 0;
  std::chrono::steady_clock::time_point start;
};

} // namespace gman
