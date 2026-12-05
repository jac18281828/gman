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

#pragma once

/*
 * A corpus RIB file rendered small. writeSmallRibCopy writes a copy at 48 x 36
 * with one sample per pixel, every request kept, so the file still parses
 * whole; a relative ReadArchive path becomes absolute against the source's
 * directory.
 */

#include <filesystem>
#include <fstream>
#include <string>

inline bool writeSmallRibCopy(std::string const& sourcePath, std::string const& outputPath) {
  constexpr char const* kSmallFormatLine = "Format 48 36 1";
  constexpr char const* kSmallSamplesLine = "PixelSamples 1 1";
  constexpr char const* kFormatPrefix = "Format ";
  constexpr char const* kSamplesPrefix = "PixelSamples ";
  constexpr char const* kArchivePrefix = "ReadArchive \"";
  const auto startsWith = [](std::string const& line, std::string const& prefix) { return line.rfind(prefix, 0) == 0; };
  auto in = std::ifstream(sourcePath);
  if (!in) {
    return false;
  }
  const auto directory = std::filesystem::path(sourcePath).parent_path().string();
  const auto archive = std::string(kArchivePrefix);
  auto out = std::ofstream(outputPath, std::ios::binary | std::ios::trunc);
  auto line = std::string();
  while (std::getline(in, line)) {
    if (startsWith(line, kSamplesPrefix)) {
      continue;
    }
    if (startsWith(line, kFormatPrefix)) {
      out << kSmallFormatLine << "\n" << kSmallSamplesLine << "\n";
      continue;
    }
    if (startsWith(line, archive) && line[archive.size()] != '/') {
      line.insert(archive.size(), directory + "/");
    }
    out << line << "\n";
  }
  return out.good();
}
