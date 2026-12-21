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
 * RiCoordinateSystem, driven through a
 * GMANRenderManImpl. RiCoordinateSystem records the current transformation at
 * shutter time 0 under its name in the options' table and replaces the table
 * with a new one, so a pointer read earlier keeps the earlier matrix. A name
 * outlives AttributeEnd, TransformEnd and SolidEnd, ends with its frame at
 * FrameEnd, and ends with its world at RiWorldEnd, which restores the table
 * RiWorldBegin found whether the frame rendered or not. A null or empty name,
 * and each name a shader already reads as a built-in space, reaches the error
 * handler once as RIE_BADTOKEN at RIE_WARNING and changes nothing.
 */

#include <array>
#include <cstddef>
#include <cstdio>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "check.h"
#include "gmancoordinatesystems.h"
#include "gmanerror.h"
#include "gmanmatrix4.h"
#include "gmanrendermanimpl.h"
#include "ri.h"

namespace {

constexpr std::array<std::string_view, 8> kReservedNames = {"current", "camera", "world",  "object",
                                                            "shader",  "screen", "raster", "NDC"};

struct RecordedError {
  RtInt code;
  RtInt severity;
  std::string message;
};

std::vector<RecordedError> recorded;

RtVoid recordingErrorHandler(RtInt code, RtInt severity, char const* message) {
  recorded.push_back({code, severity, message});
}

class TableReadingRenderMan : public GMANRenderManImpl {
public:
  GMANMatrix4 current() { return getTransform().interpolate(0.0); }

  std::shared_ptr<gman::CoordinateSystems const> table() { return getOptions().getCoordinateSystems(); }

  std::optional<gman::CoordinateSystem> find(std::string_view name) {
    const auto held = table();
    if (!held) {
      return std::nullopt;
    }
    return held->find(name);
  }
};

class RecordingHandler {
public:
  explicit RecordingHandler(TableReadingRenderMan& renderMan) : renderMan(renderMan) {
    recorded.clear();
    renderMan.RiErrorHandler(recordingErrorHandler);
  }
  ~RecordingHandler() { renderMan.RiErrorHandler(RiErrorPrint); }

private:
  TableReadingRenderMan& renderMan;
};

struct Observation {
  std::vector<RecordedError> reports;
  bool threw = false;
  RtInt thrownCode = 0;
  RtInt thrownSeverity = 0;
};

template <typename Request> Observation observe(TableReadingRenderMan& renderMan, Request&& request) {
  const auto handler = RecordingHandler(renderMan);
  auto observation = Observation();
  try {
    request(renderMan);
  } catch (GMANError const& error) {
    observation.threw = true;
    observation.thrownCode = error.getCode();
    observation.thrownSeverity = error.getSeverity();
  } catch (...) {
    observation.threw = true;
  }
  observation.reports = recorded;
  return observation;
}

bool sameMatrix(GMANMatrix4 const& a, GMANMatrix4 const& b) {
  for (auto i = std::size_t{0}; i < 4; ++i) {
    for (auto j = std::size_t{0}; j < 4; ++j) {
      if (a[i][j] != b[i][j]) {
        return false;
      }
    }
  }
  return true;
}

bool holds(TableReadingRenderMan& renderMan, std::string_view name, GMANMatrix4 const& toCamera) {
  const auto system = renderMan.find(name);
  return system && sameMatrix(system->toCamera, toCamera);
}

bool lacks(TableReadingRenderMan& renderMan, std::string_view name) { return !renderMan.find(name).has_value(); }

bool contains(std::string const& text, std::string_view part) { return text.find(part) != std::string::npos; }

void leaveWorld(TableReadingRenderMan& renderMan) {
  try {
    renderMan.RiWorldEnd();
  } catch (GMANError const&) {
  }
}

void testRecordsTheTransformationAtTimeZero() {
  auto renderMan = TableReadingRenderMan();
  renderMan.RiTranslate(1.0f, 2.0f, 3.0f);
  renderMan.RiRotate(30.0f, 0.0f, 1.0f, 0.0f);
  const auto first = renderMan.current();
  check(renderMan.table() == nullptr, "plumbing: a context starts with no table");
  renderMan.RiCoordinateSystem("mark");
  check(holds(renderMan, "mark", first), "RiCoordinateSystem records the transformation exactly");
  const auto system = renderMan.find("mark");
  check(system && system->fromCamera.has_value(), "the recorded system carries its inverse");

  const auto earlier = renderMan.table();
  renderMan.RiScale(2.0f, 3.0f, 4.0f);
  const auto second = renderMan.current();
  check(!sameMatrix(first, second), "plumbing: the transformation changed");
  renderMan.RiCoordinateSystem("mark");
  check(holds(renderMan, "mark", second), "a second call under the same name replaces it");
  check(renderMan.table() != earlier, "a declaration replaces the table pointer");
  const auto kept = earlier->find("mark");
  check(kept && sameMatrix(kept->toCamera, first),
        "a table pointer read before the second call keeps the first matrix");
}

void testNamesOutliveAttributeTransformAndSolidBlocks() {
  auto renderMan = TableReadingRenderMan();
  renderMan.RiWorldBegin();

  renderMan.RiAttributeBegin();
  renderMan.RiTranslate(1.0f, 0.0f, 0.0f);
  const auto inAttribute = renderMan.current();
  renderMan.RiCoordinateSystem("attribute");
  renderMan.RiAttributeEnd();
  check(holds(renderMan, "attribute", inAttribute), "a name declared in AttributeBegin survives AttributeEnd");

  renderMan.RiTransformBegin();
  renderMan.RiTranslate(0.0f, 2.0f, 0.0f);
  const auto inTransform = renderMan.current();
  renderMan.RiCoordinateSystem("transform");
  renderMan.RiTransformEnd();
  check(holds(renderMan, "transform", inTransform), "a name declared in TransformBegin survives TransformEnd");

  renderMan.RiSolidBegin(RI_PRIMITIVE);
  renderMan.RiTranslate(0.0f, 0.0f, 3.0f);
  const auto inSolid = renderMan.current();
  renderMan.RiCoordinateSystem("solid");
  renderMan.RiSolidEnd();
  check(holds(renderMan, "solid", inSolid), "a name declared in SolidBegin survives SolidEnd");
  check(holds(renderMan, "attribute", inAttribute) && holds(renderMan, "transform", inTransform),
        "the earlier names remain beside the later ones");
  leaveWorld(renderMan);
}

void testFrameEndDropsItsNames() {
  auto renderMan = TableReadingRenderMan();
  renderMan.RiTranslate(1.0f, 0.0f, 0.0f);
  const auto outside = renderMan.current();
  renderMan.RiCoordinateSystem("outside");
  const auto before = renderMan.table();

  renderMan.RiFrameBegin(1);
  check(holds(renderMan, "outside", outside), "a frame sees a name declared before it");
  renderMan.RiTranslate(0.0f, 1.0f, 0.0f);
  renderMan.RiCoordinateSystem("inside");
  check(!lacks(renderMan, "inside"), "plumbing: the frame holds its own name");
  renderMan.RiFrameEnd();

  check(lacks(renderMan, "inside"), "a name declared in FrameBegin is gone after FrameEnd");
  check(holds(renderMan, "outside", outside), "a name declared before FrameBegin remains after FrameEnd");
  check(renderMan.table() == before, "FrameEnd restores the table pointer it found");
}

void testWorldEndDropsItsNames() {
  auto renderMan = TableReadingRenderMan();
  renderMan.RiTranslate(0.0f, 0.0f, 5.0f);
  const auto beforeWorld = renderMan.current();
  renderMan.RiCoordinateSystem("before");
  const auto held = renderMan.table();

  renderMan.RiWorldBegin();
  renderMan.RiTranslate(1.0f, 0.0f, 0.0f);
  renderMan.RiCoordinateSystem("inside");
  check(!lacks(renderMan, "inside") && holds(renderMan, "before", beforeWorld),
        "plumbing: the world holds a name of its own beside the earlier one");
  const auto observation = observe(renderMan, [](auto& impl) { impl.RiWorldEnd(); });
  check(observation.threw && observation.thrownCode == RIE_NOTSTARTED,
        "plumbing: with no renderer RiWorldEnd reports RIE_NOTSTARTED");
  check(lacks(renderMan, "inside"), "a name declared in WorldBegin is gone after RiWorldEnd with no renderer");
  check(holds(renderMan, "before", beforeWorld), "a name declared before RiWorldBegin remains after RiWorldEnd");
  check(renderMan.table() == held, "RiWorldEnd restores the table pointer RiWorldBegin found");
}

void testWorldEndDropsItsNamesWithARenderer() {
  auto renderMan = TableReadingRenderMan();
  renderMan.RiBegin(RI_NULL);
  renderMan.RiTranslate(0.0f, 0.0f, 5.0f);
  const auto beforeWorld = renderMan.current();
  renderMan.RiCoordinateSystem("before");
  const auto held = renderMan.table();

  renderMan.RiWorldBegin();
  renderMan.RiCoordinateSystem("inside");
  const auto noOutput = observe(renderMan, [](auto& impl) { impl.RiWorldEnd(); });
  check(noOutput.threw && noOutput.thrownCode == RIE_ILLSTATE,
        "plumbing: a frame with no Display reports RIE_ILLSTATE at RiWorldEnd");
  check(lacks(renderMan, "inside"), "a name declared in WorldBegin is gone after a RiWorldEnd with no Display");
  check(holds(renderMan, "before", beforeWorld) && renderMan.table() == held,
        "a name declared before RiWorldBegin remains after a RiWorldEnd with no Display");

  const auto path = std::string("coordinatesystemrequests_frame.tif");
  std::remove(path.c_str());
  auto name = std::vector<char>(path.c_str(), path.c_str() + path.size() + 1);
  renderMan.RiFormat(8, 8, 1);
  renderMan.RiDisplayV(name.data(), "file", "rgba", 0, nullptr, nullptr);
  renderMan.RiWorldBegin();
  renderMan.RiCoordinateSystem("rendered");
  const auto rendered = observe(renderMan, [](auto& impl) { impl.RiWorldEnd(); });
  check(!rendered.threw, "plumbing: the frame renders and RiWorldEnd raises nothing");
  check(lacks(renderMan, "rendered"), "a name declared in WorldBegin is gone after a RiWorldEnd that rendered");
  check(holds(renderMan, "before", beforeWorld) && renderMan.table() == held,
        "a name declared before RiWorldBegin remains after a RiWorldEnd that rendered");
  renderMan.RiEnd();
  std::remove(path.c_str());
}

void testUnnamableNamesAreWarnedAndIgnored() {
  auto renderMan = TableReadingRenderMan();
  renderMan.RiTranslate(1.0f, 2.0f, 3.0f);
  renderMan.RiCoordinateSystem("kept");
  const auto held = renderMan.table();

  auto names = std::vector<std::string>(kReservedNames.begin(), kReservedNames.end());
  names.push_back("");
  for (auto const& name : names) {
    const auto label = std::format("\"{}\"", name);
    const auto observation = observe(renderMan, [&name](auto& impl) { impl.RiCoordinateSystem(name.c_str()); });
    check(!observation.threw, label + ": throws nothing");
    check(observation.reports.size() == 1, label + ": one report reaches the handler");
    if (observation.reports.size() == 1) {
      const auto& report = observation.reports.front();
      check(report.code == RIE_BADTOKEN && report.severity == RIE_WARNING,
            label + ": the report is RIE_BADTOKEN at RIE_WARNING");
      check(contains(report.message, "CoordinateSystem"), label + ": the message names the request");
      check(name.empty() || contains(report.message, name), label + ": the message names the name");
    }
    check(renderMan.table() == held, label + ": the table pointer is unchanged");
  }

  const auto null = observe(renderMan, [](auto& impl) { impl.RiCoordinateSystem(nullptr); });
  check(!null.threw && null.reports.size() == 1, "a null token: one report and no throw");
  check(null.reports.size() == 1 && null.reports.front().code == RIE_BADTOKEN &&
            null.reports.front().severity == RIE_WARNING,
        "a null token: the report is RIE_BADTOKEN at RIE_WARNING");
  check(renderMan.table() == held, "a null token: the table pointer is unchanged");
  check(lacks(renderMan, "world") && lacks(renderMan, "") && holds(renderMan, "kept", renderMan.current()),
        "no reserved name reached the table");
}

} // namespace

int main() {
  testRecordsTheTransformationAtTimeZero();
  testNamesOutliveAttributeTransformAndSolidBlocks();
  testFrameEndDropsItsNames();
  testWorldEndDropsItsNames();
  testWorldEndDropsItsNamesWithARenderer();
  testUnnamableNamesAreWarnedAndIgnored();
  return checkSummary("coordinate system requests hold");
}
