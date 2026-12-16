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

std::string const loggingGroup = "Logging";
std::string const defaultProgramName = "gman";
std::string const radiosityRenderer = "gmanraytracer";
std::string const radiosityFlag = "--radiosity";
std::string const radiosityVariable = "GMAN_RADIOSITY";

CLI::Validator const nonEmpty(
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
  app.add_flag_callback(names, setLevel, description)->trigger_on_parse()->group(loggingGroup);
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

  declareLevelFlag(app, into, "-d,--debug", LOGLVL_DEBUG, "Log everything, debug output included");
  declareLevelFlag(app, into, "-v,--verbose", LOGLVL_VERBOSE,
                   "Log the scene and settings a render uses, and information and above");
  declareLevelFlag(app, into, "-i,--info", LOGLVL_INFO, "Log information and above (the default)");
  declareLevelFlag(app, into, "-w,--warning", LOGLVL_WARNING, "Log warnings and above");
  declareLevelFlag(app, into, "-e,--error", LOGLVL_ERROR, "Log errors and above");
  declareLevelFlag(app, into, "-q,--quiet", LOGLVL_DISASTER, "Log disasters only");
  app.add_flag("-l,--log-file", into.writeLog, "Also write a log named after each RIB file")->group(loggingGroup);

  app.add_option("-r,--renderer", into.renderer, "Renderer plugin to load (default: gmanzbuffer)")
      ->type_name("NAME")
      ->take_last()
      ->check(nonEmpty);
  app.add_flag(
      radiosityFlag, into.radiosity,
      "Add the radiosity pass to the ray tracer, the renderer when -r names none; GMAN_RADIOSITY=1 does the same");
  app.add_flag("--progress", into.progress,
               "Log progress lines as a render runs, as Option \"statistics\" \"integer progress\" [1] does");
  app.add_option("--bit-depth", into.bitDepth,
                 "Sample depth of TIFF, PNG and PNM output when the RIB sets no Quantize: 8 (the default) or 16")
      ->type_name("BITS")
      ->take_last()
      ->check(CLI::IsMember(std::set<int>{8, 16}));
  app.add_option("files", into.files, "The RIB files to render, in order")->required();
}

std::vector<char const*> cStringsOf(std::vector<std::string> const& strings) {
  std::vector<char const*> pointers;
  for (std::string const& string : strings) {
    pointers.push_back(string.c_str());
  }
  return pointers;
}

bool environmentRequestsRadiosity() {
  auto const* const value = std::getenv(radiosityVariable.c_str());
  return value != nullptr && *value != '\0';
}

void resolveRadiosity(CLI::App const& app, CommandLine& commandLine) {
  auto const named = app.count(radiosityFlag) > 0;
  if (!named && !environmentRequestsRadiosity()) {
    return;
  }
  commandLine.radiosity = true;
  if (!commandLine.renderer) {
    commandLine.renderer = radiosityRenderer;
    return;
  }
  if (*commandLine.renderer == radiosityRenderer) {
    return;
  }
  throw CLI::ValidationError(named ? radiosityFlag : radiosityVariable,
                             std::format("renderer {} cannot host the radiosity pass; only {} does",
                                         *commandLine.renderer, radiosityRenderer));
}

} // namespace

std::variant<CommandLine, CommandLineExit> parseCommandLine(std::vector<std::string> const& argv,
                                                            std::function<std::string()> const& versionText) {
  std::vector<std::string> arguments = argv;
  if (arguments.empty()) {
    arguments.push_back(defaultProgramName);
  }
  if (arguments.size() == 1) {
    arguments.push_back("--help");
  }

  CLI::App app{"Parse RIB input files."};
  CommandLine commandLine;
  declareCommandLine(app, commandLine, versionText);

  std::vector<char const*> const pointers = cStringsOf(arguments);
  try {
    app.parse(static_cast<int>(pointers.size()), pointers.data());
    resolveRadiosity(app, commandLine);
  } catch (CLI::ParseError const& error) {
    std::ostringstream out;
    std::ostringstream err;
    int const status = app.exit(error, out, err);
    return CommandLineExit{status, out.str(), err.str()};
  }
  return commandLine;
}

} // namespace gman
