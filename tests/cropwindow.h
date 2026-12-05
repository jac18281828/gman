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
 * Renders only the pixels a test reads. writeCroppedRib copies a fixture with
 * a CropWindow line after its Format line, covering a PixelBlock of the frame;
 * a test grows the block by the pixel filter's reach with grownBlock, so each
 * block pixel resolves from the samples it would in the full frame. A pixel's
 * draws follow its absolute sample coordinates, so the crop leaves each kept
 * pixel's rendered value unchanged. CroppedImage reads the crop back and
 * addresses it by frame coordinates.
 */

#include <algorithm>
#include <cstdint>
#include <format>
#include <fstream>
#include <sstream>
#include <string>

#include "goldenimage.h"

struct PixelBlock {
  std::uint32_t x;
  std::uint32_t y;
  std::uint32_t width;
  std::uint32_t height;
};

constexpr PixelBlock grownBlock(PixelBlock const& block, std::uint32_t reach) {
  return {block.x - reach, block.y - reach, block.width + 2 * reach, block.height + 2 * reach};
}

constexpr PixelBlock enclosingBlock(PixelBlock const& a, PixelBlock const& b) {
  const auto left = std::min(a.x, b.x);
  const auto top = std::min(a.y, b.y);
  const auto right = std::max(a.x + a.width, b.x + b.width);
  const auto bottom = std::max(a.y + a.height, b.y + b.height);
  return {left, top, right - left, bottom - top};
}

// Each CropWindow fraction sits a quarter pixel below a pixel boundary, where
// the crop rule rounds it onto that boundary.
inline std::string cropWindowLine(PixelBlock const& crop, std::uint32_t frameWidth, std::uint32_t frameHeight) {
  constexpr double kCropMargin = 0.25;
  const auto width = static_cast<double>(frameWidth);
  const auto height = static_cast<double>(frameHeight);
  const auto left = static_cast<double>(crop.x) - kCropMargin;
  const auto right = static_cast<double>(crop.x + crop.width) - kCropMargin;
  const auto top = static_cast<double>(crop.y) - kCropMargin;
  const auto bottom = static_cast<double>(crop.y + crop.height) - kCropMargin;
  return std::format("CropWindow {:.6f} {:.6f} {:.6f} {:.6f}\n", left / width, right / width, top / height,
                     bottom / height);
}

inline std::string readTextFile(std::string const& path) {
  auto in = std::ifstream(path);
  auto contents = std::ostringstream();
  contents << in.rdbuf();
  return contents.str();
}

// The RIB text with a CropWindow line after its Format line, or an empty
// string when the text holds no readable Format line, so an uncropped fixture
// fails the test that asked for the crop.
inline std::string croppedRib(std::string const& rib, PixelBlock const& crop) {
  constexpr char const* kFormatPrefix = "Format ";
  auto in = std::istringstream(rib);
  auto out = std::ostringstream();
  auto cropped = false;
  auto line = std::string();
  while (std::getline(in, line)) {
    out << line << "\n";
    if (cropped || line.rfind(kFormatPrefix, 0) != 0) {
      continue;
    }
    auto fields = std::istringstream(line.substr(std::string(kFormatPrefix).size()));
    auto width = std::uint32_t{0};
    auto height = std::uint32_t{0};
    if (!(fields >> width >> height)) {
      return {};
    }
    out << cropWindowLine(crop, width, height);
    cropped = true;
  }
  if (!cropped) {
    return {};
  }
  return out.str();
}

// Writes outputPath as the RIB at sourcePath cropped by croppedRib. False when
// the crop fails or the file does not write.
inline bool writeCroppedRib(std::string const& sourcePath, std::string const& outputPath, PixelBlock const& crop) {
  const auto text = croppedRib(readTextFile(sourcePath), crop);
  if (text.empty()) {
    return false;
  }
  auto file = std::ofstream(outputPath, std::ios::binary | std::ios::trunc);
  file << text;
  return file.good();
}

struct CroppedImage {
  GmanImage image;
  PixelBlock crop;

  bool ok() const { return image.ok && image.width == crop.width && image.height == crop.height; }
  std::uint32_t at(std::uint32_t x, std::uint32_t y) const { return image.at(x - crop.x, y - crop.y); }
};

inline CroppedImage readCroppedTIFF(std::string const& path, PixelBlock const& crop) {
  return {readGmanTIFF(path), crop};
}
