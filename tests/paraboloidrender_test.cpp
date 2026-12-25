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
 * tests/rib/paraboloidradius.rib draws `Paraboloid 1 0.5 2 360` broadside
 * under an orthographic camera at 50 pixels to the unit, so a silhouette
 * column's height is the surface's diameter there. Under the named renderer
 * the silhouette is held to the RenderMan radius r = rmax * sqrt(z / zmax):
 * its width is zmax - zmin, and near each end its height is twice the radius
 * at that z. With a fourth argument of "radiosity" the scene also names the
 * radiosity pass. Ambient light alone lights it, so the pass must print once
 * that direct light misses every diffuse surface, and print that warning alone.
 */

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

#include "check.h"
#include "goldenimage.h"
#include "ri.h"
#include "rungman.h"

namespace {

constexpr int kPixelsPerUnit = 50;
constexpr int kTolerancePixels = 3;
constexpr std::uint32_t kAlphaThreshold = 127;
constexpr RtFloat kRmax = 1.0f;
constexpr RtFloat kZmin = 0.5f;
constexpr RtFloat kZmax = 2.0f;
constexpr RtFloat kInset = 0.1f;

char const* const kFixture = "paraboloidradius.rib";
char const* const kImage = "paraboloidradius.tif";
char const* const kRadiosityFixture = "paraboloidradius_radiosity.rib";
char const* const kWorldBegin = "WorldBegin";
char const* const kRadiosityOption = "Option \"render\" \"string indirect\" [\"radiosity\"]\n";

std::string slurp(std::string const& path) {
  std::ifstream in(path);
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}

bool withRadiosityOption(std::string const& source, std::string const& destination) {
  auto text = slurp(source);
  const auto at = text.find(kWorldBegin);
  if (at == std::string::npos)
    return false;
  text.insert(at, kRadiosityOption);
  std::ofstream out(destination);
  out << text;
  return static_cast<bool>(out);
}

constexpr char const* kNoLightWarning =
    "Radiosity: direct light misses every diffuse surface, so this frame matches a plain ray trace.";

// The no-light warning stands once in output, and no other radiosity warning does.
bool printsNoLightWarningAlone(std::string output) {
  const auto at = output.find(kNoLightWarning);
  if (at == std::string::npos) {
    return false;
  }
  output.erase(at, std::string_view(kNoLightWarning).size());
  return output.find("Indirect-light pass \"radiosity\"") == std::string::npos &&
         output.find("Radiosity:") == std::string::npos;
}

int silhouetteHeight(GmanImage const& image, std::uint32_t column) {
  auto height = 0;
  for (std::uint32_t y = 0; y < image.height; ++y) {
    if (TIFFGetA(image.at(column, y)) > kAlphaThreshold)
      ++height;
  }
  return height;
}

int specHeightPixels(double z) { return (int)std::lround(2.0 * kRmax * std::sqrt(z / kZmax) * kPixelsPerUnit); }

void checkWithin(std::string const& label, int measured, int expected) {
  check(std::abs(measured - expected) <= kTolerancePixels, label + ": " + std::to_string(measured) +
                                                               " pixels, the specification gives " +
                                                               std::to_string(expected) + " within 3");
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 4) {
    std::fprintf(stderr, "usage: %s <gman-binary> <rib-dir> <renderer> [radiosity]\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);
  const auto renderer = std::string(argv[3]);
  const auto radiosity = argc > 4 && std::string(argv[4]) == "radiosity";

  std::remove(kImage);
  auto rib = ribDir + "/" + kFixture;
  if (radiosity) {
    check(withRadiosityOption(rib, kRadiosityFixture), "the radiosity variant of the fixture is written");
    rib = kRadiosityFixture;
  }

  const auto run = runGman(gman, {"-r", renderer, rib});
  check(run.exitStatus == 0, renderer + " renders " + kFixture + " (exit " + std::to_string(run.exitStatus) + ")");
  if (radiosity)
    check(printsNoLightWarningAlone(run.output), "gman prints the no-light warning once and no other");

  const auto image = readGmanTIFF(kImage);
  check(image.ok, std::string(kImage) + " reads back");
  if (!image.ok)
    return checkSummary("paraboloid silhouette follows the RenderMan radius");

  auto first = image.width;
  auto last = 0u;
  for (std::uint32_t x = 0; x < image.width; ++x) {
    if (silhouetteHeight(image, x) == 0)
      continue;
    if (first == image.width)
      first = x;
    last = x;
  }
  check(first < image.width, "the silhouette is not empty");
  if (first == image.width)
    return checkSummary("paraboloid silhouette follows the RenderMan radius");

  const auto width = (int)(last - first + 1);
  const auto inset = (int)std::lround(kInset * kPixelsPerUnit);
  checkWithin("silhouette width", width, (int)std::lround((kZmax - kZmin) * kPixelsPerUnit));
  checkWithin("height 0.1 units inside the lower end", silhouetteHeight(image, first + inset),
              specHeightPixels(kZmin + kInset));
  checkWithin("height 0.1 units inside the upper end", silhouetteHeight(image, last - inset),
              specHeightPixels(kZmax - kInset));

  return checkSummary("paraboloid silhouette follows the RenderMan radius");
}
