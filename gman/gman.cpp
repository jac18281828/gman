/* SPDX-License-Identifier: LGPL-2.1-or-later */

/*
 * This is part of GMAN, a RenderMan-compatible renderer.
 *
 * Copyright (c) 2026, 1999-2001 John Cairns <john@2ad.com>
 *
 * Author: John Cairns <john@2ad.com>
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

#include <algorithm>
#include <cstdlib>
#include <format>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "gman/version.h"
#include "gmancommandline.h"
#include "gmanerror.h"
#include "gmanfiledrivers.h"
#include "gmanlog.h"
#include "gmanrendermanimpl.h"
#include "gmanribparse.h"
#include "gmanstdio.h"
#include "ri.h"

namespace {

// A path of four or more characters whose fourth-from-last character is
// '.' has those four characters replaced with ".log"; every other path
// has ".log" appended.
std::string logFileNameFor(std::string_view ribPath) {
  if (ribPath.size() >= 4 && ribPath[ribPath.size() - 4] == '.') {
    return std::string(ribPath.substr(0, ribPath.size() - 4)) + ".log";
  }
  return std::string(ribPath) + ".log";
}

std::string versionText() {
  auto text = std::format("gman {}\ndrivers:", GMAN_VERSION);
  for (auto const& name : gman::fileDrivers()) {
    text += std::format(" {}", name);
  }
  return text;
}

gman::BitDepth bitDepthOf(int bits) {
  if (bits == 16) {
    return gman::BitDepth::sixteen;
  }
  return gman::BitDepth::eight;
}

std::unique_ptr<GMANRIBParse> makeParser(GMANRenderManImpl& renderMan, std::string const& ribFile,
                                         std::optional<std::string> const& renderer) {
  if (renderer) {
    return std::make_unique<GMANRIBParse>(renderMan, ribFile.c_str(), renderer->c_str());
  }
  return std::make_unique<GMANRIBParse>(renderMan, ribFile.c_str());
}

// Thrown by handleReport once a report has already printed, so main's
// catch sites can end the file without printing it again.
class ReportedStop : public GMANError {
public:
  ReportedStop(int code, int severity, char const* message) : GMANError(code, severity, message) {}
};

// gman's own error handler: prints every report exactly as RiErrorPrint
// does, then stops the file being parsed at RIE_ERROR or above by
// throwing ReportedStop. The library's own default handler stays
// RiErrorPrint, for an embedder to replace with its own policy.
void handleReport(int code, int severity, char const* message) {
  RiErrorPrint(code, severity, message);
  if (severity >= RIE_ERROR) {
    throw ReportedStop(code, severity, message);
  }
}

void applyCommandLine(GMANRenderManImpl& renderMan, gman::CommandLine const& commandLine) {
  renderMan.RiErrorHandler(handleReport);
  if (commandLine.bitDepth) {
    renderMan.setBitDepth(bitDepthOf(*commandLine.bitDepth));
  }
  if (commandLine.radiosity) {
    renderMan.setDefaultIndirectPass("radiosity");
  }
  renderMan.setDefaultProgress(commandLine.progress);
}

// Prints an error the parser threw, naming the file and line it carries. A
// throw ends the file, so it reads as an error whatever severity it carries.
void printThrown(GMANError const& error) {
  auto const scope = gman::LocationScope(error.getLocation());
  const auto severity = std::max(error.getSeverity(), RIE_ERROR);
  RiErrorPrint(error.getCode(), severity, error.getMessage());
}

} // namespace

int main(int argc, char* argv[]) {
  gman::writeLineFeedsOnly();
  const auto arguments = std::vector<std::string>(argv, argv + argc);
  auto const parsed = gman::parseCommandLine(arguments, versionText);
  if (auto const* const leave = std::get_if<gman::CommandLineExit>(&parsed)) {
    std::cout << leave->out;
    std::cerr << leave->err;
    return leave->status;
  }
  auto const& commandLine = std::get<gman::CommandLine>(parsed);

  auto rc = EXIT_SUCCESS;
  try {
    // artificial log object for log settings
    auto logObj = GMANLog();

    logObj.setLogLevel(commandLine.level);
    // announce the banner
    verbose("gman {} -- LGPL-2.1-or-later, see COPYING\n", GMAN_VERSION);

    for (auto const& ribFile : commandLine.files) {
      auto renderMan = GMANRenderManImpl();
      applyCommandLine(renderMan, commandLine);
      try {
        if (commandLine.writeLog) {
          const auto fileName = logFileNameFor(ribFile);
          logObj.setLogFile(fileName.c_str());
        }
        verbose("Parsing {}", ribFile);

        const auto parser = makeParser(renderMan, ribFile, commandLine.renderer);

        // just parse it...
        parser->parse();
        if (!parser->hasSomethingToMake()) {
          warning("{} has no WorldBegin, so it makes no picture. Render a scene that reads it with ReadArchive.",
                  ribFile);
        }

      } catch (ReportedStop&) {
        rc = EXIT_FAILURE;
      } catch (GMANError& e) {
        printThrown(e);
        rc = EXIT_FAILURE;
      }
    }
  } catch (ReportedStop&) {
    rc = EXIT_FAILURE;
  } catch (GMANError& e) {
    printThrown(e);
    rc = EXIT_FAILURE;
  }
  return rc;
}
