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
 * At the debug level RowProgress logs one line for each whole percent of rows
 * finished, however many rows finish between two percents and however few rows
 * there are. gman::ProgressPace, given the times at which 100 rows finish, logs
 * only the lines that are due: none for a step under 2 seconds, then round
 * percents at least 2 seconds apart, narrowing from 25 to 5 to 1, and the 100%
 * line. Its line() says whether it wrote what it was given.
 */

#include <chrono>
#include <cstdio>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#include "check.h"
#include "gmanlog.h"
#include "gmanprogresspace.h"
#include "gmanrenderprogress.h"

namespace {

const std::string kName = "gmanrows";
const std::string kNamePrefix = kName + ": ";

// The progress lines that step logs at level, each from its name on.
template <class Step>
std::vector<std::string> linesDuring(std::string const& path, GMANLogLevel level, Step const& step) {
  std::remove(path.c_str());
  setLogFile(path.c_str());
  setScreenOutput(false);
  setLogLevel(level);
  step();
  setLogLevel(LOGLVL_WARNING);
  setLogFile("/dev/null");
  setScreenOutput(true);

  auto in = std::ifstream(path);
  auto lines = std::vector<std::string>();
  auto line = std::string();
  while (std::getline(in, line)) {
    const auto at = line.find(kNamePrefix);
    if (at != std::string::npos) {
      lines.push_back(line.substr(at));
    }
  }
  return lines;
}

std::vector<int> percentsOf(std::vector<std::string> const& lines) {
  auto percents = std::vector<int>();
  for (auto const& line : lines) {
    percents.push_back(std::stoi(line.substr(kNamePrefix.size())));
  }
  return percents;
}

std::vector<int> percentsLogged(int total) {
  const auto path = "renderprogressrows_" + std::to_string(total) + ".log";
  return percentsOf(linesDuring(path, LOGLVL_DEBUG, [&] {
    auto progress = gman::RowProgress(kName, "rows", total);
    for (auto done = 1; done <= total; ++done) {
      progress(done);
    }
  }));
}

std::vector<int> everyPercent() {
  std::vector<int> percents;
  for (int percent = 1; percent <= 100; ++percent) {
    percents.push_back(percent);
  }
  return percents;
}

std::vector<int> wholePercentsOf(int total) {
  std::vector<int> percents;
  for (int done = 1; done <= total; ++done) {
    percents.push_back(done * 100 / total);
  }
  return percents;
}

void testManyRowsLogEachPercentOnce() {
  check(percentsLogged(250) == everyPercent(), "250 rows log exactly one line for each percent from 1 to 100");
}

void testFewRowsLogEachRow() {
  check(percentsLogged(48) == wholePercentsOf(48), "48 rows log one line per row, at that row's whole percent");
}

void testOneRowLogsOnlyTheLastLine() {
  check(percentsLogged(1) == std::vector<int>{100}, "one row logs a single line at 100%");
}

constexpr auto kRows = 100;

// The time, since its step began, at which done rows of kRows are finished.
struct Finished {
  int done;
  std::chrono::microseconds at;
};

std::vector<std::string> linesPaced(std::string const& name, std::vector<Finished> const& finished,
                                    GMANLogLevel level = LOGLVL_WARNING) {
  return linesDuring("renderprogresspace_" + name + ".log", level, [&] {
    const auto start = gman::ProgressPace::Clock::time_point();
    auto pace = gman::ProgressPace(start);
    for (auto const& row : finished) {
      pace.counted(kName, "rows", row.done, kRows, start + row.at);
    }
  });
}

// Every row, the first finished at first and each later one a wait after the one before.
std::vector<Finished> everyRow(std::chrono::microseconds first, std::chrono::microseconds wait) {
  auto finished = std::vector<Finished>();
  for (auto done = 1; done <= kRows; ++done) {
    finished.push_back({done, first + (done - 1) * wait});
  }
  return finished;
}

// Every row, fast of them at an even pace by the time given, then each of the others a wait after the one before.
std::vector<Finished> turningSlow(int fast, std::chrono::microseconds by, std::chrono::microseconds wait) {
  auto finished = std::vector<Finished>();
  for (auto done = 1; done <= kRows; ++done) {
    finished.push_back({done, done <= fast ? done * by / fast : by + (done - fast) * wait});
  }
  return finished;
}

// The percents given, then every stride percents from the last of them to 100.
std::vector<int> continuedBy(std::vector<int> percents, int stride) {
  while (percents.back() < 100) {
    percents.push_back(percents.back() + stride);
  }
  return percents;
}

void testDueLines() {
  using namespace std::chrono_literals;

  const auto burst = everyRow(2000100us, 100us);
  const auto burstLines = std::vector<std::string>{"gmanrows: 25% (25/100 rows), 2s elapsed, ~6s left",
                                                   "gmanrows: 100% (100/100 rows), 2s elapsed"};
  check(linesPaced("burst", burst) == burstLines, "100 rows just after 2 seconds log one line and the last");
  check(linesPaced("errors", burst, LOGLVL_ERROR) == burstLines, "the lines due print at the error level too");
  check(linesPaced("quick", everyRow(19900us, 19900us)).empty(), "a step within 2 seconds logs nothing");
  check(linesPaced("ending", {{98, 2500ms}, {99, 5s}, {100, 5100ms}}) ==
            std::vector<std::string>{"gmanrows: 100% (100/100 rows), 5s elapsed"},
        "with under a second left, the 100% line alone prints");
  check(linesPaced("jump", {{23, 1s}, {61, 3s}, {100, 5s}}) ==
            std::vector<std::string>{"gmanrows: 61% (61/100 rows), 3s elapsed, ~1s left",
                                     "gmanrows: 100% (100/100 rows), 5s elapsed"},
        "a line states the percent of the call that prints it");
}

void testStride() {
  using namespace std::chrono_literals;

  const auto percents = [](std::string const& name, std::vector<Finished> const& finished) {
    return percentsOf(linesPaced(name, finished));
  };
  check(percents("steady9", everyRow(90ms, 90ms)) == std::vector<int>{25, 50, 75, 100},
        "a steady 9 seconds logs by 25 percent");
  check(percents("steady60", everyRow(600ms, 600ms)) == continuedBy({20}, 5),
        "a steady minute logs by 5 percent once 10 seconds have passed");
  check(percents("steady300", everyRow(3s, 3s)) == continuedBy({5, 9}, 1),
        "a steady 5 minutes logs by 1 percent once 5 percent takes over 10 seconds");

  const auto slowed = linesPaced("slowed", turningSlow(45, 1800ms, 9s));
  check(!slowed.empty() && slowed.front() == "gmanrows: 48% (48/100 rows), 28s elapsed, ~30s left" &&
            percentsOf(slowed) == continuedBy({48}, 1),
        "a step that slows sharply narrows to 1 percent");
  const auto dropped = linesPaced("dropped", turningSlow(50, 1800ms, 1800ms));
  check(!dropped.empty() && dropped.front() == "gmanrows: 60% (60/100 rows), 19s elapsed, ~12s left" &&
            percentsOf(dropped) == continuedBy({60}, 5),
        "a multiple whose line is dropped restarts the 10 seconds");
  const auto late = linesPaced("late", everyRow(40s, 30ms));
  check(!late.empty() && late.front() == "gmanrows: 1% (1/100 rows), 40s elapsed, ~1h06m left" &&
            percentsOf(late) == std::vector<int>{1, 68, 100},
        "a slow first row narrows to 1 percent at once, and the fast rows after it log no burst");
}

void testLine() {
  using namespace std::chrono_literals;

  linesDuring("renderprogresspace_line.log", LOGLVL_WARNING, [] {
    const auto start = gman::ProgressPace::Clock::time_point();
    auto pace = gman::ProgressPace(start);
    const auto text = kNamePrefix + "a line";
    check(!pace.line(text, true, 9s, start + 1s), "no line is written within 2 seconds of the start");
    check(!pace.line(text, true, 0s, start + 3s), "no line is written with under a second left");
    check(pace.line(text, true, std::nullopt, start + 4s), "a line without an estimate is written");
    check(!pace.line(text, true, std::nullopt, start + 5s), "no line is written within 2 seconds of the last");
    check(!pace.line(text, false, 9s, start + 9s), "no line is written unless wanted");
  });
}

} // namespace

int main() {
  testManyRowsLogEachPercentOnce();
  testFewRowsLogEachRow();
  testOneRowLogsOnlyTheLastLine();
  testDueLines();
  testStride();
  testLine();

  return checkSummary("RowProgress logs each whole percent at the debug level, and ProgressPace the lines due");
}
