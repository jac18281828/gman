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
 * Every loader refuses a plugin built for another minor version of gman, or one
 * that records no version, with one error that names this gman's version and the
 * plugin's where one is recorded, and loads one built for another patch.
 * otherminor, otherpatch and nullversion are otherversion_test_plugin.cpp,
 * unversioned is unversioned_test_plugin.cpp. Each returns null from every entry
 * point that builds an object, so a loader that reaches one reports that null.
 */

#include <cstdio>
#include <format>
#include <fstream>
#include <sstream>
#include <string>
#include <type_traits>

#include "check.h"
#include "gman/version.h"
#include "gmanerror.h"
#include "gmanindirectpass.h"
#include "gmanloadable.h"
#include "gmanloadablerenderer.h"
#include "gmanloadablerenderman.h"
#include "gmanloadableshader.h"
#include "gmanlog.h"
#include "gmanparameterlist.h"
#include "gmantexture.h"
#include "ri.h"

namespace {

// A plugin states its name, author and description; only builtFor has a default.
static_assert(std::is_constructible_v<GMANLoadableObjectInfo, char const*, char const*, char const*>);
static_assert(!std::is_constructible_v<GMANLoadableObjectInfo, char const*, char const*>);
static_assert(!std::is_default_constructible_v<GMANLoadableObjectInfo>);

struct Report {
  int code;
  int severity;
  std::string message;
};

template <class Load> Report reportOf(Load const& load) {
  try {
    load();
  } catch (GMANError const& error) {
    return {error.getCode(), error.getSeverity(), error.getMessage()};
  }
  return {RIE_NOERROR, RIE_INFO, "no error"};
}

void checkReport(Report const& actual, Report const& expected, std::string const& what) {
  std::printf("%s: code %d, severity %d, message \"%s\"\n", what.c_str(), actual.code, actual.severity,
              actual.message.c_str());
  check(actual.code == expected.code && actual.severity == expected.severity && actual.message == expected.message,
        std::format("{} reports \"{}\"", what, expected.message));
}

// The warnings gman::loadIndirectPass logs for name. The log API cannot clear
// its file, so the log is left on /dev/null with the screen on.
std::string indirectWarningFor(std::string const& name) {
  const auto logPath = name + "_indirect.log";
  std::remove(logPath.c_str());
  setLogFile(logPath.c_str());
  setScreenOutput(false);

  const auto pass = gman::loadIndirectPass(name);

  setLogFile("/dev/null");
  setScreenOutput(true);

  auto in = std::ifstream(logPath, std::ios::binary);
  auto contents = std::ostringstream();
  contents << in.rdbuf();
  return contents.str();
}

void checkLoaders(std::string const& name, Report const& shader, Report const& renderer, Report const& renderMan,
                  std::string const& indirect) {
  const auto path = gman::pluginFileName(name);
  const auto parameters = GMANParameterList();
  auto textures = gman::TextureRegistry();

  checkReport(reportOf([&] { const auto loaded = GMANLoadableShader(path.c_str(), parameters, textures); }), shader,
              name + " as a shader");
  checkReport(reportOf([&] { const auto loaded = GMANLoadableRenderer(path.c_str()); }), renderer,
              name + " as a renderer");
  checkReport(reportOf([&] { const auto loaded = gman::loadRenderMan(path.c_str()); }), renderMan,
              name + " as a RenderMan backend");

  const auto warning = indirectWarningFor(name);
  std::printf("%s as an indirect pass: %s", name.c_str(), warning.c_str());
  const auto expected = std::format("Indirect-light pass \"{}\": {}", name, indirect);
  check(warning.find(expected) != std::string::npos,
        std::format("{} as an indirect pass warns \"{}\"", name, expected));
}

void checkRefused(std::string const& name, std::string const& builtFor) {
  const auto path = gman::pluginFileName(name);
  const auto message =
      std::format("{} was built for {}, and this is gman {}; rebuild the plugin", path, builtFor, GMAN_VERSION);
  const auto refused = Report{RIE_SYSTEM, RIE_SEVERE, message};
  checkLoaders(name, refused, refused, refused, std::format("{} ({}).", path, message));
}

void checkLoaded(std::string const& name) {
  checkLoaders(name, {RIE_NOSHADER, RIE_SEVERE, "Loadable module missing shader."},
               {RIE_SYSTEM, RIE_SEVERE, "Loadable module missing renderer."},
               {RIE_SYSTEM, RIE_SEVERE, "GMANLoadRenderMan returned no RenderMan instance."},
               std::format("{}'s GMANCreateIndirectPass returned null.", gman::pluginFileName(name)));
}

} // namespace

int main() {
  checkRefused("otherminor", OTHERMINOR_BUILT_FOR);
  checkRefused("unversioned", "an older gman that recorded no version");
  checkRefused("nullversion", "an older gman that recorded no version");
  checkLoaded("otherpatch");

  return checkSummary("plugin versions: another minor version or none is refused, another patch loads");
}
