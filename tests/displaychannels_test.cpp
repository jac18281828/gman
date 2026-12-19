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

/*
 * gman::displayChannels names the samples of a pixel's four -- R, G, B,
 * coverage -- that each display mode writes: "rgb" the first three, "rgba"
 * all four and "a" the coverage alone. "z", "az" and "rgbaz" need depth,
 * which no driver writes, so each throws GMANError at RIE_ERROR with
 * RIE_UNIMPLEMENT and a message naming the mode's RIB token.
 */

#include <cstddef>
#include <string>

#include "check.h"
#include "gmanerror.h"
#include "gmanoutput.h"
#include "ri.h"

namespace {

void checkChannels(char const* label, GMANOutput::DisplayMode mode, std::size_t first, std::size_t count) {
  const auto channels = gman::displayChannels(mode);
  check(channels.first == first && channels.count == count,
        std::string(label) + ": channels " + std::to_string(channels.first) + " for " + std::to_string(channels.count) +
            " (expected " + std::to_string(first) + " for " + std::to_string(count) + ")");
}

void checkRefusal(char const* token, GMANOutput::DisplayMode mode) {
  const auto label = std::string(token);
  auto threw = false;
  auto code = RtInt{0};
  auto severity = RtInt{0};
  auto message = std::string();
  try {
    gman::displayChannels(mode);
  } catch (GMANError const& error) {
    threw = true;
    code = error.getCode();
    severity = error.getSeverity();
    message = error.getMessage();
  }
  check(threw, label + ": throws");
  check(code == RIE_UNIMPLEMENT, label + ": carries RIE_UNIMPLEMENT");
  check(severity == RIE_ERROR, label + ": carries RIE_ERROR");
  const auto expected = "Display mode \"" + label + "\" needs depth, which no driver writes";
  check(message == expected, label + ": message reads \"" + expected + "\" (got \"" + message + "\")");
}

} // namespace

int main() {
  checkChannels("rgb", GMANOutput::RGB, 0, 3);
  checkChannels("rgba", GMANOutput::RGBA, 0, 4);
  checkChannels("a", GMANOutput::A, 3, 1);
  checkRefusal("z", GMANOutput::Z);
  checkRefusal("az", GMANOutput::AZ);
  checkRefusal("rgbaz", GMANOutput::RGBAZ);

  return checkSummary("displaychannels holds");
}
