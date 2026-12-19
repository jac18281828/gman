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
 * environment(), MakeLatLongEnvironment and shinymetal (RISpec 3.2
 * Sec 7.1.2, Sec 15.7.2, Appendix A.2.4), proved in three parts matching
 * this task's three commits:
 *
 *  - toWorld and the camera-to-world matrix reaching the shading path
 *    (commit 1);
 *  - gman::makeLatLongEnvironment's writer and environment()'s lookup,
 *    direct and through RIB (commit 2);
 *  - shinymetal rendered under three camera orientations (commit 3).
 *
 * Writes its own maps into its working directory, as tests/texture_test.cpp
 * writes its checker.
 */

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include <tiffio.h>

#include "check.h"
#include "gmanattributes.h"
#include "gmanmath.h"
#include "gmanmatrix4.h"
#include "gmanobject.h"
#include "gmanoptions.h"
#include "gmanparameterlist.h"
#include "gmanrasterprimitivefactory.h"
#include "gmanshaderenvironment.h"
#include "gmantexture.h"
#include "gmantransform.h"
#include "gmanvector.h"
#include "gmanvertex.h"
#include "gmanworld.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

const RtFloat kTightTol = (RtFloat)1.0e-5;

bool near(RtFloat a, RtFloat b, RtFloat tol) { return std::fabs(a - b) <= tol; }

void checkVectorNear(GMANVector const& got, GMANVector const& want, RtFloat tol, std::string const& what) {
  check(near(got.getX(), want.getX(), tol) && near(got.getY(), want.getY(), tol) && near(got.getZ(), want.getZ(), tol),
        what + ": got (" + std::to_string(got.getX()) + ", " + std::to_string(got.getY()) + ", " +
            std::to_string(got.getZ()) + "), want (" + std::to_string(want.getX()) + ", " +
            std::to_string(want.getY()) + ", " + std::to_string(want.getZ()) + ")");
}

void checkColorNear(GMANColor const& got, GMANColor const& want, RtFloat tol, std::string const& what) {
  check(near(got.getRed(), want.getRed(), tol) && near(got.getGreen(), want.getGreen(), tol) &&
            near(got.getBlue(), want.getBlue(), tol),
        what + ": got (" + std::to_string(got.getRed()) + ", " + std::to_string(got.getGreen()) + ", " +
            std::to_string(got.getBlue()) + "), want (" + std::to_string(want.getRed()) + ", " +
            std::to_string(want.getGreen()) + ", " + std::to_string(want.getBlue()) + ")");
}

// ---- toWorld and the plumbing (commit 1) ----

// AGENTS.md's row-vector convention: gman::rot's own y-axis matrix
// gives v' = (x*cos(a) + z*sin(a), y, -x*sin(a) + z*cos(a)) -- calibrated
// against tests/rib/rotate.rib's own comment ("Rotate 90 0 1 0 turns the
// world x axis onto -z", i.e. (1,0,0) -> (0,0,-1) under this same matrix).
// At a=90 degrees, (0,0,1) -> (1,0,0).
void testToWorldRotatesDirection() {
  auto env = GMANSurfaceEnv();
  auto m = GMANMatrix4();
  m = m * gman::rot<RtFloat>((RtFloat)(std::numbers::pi / 2.0), 0, 1, 0);
  // A translation must not move a direction: toWorld is RSL's
  // vtransform("current", "world", v), which reads only cameraToWorld's
  // upper-left 3x3. Folded in here to prove exactly that.
  m = m * gman::trans<RtFloat>((RtFloat)3.0, (RtFloat)-7.0, (RtFloat)11.0);
  env.cameraToWorld = m;

  const auto world = env.toWorld(GMANVector((RtFloat)0.0, (RtFloat)0.0, (RtFloat)1.0));
  checkVectorNear(world, GMANVector((RtFloat)1.0, (RtFloat)0.0, (RtFloat)0.0), kTightTol,
                  "toWorld: a 90-deg Y rotation maps (0,0,1) to (1,0,0)");
}

// Call getRSSphere directly with a GMANOptions carrying the same rotation
// and a test-local shader (tests/camerashader_test_plugin.cpp) that encodes
// se.cameraToWorld's [0][0], [0][2] and [2][0] entries into Ci -- the only
// channel a dlopen'd module and its caller share. For the rotation above,
// [0][0]=cos(90)=0, [0][2]=-sin(90)=-1, [2][0]=sin(90)=1.
void testMatrixReachesShader() {
  auto options = GMANOptions();
  auto m = GMANMatrix4();
  m = m * gman::rot<RtFloat>((RtFloat)(std::numbers::pi / 2.0), 0, 1, 0);
  options.setCameraToWorld(m);

  auto attr = GMANAttributes();
  auto emptyPl = GMANParameterList();
  auto textures = gman::TextureRegistry();
  attr.setSurface("camerashader", emptyPl, textures);

  auto factory = GMANRasterPrimitiveFactory();
  auto spherePl = GMANParameterList();
  auto transform = GMANTransform(); // identity

  auto prim = factory.getRSSphere((RtFloat)1.0, (RtFloat)-1.0, (RtFloat)1.0, (RtFloat)360.0, spherePl, options, attr,
                                  transform);
  // The static world keeps prim alive to exit.
  auto builder = gman::WorldBuilder();
  auto* object = dynamic_cast<GMANObject*>(prim.get());
  builder.add(std::move(prim));
  static const auto world = std::move(builder).freeze();

  check(object != nullptr, "plumbing: getRSSphere returns an object");
  if (!object) {
    return;
  }
  const auto vertices = object->vertices();
  check(!vertices.empty(), "plumbing: object has a vertex");
  if (vertices.empty()) {
    return;
  }
  checkColorNear(vertices.front().getColor(), GMANColor((RtFloat)0.0, (RtFloat)-1.0, (RtFloat)1.0), (RtFloat)1.0e-4,
                 "plumbing: GMANOptions's camera-to-world reaches "
                 "GMANSurfaceEnv::cameraToWorld through getRSSphere");
}

// ---- the writer and the lookup (commit 2) ----

const int kLatLongWidth = 8;
const int kLatLongHeight = 4;

// Every texel a distinct colour: R varies with column (longitude), G with
// row (latitude), B disambiguates the pair outright -- an asymmetric map
// is what makes a swapped axis, a flipped latitude or a mirrored longitude
// change a colour.
unsigned char latLongByte(int channel, int i, int j) {
  switch (channel) {
  case 0:
    return (unsigned char)(i * 255 / (kLatLongWidth - 1));
  case 1:
    return (unsigned char)(j * 255 / (kLatLongHeight - 1));
  default:
    return (unsigned char)((i * kLatLongHeight + j) * 255 / (kLatLongWidth * kLatLongHeight - 1));
  }
}

GMANColor latLongTexel(int i, int j) {
  return GMANColor((RtFloat)latLongByte(0, i, j) / (RtFloat)255.0, (RtFloat)latLongByte(1, i, j) / (RtFloat)255.0,
                   (RtFloat)latLongByte(2, i, j) / (RtFloat)255.0);
}

// The plain RGB TIFF gman::makeLatLongEnvironment's own "picture" argument
// reads -- not yet tagged as an environment; the writer adds that.
bool writeLatLongPicture(std::string const& path) {
  auto* tif = TIFFOpen(path.c_str(), "w");
  if (tif == nullptr) {
    return false;
  }
  TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, (uint32_t)kLatLongWidth);
  TIFFSetField(tif, TIFFTAG_IMAGELENGTH, (uint32_t)kLatLongHeight);
  TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 8);
  TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, 3);
  TIFFSetField(tif, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
  TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB);
  TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, 1);

  auto ok = true;
  for (auto j = 0; j < kLatLongHeight && ok; ++j) {
    auto row = std::vector<unsigned char>((std::size_t)kLatLongWidth * 3);
    for (auto i = 0; i < kLatLongWidth; ++i) {
      row[(std::size_t)i * 3 + 0] = latLongByte(0, i, j);
      row[(std::size_t)i * 3 + 1] = latLongByte(1, i, j);
      row[(std::size_t)i * 3 + 2] = latLongByte(2, i, j);
    }
    ok = TIFFWriteScanline(tif, row.data(), (uint32_t)j, 0) >= 0;
  }
  TIFFClose(tif);
  return ok;
}

// RISpec 3.2 Sec 7.1.2's own formula, applied as written (handedness
// included -- gman is left-handed and latlong maps are handedness-
// sensitive): x=cos(lon)cos(lat), y=sin(lon)cos(lat), z=sin(lat).
GMANVector directionAt(RtFloat lon, RtFloat lat) {
  return GMANVector((RtFloat)(std::cos(lon) * std::cos(lat)), (RtFloat)(std::sin(lon) * std::cos(lat)),
                    (RtFloat)std::sin(lat));
}

// Texel (i, j)'s own centre direction, RISpec's lat-long picture: longitude
// 0 at the left, 360 at the right; latitude -90 at the bottom, 90 at the
// top.
GMANVector texelCentreDirection(int i, int j) {
  auto lon = (RtFloat)(2.0 * std::numbers::pi * (i + 0.5) / kLatLongWidth);
  auto lat = (RtFloat)(std::numbers::pi / 2.0 - std::numbers::pi * (j + 0.5) / kLatLongHeight);
  return directionAt(lon, lat);
}

std::string readAsciiTag(std::string const& path, ttag_t tag) {
  auto* tif = TIFFOpen(path.c_str(), "r");
  if (tif == nullptr) {
    return std::string();
  }
  char* value = nullptr;
  auto result = std::string();
  if (TIFFGetField(tif, tag, &value) && value != nullptr) {
    result = value;
  }
  TIFFClose(tif);
  return result;
}

bool fileExists(std::string const& path) { return std::filesystem::exists(path); }

// Direct lookups: environment(map, R) at every texel centre returns that
// texel's colour, independent of R's own length (RISpec: "the length of
// this vector is unimportant").
void testDirectLookups(gman::Texture const& map) {
  auto env = GMANSurfaceEnv();
  for (auto i = 0; i < kLatLongWidth; ++i) {
    for (auto j = 0; j < kLatLongHeight; ++j) {
      auto r = texelCentreDirection(i, j);
      const auto what = "environment: texel (" + std::to_string(i) + ", " + std::to_string(j) + ")";
      checkColorNear(env.environment(map, r), latLongTexel(i, j), (RtFloat)1.0e-4, what);
      checkColorNear(env.environment(map, r * (RtFloat)1.0e3), latLongTexel(i, j), (RtFloat)1.0e-4, what + " (*1e3)");
      checkColorNear(env.environment(map, r * (RtFloat)1.0e-3), latLongTexel(i, j), (RtFloat)1.0e-4, what + " (*1e-3)");
      checkColorNear(env.environment(map, r * (RtFloat)1.0e-12), latLongTexel(i, j), (RtFloat)1.0e-4,
                     what + " (*1e-12)");
    }
  }
  checkColorNear(env.environment(map, GMANVector((RtFloat)0.0, (RtFloat)0.0, (RtFloat)0.0)),
                 GMANColor((RtFloat)0.0, (RtFloat)0.0, (RtFloat)0.0), (RtFloat)1.0e-6,
                 "environment: R=0 returns black");
  const auto black = GMANColor((RtFloat)0.0, (RtFloat)0.0, (RtFloat)0.0);
  const auto infinity = std::numeric_limits<RtFloat>::infinity();
  const auto notANumber = std::numeric_limits<RtFloat>::quiet_NaN();
  checkColorNear(env.environment(map, GMANVector(infinity, (RtFloat)0.0, (RtFloat)0.0)), black, (RtFloat)1.0e-6,
                 "environment: R=(inf, 0, 0) returns black");
  checkColorNear(env.environment(map, GMANVector(notANumber, (RtFloat)0.0, (RtFloat)0.0)), black, (RtFloat)1.0e-6,
                 "environment: R=(NaN, 0, 0) returns black");
}

// A direction at lon just below 2*pi blends texel (7, j) with (0, j) --
// periodic wrap, not clamp holding (7, j) alone. s = 31/32 sits a quarter
// texel short of the wrap (texel 7's own centre is at s=7.5/8=0.9375), so
// gman::Texture::sample's bilinear weights are exactly 0.75 on texel 7 and
// 0.25 on texel 0 (wrapped from column 8).
void testLongitudeWraps(gman::Texture const& map) {
  auto env = GMANSurfaceEnv();
  const auto j = 1;
  auto lat = (RtFloat)(std::numbers::pi / 2.0 - std::numbers::pi * (j + 0.5) / kLatLongHeight);
  auto lon = (RtFloat)(2.0 * std::numbers::pi * (31.0 / 32.0));
  auto r = directionAt(lon, lat);

  auto c7 = latLongTexel(kLatLongWidth - 1, j);
  auto c0 = latLongTexel(0, j);
  auto want = GMANColor((RtFloat)0.75 * c7.getRed() + (RtFloat)0.25 * c0.getRed(),
                        (RtFloat)0.75 * c7.getGreen() + (RtFloat)0.25 * c0.getGreen(),
                        (RtFloat)0.75 * c7.getBlue() + (RtFloat)0.25 * c0.getBlue());
  checkColorNear(env.environment(map, r), want, (RtFloat)1.0e-3,
                 "environment: longitude just below 2*pi blends texel "
                 "(7, j) with (0, j)");
}

// The written file's tags, and the writer's failure shape.
void testWriterTagsAndFailures(std::string const& picture, std::string const& map) {
  std::remove(map.c_str());
  auto textures = gman::TextureRegistry();
  check(gman::makeLatLongEnvironment(picture.c_str(), map.c_str(), textures),
        "gman::makeLatLongEnvironment returns true");
  check(readAsciiTag(map, TIFFTAG_PIXAR_WRAPMODES) == "periodic,clamp",
        map + "'s TIFFTAG_PIXAR_WRAPMODES is \"periodic,clamp\"");
  check(readAsciiTag(map, TIFFTAG_PIXAR_TEXTUREFORMAT) == "LatLong Environment",
        map + "'s TIFFTAG_PIXAR_TEXTUREFORMAT is \"LatLong Environment\"");

  const auto emptyTarget = std::string("made_empty_name.env");
  std::remove(emptyTarget.c_str());
  check(!gman::makeLatLongEnvironment(picture.c_str(), "", textures),
        "gman::makeLatLongEnvironment with an empty texture name returns "
        "false");
  check(!fileExists(emptyTarget), emptyTarget + " is not written");

  const auto missingPictureTarget = std::string("made_missing_picture.env");
  std::remove(missingPictureTarget.c_str());
  check(!gman::makeLatLongEnvironment("environment_test_missing_9f3ab2.tif", missingPictureTarget.c_str(), textures),
        "gman::makeLatLongEnvironment with a missing picture returns false");
  check(!fileExists(missingPictureTarget), missingPictureTarget + " is not written");
}

// ---- the mirror (commit 3) ----

int runGman(std::string const& gman, std::string const& rib) { return ::runGman(gman, {rib}).exitStatus; }

const int kSixRegionWidth = 64;
const int kSixRegionHeight = 32;

enum Region {
  REGION_PLUS_X,
  REGION_MINUS_X,
  REGION_PLUS_Y,
  REGION_MINUS_Y,
  REGION_PLUS_Z,
  REGION_MINUS_Z,
};

GMANColor regionColor(Region r) {
  switch (r) {
  case REGION_PLUS_X:
    return GMANColor((RtFloat)1.0, (RtFloat)0.0, (RtFloat)0.0);
  case REGION_MINUS_X:
    return GMANColor((RtFloat)0.0, (RtFloat)1.0, (RtFloat)1.0);
  case REGION_PLUS_Y:
    return GMANColor((RtFloat)0.0, (RtFloat)1.0, (RtFloat)0.0);
  case REGION_MINUS_Y:
    return GMANColor((RtFloat)1.0, (RtFloat)0.0, (RtFloat)1.0);
  case REGION_PLUS_Z:
    return GMANColor((RtFloat)0.0, (RtFloat)0.0, (RtFloat)1.0);
  default: // REGION_MINUS_Z
    return GMANColor((RtFloat)1.0, (RtFloat)1.0, (RtFloat)0.0);
  }
}

// The nearest cube face to d, RISpec's own +x/-x/+y/-y/+z/-z direction
// formula: the region every point within 45 degrees of one axis belongs
// to, so each of the six spans a full hemisphere-quadrant, "well over"
// the few degrees a patch this small subtends from its own centre.
Region regionAt(GMANVector const& d) {
  auto ax = (RtFloat)std::fabs(d.getX());
  auto ay = (RtFloat)std::fabs(d.getY());
  auto az = (RtFloat)std::fabs(d.getZ());
  if (ax >= ay && ax >= az) {
    return d.getX() > 0 ? REGION_PLUS_X : REGION_MINUS_X;
  }
  if (ay >= az) {
    return d.getY() > 0 ? REGION_PLUS_Y : REGION_MINUS_Y;
  }
  return d.getZ() > 0 ? REGION_PLUS_Z : REGION_MINUS_Z;
}

bool writeSixRegionPicture(std::string const& path) {
  auto* tif = TIFFOpen(path.c_str(), "w");
  if (tif == nullptr) {
    return false;
  }
  TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, (uint32_t)kSixRegionWidth);
  TIFFSetField(tif, TIFFTAG_IMAGELENGTH, (uint32_t)kSixRegionHeight);
  TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 8);
  TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, 3);
  TIFFSetField(tif, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
  TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_RGB);
  TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, 1);

  auto ok = true;
  for (auto j = 0; j < kSixRegionHeight && ok; ++j) {
    auto row = std::vector<unsigned char>((std::size_t)kSixRegionWidth * 3);
    for (auto i = 0; i < kSixRegionWidth; ++i) {
      auto lon = (RtFloat)(2.0 * std::numbers::pi * (i + 0.5) / kSixRegionWidth);
      auto lat = (RtFloat)(std::numbers::pi / 2.0 - std::numbers::pi * (j + 0.5) / kSixRegionHeight);
      auto c = regionColor(regionAt(directionAt(lon, lat)));
      row[(std::size_t)i * 3 + 0] = (unsigned char)(c.getRed() * 255.0);
      row[(std::size_t)i * 3 + 1] = (unsigned char)(c.getGreen() * 255.0);
      row[(std::size_t)i * 3 + 2] = (unsigned char)(c.getBlue() * 255.0);
    }
    ok = TIFFWriteScanline(tif, row.data(), (uint32_t)j, 0) >= 0;
  }
  TIFFClose(tif);
  return ok;
}

// Renders fixture and reads back its own Display name (fixture's base name
// with ".tif"), checking the pixel at the patch's centre -- a grid vertex
// where every fixture's own derivation (see the .rib files) puts I on the
// camera's own axis and the reflection pointing straight back at it.
void testMirrorView(std::string const& gman, std::string const& ribDir, std::string const& fixture, Region want) {
  check(runGman(gman, ribDir + "/" + fixture) == 0, fixture + " renders");
  const auto outputTif = fixture.substr(0, fixture.size() - 4) + ".tif"; // strip ".rib"
  auto img = readGmanTIFF(outputTif);
  check(img.ok, outputTif + " reads back");
  if (!img.ok) {
    return;
  }
  auto cx = img.width / 2;
  auto cy = img.height / 2;
  auto px = img.at(cx, cy);
  auto got = GMANColor((RtFloat)TIFFGetR(px) / (RtFloat)255.0, (RtFloat)TIFFGetG(px) / (RtFloat)255.0,
                       (RtFloat)TIFFGetB(px) / (RtFloat)255.0);
  checkColorNear(got, regionColor(want), (RtFloat)0.05, fixture + ": centre pixel shows its derived region");
}

// shinymetal with an empty texturename skips the environment lookup and
// adds black, degrading to metal (RISpec: an implementation without
// environment mapping behaves this way) -- proved by rendering the same
// lit sphere through both and comparing pixel by pixel.
void testShinyMetalDegradesToMetal(std::string const& gman, std::string const& ribDir) {
  check(runGman(gman, ribDir + "/shinymetal_degrades.rib") == 0, "shinymetal_degrades.rib renders");
  check(runGman(gman, ribDir + "/metal_reference.rib") == 0, "metal_reference.rib renders");
  checkGoldenImage("shinymetal_degrades.tif", "metal_reference.tif", GOLDEN_CHANNEL_TOL, GOLDEN_MAX_FRACTION,
                   "shinymetal_degrades_diff.tif");
}

} // namespace

int main(int argc, char* argv[]) {
  testToWorldRotatesDirection();
  testMatrixReachesShader();

  const auto picture = std::string("latlong_picture.tif");
  const auto map = std::string("latlong.env");
  check(writeLatLongPicture(picture), picture + " writes for gman::makeLatLongEnvironment");
  auto textures = gman::TextureRegistry();
  check(gman::makeLatLongEnvironment(picture.c_str(), map.c_str(), textures),
        map + " writes via gman::makeLatLongEnvironment");
  auto const lookup = textures.resolve(map);
  testDirectLookups(*lookup);
  testLongitudeWraps(*lookup);
  testWriterTagsAndFailures(picture, map);

  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib-dir>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);

  check(writeSixRegionPicture("sixregion_picture.tif"),
        "sixregion_picture.tif writes for gman::makeLatLongEnvironment");
  check(gman::makeLatLongEnvironment("sixregion_picture.tif", "sixregion.env", textures),
        "sixregion.env writes via gman::makeLatLongEnvironment");

  testMirrorView(gman, ribDir, "shinymetal_view_z.rib", REGION_MINUS_Z);
  testMirrorView(gman, ribDir, "shinymetal_view_x.rib", REGION_MINUS_X);
  testMirrorView(gman, ribDir, "shinymetal_view_y.rib", REGION_MINUS_Y);
  testShinyMetalDegradesToMetal(gman, ribDir);

  return checkSummary("environment holds");
}
