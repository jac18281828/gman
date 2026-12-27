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
 * A distantlight along +x makes the brightest pixel land on the +x side
 * and the terminator fall where N.L = 0; a RiSides 1 scene with reversed
 * winding culls every face and a RiSides 2 scene of the same geometry
 * does not; tests/rib/lights.rib (the goal scene) matches a checked-in
 * golden image within a per-channel tolerance.
 *
 * testMetalKaResponse and testMetalSpecularHighlight --
 * shaders/metal/metal.cpp is built and installed but rendered by no other
 * test. A metal surface has no diffuse term (unlike matte/plastic), so an
 * ambient-only light must shade it perfectly flat and scale linearly with
 * Ka, and a single directional light must produce a small, concentrated
 * specular highlight rather than a diffuse-lit hemisphere.
 *
 * Revert checks (verified by actually reverting, not asserted):
 *   - Revert step 2 (createParametric's vertex-normal wiring): every
 *     vertex keeps the default zero normal, N.L is zero everywhere, and
 *     the sphere shades flat ambient -- testTerminator's brightest-pixel
 *     and terminator-position assertions both go red.
 *   - Revert step 6 (GMANZBufferRenderer::getVertexInfo back to drand48):
 *     testGoldenImage fails immediately -- confetti has no relationship to
 *     the checked-in reference.
 *   - Break metal.cpp's Ka term (e.g. drop the `lit = lit * ka` statement):
 *     testMetalKaResponse's brightness-ratio assertion fails -- both Ka
 *     values would render identically instead of scaling.
 *   - Break metal.cpp's Ks/specular term (e.g. drop the specular
 *     summand): testMetalSpecularHighlight's "a lit pixel exists" check
 *     fails -- the sphere renders solid black.
 *   - Add a diffuse term to metal.cpp (e.g. `lit = lit + se.diffuse(nf)`):
 *     testMetalSpecularHighlight's lit-fraction assertion fails -- far
 *     more than a tight specular highlight would light up.
 */

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <numbers>
#include <string>
#include <vector>

#include <tiffio.h>

#include "check.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

int runGman(std::string const& gman, std::string const& rib) { return ::runGman(gman, {rib}).exitStatus; }

void writeFile(const std::string& path, const std::string& contents) {
  auto out = std::ofstream(path);
  out << contents;
}

struct Image {
  bool ok = false;
  uint32_t width = 0, height = 0;
  std::vector<uint32_t> raster;

  uint32_t at(uint32_t x, uint32_t y) const { return raster[y * width + x]; }
};

Image readTIFF(const std::string& path) {
  auto img = Image();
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

struct AnalyticCircle {
  double centreX, centreY, radius;
};

// testMetalSpecularHighlight's own scene (Sphere 1 -1 1 360, Translate 0 0
// 5, fov 45, Format 200 200) is identical to tests/silhouette_test.cpp's
// base case, and Ka=0 there leaves every unlit pixel exactly equal to a
// future black background -- a background-diff read would find only the
// specular highlight, not the sphere's own silhouette. This is the circle
// silhouette_test.cpp's own formula predicts instead: centred at (100,
// 100), radius = tan(asin(r/d)) / tan(fov/2) * (width/2), r=1, d=5.
const AnalyticCircle kMetalSpecularCircle{100.0, 100.0,
                                          std::tan(std::asin(0.2)) / std::tan(22.5 * std::numbers::pi / 180.0) * 100.0};

// ---- proof item 4: lighting, brightest pixel and the N.L=0 terminator ----
void testTerminator(const std::string& gman) {
  // Matte, no ambient: Ci is exactly Kd*(N.L) clamped at 0, so the
  // terminator (where shading crosses from lit to unlit) is exactly
  // where N.L = 0 -- a hard boundary, not a matter of degree.
  auto const* rib = "Display \"lighting_terminator.tif\" \"file\" \"rgba\"\n"
                    "Format 200 200 1\n"
                    "Projection \"perspective\" \"fov\" [45]\n"
                    "Clipping 0.5 50\n"
                    "Translate 0 0 5\n"
                    "WorldBegin\n"
                    "LightSource \"distantlight\" 1 \"intensity\" [1] \"from\" [5 0 0] \"to\" [0 0 0]\n"
                    "Surface \"matte\" \"Ka\" [0] \"Kd\" [1]\n"
                    "Sphere 1 -1 1 360\n"
                    "WorldEnd\n";
  writeFile("lighting_terminator.rib", rib);
  check(runGman(gman, "lighting_terminator.rib") == 0, "terminator scene renders");

  auto img = readTIFF("lighting_terminator.tif");
  check(img.ok, "terminator scene: TIFF read back");
  if (!img.ok) {
    return;
  }

  // The background (DefaultBGColor) is black, an extreme value like any
  // lit or unlit sample of an unlit-capable matte sphere (Ka=0 here), so
  // "brightest pixel" and "first lit pixel" both have to stay inside the
  // sphere's own silhouette -- otherwise the background itself, everywhere
  // at the frame's edges, wins trivially. Find the silhouette first, the
  // same way silhouette_test.cpp does.
  const auto bg = img.at(0, 0);
  auto differsFromBackground = [&](uint32_t p) {
    return std::abs(int(TIFFGetR(p)) - int(TIFFGetR(bg))) > 8 || std::abs(int(TIFFGetG(p)) - int(TIFFGetG(bg))) > 8 ||
           std::abs(int(TIFFGetB(p)) - int(TIFFGetB(bg))) > 8;
  };

  auto silXmin = img.width;
  auto silXmax = uint32_t{0};
  auto silYmin = img.height;
  auto silYmax = uint32_t{0};
  auto silFound = false;
  for (auto y = uint32_t{0}; y < img.height; ++y) {
    for (auto x = uint32_t{0}; x < img.width; ++x) {
      if (differsFromBackground(img.at(x, y))) {
        silFound = true;
        silXmin = std::min(silXmin, x);
        silXmax = std::max(silXmax, x);
        silYmin = std::min(silYmin, y);
        silYmax = std::max(silYmax, y);
      }
    }
  }
  check(silFound, "terminator: a silhouette was found");
  if (!silFound) {
    return;
  }

  // Average brightness of the +x half versus the -x half of the
  // silhouette: a single "brightest pixel" is not a robust measure here
  // -- Gouraud interpolation across a coarse 16x16 tessellation can put
  // one isolated bright vertex sample near the boundary of a clipped
  // facet, so a single-pixel maximum is exactly the kind of outlier this
  // averages away. What must hold, robustly, is that the +x side (the
  // light's side) reads brighter overall than the -x side.
  auto silCentreX = (silXmin + silXmax) / 2;
  auto negSum = 0L;
  auto negCount = 0L;
  auto posSum = 0L;
  auto posCount = 0L;
  auto maxVal = -1;
  for (auto y = silYmin; y <= silYmax; ++y) {
    for (auto x = silXmin; x <= silXmax; ++x) {
      auto p = img.at(x, y);
      if (!differsFromBackground(p)) {
        continue; // background showing through a corner of the bbox
      }
      auto v = (int)TIFFGetR(p);
      maxVal = std::max(maxVal, v);
      if (x < silCentreX) {
        negSum += v;
        ++negCount;
      } else if (x > silCentreX) {
        posSum += v;
        ++posCount;
      }
    }
  }
  check(maxVal > 200, "terminator: a strongly lit pixel exists within the silhouette "
                      "(brightest sample channel > 200/255)");
  check(negCount > 0 && posCount > 0, "terminator: both halves of the silhouette have samples");
  if (negCount > 0 && posCount > 0) {
    auto negAvg = (double)negSum / (double)negCount;
    auto posAvg = (double)posSum / (double)posCount;
    check(posAvg > negAvg, "terminator: the +x (light) side of the silhouette is brighter "
                           "on average than the -x side (" +
                               std::to_string(posAvg) + " vs " + std::to_string(negAvg) + ")");
  }

  // Terminator: along the horizontal scanline through the silhouette's
  // vertical centre, walk from its left edge (unlit -- Ka=0, so
  // diffuse's max(0, N.L) clamp makes that side read exactly zero, not
  // just dark) to find where it turns, and stays, nonzero. Kd*(N.L) is
  // continuous through the terminator (a kink at zero, not a step), so
  // this has to catch the sustained departure from exactly 0, not an
  // arbitrary brightness threshold partway up the ramp -- the sphere is
  // centred on-axis (Translate 0 0 5, no lateral offset), so N.L=0 -- the
  // y-z plane through the sphere's centre -- projects to the
  // silhouette's own centre column, within one tessellation facet.
  // silXmin is the leftmost silhouette column over the *whole* image,
  // not necessarily this row (a circle is narrower off its own widest
  // row); background pixels at (silXmin, midY) read the same black as an
  // unlit sphere pixel there, so this has to enter the silhouette on this
  // row first (via differsFromBackground's corner-diff), then look for
  // the lit transition from there.
  auto midY = (silYmin + silYmax) / 2;
  auto enteredSilhouetteX = -1;
  for (auto x = silXmin; x <= silXmax; ++x) {
    if (differsFromBackground(img.at(x, midY))) {
      enteredSilhouetteX = (int)x;
      break;
    }
  }
  check(enteredSilhouetteX >= 0, "terminator: the silhouette's centre scanline actually crosses "
                                 "the silhouette");

  // The unlit side reads exactly 0 up to the real terminator, except along
  // the rim: matte turns the normal of a vertex past the horizon toward the
  // eye, which lights it, and the pixel filter (Gaussian by default) spreads
  // that to as many as three columns in from the silhouette, the last as low
  // as 2 of 255. Requiring four consecutive nonzero columns tells the
  // sustained N.L ramp apart from the rim.
  const auto kSustainedLit = uint32_t{4};
  auto firstLitX = -1;
  if (enteredSilhouetteX >= 0) {
    for (auto x = (uint32_t)enteredSilhouetteX; x + kSustainedLit <= img.width; ++x) {
      auto allLit = true;
      for (auto k = uint32_t{0}; k < kSustainedLit; ++k) {
        if ((int)TIFFGetR(img.at(x + k, midY)) <= 0) {
          allLit = false;
          break;
        }
      }
      if (allLit) {
        firstLitX = (int)x;
        break;
      }
    }
  }
  check(firstLitX >= 0, "terminator: a lit pixel exists on the silhouette's centre scanline");
  if (firstLitX >= 0) {
    auto silCentre = (silXmin + silXmax) / 2.0;
    auto tol = 10.0; // px, 16x16 tessellation facet width at this scale
    check(std::fabs(firstLitX - silCentre) <= tol, "terminator: the lit/unlit boundary on the centre scanline "
                                                   "falls at the silhouette's own centre (N.L = 0), not offset "
                                                   "toward either side");
  }
}

// ---- proof item 5: RiSides 1 vs RiSides 2 ----
void testBackfaceCulling(const std::string& gman) {
  // Disk, not Sphere: every point of a flat disk, turned to face the camera, shares the
  // same view-vector/normal angle, so there is no grazing-silhouette
  // region where the cull test's dot product is inherently close to zero
  // (as it is across a good fraction of any sphere's own surface, which
  // made this test numerically noisy under -O0). ReverseOrientation makes
  // the whole disk read as backfacing, so RiSides 1 culls it completely
  // and RiSides 2 shows it regardless of winding.
  auto const* sidesOneRib = "Display \"lighting_sides1.tif\" \"file\" \"rgba\"\n"
                            "Format 100 100 1\n"
                            "Projection \"perspective\" \"fov\" [45]\n"
                            "Clipping 0.5 50\n"
                            "Translate 0 0 5\n"
                            "WorldBegin\n"
                            "LightSource \"ambientlight\" 1 \"intensity\" [0.5]\n"
                            "ReverseOrientation\n"
                            "Sides 1\n"
                            "Rotate 180 0 1 0\n"
                            "Disk 0 1 360\n"
                            "WorldEnd\n";
  writeFile("lighting_sides1.rib", sidesOneRib);
  check(runGman(gman, "lighting_sides1.rib") == 0, "Sides 1 scene renders");

  auto sides1 = readTIFF("lighting_sides1.tif");
  check(sides1.ok, "Sides 1 scene: TIFF read back");

  auto const* sidesTwoRib = "Display \"lighting_sides2.tif\" \"file\" \"rgba\"\n"
                            "Format 100 100 1\n"
                            "Projection \"perspective\" \"fov\" [45]\n"
                            "Clipping 0.5 50\n"
                            "Translate 0 0 5\n"
                            "WorldBegin\n"
                            "LightSource \"ambientlight\" 1 \"intensity\" [0.5]\n"
                            "ReverseOrientation\n"
                            "Sides 2\n"
                            "Rotate 180 0 1 0\n"
                            "Disk 0 1 360\n"
                            "WorldEnd\n";
  writeFile("lighting_sides2.rib", sidesTwoRib);
  check(runGman(gman, "lighting_sides2.rib") == 0, "Sides 2 scene renders");

  auto sides2 = readTIFF("lighting_sides2.tif");
  check(sides2.ok, "Sides 2 scene: TIFF read back");

  if (!sides1.ok || !sides2.ok) {
    return;
  }

  const auto bg = sides1.at(0, 0);
  auto nonBackgroundFraction = [&](const Image& img) {
    auto count = 0L;
    for (auto y = uint32_t{0}; y < img.height; ++y) {
      for (auto x = uint32_t{0}; x < img.width; ++x) {
        auto p = img.at(x, y);
        if (std::abs(int(TIFFGetR(p)) - int(TIFFGetR(bg))) > 8 || std::abs(int(TIFFGetG(p)) - int(TIFFGetG(bg))) > 8 ||
            std::abs(int(TIFFGetB(p)) - int(TIFFGetB(bg))) > 8) {
          ++count;
        }
      }
    }
    return (double)count / (double)(img.width * img.height);
  };

  // A flat disk has no grazing-angle region (every point shares the same
  // view-vector/normal angle), so this is a clean pass/fail, not a
  // tolerance: RiSides 1 culls the whole disk, RiSides 2 does not.
  check(nonBackgroundFraction(sides1) < 0.01, "Sides 1 + ReverseOrientation: the whole disk reads as "
                                              "backfacing and vanishes -- nothing but background is drawn");
  check(nonBackgroundFraction(sides2) > 0.15, "Sides 2 + ReverseOrientation: the same disk still renders "
                                              "(no culling at Sides 2, regardless of winding)");
}

// ---- proof item 6: the golden image ----
void testGoldenImage(const std::string& gman, const std::string& ribDir) {
  const auto rib = ribDir + "/lights.rib";
  check(runGman(gman, rib) == 0, "lights.rib renders");

  // Tolerance: see tests/goldenimage.h for the measured provenance. On
  // failure, lights_diff.tif (this test's own build-tree run directory)
  // shows which pixels differed.
  checkGoldenImage("lights.tif", ribDir + "/lights_golden.tif", GOLDEN_CHANNEL_TOL, GOLDEN_MAX_FRACTION,
                   "lights_diff.tif");
}

// Silhouette pixels of a rendered sphere (non-background), and their mean
// R-channel brightness -- shared by the two metal tests below, which both
// need to isolate the sphere from the (black) background.
struct SilhouetteStats {
  bool found = false;
  double meanR = 0.0;
  double stddevR = 0.0;
  int maxR = -1;
  long litCount = 0; // R above a low threshold
  long totalCount = 0;
};

SilhouetteStats silhouetteStats(const Image& img, int litThreshold) {
  auto stats = SilhouetteStats();
  if (!img.ok) {
    return stats;
  }
  const auto bg = img.at(0, 0);
  auto values = std::vector<int>();
  for (auto y = uint32_t{0}; y < img.height; ++y) {
    for (auto x = uint32_t{0}; x < img.width; ++x) {
      auto p = img.at(x, y);
      if (std::abs(int(TIFFGetR(p)) - int(TIFFGetR(bg))) > 8 || std::abs(int(TIFFGetG(p)) - int(TIFFGetG(bg))) > 8 ||
          std::abs(int(TIFFGetB(p)) - int(TIFFGetB(bg))) > 8) {
        auto v = (int)TIFFGetR(p);
        values.push_back(v);
        stats.maxR = std::max(stats.maxR, v);
        if (v > litThreshold) {
          ++stats.litCount;
        }
      }
    }
  }
  stats.totalCount = (long)values.size();
  stats.found = !values.empty();
  if (!stats.found) {
    return stats;
  }
  auto sum = 0.0;
  for (auto v : values) {
    sum += v;
  }
  stats.meanR = sum / (double)values.size();
  auto sqSum = 0.0;
  for (auto v : values) {
    auto d = v - stats.meanR;
    sqSum += d * d;
  }
  stats.stddevR = std::sqrt(sqSum / (double)values.size());
  return stats;
}

// A pixel filter blends a covered silhouette pixel with the background for
// roughly its own support's reach in from the true edge (the default
// Gaussian, width 2, reaches about a pixel); that is coverage
// antialiasing, not a shading difference, and it erodes any check that
// measures the silhouette's mean, spread or lit-pixel count. Collect only
// pixels whose whole (2*margin+1)^2 neighbourhood is non-background --
// solidly inside the silhouette, past any coverage blend. Shared by every
// check below that needs the same AA-safe interior pixel set.
std::vector<int> interiorValues(const Image& img, uint32_t bg, int margin) {
  auto differs = [&](uint32_t p) {
    return std::abs(int(TIFFGetR(p)) - int(TIFFGetR(bg))) > 8 || std::abs(int(TIFFGetG(p)) - int(TIFFGetG(bg))) > 8 ||
           std::abs(int(TIFFGetB(p)) - int(TIFFGetB(bg))) > 8;
  };
  auto values = std::vector<int>();
  for (auto y = 0; y < (int)img.height; ++y) {
    for (auto x = 0; x < (int)img.width; ++x) {
      if (!differs(img.at(x, y))) {
        continue;
      }
      auto interior = true;
      for (auto dy = -margin; dy <= margin && interior; ++dy) {
        for (auto dx = -margin; dx <= margin && interior; ++dx) {
          auto nx = x + dx;
          auto ny = y + dy;
          if (nx < 0 || ny < 0 || nx >= (int)img.width || ny >= (int)img.height || !differs(img.at(nx, ny))) {
            interior = false;
          }
        }
      }
      if (interior) {
        values.push_back((int)TIFFGetR(img.at(x, y)));
      }
    }
  }
  return values;
}

double computeInteriorStddevR(const Image& img, uint32_t bg, int margin) {
  auto values = interiorValues(img, bg, margin);
  if (values.empty()) {
    return 0.0;
  }
  auto sum = 0.0;
  for (auto v : values) {
    sum += v;
  }
  auto mean = sum / (double)values.size();
  auto sqSum = 0.0;
  for (auto v : values) {
    auto d = v - mean;
    sqSum += d * d;
  }
  return std::sqrt(sqSum / (double)values.size());
}

double interiorMeanR(const Image& img, uint32_t bg, int margin) {
  auto values = interiorValues(img, bg, margin);
  if (values.empty()) {
    return 0.0;
  }
  auto sum = 0.0;
  for (auto v : values) {
    sum += v;
  }
  return sum / (double)values.size();
}

bool insideCircle(AnalyticCircle const& c, int x, int y) {
  const auto dx = x - c.centreX;
  const auto dy = y - c.centreY;
  return dx * dx + dy * dy <= c.radius * c.radius;
}

SilhouetteStats analyticSilhouetteStats(Image const& img, int litThreshold, AnalyticCircle const& circle) {
  auto stats = SilhouetteStats();
  if (!img.ok) {
    return stats;
  }
  auto values = std::vector<int>();
  for (auto y = uint32_t{0}; y < img.height; ++y) {
    for (auto x = uint32_t{0}; x < img.width; ++x) {
      if (!insideCircle(circle, (int)x, (int)y)) {
        continue;
      }
      const auto v = (int)TIFFGetR(img.at(x, y));
      values.push_back(v);
      stats.maxR = std::max(stats.maxR, v);
      if (v > litThreshold) {
        ++stats.litCount;
      }
    }
  }
  stats.totalCount = (long)values.size();
  stats.found = !values.empty();
  if (!stats.found) {
    return stats;
  }
  auto sum = 0.0;
  for (auto v : values) {
    sum += v;
  }
  stats.meanR = sum / (double)values.size();
  auto sqSum = 0.0;
  for (auto v : values) {
    auto d = v - stats.meanR;
    sqSum += d * d;
  }
  stats.stddevR = std::sqrt(sqSum / (double)values.size());
  return stats;
}

// Same AA-safe-interior reasoning as interiorLitFraction, eroded from the
// analytic circle's own edge rather than from a background-diff-detected
// one -- the diff read has the same Ka=0-vs-black-background collision the
// circle itself exists to avoid.
double analyticInteriorLitFraction(Image const& img, AnalyticCircle const& circle, int margin, int litThreshold) {
  const auto eroded = AnalyticCircle{circle.centreX, circle.centreY, circle.radius - margin};
  auto lit = 0L;
  auto total = 0L;
  for (auto y = uint32_t{0}; y < img.height; ++y) {
    for (auto x = uint32_t{0}; x < img.width; ++x) {
      if (!insideCircle(eroded, (int)x, (int)y)) {
        continue;
      }
      ++total;
      if ((int)TIFFGetR(img.at(x, y)) > litThreshold) {
        ++lit;
      }
    }
  }
  return total == 0 ? 0.0 : (double)lit / (double)total;
}

// ---- metal shader ----
// A metal surface has no diffuse term (unlike matte/plastic): Ci is
// Os*Cs*(Ka*ambient() + specularcolor*Ks*specular(Nf,Vf,roughness)).
// Under an ambient-only light, that collapses to a direction-independent
// constant -- a metal sphere shades perfectly flat, scaling linearly with
// Ka. This is a real test of the shader's own arithmetic, not a
// restatement of it: it renders through the full pipeline (RiSurface,
// dlopen, GMANSurfaceEnv, the tessellator's per-vertex shading) and
// checks the result against a value computed independently of
// metal.cpp's own code.
void testMetalKaResponse(const std::string& gman) {
  auto renderKa = [&](double ka, const std::string& name) -> SilhouetteStats {
    const auto rib = "Display \"" + name +
                     ".tif\" \"file\" \"rgba\"\n"
                     "Format 100 100 1\n"
                     "Projection \"perspective\" \"fov\" [45]\n"
                     "Clipping 0.5 50\n"
                     "Translate 0 0 5\n"
                     "WorldBegin\n"
                     "LightSource \"ambientlight\" 1 \"intensity\" [0.5]\n"
                     "Surface \"metal\" \"Ka\" [" +
                     std::to_string(ka) +
                     "] \"Ks\" [0] "
                     "\"roughness\" [0.1]\n"
                     "Sphere 1 -1 1 360\n"
                     "WorldEnd\n";
    writeFile(name + ".rib", rib);
    check(runGman(gman, name + ".rib") == 0, name + ": scene renders");
    return silhouetteStats(readTIFF(name + ".tif"), 0);
  };

  auto low = renderKa(0.3, "metal_ka_low");
  auto high = renderKa(0.6, "metal_ka_high");

  check(low.found && high.found, "metal Ka: both ambient-only renders found a silhouette");
  if (!low.found || !high.found) {
    return;
  }

  // No diffuse or specular term is active here (Ks=0, no directional
  // light), so an ambient-only metal sphere has no direction-dependent
  // shading at all -- every silhouette pixel should read the same value,
  // away from the pixel filter's antialiased edge (computeInteriorStddevR).
  auto lowImg = readTIFF("metal_ka_low.tif");
  auto highImg = readTIFF("metal_ka_high.tif");
  auto lowStddev = computeInteriorStddevR(lowImg, lowImg.at(0, 0), 2);
  auto highStddev = computeInteriorStddevR(highImg, highImg.at(0, 0), 2);
  check(lowStddev < 4.0 && highStddev < 4.0, "metal Ka: ambient-only shading is flat across the silhouette's "
                                             "interior (stddev " +
                                                 std::to_string(lowStddev) + ", " + std::to_string(highStddev) + ")");

  // Ci = Os*Cs*Ka*ambient() = Ka * 0.5 (intensity), independent of
  // metal.cpp's own code -- computed here from the RISpec's own
  // formula for a metal shader's ambient term. Compare against the
  // interior mean, not the whole silhouette's: antialiasing blends
  // silhouette-edge pixels toward the (black) background, so any
  // whole-silhouette statistic drifts as the filter widens, the same
  // erosion computeInteriorStddevR guards against above. Restricting to the
  // AA-safe interior keeps this measuring only fully-covered pixels.
  auto lowMeanR = interiorMeanR(lowImg, lowImg.at(0, 0), 2);
  auto highMeanR = interiorMeanR(highImg, highImg.at(0, 0), 2);
  auto expectedLow = 0.3 * 0.5 * 255.0;
  auto expectedHigh = 0.6 * 0.5 * 255.0;
  const auto tol = 20.0; // quantization + tessellation rounding
  check(std::fabs(lowMeanR - expectedLow) < tol, "metal Ka=0.3: mean brightness matches Ka*ambient (expected ~" +
                                                     std::to_string(expectedLow) + ", got " + std::to_string(lowMeanR) +
                                                     ")");
  check(std::fabs(highMeanR - expectedHigh) < tol, "metal Ka=0.6: mean brightness matches Ka*ambient (expected ~" +
                                                       std::to_string(expectedHigh) + ", got " +
                                                       std::to_string(highMeanR) + ")");
  check(highMeanR > lowMeanR * 1.5, "metal Ka: doubling Ka roughly doubles brightness (Ka=0.3 -> " +
                                        std::to_string(lowMeanR) + ", Ka=0.6 -> " + std::to_string(highMeanR) + ")");
}

// A metal sphere lit by one directional light, Ka=0: the whole picture
// comes from the specular term alone. Unlike a diffuse-lit sphere (which
// lights up across roughly the half facing the light), a specular
// highlight is small and concentrated -- and a rougher surface spreads it
// wider. Both properties would break if metal.cpp dropped Ks, ignored
// roughness, or (wrongly) added a diffuse contribution.
void testMetalSpecularHighlight(const std::string& gman) {
  auto renderSpecular = [&](double roughness, const std::string& name) -> SilhouetteStats {
    const auto rib = "Display \"" + name +
                     ".tif\" \"file\" \"rgba\"\n"
                     "Format 200 200 1\n"
                     "Projection \"perspective\" \"fov\" [45]\n"
                     "Clipping 0.5 50\n"
                     "Translate 0 0 5\n"
                     "WorldBegin\n"
                     "LightSource \"distantlight\" 1 \"intensity\" [1] \"from\" [5 0 0] "
                     "\"to\" [0 0 0]\n"
                     "Surface \"metal\" \"Ka\" [0] \"Ks\" [1] \"roughness\" [" +
                     std::to_string(roughness) +
                     "] \"specularcolor\" [1 1 1]\n"
                     "Sphere 1 -1 1 360\n"
                     "WorldEnd\n";
    writeFile(name + ".rib", rib);
    check(runGman(gman, name + ".rib") == 0, name + ": scene renders");
    return analyticSilhouetteStats(readTIFF(name + ".tif"), 15, kMetalSpecularCircle);
  };

  auto tight = renderSpecular(0.05, "metal_spec_tight");
  auto broad = renderSpecular(0.5, "metal_spec_broad");

  check(tight.found && broad.found, "metal specular: both directional-light renders found a "
                                    "silhouette");
  if (!tight.found || !broad.found) {
    return;
  }

  check(tight.maxR > 150, "metal specular: a strongly lit highlight exists (Ks and "
                          "specular() both contributed; brightest sample " +
                              std::to_string(tight.maxR) + "/255)");

  // No diffuse term: a Lambertian half-sphere would light up roughly half
  // the silhouette. A specular highlight, even a broad one, is a small
  // fraction of it. Count over the AA-safe interior, not the whole
  // silhouette: near the (black) background, coverage blending pulls rim
  // pixels above litThreshold regardless of shading, inflating both
  // fractions as the filter widens -- the same erosion computeInteriorStddevR
  // guards against above.
  auto tightImg = readTIFF("metal_spec_tight.tif");
  auto broadImg = readTIFF("metal_spec_broad.tif");
  auto tightFraction = analyticInteriorLitFraction(tightImg, kMetalSpecularCircle, 2, 15);
  auto broadFraction = analyticInteriorLitFraction(broadImg, kMetalSpecularCircle, 2, 15);
  check(tightFraction < 0.25, "metal specular: a tight highlight (roughness=0.05) covers well "
                              "under half the silhouette, not a diffuse-lit hemisphere (" +
                                  std::to_string(tightFraction) + ")");

  // Roughness response: a rougher surface (larger roughness -> smaller
  // Blinn-Phong exponent) spreads the same highlight over more of the
  // silhouette.
  check(broadFraction > tightFraction, "metal specular: roughness=0.5's highlight covers more of the "
                                       "silhouette than roughness=0.05's (" +
                                           std::to_string(broadFraction) + " vs " + std::to_string(tightFraction) +
                                           ")");
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <rib-dir>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);

  testTerminator(gman);
  testBackfaceCulling(gman);
  testGoldenImage(gman, ribDir);
  testMetalKaResponse(gman);
  testMetalSpecularHighlight(gman);

  return checkSummary("lighting holds");
}
