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
 * RiWorldBegin refuses a Display whose mode needs depth ("z", "az" and
 * "rgbaz") with RIE_UNIMPLEMENT at RIE_ERROR before any frame renders. The
 * world then holds no output: RiWorldEnd reports RIE_ILLSTATE, "No display
 * output to render into.", and no file exists at the Display's path. An
 * "rgba" frame on the same scene renders and writes its file. The test
 * drives the impl directly, as invaliddisplaymode_test.cpp does.
 */

#include <cstdio>
#include <string>
#include <vector>

#include "check.h"
#include "gmanerror.h"
#include "gmanrendermanimpl.h"
#include "ri.h"

namespace {

struct Raised {
  bool raised = false;
  RtInt code = 0;
  RtInt severity = 0;
  std::string message;
};

template <typename Request> Raised raisedBy(Request request) {
  try {
    request();
  } catch (GMANError const& error) {
    return {true, error.getCode(), error.getSeverity(), error.getMessage()};
  }
  return {};
}

bool fileExists(std::string const& path) {
  auto* const file = std::fopen(path.c_str(), "rb");
  if (file == nullptr) {
    return false;
  }
  std::fclose(file);
  return true;
}

void checkRefusedMode(RtToken mode) {
  const auto label = std::string(mode);
  const auto path = "depthdisplaymode_" + label + ".tif";
  std::remove(path.c_str());

  auto impl = GMANRenderManImpl();
  impl.RiBegin(RI_NULL);
  impl.RiFormat(8, 8, 1);
  auto name = std::vector<char>(path.c_str(), path.c_str() + path.size() + 1);
  impl.RiDisplayV(name.data(), "file", mode, 0, nullptr, nullptr);

  const auto worldBegin = raisedBy([&impl] { impl.RiWorldBegin(); });
  check(worldBegin.raised, label + ": RiWorldBegin raises");
  check(worldBegin.code == RIE_UNIMPLEMENT, label + ": the code is RIE_UNIMPLEMENT");
  check(worldBegin.severity == RIE_ERROR, label + ": the severity is RIE_ERROR");

  const auto worldEnd = raisedBy([&impl] { impl.RiWorldEnd(); });
  check(worldEnd.raised, label + ": RiWorldEnd raises");
  check(worldEnd.code == RIE_ILLSTATE, label + ": RiWorldEnd's code is RIE_ILLSTATE");
  check(worldEnd.message == "No display output to render into.",
        label + ": RiWorldEnd's message is exactly \"No display output to render into.\"");
  check(!fileExists(path), label + ": no file exists at the Display's path");
  impl.RiEnd();
}

void checkRGBAFrame() {
  const auto path = std::string("depthdisplaymode_rgba.tif");
  std::remove(path.c_str());

  auto impl = GMANRenderManImpl();
  impl.RiBegin(RI_NULL);
  impl.RiFormat(8, 8, 1);
  auto name = std::vector<char>(path.c_str(), path.c_str() + path.size() + 1);
  impl.RiDisplayV(name.data(), "file", "rgba", 0, nullptr, nullptr);

  check(!raisedBy([&impl] { impl.RiWorldBegin(); }).raised, "rgba: RiWorldBegin raises nothing");
  const auto worldEnd = raisedBy([&impl] { impl.RiWorldEnd(); });
  check(!worldEnd.raised, "rgba: RiWorldEnd raises nothing");
  check(fileExists(path), "rgba: the frame writes its file");
  impl.RiEnd();
}

} // namespace

int main() {
  checkRefusedMode("z");
  checkRefusedMode("az");
  checkRefusedMode("rgbaz");
  checkRGBAFrame();

  return checkSummary("depthdisplaymode holds");
}
