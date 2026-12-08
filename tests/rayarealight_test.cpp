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
 * The ray tracer lights a matte wall from an area emitter as the path tracer
 * does. Each tests/rib/rayarealight_*.rib fixture is direct-only by
 * construction: a black emitter and blocker, one receiving plane and a black
 * background, so the path tracer reaches light only by next-event estimation
 * or a BSDF draw from the wall.
 *
 * Without arguments beyond the gman binary and the fixture directory, the test
 * checks Option "raytracer" "integer lightsamples" on copies of the sphere
 * fixture: it changes the draws only through its value, and a value below 1 or
 * one that is not an integer reads as the default of 4. The deprecated
 * arealightsamples sets the draws alone, warning of its deprecation, while
 * lightsamples is absent; an invalid lightsamples still counts as set.
 *
 * With --statistical, each fixture renders under both renderers and the ray
 * tracer's mean over a lit block and over the blocker's penumbra agrees with
 * the path tracer's within a tolerance of four standard errors of the two
 * renderers' noise plus a bias budget: 1.5% on the lit block, 4% on the
 * penumbra. The glass fixture, which puts a clear slab in front of the
 * emitter, checks the lit block alone, and its lit block over the panel
 * fixture's reads the two faces' transmittance. More draws per shading point
 * sit closer to the path tracer. Each block read renders through a CropWindow
 * over the lit and penumbra blocks grown by one pixel, the reach of the
 * default Gaussian filter.
 */

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <tiffio.h>

#include "check.h"
#include "cropwindow.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr PixelBlock kLit = {28, 6, 4, 4};
constexpr PixelBlock kPenumbra = {28, 13, 4, 4};
constexpr uint32_t kFilterReach = 1;
constexpr PixelBlock kCrop = grownBlock(enclosingBlock(kLit, kPenumbra), kFilterReach);

constexpr double kLitTolerance = 0.015;
constexpr double kPenumbraTolerance = 0.04;
constexpr double kLitFloor = 64.0;
constexpr double kPenumbraFloor = 16.0;
constexpr double kPenumbraShare = 0.5;
constexpr double kGlassRatioLow = 0.90;
constexpr double kGlassRatioHigh = 0.94;
constexpr double kDrawsErrorShare = 0.5;

constexpr std::size_t kChannels = 3;

char const* const kRayTracer = "gmanraytracer";
char const* const kPathTracer = "gmanpathtracer";

constexpr char const* kSphereFixture = "rayarealight_sphere";
constexpr char const* kDisplayLine = "Display \"rayarealight_sphere.tif\" \"file\" \"rgba\"";
constexpr char const* kFormatLine = "Format 64 48 1";
constexpr char const* kPixelSamplesLine = "PixelSamples 2 2";
constexpr char const* kDrawsLine = "Option \"raytracer\" \"integer lightsamples\" [64]";
constexpr char const* kDeprecationWarning =
    "gmanraytracer: Option \"raytracer\" \"arealightsamples\" is deprecated; use \"lightsamples\".";
constexpr char const* kInvalidWarning = "gmanraytracer: Option \"raytracer\" \"lightsamples\" must be an integer of "
                                        "at least 1; using 4 for area lights and 16 for the dome.";
constexpr char const* kInvalidAliasWarning =
    "gmanraytracer: Option \"raytracer\" \"arealightsamples\" must be an integer of at least 1; using 4.";

constexpr char const* kStatisticalFlag = "--statistical";

using Mean = std::array<double, kChannels>;

struct Fixture {
  char const* name;
  bool penumbra;
};

struct Reading {
  CroppedImage image;
  Mean lit{};
  Mean penumbra{};
};

struct Pair {
  Reading ray;
  Reading path;
};

double channelOf(uint32_t pixel, std::size_t channel) {
  if (channel == 0) {
    return TIFFGetR(pixel);
  }
  if (channel == 1) {
    return TIFFGetG(pixel);
  }
  return TIFFGetB(pixel);
}

Mean blockMean(CroppedImage const& image, PixelBlock const& block) {
  auto mean = Mean{};
  for (auto y = block.y; y < block.y + block.height; ++y) {
    for (auto x = block.x; x < block.x + block.width; ++x) {
      for (auto channel = std::size_t{0}; channel < kChannels; ++channel) {
        mean[channel] += channelOf(image.at(x, y), channel);
      }
    }
  }
  const auto count = static_cast<double>(block.width) * static_cast<double>(block.height);
  for (auto& value : mean) {
    value /= count;
  }
  return mean;
}

std::string describe(Mean const& mean) {
  return "(" + std::to_string(mean[0]) + ", " + std::to_string(mean[1]) + ", " + std::to_string(mean[2]) + ")";
}

bool sameImage(GmanImage const& a, GmanImage const& b) {
  return a.ok && b.ok && a.width == b.width && a.height == b.height && a.raster == b.raster;
}

struct Render {
  GmanImage image;
  std::string output;
};

Render renderWithOutput(std::string const& gman, std::string const& renderer, std::string const& rib,
                        std::string const& tif) {
  std::remove(tif.c_str());
  const auto run = runGman(gman, {"-r", renderer, rib});
  check(run.exitStatus == 0, renderer + " renders " + rib + " (exit " + std::to_string(run.exitStatus) + ")");
  auto image = readGmanTIFF(tif);
  check(image.ok, renderer + ": " + tif + " reads back");
  return {std::move(image), run.output};
}

GmanImage renderTo(std::string const& gman, std::string const& renderer, std::string const& rib,
                   std::string const& tif) {
  return renderWithOutput(gman, renderer, rib, tif).image;
}

CroppedImage croppedImage(GmanImage image, std::string const& what) {
  auto cropped = CroppedImage{std::move(image), kCrop};
  check(!cropped.image.ok || cropped.ok(), what + " measures the cropped block");
  return cropped;
}

Reading readingOf(CroppedImage image) {
  auto reading = Reading{};
  reading.lit = blockMean(image, kLit);
  reading.penumbra = blockMean(image, kPenumbra);
  reading.image = std::move(image);
  return reading;
}

bool renderPair(std::string const& gman, std::string const& ribDir, std::string const& name, Pair& pair) {
  const auto rib = name + ".rib";
  const auto tif = name + ".tif";
  if (!writeCroppedRib(ribDir + "/" + rib, rib, kCrop)) {
    check(false, name + ": the fixture writes with a CropWindow after its Format line");
    return false;
  }
  auto ray = renderTo(gman, kRayTracer, rib, tif);
  auto path = renderTo(gman, kPathTracer, rib, tif);
  if (!ray.ok || !path.ok) {
    return false;
  }
  auto rayImage = croppedImage(std::move(ray), std::string(kRayTracer) + ": " + tif);
  auto pathImage = croppedImage(std::move(path), std::string(kPathTracer) + ": " + tif);
  if (!rayImage.ok() || !pathImage.ok()) {
    return false;
  }
  pair.ray = readingOf(std::move(rayImage));
  pair.path = readingOf(std::move(pathImage));
  return true;
}

void checkSetup(Pair const& pair, std::string const& name) {
  for (auto channel = std::size_t{0}; channel < kChannels; ++channel) {
    const auto label = name + " channel " + std::to_string(channel) + " setup: ";
    check(pair.path.lit[channel] > kLitFloor,
          label + "the path tracer's lit block exceeds 64 levels, " + describe(pair.path.lit));
    check(pair.path.penumbra[channel] > kPenumbraFloor &&
              pair.path.penumbra[channel] < kPenumbraShare * pair.path.lit[channel],
          label + "the path tracer's penumbra block exceeds 16 levels and lies below half the lit block, " +
              describe(pair.path.penumbra));
  }
}

void checkAgreement(Pair const& pair, Fixture const& fixture) {
  for (auto channel = std::size_t{0}; channel < kChannels; ++channel) {
    const auto label = std::string(fixture.name) + " channel " + std::to_string(channel) + ": ";
    const auto lit = pair.ray.lit[channel] / pair.path.lit[channel] - 1.0;
    std::printf("%slit: ray %.4f, path %.4f, ratio - 1 %+.4f, tolerance %.3f\n", label.c_str(), pair.ray.lit[channel],
                pair.path.lit[channel], lit, kLitTolerance);
    check(std::fabs(lit) <= kLitTolerance, label + "the ray tracer's lit block is within " +
                                               std::to_string(kLitTolerance * 100.0) + "% of the path tracer's (" +
                                               std::to_string(lit * 100.0) + "%)");
    if (!fixture.penumbra) {
      continue;
    }
    const auto penumbra = pair.ray.penumbra[channel] / pair.path.penumbra[channel] - 1.0;
    std::printf("%spenumbra: ray %.4f, path %.4f, ratio - 1 %+.4f, tolerance %.3f\n", label.c_str(),
                pair.ray.penumbra[channel], pair.path.penumbra[channel], penumbra, kPenumbraTolerance);
    check(std::fabs(penumbra) <= kPenumbraTolerance,
          label + "the ray tracer's penumbra block is within " + std::to_string(kPenumbraTolerance * 100.0) +
              "% of the path tracer's (" + std::to_string(penumbra * 100.0) + "%)");
  }
}

void checkGlassTransmittance(Pair const& glass, Pair const& panel) {
  for (auto channel = std::size_t{0}; channel < kChannels; ++channel) {
    const auto label = "glass over panel, channel " + std::to_string(channel) + ": ";
    const auto ray = glass.ray.lit[channel] / panel.ray.lit[channel];
    const auto path = glass.path.lit[channel] / panel.path.lit[channel];
    std::printf("%s ray tracer %.4f, path tracer %.4f\n", label.c_str(), ray, path);
    check(ray >= kGlassRatioLow && ray <= kGlassRatioHigh,
          label + "the ray tracer's lit block is " + std::to_string(ray) + " of the panel's, in [0.90, 0.94]");
    check(path >= kGlassRatioLow && path <= kGlassRatioHigh,
          label + "the path tracer's lit block is " + std::to_string(path) + " of the panel's, in [0.90, 0.94]");
  }
}

std::string fixtureText(std::string const& ribDir, std::string const& name) {
  return readTextFile(ribDir + "/" + name + ".rib");
}

// text with each line that equals a key of edits replaced by that key's value,
// the whole line dropped when the value is empty. A key that equals no line of
// text fails a check, so a variant cannot silently render the unedited fixture.
std::string withLines(std::string const& text, std::map<std::string, std::string> const& edits,
                      std::string const& label) {
  auto found = std::map<std::string, bool>();
  auto in = std::istringstream(text);
  auto out = std::ostringstream();
  auto line = std::string();
  while (std::getline(in, line)) {
    auto const edit = edits.find(line);
    if (edit == edits.end()) {
      out << line << "\n";
      continue;
    }
    found[line] = true;
    if (!edit->second.empty()) {
      out << edit->second << "\n";
    }
  }
  for (auto const& edit : edits) {
    check(found[edit.first], label + ": the fixture holds the line " + edit.first);
  }
  return out.str();
}

void writeFile(std::string const& path, std::string const& text) {
  auto out = std::ofstream(path, std::ios::binary | std::ios::trunc);
  out << text;
}

std::string displayLine(std::string const& name) { return "Display \"" + name + ".tif\" \"file\" \"rgba\""; }

std::string drawsLine(std::string const& typeAndName, std::string const& value) {
  return "Option \"raytracer\" \"" + typeAndName + "\" [" + value + "]";
}

// The root-mean-square of ray's reading minus path's over the penumbra block,
// every channel pooled.
double penumbraRms(CroppedImage const& ray, CroppedImage const& path) {
  auto sum = 0.0;
  for (auto y = kPenumbra.y; y < kPenumbra.y + kPenumbra.height; ++y) {
    for (auto x = kPenumbra.x; x < kPenumbra.x + kPenumbra.width; ++x) {
      for (auto channel = std::size_t{0}; channel < kChannels; ++channel) {
        const auto difference = channelOf(ray.at(x, y), channel) - channelOf(path.at(x, y), channel);
        sum += difference * difference;
      }
    }
  }
  return std::sqrt(sum / (static_cast<double>(kPenumbra.width) * kPenumbra.height * kChannels));
}

void checkMoreDrawsSitCloser(std::string const& gman, std::string const& ribDir, Pair const& sphere) {
  const auto name = std::string("rayarealight_draws");
  const auto text =
      withLines(fixtureText(ribDir, kSphereFixture),
                {{kDisplayLine, displayLine(name)}, {kDrawsLine, drawsLine("integer lightsamples", "4")}}, "draws");
  const auto croppedText = croppedRib(text, kCrop);
  check(!croppedText.empty(), "draws: the fixture holds a Format line to crop after");
  writeFile(name + ".rib", croppedText);
  auto few = renderTo(gman, kRayTracer, name + ".rib", name + ".tif");
  if (!few.ok) {
    return;
  }
  const auto fewImage = croppedImage(std::move(few), "draws: " + name + ".tif");
  if (!fewImage.ok()) {
    return;
  }
  const auto fewRms = penumbraRms(fewImage, sphere.path.image);
  const auto manyRms = penumbraRms(sphere.ray.image, sphere.path.image);
  std::printf("penumbra rms against the path tracer: 4 draws %.4f, 64 draws %.4f, ratio %.4f\n", fewRms, manyRms,
              manyRms / fewRms);
  check(manyRms <= kDrawsErrorShare * fewRms,
        "the ray tracer at 64 draws is at most half as far from the path tracer, in rms over the penumbra, as at 4 "
        "draws (" +
            std::to_string(manyRms) + " against " + std::to_string(fewRms) + ")");
}

struct CountVariant {
  char const* label;
  std::string drawsOption;
};

Render renderCountVariant(std::string const& gman, std::string const& ribDir, CountVariant const& variant,
                          std::string const& name) {
  const auto text = withLines(fixtureText(ribDir, kSphereFixture),
                              {{kDisplayLine, displayLine(name)},
                               {kFormatLine, "Format 16 12 1"},
                               {kPixelSamplesLine, "PixelSamples 1 1"},
                               {kDrawsLine, variant.drawsOption}},
                              variant.label);
  writeFile(name + ".rib", text);
  return renderWithOutput(gman, kRayTracer, name + ".rib", name + ".tif");
}

std::size_t occurrences(std::string const& text, std::string const& needle) {
  auto count = std::size_t{0};
  for (auto at = text.find(needle); at != std::string::npos; at = text.find(needle, at + needle.size())) {
    ++count;
  }
  return count;
}

void checkDrawCountOption(std::string const& gman, std::string const& ribDir) {
  const auto integer = std::string("integer lightsamples");
  const auto alias = std::string("integer arealightsamples");
  const auto variants = std::vector<CountVariant>{
      {"absent", ""},
      {"four", drawsLine(integer, "4")},
      {"sixteen", drawsLine(integer, "16")},
      {"zero", drawsLine(integer, "0")},
      {"negative", drawsLine(integer, "-3")},
      {"float", drawsLine("float lightsamples", "8")},
      {"alias", drawsLine(alias, "16")},
      {"aliasWithFour", drawsLine(alias, "16") + "\n" + drawsLine(integer, "4")},
      {"aliasWithZero", drawsLine(alias, "16") + "\n" + drawsLine(integer, "0")},
      {"aliasInvalid", drawsLine(alias, "0")},
      {"aliasInvalidWithFour", drawsLine(alias, "0") + "\n" + drawsLine(integer, "4")},
  };
  auto renders = std::map<std::string, Render>();
  for (auto const& variant : variants) {
    renders[variant.label] =
        renderCountVariant(gman, ribDir, variant, std::string("rayarealight_count_") + variant.label);
  }

  auto const& absent = renders["absent"].image;
  auto const& four = renders["four"].image;
  auto const& sixteen = renders["sixteen"].image;
  check(sameImage(absent, four), "draw count: an absent option renders as 4 draws do");
  check(four.ok && sixteen.ok && !sameImage(sixteen, four), "draw count: 16 draws render differently from 4");
  for (auto const* label : {"zero", "negative", "float"}) {
    check(sameImage(renders[label].image, absent),
          std::string("draw count ") + label + ": an invalid option renders as 4 draws do");
  }
  check(sameImage(renders["alias"].image, sixteen), "draw count: arealightsamples 16 alone renders as 16 draws do");
  check(sameImage(renders["aliasWithFour"].image, four), "draw count: lightsamples 4 wins over arealightsamples 16");
  check(sameImage(renders["aliasWithZero"].image, absent),
        "draw count: an invalid lightsamples still counts as set, so arealightsamples 16 does not apply");
  check(sameImage(renders["aliasInvalid"].image, absent),
        "draw count: an invalid arealightsamples alone renders as 4 draws do");
  check(sameImage(renders["aliasInvalidWithFour"].image, four),
        "draw count: lightsamples 4 wins over an invalid arealightsamples");

  for (auto const& variant : variants) {
    auto const& output = renders[variant.label].output;
    const auto named = variant.drawsOption.find("arealightsamples") != std::string::npos;
    check(occurrences(output, kDeprecationWarning) == (named ? 1u : 0u),
          std::string("draw count ") + variant.label +
              ": the deprecation warning prints once if and only if arealightsamples is named");
  }
  for (auto const* label : {"zero", "negative", "float", "aliasWithZero"}) {
    check(occurrences(renders[label].output, kInvalidWarning) == 1,
          std::string("draw count ") + label + ": an invalid lightsamples warns once, naming both defaults");
  }
  for (auto const& variant : variants) {
    const auto invalid = std::string(variant.label).starts_with("aliasInvalid");
    check(occurrences(renders[variant.label].output, kInvalidAliasWarning) == (invalid ? 1u : 0u),
          std::string("draw count ") + variant.label +
              ": the invalid-value warning for arealightsamples prints once if and only if its value is invalid");
  }
}

void runDefault(std::string const& gman, std::string const& ribDir) { checkDrawCountOption(gman, ribDir); }

void runStatistical(std::string const& gman, std::string const& ribDir) {
  auto pairs = std::map<std::string, Pair>();
  for (auto const& fixture : {Fixture{"rayarealight_sphere", true}, Fixture{"rayarealight_disk", true},
                              Fixture{"rayarealight_panel", true}, Fixture{"rayarealight_glass", false}}) {
    auto& pair = pairs[fixture.name];
    if (!renderPair(gman, ribDir, fixture.name, pair)) {
      continue;
    }
    checkSetup(pair, fixture.name);
    checkAgreement(pair, fixture);
  }

  if (pairs["rayarealight_glass"].ray.image.ok() && pairs["rayarealight_panel"].ray.image.ok()) {
    checkGlassTransmittance(pairs["rayarealight_glass"], pairs["rayarealight_panel"]);
  }
  if (pairs[kSphereFixture].ray.image.ok() && pairs[kSphereFixture].path.image.ok()) {
    checkMoreDrawsSitCloser(gman, ribDir, pairs[kSphereFixture]);
  }
}

} // namespace

int main(int argc, char* argv[]) {
  const auto statistical = argc == 4 && std::string(argv[3]) == kStatisticalFlag;
  if (argc < 3 || argc > 4 || (argc == 4 && !statistical)) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib dir> [%s]\n", argv[0], kStatisticalFlag);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);

  if (statistical) {
    runStatistical(gman, ribDir);
    return checkSummary("the ray tracer's area-lit blocks agree with the path tracer's");
  }
  runDefault(gman, ribDir);
  return checkSummary("the ray tracer's draw count follows its option");
}
