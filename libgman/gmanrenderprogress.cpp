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

#include <chrono>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "gmanlog.h"
#include "gmanoptions.h"
#include "gmanprogresspace.h"
#include "gmanrenderprogress.h"

namespace gman {

namespace {

constexpr std::int64_t kPercentWhole = 100;

// The pace of the loop that the latest RowProgress counts, kept here because the class's installed layout is fixed.
auto rowPace = ProgressPace();

int percentDone(int done, int total) {
  if (total <= 0) {
    return static_cast<int>(kPercentWhole);
  }
  return static_cast<int>(static_cast<std::int64_t>(done) * kPercentWhole / total);
}

// The time the items left take at the rate of those done; done is above 0.
std::chrono::seconds timeLeft(int done, int total, std::chrono::seconds elapsed) {
  return std::chrono::seconds{elapsed.count() * (total - done) / done};
}

} // namespace

bool progressRequested(GMANOptions const& options) {
  auto const* const named = options.getNamedOption("statistics", "progress");
  if (named == nullptr) {
    return false;
  }
  auto const* const integers = std::get_if<std::vector<int>>(named);
  return integers != nullptr && !integers->empty() && integers->front() != 0;
}

std::string formatDuration(std::chrono::seconds duration) {
  const auto split = std::chrono::hh_mm_ss(duration);
  if (split.hours().count() > 0) {
    return std::format("{}h{:02}m", split.hours().count(), split.minutes().count());
  }
  if (split.minutes().count() > 0) {
    return std::format("{}m{:02}s", split.minutes().count(), split.seconds().count());
  }
  return std::format("{}s", split.seconds().count());
}

std::string progressLine(std::string_view name, std::string_view noun, int done, int total,
                         std::chrono::seconds elapsed) {
  const auto head = std::format("{}: {}% ({}/{} {}), {} elapsed", name, percentDone(done, total), done, total, noun,
                                formatDuration(elapsed));
  if (done <= 0 || done >= total) {
    return head;
  }
  return std::format("{}, ~{} left", head, formatDuration(timeLeft(done, total, elapsed)));
}

bool ProgressPace::passesStride(int percent, Clock::time_point now) {
  const auto passes = [&] { return percent / stride > lastPercent / stride; };
  while (!passes() && stride > 1 && now - lastPass >= kStridePatience) {
    stride /= kStrideRatio;
    lastPass += kStridePatience;
  }
  const auto passed = passes();
  if (passed) {
    lastPass = now;
  }
  lastPercent = percent;
  return passed;
}

bool ProgressPace::line(std::string_view text, bool wanted, std::optional<std::chrono::seconds> left,
                        Clock::time_point now) {
  const auto due = wanted && now - lastLine >= kProgressInterval && (!left || *left >= kLeastTimeLeft);
  if (!due && !logEnabled(LOGLVL_DEBUG)) {
    return false;
  }
  lastLine = now;
  logWrite(LOGLVL_VERBOSE, text);
  return true;
}

void ProgressPace::closingLine(std::string_view text, Clock::time_point now) const {
  if (now - start >= kProgressInterval || logEnabled(LOGLVL_DEBUG)) {
    logWrite(LOGLVL_VERBOSE, text);
  }
}

void ProgressPace::counted(std::string_view name, std::string_view noun, int done, int total, Clock::time_point now) {
  const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - start);
  const auto text = progressLine(name, noun, done, total, elapsed);
  if (done >= total) {
    closingLine(text, now);
    return;
  }
  const auto passed = passesStride(percentDone(done, total), now);
  line(text, passed, timeLeft(done, total, elapsed), now);
}

RowProgress::RowProgress(std::string name, std::string noun, int total)
    : name(std::move(name)), noun(std::move(noun)), total(total), start(std::chrono::steady_clock::now()) {
  rowPace = ProgressPace(start);
}

void RowProgress::operator()(int done) {
  const auto percent = percentDone(done, total);
  if (percent <= lastPercent) {
    return;
  }
  lastPercent = percent;
  rowPace.counted(name, noun, done, total);
}

} // namespace gman
