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

#include <cstdlib>
#include <format>
#include <functional>
#include <set>
#include <sstream>
#include <string>
#include <variant>
#include <vector>

#include <CLI/CLI.hpp>

#include "gmancommandline.h"
#include "gmanlog.h"

namespace gman {

namespace {

std::string const kLoggingGroup = "Logging";
std::string const kDefaultProgramName = "gman";
std::string const kRadiosityRenderer = "gmanraytracer";
std::string const kRadiosityFlag = "--radiosity";
std::string const kRadiosityVariable = "GMAN_RADIOSITY";

CLI::Validator const kNonEmpty(
    [](std::string const& name) {
      if (name.empty()) {
        return std::string("must not be empty");
      }
      return std::string();
    },
    "");

void declareLevelFlag(CLI::App& app, CommandLine& into, std::string const& names, GMANLogLevel level,
                      std::string const& description) {
  auto const setLevel = [&into, level] { into.level = level; };
  app.add_flag_callback(names, setLevel, description)->trigger_on_parse()->group(kLoggingGroup);
}

// The first -v names each image written. A -v that follows it adds the version, each RIB file and the settings.
void declareVerboseFlag(CLI::App& app, CommandLine& into) {
  auto const raiseVerbosity = [&into] {
    auto const repeated = into.level == LOGLVL_INFO || into.level == LOGLVL_VERBOSE;
    into.level = repeated ? LOGLVL_VERBOSE : LOGLVL_INFO;
  };
  app.add_flag_callback("-v,--verbose", raiseVerbosity,
                        "Also print a line for each image written; -vv adds the version, each RIB file and the "
                        "scene settings")
      ->trigger_on_parse()
      ->group(kLoggingGroup);
}

void matchOptionNamesIgnoringCase([[maybe_unused]] CLI::App& app) {
#ifdef _WIN32
  app.option_defaults()->ignore_case();
  app.get_help_ptr()->ignore_case();
#endif
}

void declareCommandLine(CLI::App& app, CommandLine& into, std::function<std::string()> const& versionText) {
  matchOptionNamesIgnoringCase(app);
  auto const printVersion = [&versionText] { throw CLI::CallForVersion(versionText(), 0); };
  app.add_flag_callback("--version", printVersion, "Print the version and the drivers built in, then exit")
      ->trigger_on_parse();

  declareLevelFlag(app, into, "-q,--quiet", LOGLVL_ERROR, "Print errors only; the default prints errors and warnings");
  declareVerboseFlag(app, into);
  declareLevelFlag(app, into, "-d,--debug", LOGLVL_DEBUG, "Print everything");
  app.add_flag("-l,--log-file", into.writeLog, "Also write what gman prints to a log named after each RIB file")
      ->group(kLoggingGroup);

  app.add_option("-r,--renderer", into.renderer, "Renderer plugin to load (default: gmanzbuffer)")
      ->type_name("NAME")
      ->take_last()
      ->check(kNonEmpty);
  app.add_flag(
      kRadiosityFlag, into.radiosity,
      "Add the radiosity pass to the ray tracer, the renderer when -r names none; GMAN_RADIOSITY=1 does the same");
  app.add_flag("--progress", into.progress,
               "Print progress lines during any step of a render that takes over 2 seconds, as Option \"statistics\" "
               "\"integer progress\" [1] does");
  app.add_option("--bit-depth", into.bitDepth,
                 "Sample depth of TIFF, PNG and PNM output when the RIB sets no Quantize: 8 (the default) or 16")
      ->type_name("BITS")
      ->take_last()
      ->check(CLI::IsMember(std::set<int>{8, 16}));
  app.add_option("files", into.files, "The RIB files to render, in order")->required();
}

std::vector<char const*> cStringsOf(std::vector<std::string> const& strings) {
  auto pointers = std::vector<char const*>();
  for (auto const& string : strings) {
    pointers.push_back(string.c_str());
  }
  return pointers;
}

bool environmentRequestsRadiosity() {
  auto const* const value = std::getenv(kRadiosityVariable.c_str());
  return value != nullptr && *value != '\0';
}

void resolveRadiosity(CLI::App const& app, CommandLine& commandLine) {
  auto const named = app.count(kRadiosityFlag) > 0;
  if (!named && !environmentRequestsRadiosity()) {
    return;
  }
  commandLine.radiosity = true;
  if (!commandLine.renderer) {
    commandLine.renderer = kRadiosityRenderer;
    return;
  }
  if (*commandLine.renderer == kRadiosityRenderer) {
    return;
  }
  throw CLI::ValidationError(named ? kRadiosityFlag : kRadiosityVariable,
                             std::format("renderer {} cannot host the radiosity pass; only {} does",
                                         *commandLine.renderer, kRadiosityRenderer));
}

} // namespace

std::variant<CommandLine, CommandLineExit> parseCommandLine(std::vector<std::string> const& argv,
                                                            std::function<std::string()> const& versionText) {
  auto arguments = argv;
  if (arguments.empty()) {
    arguments.push_back(kDefaultProgramName);
  }
  if (arguments.size() == 1) {
    arguments.push_back("--help");
  }

  auto app = CLI::App("Parse RIB input files.");
  auto commandLine = CommandLine();
  declareCommandLine(app, commandLine, versionText);

  const auto pointers = cStringsOf(arguments);
  try {
    app.parse(static_cast<int>(pointers.size()), pointers.data());
    resolveRadiosity(app, commandLine);
  } catch (CLI::ParseError const& error) {
    auto out = std::ostringstream();
    auto err = std::ostringstream();
    const auto status = app.exit(error, out, err);
    return CommandLineExit{status, out.str(), err.str()};
  }
  return commandLine;
}

} // namespace gman
