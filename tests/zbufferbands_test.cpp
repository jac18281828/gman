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
 * The z-buffer rasterizes its faces in batches, each clipped in parallel and drawn in bands of sample rows, and
 * composites every sample once, in the order the faces were drawn. One fixture per run, under gmanzbuffer at one sample
 * per pixel unless the fixture says otherwise, proves one property of that design through a closed form held in raster
 * space; a pixel within 3 pixels of a silhouette edge goes uninspected, and every channel reads within 3 counts:
 *
 *   batches    625 partly opaque disks over an opaque quad make 160,002 faces, three batches with a disk straddling
 *              each boundary, and every disk reads one layer over the quad.
 *   cards      equal-depth cards composite in the order they are drawn: the first of two opaque faces at one depth
 *              wins, the first of two partly opaque faces lies in front, and a partly opaque face at an opaque
 *              face's depth never shows.
 *   magnified  a triangle about 2e-5 world units across, magnified over 200 pixels and diced into steep slivers, reads
 *              one layer inside and nothing outside across every band.
 *   cover      a partly opaque surface over an opaque one, both overrunning a frame of 2 by 2 samples per pixel, reads
 *              one layer over the opaque colour at every pixel.
 *   clipped    the magnified triangle overrunning the top and bottom of the frame should read one layer at every
 *              pixel well inside it. Samples on edges that diced facets share and the frame clips read two layers, so
 *              this fixture is registered WILL_FAIL.
 */

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include <tiffio.h>

#include "check.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr double kInset = 3.0;
constexpr double kTolerance = 3.0;
constexpr double kChannelMax = 255.0;
constexpr double kCameraDistance = 5.0;
constexpr char const* kSummary = "the z-buffer composites every sample once across batches and bands";

constexpr int kBatchesImageSize = 400;
constexpr int kBatchesGridSide = 25;
constexpr double kDiskSpacing = 16.0;
constexpr double kDiskFirstCentre = 8.0;
constexpr double kDiskReach = 4.8;
constexpr double kClearOfDisks = 8.0;
constexpr int kDiskFaces = 256;
constexpr int kLeadingFaces = 2;
constexpr int kBatchFaces = 65536;
constexpr int kMinPixelsPerDisk = 60;
constexpr int kMinPixelsClearOfDisks = 20000;

constexpr int kCardsImageSize = 200;
constexpr int kMinCardPixels = 20000;

constexpr int kSliverImageSize = 200;
constexpr int kMinSliverInside = 1000;
constexpr int kMinSliverOutside = 10000;
constexpr double kOneLayerAlpha = 127.5;

constexpr std::uint32_t kCoverWidth = 200;
constexpr std::uint32_t kCoverHeight = 190;

struct Point {
  double x;
  double y;
};

struct Colour {
  double red;
  double green;
  double blue;
  double alpha;
};

constexpr Colour kRed = {255.0, 0.0, 0.0, 255.0};
constexpr Colour kOneGreenLayerOverRed = {127.5, 127.5, 0.0, 255.0};

struct Rect {
  double left;
  double top;
  double right;
  double bottom;
};

struct Card {
  double worldZ;
  Rect rect;
  Colour colour;
  double opacity;
};

const std::vector<Card> kCards = {
    {2, {150, 10, 190, 90}, {0, 255, 0, 255}, 0.5},       {2, {-20, -20, 220, 220}, {255, 0, 0, 255}, 1.0},
    {2, {-20, -20, 220, 220}, {0, 0, 255, 255}, 1.0},     {1, {20, 20, 120, 110}, {0, 255, 0, 255}, 0.5},
    {1, {70, 50, 170, 150}, {0, 0, 255, 255}, 0.5},       {1, {40, 90, 110, 185}, {255, 255, 0, 255}, 0.5},
    {0, {55, 35, 145, 125}, {255, 0, 255, 255}, 0.5},     {0, {55, 35, 145, 125}, {0, 255, 255, 255}, 0.5},
    {0, {100, 100, 190, 190}, {255, 255, 255, 255}, 0.5},
};

const std::vector<Point> kSliver = {{106.9, 3.3}, {61.2, 196.7}, {111.5, 196.7}};
const std::vector<Point> kClippedSliver = {{106.875, -816.732}, {31.245, 1016.732}, {111.459, 1016.732}};

std::vector<Point> corners(Rect const& rect) {
  return {{rect.left, rect.top}, {rect.right, rect.top}, {rect.right, rect.bottom}, {rect.left, rect.bottom}};
}

double distanceToSegment(Point const& from, Point const& to, Point const& point) {
  const auto dx = to.x - from.x;
  const auto dy = to.y - from.y;
  const auto along = std::clamp(((point.x - from.x) * dx + (point.y - from.y) * dy) / (dx * dx + dy * dy), 0.0, 1.0);
  return std::hypot(point.x - (from.x + along * dx), point.y - (from.y + along * dy));
}

double cross(Point const& from, Point const& to, Point const& point) {
  return (to.x - from.x) * (point.y - from.y) - (to.y - from.y) * (point.x - from.x);
}

// Distance from the point to the convex polygon's boundary, negative inside.
double signedDistance(std::vector<Point> const& polygon, Point const& point) {
  auto nearest = std::numeric_limits<double>::max();
  auto positive = 0;
  auto negative = 0;
  for (auto i = std::size_t{0}; i < polygon.size(); ++i) {
    auto const& from = polygon[i];
    auto const& to = polygon[(i + 1) % polygon.size()];
    nearest = std::min(nearest, distanceToSegment(from, to, point));
    if (cross(from, to, point) >= 0.0) {
      ++positive;
    } else {
      ++negative;
    }
  }
  const auto inside = positive == 0 || negative == 0;
  return inside ? -nearest : nearest;
}

Point centreOf(int column, int row) { return {column + 0.5, row + 0.5}; }

std::uint32_t pixelAt(GmanImage const& image, int column, int row) {
  return image.at(static_cast<std::uint32_t>(column), static_cast<std::uint32_t>(row));
}

bool reads(std::uint32_t pixel, Colour const& expected) {
  return std::abs(static_cast<double>(TIFFGetR(pixel)) - expected.red) <= kTolerance &&
         std::abs(static_cast<double>(TIFFGetG(pixel)) - expected.green) <= kTolerance &&
         std::abs(static_cast<double>(TIFFGetB(pixel)) - expected.blue) <= kTolerance &&
         std::abs(static_cast<double>(TIFFGetA(pixel)) - expected.alpha) <= kTolerance;
}

std::string pixelText(int column, int row) { return "(" + std::to_string(column) + ", " + std::to_string(row) + ")"; }

struct Tally {
  int inspected = 0;
  int misses = 0;
  int firstColumn = 0;
  int firstRow = 0;

  void record(bool ok, int column, int row) {
    ++inspected;
    if (ok) {
      return;
    }
    if (misses == 0) {
      firstColumn = column;
      firstRow = row;
    }
    ++misses;
  }

  std::string missesText() const {
    if (misses == 0) {
      return "";
    }
    return ", but " + std::to_string(misses) + " do not, the first at " + pixelText(firstColumn, firstRow);
  }
};

std::optional<GmanImage> render(std::string const& gman, std::string const& ribDir, std::string const& fixture,
                                std::uint32_t width, std::uint32_t height) {
  const auto name = "zbufferbands_" + fixture;
  std::remove((name + ".tif").c_str());
  check(runGman(gman, {"-r", "gmanzbuffer", ribDir + "/" + name + ".rib"}).exitStatus == 0, fixture + ": renders");

  auto image = readGmanTIFF(name + ".tif");
  const auto sized = image.ok && image.width == width && image.height == height;
  check(sized, fixture + ": TIFF read back at " + std::to_string(width) + " x " + std::to_string(height));
  if (!sized) {
    return std::nullopt;
  }
  return image;
}

std::string badDiskText(std::vector<Tally> const& onDisk, int badDisks, int firstBad) {
  if (badDisks == 0) {
    return "";
  }
  auto const& bad = onDisk[static_cast<std::size_t>(firstBad)];
  const auto firstFace = kLeadingFaces + kDiskFaces * firstBad;
  return ", but " + std::to_string(badDisks) + " do not, the first disk " + std::to_string(firstBad) + " (faces from " +
         std::to_string(firstFace) + ", in batch " + std::to_string(firstFace / kBatchFaces) + ") at " +
         pixelText(bad.firstColumn, bad.firstRow);
}

// The disk whose centre lies nearest a point: its index in the grid, row by row, and the distance to its centre.
struct NearestDisk {
  std::size_t index;
  double distance;
};

NearestDisk nearestDisk(Point const& point) {
  const auto column =
      std::clamp(std::lround((point.x - kDiskFirstCentre) / kDiskSpacing), 0L, static_cast<long>(kBatchesGridSide - 1));
  const auto row =
      std::clamp(std::lround((point.y - kDiskFirstCentre) / kDiskSpacing), 0L, static_cast<long>(kBatchesGridSide - 1));
  const auto distance = std::hypot(point.x - (kDiskFirstCentre + kDiskSpacing * static_cast<double>(column)),
                                   point.y - (kDiskFirstCentre + kDiskSpacing * static_cast<double>(row)));
  return {static_cast<std::size_t>(kBatchesGridSide * row + column), distance};
}

void checkBatches(GmanImage const& image) {
  auto clear = Tally();
  auto onDisk = std::vector<Tally>(kBatchesGridSide * kBatchesGridSide);
  for (auto row = 0; row < kBatchesImageSize; ++row) {
    for (auto column = 0; column < kBatchesImageSize; ++column) {
      const auto pixel = pixelAt(image, column, row);
      const auto disk = nearestDisk(centreOf(column, row));
      if (disk.distance <= kDiskReach) {
        onDisk[disk.index].record(reads(pixel, kOneGreenLayerOverRed), column, row);
      } else if (disk.distance >= kClearOfDisks) {
        clear.record(reads(pixel, kRed), column, row);
      }
    }
  }

  auto badDisks = 0;
  auto leastInspected = std::numeric_limits<int>::max();
  auto firstBad = -1;
  for (auto disk = 0; disk < static_cast<int>(onDisk.size()); ++disk) {
    auto const& tally = onDisk[static_cast<std::size_t>(disk)];
    leastInspected = std::min(leastInspected, tally.inspected);
    if (tally.misses == 0) {
      continue;
    }
    if (badDisks == 0) {
      firstBad = disk;
    }
    ++badDisks;
  }

  check(leastInspected >= kMinPixelsPerDisk, "batches: every disk has at least " + std::to_string(kMinPixelsPerDisk) +
                                                 " inspected pixels, the least " + std::to_string(leastInspected));
  check(clear.inspected >= kMinPixelsClearOfDisks,
        "batches: " + std::to_string(clear.inspected) + " pixels lie clear of every disk");
  check(clear.misses == 0, "batches: every pixel clear of the disks reads the opaque quad" + clear.missesText());
  check(badDisks == 0, "batches: every disk reads one layer over the quad" + badDiskText(onDisk, badDisks, firstBad));
}

// The composite of the cards over the pixel centre, front to back, or nothing when a card edge lies within kInset.
std::optional<Colour> cardsAt(Point const& centre) {
  auto order = std::vector<std::size_t>();
  for (auto i = std::size_t{0}; i < kCards.size(); ++i) {
    const auto distance = signedDistance(corners(kCards[i].rect), centre);
    if (std::abs(distance) < kInset) {
      return std::nullopt;
    }
    if (distance < 0.0) {
      order.push_back(i);
    }
  }
  std::ranges::stable_sort(order, [](std::size_t a, std::size_t b) { return kCards[a].worldZ < kCards[b].worldZ; });

  auto opaqueDepth = std::numeric_limits<double>::max();
  for (const auto i : order) {
    if (kCards[i].opacity >= 1.0) {
      opaqueDepth = std::min(opaqueDepth, kCameraDistance + kCards[i].worldZ);
    }
  }

  auto result = Colour{0.0, 0.0, 0.0, 0.0};
  auto transmitted = 1.0;
  for (const auto i : order) {
    auto const& card = kCards[i];
    if (kCameraDistance + card.worldZ >= opaqueDepth && card.opacity < 1.0) {
      continue;
    }
    result.red += transmitted * card.opacity * card.colour.red;
    result.green += transmitted * card.opacity * card.colour.green;
    result.blue += transmitted * card.opacity * card.colour.blue;
    transmitted *= 1.0 - card.opacity;
    if (card.opacity >= 1.0) {
      break;
    }
  }
  result.alpha = kChannelMax * (1.0 - transmitted);
  return result;
}

void checkCards(GmanImage const& image) {
  auto found = Tally();
  for (auto row = 0; row < kCardsImageSize; ++row) {
    for (auto column = 0; column < kCardsImageSize; ++column) {
      const auto expected = cardsAt(centreOf(column, row));
      if (!expected) {
        continue;
      }
      found.record(reads(pixelAt(image, column, row), *expected), column, row);
    }
  }
  check(found.inspected >= kMinCardPixels,
        "cards: " + std::to_string(found.inspected) + " pixels lie clear of every card edge");
  check(found.misses == 0, "cards: equal-depth cards composite in the order they are drawn" + found.missesText());
}

struct SliverTally {
  int inside = 0;
  int outside = 0;
  int doubled = 0;
  int holes = 0;
  int strays = 0;
  int firstColumn = 0;
  int firstRow = 0;

  int misses() const { return doubled + holes + strays; }

  std::string missesText() const {
    if (misses() == 0) {
      return "";
    }
    return ", but " + std::to_string(doubled) + " read two layers, " + std::to_string(holes) + " read none and " +
           std::to_string(strays) + " outside read some, the first at " + pixelText(firstColumn, firstRow);
  }
};

SliverTally sliverTally(GmanImage const& image, std::vector<Point> const& silhouette) {
  auto found = SliverTally();
  for (auto row = 0; row < kSliverImageSize; ++row) {
    for (auto column = 0; column < kSliverImageSize; ++column) {
      const auto distance = signedDistance(silhouette, centreOf(column, row));
      if (std::abs(distance) < kInset) {
        continue;
      }
      const auto alpha = static_cast<double>(TIFFGetA(pixelAt(image, column, row)));
      const auto before = found.misses();
      if (distance < 0.0) {
        ++found.inside;
        found.doubled += alpha > kOneLayerAlpha + kTolerance ? 1 : 0;
        found.holes += alpha < kOneLayerAlpha - kTolerance ? 1 : 0;
      } else {
        ++found.outside;
        found.strays += alpha > kTolerance ? 1 : 0;
      }
      if (before == 0 && found.misses() == 1) {
        found.firstColumn = column;
        found.firstRow = row;
      }
    }
  }
  return found;
}

void checkSliver(GmanImage const& image, std::vector<Point> const& silhouette, std::string const& label) {
  const auto found = sliverTally(image, silhouette);
  check(found.inside >= kMinSliverInside && found.outside >= kMinSliverOutside,
        label + ": " + std::to_string(found.inside) + " pixels lie 3 pixels inside and " +
            std::to_string(found.outside) + " lie 3 pixels outside");
  check(found.misses() == 0,
        label + ": every pixel well inside reads one layer and every pixel well outside none" + found.missesText());
}

void checkMagnified(GmanImage const& image) { checkSliver(image, kSliver, "magnified"); }

void checkClipped(GmanImage const& image) { checkSliver(image, kClippedSliver, "clipped"); }

void checkCover(GmanImage const& image) {
  auto found = Tally();
  for (auto row = std::uint32_t{0}; row < kCoverHeight; ++row) {
    for (auto column = std::uint32_t{0}; column < kCoverWidth; ++column) {
      found.record(reads(image.at(column, row), kOneGreenLayerOverRed), static_cast<int>(column),
                   static_cast<int>(row));
    }
  }
  check(found.inspected == static_cast<int>(kCoverWidth * kCoverHeight),
        "cover: " + std::to_string(found.inspected) + " pixels inspected");
  check(found.misses == 0, "cover: every pixel reads one layer over the opaque surface" + found.missesText());
}

struct Fixture {
  std::string name;
  std::uint32_t width;
  std::uint32_t height;
  void (*check)(GmanImage const&);
};

const std::vector<Fixture> kFixtures = {
    {"batches", kBatchesImageSize, kBatchesImageSize, checkBatches},
    {"cards", kCardsImageSize, kCardsImageSize, checkCards},
    {"magnified", kSliverImageSize, kSliverImageSize, checkMagnified},
    {"cover", kCoverWidth, kCoverHeight, checkCover},
    {"clipped", kSliverImageSize, kSliverImageSize, checkClipped},
};

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 4) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib-dir> <batches|cards|magnified|cover|clipped>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);
  const auto name = std::string(argv[3]);

  const auto found = std::ranges::find(kFixtures, name, &Fixture::name);
  if (found == kFixtures.end()) {
    std::fprintf(stderr, "%s: no fixture named %s\n", argv[0], name.c_str());
    return 2;
  }

  const auto image = render(gman, ribDir, found->name, found->width, found->height);
  if (image) {
    found->check(*image);
  }
  return checkSummary(kSummary);
}
