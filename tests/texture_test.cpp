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
 * The texture registry (gmantexture.h), the texture() shadeop that samples
 * what it resolves, and gman::makeTexture (RiMakeTexture's implementation),
 * proved three ways: directly, against the sampler's contract and the
 * writer's;
 * by rendering tests/rib/texture.rib -- a screen-facing Patch "bilinear"
 * with a paintedplastic surface -- and reading back the four distinct
 * colours its four quadrants should show; and through
 * tests/rib/maketexture_wrap.rib, which writes a texture with MakeTexture
 * before rendering the same quadrants from it.
 *
 * The fixture's own texture is 2x2 and asymmetric on purpose (row 0, top:
 * red, green; row 1, bottom: blue, white) -- a checker survives a
 * vertical flip, a horizontal flip and an s/t transposition, and all
 * three are the mistakes this test exists to catch.
 *
 * Quadrant geometry: the patch's "P" spans world x, y in [-1, 1] at z=0,
 * and createParametric sets s=u, t=v directly, so a shading vertex at
 * (u, v) = (0.25, 0.25) has world position (-0.5, -0.5) and texture
 * coordinate (s, t) = (0.25, 0.25) -- the exact centre of the 2x2
 * texture's top-left texel. The fixture's camera (Translate 0 0 5, fov
 * 90) is polygon_test.cpp's own: world z=0 maps to camera z=5, so the
 * projection is exactly affine at this fixed depth (raster = 20*x + 100,
 * 100 - 20*y). Hand-projecting the four quadrant centres:
 *
 *   (u, v)        world (x, y)   (s, t)        raster      texel
 *   (0.25, 0.25)  (-0.5, -0.5)   (0.25, 0.25)  (90, 110)   top-left  (red)
 *   (0.75, 0.25)  ( 0.5, -0.5)   (0.75, 0.25)  (110, 110)  top-right (green)
 *   (0.25, 0.75)  (-0.5,  0.5)   (0.25, 0.75)  (90, 90)    bot-left  (blue)
 *   (0.75, 0.75)  ( 0.5,  0.5)   (0.75, 0.75)  (110, 90)   bot-right (white)
 *
 * u=0.25 and u=0.75 land exactly on grid vertices (URES=16 in
 * createParametric), so bilinear texture sampling there returns the
 * texel's own colour with no blend, and Gouraud interpolation introduces
 * no gradient at a grid vertex itself.
 *
 * Lighting matches polygon_test.cpp's own fixture: a single ambientlight
 * at intensity 0.3, Ka=1, Kd=0, Ks=0, so
 * Ci = Os * texture() * Cs * Ka * ambient_intensity = texel * 0.3
 * (gmanshader::paintedplastic::computeCi), independent of N/I/E.
 *
 * Revert-falsifiable by construction: a texture() returning any constant
 * collapses all four quadrants to one colour and fails at least three of
 * the four kQuadrant assertions below. Verified by actually reverting
 * GMANSurfaceEnv::texture to return a constant white -- see this task's
 * closing report, not this file, for that result.
 */

#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include <tiffio.h>

#include "check.h"
#include "checkertexture.h"
#include "gmancolor.h"
#include "gmanshaderenvironment.h"
#include "gmantexture.h"
#include "rungman.h"

namespace {

const int kColorTol = 8; // per-channel tolerance out of 255, this
                         // codebase's standard (polygon_test.cpp,
                         // silhouette_test.cpp, lighting_test.cpp)

// Direct GMANColor comparisons below are exact rational arithmetic over
// texel centres (0.25, 0.75) and half-integer texel-space offsets, so a
// tight float tolerance still leaves headroom for rounding.
const RtFloat kSampleTol = (RtFloat)1.0e-4;

const GMANColor kRed((RtFloat)1.0, (RtFloat)0.0, (RtFloat)0.0);
const GMANColor kGreen((RtFloat)0.0, (RtFloat)1.0, (RtFloat)0.0);
const GMANColor kBlue((RtFloat)0.0, (RtFloat)0.0, (RtFloat)1.0);
const GMANColor kWhite((RtFloat)1.0, (RtFloat)1.0, (RtFloat)1.0);
const GMANColor kBlack((RtFloat)0.0, (RtFloat)0.0, (RtFloat)0.0);

bool colorNear(const GMANColor& got, const GMANColor& want, RtFloat tol) {
  return std::fabs(got.getRed() - want.getRed()) <= tol && std::fabs(got.getGreen() - want.getGreen()) <= tol &&
         std::fabs(got.getBlue() - want.getBlue()) <= tol;
}

std::string describe(const GMANColor& c) {
  return "(" + std::to_string(c.getRed()) + ", " + std::to_string(c.getGreen()) + ", " + std::to_string(c.getBlue()) +
         ")";
}

void checkColor(const GMANColor& got, const GMANColor& want, const std::string& what) {
  check(colorNear(got, want, kSampleTol), what + ": got " + describe(got) + ", want " + describe(want));
}

// ---- direct sampler assertions: tests/rib/texture.rib's own fixture is
// the same checker, so these pin the sampler's contract independent of
// the shading and rasterization the render assertion also exercises. ----

GMANColor recorded(gman::Texture const& map, RtFloat s, RtFloat t) { return GMANSurfaceEnv().texture(map, s, t); }

void testBilinearAtTexelCentres(const std::string& name) {
  auto textures = gman::TextureRegistry();
  checkColor(textures.resolve(name)->sample(0.25, 0.25, gman::TEXTURE_CLAMP), kRed,
             "texel centre (0.25, 0.25) is the top-left texel exactly");
  checkColor(textures.resolve(name)->sample(0.75, 0.25, gman::TEXTURE_CLAMP), kGreen,
             "texel centre (0.75, 0.25) is the top-right texel exactly");
  checkColor(textures.resolve(name)->sample(0.25, 0.75, gman::TEXTURE_CLAMP), kBlue,
             "texel centre (0.25, 0.75) is the bottom-left texel exactly");
  checkColor(textures.resolve(name)->sample(0.75, 0.75, gman::TEXTURE_CLAMP), kWhite,
             "texel centre (0.75, 0.75) is the bottom-right texel exactly");
}

void testBilinearHalfway(const std::string& name) {
  auto textures = gman::TextureRegistry();
  auto const redGreenMean = GMANColor((RtFloat)0.5, (RtFloat)0.5, (RtFloat)0.0);
  auto const redBlueMean = GMANColor((RtFloat)0.5, (RtFloat)0.0, (RtFloat)0.5);
  checkColor(textures.resolve(name)->sample(0.5, 0.25, gman::TEXTURE_CLAMP), redGreenMean,
             "halfway between the top two texel centres is their mean");
  checkColor(textures.resolve(name)->sample(0.25, 0.5, gman::TEXTURE_CLAMP), redBlueMean,
             "halfway between the left two texel centres is their mean");
}

void testTopRowConvention(const std::string& name) {
  auto textures = gman::TextureRegistry();
  checkColor(textures.resolve(name)->sample(0.25, 0.0, gman::TEXTURE_CLAMP), kRed,
             "t=0 samples the image's top row (red), not the bottom");
  checkColor(textures.resolve(name)->sample(0.25, 1.0, gman::TEXTURE_CLAMP), kBlue,
             "t=1 samples the image's bottom row (blue), not the top");
}

void testWrapModes(const std::string& name) {
  auto textures = gman::TextureRegistry();

  checkColor(textures.resolve(name)->sample(-0.5, 0.25, gman::TEXTURE_CLAMP), kRed,
             "clamp: s<0 holds the left edge texel");
  checkColor(textures.resolve(name)->sample(1.5, 0.25, gman::TEXTURE_CLAMP), kGreen,
             "clamp: s>1 holds the right edge texel");

  checkColor(textures.resolve(name)->sample(-0.75, 0.25, gman::TEXTURE_PERIODIC), kRed,
             "periodic: s=-0.75 wraps to the same texel as s=0.25");
  checkColor(textures.resolve(name)->sample(1.25, 0.25, gman::TEXTURE_PERIODIC), kRed,
             "periodic: s=1.25 wraps to the same texel as s=0.25");

  checkColor(textures.resolve(name)->sample(-0.5, 0.25, gman::TEXTURE_BLACK), kBlack, "black: s<0 returns black");
  checkColor(textures.resolve(name)->sample(1.5, 0.25, gman::TEXTURE_BLACK), kBlack, "black: s>1 returns black");
}

// The texture() shadeop reads a file's own recorded wrap modes instead of
// taking one from the caller -- proved against a tag of "periodic,black",
// asymmetric on purpose so an axis swap is visible.
void testRecordedWrapModes(const std::string& pbName, const std::string& plainName,
                           const std::string& mirrorClampName) {
  check(writeCheckerTexture(pbName, "periodic", "black"), pbName + " writes with wrap tag \"periodic,black\"");
  auto textures = gman::TextureRegistry();

  checkColor(recorded(*textures.resolve(pbName), 1.25, 0.25), kRed, "periodic,black: s=1.25 wraps periodically to red");
  checkColor(recorded(*textures.resolve(pbName), 0.25, 1.5), kBlack,
             "periodic,black: t=1.5 is black outside the image");
  checkColor(recorded(*textures.resolve(pbName), 0.25, 0.25), kRed, "periodic,black: texel centre (0.25, 0.25) is red");
  checkColor(recorded(*textures.resolve(pbName), 0.75, 0.25), kGreen,
             "periodic,black: texel centre (0.75, 0.25) is green");
  checkColor(recorded(*textures.resolve(pbName), 0.25, 0.75), kBlue,
             "periodic,black: texel centre (0.25, 0.75) is blue");
  checkColor(recorded(*textures.resolve(pbName), 0.75, 0.75), kWhite,
             "periodic,black: texel centre (0.75, 0.75) is white");

  check(writeCheckerTexture(plainName), plainName + " writes with no tag");
  checkColor(recorded(*textures.resolve(plainName), 1.5, 0.25), kGreen, "no tag: s=1.5 clamps to the right edge texel");

  check(writeCheckerTexture(mirrorClampName, "mirror", "clamp"),
        mirrorClampName + " writes with wrap tag \"mirror,clamp\"");
  checkColor(recorded(*textures.resolve(mirrorClampName), 1.5, 0.25), kGreen,
             "unparseable tag: falls back to clamp on both axes");
}

// The shadeop on a texture a registry resolved, from a default-constructed
// GMANSurfaceEnv, honors the file's own recorded modes.
void testShadeopUsesRecordedWrapModes(const std::string& pbName) {
  auto textures = gman::TextureRegistry();
  GMANSurfaceEnv env;
  checkColor(env.texture(*textures.resolve(pbName), 1.25, 0.25), kRed,
             "texture() shadeop: s=1.25 wraps periodically to red");
}

void testMissingFile() {
  auto textures = gman::TextureRegistry();
  auto c = textures.resolve("texture_test_missing_9f3ab2.tif")->sample(0.5, 0.5, gman::TEXTURE_CLAMP);
  checkColor(c, kBlack, "a name that cannot be decoded returns opaque black");
}

void testSecondLookupReadsNoFile(const std::string& name) {
  check(writeCheckerTexture(name), name + " writes");
  auto textures = gman::TextureRegistry();
  auto const first = textures.resolve(name);
  checkColor(first->sample(0.25, 0.25, gman::TEXTURE_CLAMP), kRed, "first lookup decodes the file");

  check(std::remove(name.c_str()) == 0, name + " deletes");
  auto const second = textures.resolve(name);
  check(second == first, "second lookup after deleting the file answers the same texture");
  checkColor(second->sample(0.25, 0.25, gman::TEXTURE_CLAMP), kRed,
             "second lookup after deleting the file still reads red: the "
             "registry, not a second decode");
}

// ---- the render assertion ----

int runGman(std::string const& gman, std::string const& rib) { return ::runGman(gman, {rib}).exitStatus; }

struct Image {
  bool ok = false;
  uint32_t width = 0, height = 0;
  std::vector<uint32_t> raster;

  uint32_t at(int x, int y) const { return raster[y * width + x]; }
};

Image readTIFF(const std::string& path) {
  Image img;
  auto* tif = TIFFOpen(path.c_str(), "r");
  if (tif == nullptr) {
    return img;
  }
  TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &img.width);
  TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &img.height);
  img.raster.resize(img.width * img.height);
  img.ok = TIFFReadRGBAImageOriented(tif, img.width, img.height, img.raster.data(), ORIENTATION_TOPLEFT, 0);
  TIFFClose(tif);
  return img;
}

struct Quadrant {
  int x, y;
  const char* label;
  GMANColor expected; // texel colour * 0.3 (ambientlight intensity, Ka=1)
};

// texture.rib and maketexture_wrap.rib share this checker, this camera and
// this ambientlight, so both read back the same four quadrant colours.
void checkQuadrants(const Image& img) {
  auto const kAmbient = (RtFloat)0.3;
  const Quadrant quadrants[4] = {
      {90, 110, "top-left (red)",
       GMANColor(kRed.getRed() * kAmbient, kRed.getGreen() * kAmbient, kRed.getBlue() * kAmbient)},
      {110, 110, "top-right (green)",
       GMANColor(kGreen.getRed() * kAmbient, kGreen.getGreen() * kAmbient, kGreen.getBlue() * kAmbient)},
      {90, 90, "bottom-left (blue)",
       GMANColor(kBlue.getRed() * kAmbient, kBlue.getGreen() * kAmbient, kBlue.getBlue() * kAmbient)},
      {110, 90, "bottom-right (white)",
       GMANColor(kWhite.getRed() * kAmbient, kWhite.getGreen() * kAmbient, kWhite.getBlue() * kAmbient)},
  };

  for (auto const& q : quadrants) {
    auto p = img.at(q.x, q.y);
    auto expectedR = (double)q.expected.getRed() * 255.0;
    auto expectedG = (double)q.expected.getGreen() * 255.0;
    auto expectedB = (double)q.expected.getBlue() * 255.0;
    check(std::fabs((double)TIFFGetR(p) - expectedR) <= kColorTol,
          std::string("quadrant ") + q.label + " red matches (got " + std::to_string(TIFFGetR(p)) + ", expected " +
              std::to_string(expectedR) + ")");
    check(std::fabs((double)TIFFGetG(p) - expectedG) <= kColorTol,
          std::string("quadrant ") + q.label + " green matches (got " + std::to_string(TIFFGetG(p)) + ", expected " +
              std::to_string(expectedG) + ")");
    check(std::fabs((double)TIFFGetB(p) - expectedB) <= kColorTol,
          std::string("quadrant ") + q.label + " blue matches (got " + std::to_string(TIFFGetB(p)) + ", expected " +
              std::to_string(expectedB) + ")");
  }
}

void testRenderedQuadrants(const std::string& gman, const std::string& ribDir) {
  check(writeCheckerTexture("checker_texture.tif"), "checker_texture.tif writes into the render's working directory");

  auto const rib = ribDir + "/texture.rib";
  check(runGman(gman, rib) == 0, "texture.rib renders");

  auto img = readTIFF("texture.tif");
  check(img.ok, "texture.tif reads back");
  if (!img.ok) {
    return;
  }
  checkQuadrants(img);
}

// ---- the writer: gman::makeTexture (commit 2) ----

std::string readAsciiTag(const std::string& path, ttag_t tag) {
  auto* tif = TIFFOpen(path.c_str(), "r");
  if (tif == nullptr) {
    return std::string();
  }
  char* value = nullptr;
  std::string result;
  if (TIFFGetField(tif, tag, &value) && value != nullptr) {
    result = value;
  }
  TIFFClose(tif);
  return result;
}

bool fileExists(const std::string& path) { return std::filesystem::exists(path); }

void testMakeTextureWriter(const std::string& picture, const std::string& texture) {
  std::remove(texture.c_str());
  auto textures = gman::TextureRegistry();
  check(gman::makeTexture(picture.c_str(), texture.c_str(), "periodic", "black", textures),
        "gman::makeTexture(\"periodic\", \"black\") returns true");

  check(readAsciiTag(texture, TIFFTAG_PIXAR_WRAPMODES) == "periodic,black",
        texture + "'s TIFFTAG_PIXAR_WRAPMODES is \"periodic,black\"");
  check(readAsciiTag(texture, TIFFTAG_PIXAR_TEXTUREFORMAT) == "Plain Texture",
        texture + "'s TIFFTAG_PIXAR_TEXTUREFORMAT is \"Plain Texture\"");

  checkColor(recorded(*textures.resolve(texture), 0.25, 0.25), kRed, "made texture: texel centre (0.25, 0.25) is red");
  checkColor(recorded(*textures.resolve(texture), 0.75, 0.25), kGreen,
             "made texture: texel centre (0.75, 0.25) is green");
  checkColor(recorded(*textures.resolve(texture), 0.25, 0.75), kBlue,
             "made texture: texel centre (0.25, 0.75) is blue");
  checkColor(recorded(*textures.resolve(texture), 0.75, 0.75), kWhite,
             "made texture: texel centre (0.75, 0.75) is white");
  checkColor(recorded(*textures.resolve(texture), 1.25, 0.25), kRed, "made texture: s=1.25 wraps periodically to red");
  checkColor(recorded(*textures.resolve(texture), 0.25, 1.5), kBlack, "made texture: t=1.5 is black outside the image");
}

void testMakeTextureEviction(const std::string& picture, const std::string& texture) {
  std::remove(texture.c_str());
  auto textures = gman::TextureRegistry();

  check(gman::makeTexture(picture.c_str(), texture.c_str(), "clamp", "clamp", textures),
        "gman::makeTexture(\"clamp\", \"clamp\") returns true");
  auto const clamped = textures.resolve(texture);
  checkColor(recorded(*clamped, 1.25, 0.25), kGreen, "eviction: clamp holds the right edge texel (green)");

  check(gman::makeTexture(picture.c_str(), texture.c_str(), "periodic", "periodic", textures),
        "gman::makeTexture(\"periodic\", \"periodic\") returns true");
  auto const periodic = textures.resolve(texture);
  checkColor(recorded(*periodic, 1.25, 0.25), kRed,
             "eviction: a second MakeTexture forgets the registered name, so "
             "this reads periodic (red)");
  check(periodic != clamped, "eviction: the resolve after the second MakeTexture answers a different texture");
  checkColor(recorded(*clamped, 1.25, 0.25), kGreen,
             "eviction: the handle resolved before the second MakeTexture still reads clamp");
}

void testMakeTextureFailures(const std::string& picture) {
  auto textures = gman::TextureRegistry();
  auto const badWrap = std::string("made_bad_wrap.tex");
  std::remove(badWrap.c_str());
  check(!gman::makeTexture(picture.c_str(), badWrap.c_str(), "mirror", "black", textures),
        "gman::makeTexture with an unknown wrap name returns false");
  check(!fileExists(badWrap), badWrap + " is not written");

  auto const missingPictureTarget = std::string("made_missing_picture.tex");
  std::remove(missingPictureTarget.c_str());
  check(!gman::makeTexture("texture_test_missing_9f3ab2.tif", missingPictureTarget.c_str(), "clamp", "clamp", textures),
        "gman::makeTexture with a picture that does not exist returns false");
  check(!fileExists(missingPictureTarget), missingPictureTarget + " is not written");

  check(!gman::makeTexture(picture.c_str(), "", "clamp", "clamp", textures),
        "gman::makeTexture with an empty texture name returns false");
}

// ---- through RIB: MakeTexture followed by a render (commit 2) ----

void testMadeTextureRenders(const std::string& gman, const std::string& ribDir) {
  check(writeCheckerTexture("checker_texture.tif"),
        "checker_texture.tif writes for maketexture_wrap.rib's MakeTexture");
  std::remove("checker_made.tex");

  auto const rib = ribDir + "/maketexture_wrap.rib";
  check(runGman(gman, rib) == 0, "maketexture_wrap.rib renders");

  check(readAsciiTag("checker_made.tex", TIFFTAG_PIXAR_WRAPMODES) == "periodic,black",
        "checker_made.tex's TIFFTAG_PIXAR_WRAPMODES is \"periodic,black\"");

  auto img = readTIFF("maketexture_wrap.tif");
  check(img.ok, "maketexture_wrap.tif reads back");
  if (!img.ok) {
    return;
  }
  checkQuadrants(img);
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib-dir>\n", argv[0]);
    return 2;
  }
  auto const gman = std::string(argv[1]);
  auto const ribDir = std::string(argv[2]);

  check(writeCheckerTexture("checker_direct.tif"), "checker_direct.tif writes for the direct sampler assertions");
  testBilinearAtTexelCentres("checker_direct.tif");
  testBilinearHalfway("checker_direct.tif");
  testTopRowConvention("checker_direct.tif");
  testWrapModes("checker_direct.tif");
  testMissingFile();
  testSecondLookupReadsNoFile("checker_reload.tif");

  std::remove("checker_pb.tif");
  std::remove("checker_plain.tif");
  std::remove("checker_mirror_clamp.tif");
  testRecordedWrapModes("checker_pb.tif", "checker_plain.tif", "checker_mirror_clamp.tif");
  testShadeopUsesRecordedWrapModes("checker_pb.tif");

  testRenderedQuadrants(gman, ribDir);

  testMakeTextureWriter("checker_direct.tif", "made_pb.tex");
  testMakeTextureEviction("checker_direct.tif", "made_evict.tex");
  testMakeTextureFailures("checker_direct.tif");

  testMadeTextureRenders(gman, ribDir);

  return checkSummary("texture holds");
}
