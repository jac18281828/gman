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
 * A plugin module closes after its last user, and once. The lifetimeprobe
 * plugin appends one line to loadablelifetime.log for each event in its life
 * (see loadablelifetime_test_plugin.cpp), so the order of the lines is the
 * unload record. Two loads share one module. The module stays open in the
 * loader cache after both loads drop. The cache's release function drops the
 * cache's reference, and the module stays open for a load that is still
 * alive. The module closes when that load is destroyed, after its shader.
 *
 * The last step closes the last module this test loads. No load follows it.
 */

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <format>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "check.h"
#include "gmancolor.h"
#include "gmanindirectpass.h"
#include "gmanloadablecache.h"
#include "gmanloadableshader.h"
#include "gmanoptions.h"
#include "gmanparameterlist.h"
#include "gmanray.h"
#include "gmanrayoccluder.h"
#include "gmanshader.h"
#include "gmanvector.h"
#include "gmanworld.h"

namespace {

constexpr auto kLogName = "loadablelifetime.log";

struct Counts {
  std::size_t loaded;
  std::size_t created;
  std::size_t destroyed;
  std::size_t unloaded;
};

std::vector<std::string> logLines() {
  auto lines = std::vector<std::string>();
  auto in = std::ifstream(kLogName);
  for (auto line = std::string(); std::getline(in, line);) {
    lines.push_back(line);
  }
  return lines;
}

std::size_t countOf(std::vector<std::string> const& lines, std::string const& event) {
  return static_cast<std::size_t>(std::ranges::count(lines, event));
}

void checkCounts(std::string const& step, Counts const& expected) {
  const auto lines = logLines();
  check(countOf(lines, "loaded") == expected.loaded, std::format("{}: loaded {} time(s)", step, expected.loaded));
  check(countOf(lines, "created") == expected.created, std::format("{}: created {} time(s)", step, expected.created));
  check(countOf(lines, "destroyed") == expected.destroyed,
        std::format("{}: destroyed {} time(s)", step, expected.destroyed));
  check(countOf(lines, "unloaded") == expected.unloaded,
        std::format("{}: unloaded {} time(s)", step, expected.unloaded));
}

std::unique_ptr<GMANLoadableShader> loadProbe() {
  return gman::resolveLoadableShader("Surface", "lifetimeprobe", GMANParameterList(), GMANShader::SURFACE);
}

class DestroyedFlagPass : public gman::IndirectPass {
public:
  explicit DestroyedFlagPass(bool* destroyedFlag) : destroyed(destroyedFlag) {}

  ~DestroyedFlagPass() override { *destroyed = true; }

  void prepare(GMANWorld const& /*world*/, GMANRayOccluder const& /*occluder*/,
               GMANOptions const& /*options*/) override {}

  GMANColor irradiance(GMANHit const& /*hit*/, GMANVector const& /*I*/) const override { return GMANColor(); }

private:
  bool* destroyed;
};

void checkDefaultOwnerDestroysPass() {
  auto destroyed = false;
  {
    const auto owner = gman::IndirectPassPtr(std::make_unique<DestroyedFlagPass>(&destroyed).release());
    check(owner != nullptr, "a default-constructed pass owner points at the pass");
    check(!destroyed, "the pass is alive while its owner lives");
  }
  check(destroyed, "a default-constructed pass owner destroys the pass");
}

} // namespace

int main() {
  std::remove(kLogName);

  auto first = loadProbe();
  auto second = loadProbe();
  check(first != nullptr && second != nullptr, "A: both loads of lifetimeprobe succeed");
  checkCounts("A: two live loads", {1, 2, 0, 0});

  first.reset();
  second.reset();
  checkCounts("B: both dropped, the module stays open in the cache", {1, 2, 2, 0});

  auto third = loadProbe();
  check(third != nullptr, "C: the third load of lifetimeprobe succeeds");
  checkCounts("C: a third load reuses the module by path", {1, 3, 2, 0});

  gman::releaseLoadableCache();
  checkCounts("D: the cache released while the third load lives", {1, 3, 2, 0});

  third.reset();
  checkCounts("E: the third load dropped", {1, 3, 3, 1});
  const auto lines = logLines();
  check(lines.size() >= 2 && lines[lines.size() - 2] == "destroyed" && lines.back() == "unloaded",
        "E: the last two lines are destroyed, then unloaded");
  const auto expected = std::vector<std::string>{"loaded",    "created", "created",   "destroyed",
                                                 "destroyed", "created", "destroyed", "unloaded"};
  check(lines == expected, "E: the whole log is one load, three instances destroyed, one unload");

  checkDefaultOwnerDestroysPass();

  return checkSummary("loadablelifetime: a module closes after its last user, once");
}
