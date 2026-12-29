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
#include <optional>
#include <string_view>

#include "gman/export.h"

namespace gman {

// The time a step runs before its first line, and the least time between two lines in progress.
inline constexpr std::chrono::seconds kProgressInterval{2};

// The least time left that a line in progress gives.
inline constexpr std::chrono::seconds kLeastTimeLeft{1};

// The percents between lines: the widest, and the factor by which each narrower stride divides it.
inline constexpr int kWidestStride = 25;
inline constexpr int kStrideRatio = 5;

// A stride that passes no multiple for this long narrows. At that pace the next stride's multiples come more than
// kProgressInterval apart.
inline constexpr auto kStridePatience = kStrideRatio * kProgressInterval;

// Writes the progress lines of one step, at every log level; LOGLVL_DEBUG writes every line it is given. Each member
// takes the time it is called at.
class GMAN_EXPORT ProgressPace {
public:
  using Clock = std::chrono::steady_clock;

  explicit ProgressPace(Clock::time_point start = Clock::now()) : start(start), lastLine(start), lastPass(start) {}

  // True when percent passes a multiple of the stride, which this first narrows as far as the time since the last
  // multiple passed asks.
  bool passesStride(int percent, Clock::time_point now = Clock::now());

  // Writes a line in progress when it is wanted, kProgressInterval after the start and the line before, with at least
  // kLeastTimeLeft left or no estimate of it. Returns whether it wrote; a line that is not written is dropped.
  bool line(std::string_view text, bool wanted, std::optional<std::chrono::seconds> left,
            Clock::time_point now = Clock::now());

  // Writes the line that ends a step of kProgressInterval or longer.
  void closingLine(std::string_view text, Clock::time_point now = Clock::now()) const;

  // Writes the line due when done of total are finished: a line in progress, or at total the closing line.
  void counted(std::string_view name, std::string_view noun, int done, int total, Clock::time_point now = Clock::now());

private:
  Clock::time_point start;
  Clock::time_point lastLine;
  Clock::time_point lastPass;
  int lastPercent = 0;
  int stride = kWidestStride;
};

} // namespace gman
