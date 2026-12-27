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
 * What a test reads of a gman run: its two streams apart, as lines, and the line that names an image written.
 */

#pragma once

#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "rungman.h"

// The lines of text, without their line endings.
inline std::vector<std::string> linesOf(std::string const& text) {
  auto lines = std::vector<std::string>{};
  auto in = std::istringstream{text};
  auto line = std::string{};
  while (std::getline(in, line)) {
    if (line.ends_with('\r')) {
      line.pop_back();
    }
    lines.push_back(line);
  }
  return lines;
}

struct GMANStreams {
  int exitStatus = -1;
  std::vector<std::string> out;
  std::vector<std::string> err;
};

// Runs gman once for its stdout and once for its stderr. exitStatus is -1 when the two runs disagree.
inline GMANStreams runApart(std::string const& gman, std::vector<std::string> const& arguments,
                            std::string const& workingDirectory = {}) {
  auto options = GMANRunOptions();
  options.workingDirectory = workingDirectory;
  options.capture = GMANRunOptions::Capture::stdoutOnly;
  const auto out = runGman(gman, arguments, options);
  options.capture = GMANRunOptions::Capture::stderrOnly;
  const auto err = runGman(gman, arguments, options);
  auto streams = GMANStreams{-1, linesOf(out.output), linesOf(err.output)};
  if (out.exitStatus == err.exitStatus) {
    streams.exitStatus = out.exitStatus;
  }
  return streams;
}

// The seconds of a line that reads "wrote <image> (<renderer>, <seconds> s)", where <seconds> is digits, a point and
// one digit; empty for any other line.
inline std::optional<float> imageSeconds(std::string const& line, std::string const& image,
                                         std::string const& renderer) {
  const auto head = "wrote " + image + " (" + renderer + ", ";
  const auto tail = std::string{" s)"};
  if (!line.starts_with(head) || !line.ends_with(tail) || line.size() <= head.size() + tail.size()) {
    return std::nullopt;
  }
  const auto seconds = line.substr(head.size(), line.size() - head.size() - tail.size());
  constexpr auto kDigits = "0123456789";
  const auto point = seconds.find_first_not_of(kDigits);
  const auto oneDecimal = point != 0 && point != std::string::npos && point + 2 == seconds.size() &&
                          seconds[point] == '.' && seconds.find_first_not_of(kDigits, point + 1) == std::string::npos;
  if (!oneDecimal) {
    return std::nullopt;
  }
  return std::stof(seconds);
}

// True when lines is one line naming image and renderer, and nothing else.
inline bool isImageLineAlone(std::vector<std::string> const& lines, std::string const& image,
                             std::string const& renderer) {
  return lines.size() == 1 && imageSeconds(lines.front(), image, renderer).has_value();
}
