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
 * Each world block is its own world: GMANRenderManImpl hands the renderer a
 * world holding the primitives of that block alone, however many
 * blocks the session holds. A primitive requested outside a world block
 * reports RIE_ILLSTATE at RIE_WARNING, throws nothing and joins no world.
 * Driven through a probe renderer plugin that records, per render() call,
 * how many primitives its world held. A world block
 * whose RiWorldBegin fails stays open: a primitive still adds to its world. A
 * world block whose render or save fails ends: a primitive after the failed
 * RiWorldEnd is ignored, and the next world block renders and saves.
 */

#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#include "check.h"
#include "gmanerror.h"
#include "gmanloadable.h"
#include "gmanmodule.h"
#include "gmanrendermanimpl.h"
#include "ri.h"

namespace {

std::string const ignoredMessage = "Sphere is outside WorldBegin and WorldEnd; the request is ignored.";

struct RecordedError {
  int code;
  int severity;
  std::string message;
};

std::vector<RecordedError> recorded;

void recordingErrorHandler(int code, int severity, char const* message) {
  recorded.push_back({code, severity, message});
}

struct Probe {
  int (*renderCount)() = nullptr;
  int (*primitiveCount)(int) = nullptr;
};

Probe openProbe() {
  auto* const handle = gman::openModule(gman::pluginFileName("worldprobe").c_str());
  auto probe = Probe();
  if (handle == nullptr) {
    return probe;
  }
  probe.renderCount = reinterpret_cast<int (*)()>(gman::findSymbol(handle, "GMANWorldProbeRenderCount"));
  probe.primitiveCount = reinterpret_cast<int (*)(int)>(gman::findSymbol(handle, "GMANWorldProbePrimitiveCount"));
  return probe;
}

bool complete(Probe const& probe) { return probe.renderCount != nullptr && probe.primitiveCount != nullptr; }

void beginSession(GMANRenderManImpl& renderMan, std::string displayName) {
  renderMan.RiBegin("worldprobe");
  renderMan.RiFormat(8, 8, 1.0f);
  renderMan.RiDisplayV(displayName.data(), RI_FILE, RI_RGBA, 0, nullptr, nullptr);
}

void sphere(GMANRenderManImpl& renderMan) { renderMan.RiSphereV(1.0f, -1.0f, 1.0f, 360.0f, 0, nullptr, nullptr); }

void worldBlockOfSpheres(GMANRenderManImpl& renderMan, int spheres) {
  renderMan.RiWorldBegin();
  for (auto i = 0; i < spheres; ++i) {
    sphere(renderMan);
  }
  renderMan.RiWorldEnd();
}

void testEachBlockIsItsOwnWorld() {
  auto renderMan = GMANRenderManImpl();
  beginSession(renderMan, "worldlifecycle_blocks.tif");
  const auto probe = openProbe();
  check(complete(probe), "the probe renderer exports its records");
  if (!complete(probe)) {
    return;
  }
  const auto first = probe.renderCount();

  renderMan.RiFrameBegin(1);
  worldBlockOfSpheres(renderMan, 2);
  renderMan.RiFrameEnd();
  check(probe.renderCount() == first + 1, "L1: a world block renders once");
  check(probe.primitiveCount(first) == 2, "L1: the world holds the two spheres of the block");

  renderMan.RiFrameBegin(2);
  worldBlockOfSpheres(renderMan, 1);
  renderMan.RiFrameEnd();
  check(probe.renderCount() == first + 2, "L2: a second world block renders once more");
  check(probe.primitiveCount(first + 1) == 1, "L2: the second block's world holds its one sphere, not three");

  renderMan.RiEnd();
}

void testPrimitivesOutsideAWorldAreIgnored() {
  auto renderMan = GMANRenderManImpl();
  beginSession(renderMan, "worldlifecycle_outside.tif");
  const auto probe = openProbe();
  check(complete(probe), "the probe renderer exports its records");
  if (!complete(probe)) {
    return;
  }
  const auto first = probe.renderCount();

  recorded.clear();
  renderMan.RiErrorHandler(recordingErrorHandler);
  auto threw = false;
  try {
    renderMan.RiObjectBegin();
    sphere(renderMan);
    renderMan.RiObjectEnd();

    worldBlockOfSpheres(renderMan, 1);

    RtFloat times[2] = {0.0f, 1.0f};
    renderMan.RiMotionBeginV(2, times);
    sphere(renderMan);
    sphere(renderMan);
    renderMan.RiMotionEnd();

    worldBlockOfSpheres(renderMan, 1);
  } catch (...) {
    threw = true;
  }
  renderMan.RiErrorHandler(RiErrorPrint);
  renderMan.RiEnd();

  check(!threw, "L3: a primitive outside a world block throws nothing");
  check(recorded.size() == 3, "L3: the handler sees exactly three reports, one per ignored sphere");
  auto expectedReports = true;
  for (auto const& error : recorded) {
    expectedReports = expectedReports && error.code == RIE_ILLSTATE && error.severity == RIE_WARNING &&
                      error.message == ignoredMessage;
  }
  check(expectedReports, "L3: each report is RIE_ILLSTATE at RIE_WARNING and says the request is ignored");
  check(probe.renderCount() == first + 2, "L3: each of the two world blocks renders once");
  check(probe.primitiveCount(first) == 1, "L3: the first block's world holds only its own sphere");
  check(probe.primitiveCount(first + 1) == 1, "L3: the next block's world holds only its own sphere");
}

void testFailedWorldBeginLeavesTheWorldOpen() {
  auto renderMan = GMANRenderManImpl();
  beginSession(renderMan, "worldlifecycle.nosuchext");

  auto worldBeginThrew = false;
  try {
    renderMan.RiWorldBegin();
  } catch (GMANError const&) {
    worldBeginThrew = true;
  }
  check(worldBeginThrew, "L4: RiWorldBegin throws for an unrecognized file extension");

  auto sphereThrew = false;
  try {
    sphere(renderMan);
  } catch (GMANError const&) {
    sphereThrew = true;
  }
  check(!sphereThrew, "L4: a primitive adds to the world a failed RiWorldBegin opened");

  renderMan.RiEnd();
}

void testFailedSaveLeavesTheWorldBlock() {
  auto renderMan = GMANRenderManImpl();
  beginSession(renderMan, "worldlifecycle_missing_directory/failed.tif");
  const auto probe = openProbe();
  check(complete(probe), "the probe renderer exports its records");
  if (!complete(probe)) {
    return;
  }
  const auto first = probe.renderCount();

  renderMan.RiWorldBegin();
  sphere(renderMan);
  auto worldEndThrew = false;
  try {
    renderMan.RiWorldEnd();
  } catch (GMANError const&) {
    worldEndThrew = true;
  }
  check(worldEndThrew, "L5: RiWorldEnd reports a Display file that cannot be saved");
  check(probe.renderCount() == first + 1, "L5: the world rendered before the save failed");

  recorded.clear();
  renderMan.RiErrorHandler(recordingErrorHandler);
  auto sphereThrew = false;
  try {
    sphere(renderMan);
  } catch (...) {
    sphereThrew = true;
  }
  renderMan.RiErrorHandler(RiErrorPrint);
  check(!sphereThrew, "L5: a primitive after the failed RiWorldEnd throws nothing");
  check(recorded.size() == 1 && recorded[0].code == RIE_ILLSTATE && recorded[0].severity == RIE_WARNING &&
            recorded[0].message == ignoredMessage,
        "L5: the primitive is ignored with RIE_ILLSTATE at RIE_WARNING");

  const auto savedName = std::string("worldlifecycle_recovered.tif");
  std::remove(savedName.c_str());
  auto name = savedName;
  renderMan.RiDisplayV(name.data(), RI_FILE, RI_RGBA, 0, nullptr, nullptr);
  worldBlockOfSpheres(renderMan, 2);
  check(probe.renderCount() == first + 2, "L5: the next world block renders");
  check(probe.primitiveCount(first + 1) == 2,
        "L5: the next world holds its two spheres and nothing the failed block left");
  check(std::ifstream(savedName).good(), "L5: the next world block saves its file");

  renderMan.RiEnd();
}

} // namespace

int main() {
  testEachBlockIsItsOwnWorld();
  testPrimitivesOutsideAWorldAreIgnored();
  testFailedWorldBeginLeavesTheWorldOpen();
  testFailedSaveLeavesTheWorldBlock();

  return checkSummary("each world block renders its own world and a primitive outside one is ignored with a "
                      "warning");
}
