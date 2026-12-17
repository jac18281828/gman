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
 * NuPatch: GMANNuPatch implements GMANParametric with a Cox-de Boor
 * evaluator, RiNuPatchV validates and sizes the request, parseNuPatch
 * checks knot lengths and owns its arrays, and getRSNuPatch wires the
 * surface through createParametric.
 *
 * Four proof mechanisms:
 *
 *  - Evaluator (white-box): GMANNuPatch instantiated directly against
 *    closed-form cases (a Bezier-equivalent patch checked against
 *    GMANPatch, an exact NURBS circle swept into a cylinder), run at
 *    three scales to keep every tolerance dimensionless.
 *  - Rendering: an order-2x2 NuPatch and the equivalent bilinear Patch,
 *    same points, same frame, compared pixel by pixel.
 *  - Texture coordinates no-op: an order-2x2 NuPatch with and without
 *    RiTextureCoordinates renders bit-for-bit the same, pinning the
 *    out-of-scope decision that getRSNuPatch always passes
 *    kIdentityCorners.
 *  - Malformed requests and exception safety: tests/paramclamp_test.cpp's
 *    own Fixture{file, expectedWarning} shape, an illegal-block case
 *    proving parseNuPatch's knot arrays are freed when RiNuPatchV ignores
 *    the request, and a singular-CTM case proving RiNuPatchV's stack
 *    transform survives a throw.
 */

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <string>
#include <system_error>
#include <vector>

#include "check.h"
#include "checkertexture.h"
#include "cropwindow.h"
#include "gmanmath.h"
#include "gmanparameterlist.h"
#include "gmanprimitives.h"
#include "goldenimage.h"
#include "rungman.h"

namespace {

constexpr char const* kTwinSourceFormat = "Format 200 200 1";
constexpr char const* kSmallFormat = "Format 100 100 1";
constexpr std::uint32_t kProbeLeftX = 45;
constexpr std::uint32_t kProbeRightX = 55;
constexpr std::uint32_t kProbeY = 55;

// ---- geometry helpers ----

double hullExtent(std::vector<GMANPoint> const& points) {
  auto minX = 1e300;
  auto maxX = -1e300;
  auto minY = 1e300;
  auto maxY = -1e300;
  auto minZ = 1e300;
  auto maxZ = -1e300;
  for (auto const& p : points) {
    minX = std::min(minX, (double)p.getX());
    maxX = std::max(maxX, (double)p.getX());
    minY = std::min(minY, (double)p.getY());
    maxY = std::max(maxY, (double)p.getY());
    minZ = std::min(minZ, (double)p.getZ());
    maxZ = std::max(maxZ, (double)p.getZ());
  }
  return GMANMax(maxX - minX, maxY - minY, maxZ - minZ);
}

bool pointsNear(GMANPoint const& a, GMANPoint const& b, double tol) {
  return std::fabs(a.getX() - b.getX()) <= tol && std::fabs(a.getY() - b.getY()) <= tol &&
         std::fabs(a.getZ() - b.getZ()) <= tol;
}

// |n-hat . m-hat| >= 1 - tol; sameSign asserts the dot product itself
// (not its absolute value) meets that bound, for cases that also derive
// the expected sign.
bool normalsParallel(GMANVector const& a, GMANVector const& b, double tol, bool sameSign) {
  auto am = a;
  auto bm = b;
  auto amag = static_cast<double>(gman::magnitude(am));
  auto bmag = static_cast<double>(gman::magnitude(bm));
  if (amag == 0.0 || bmag == 0.0) {
    return false;
  }
  auto dot = static_cast<double>((a.getX() * b.getX() + a.getY() * b.getY() + a.getZ() * b.getZ()) / (amag * bmag));
  return sameSign ? dot >= 1.0 - tol : std::fabs(dot) >= 1.0 - tol;
}

// Scales every control point's cartesian coordinates by scale, in place.
// pntSize is 3 ("P") or 4 ("Pw" -- the fourth float is the weight, left
// untouched so the represented cartesian point still scales correctly:
// Pw's xyz is cartesian*weight, so scaling xyz alone scales the point).
std::vector<RtFloat> scaled(std::vector<RtFloat> const& base, double scale, int pntSize) {
  auto out = std::vector<RtFloat>(base);
  for (auto i = std::size_t{0}; i + 2 < out.size(); i += pntSize) {
    out[i + 0] = (RtFloat)(base[i + 0] * scale);
    out[i + 1] = (RtFloat)(base[i + 1] * scale);
    out[i + 2] = (RtFloat)(base[i + 2] * scale);
  }
  return out;
}

const double kScales[] = {1e-3, 1.0, 1e3};

// ---- Evaluator (commit 2) ----

// A non-planar 4x4 control net, u-fastest/v-major (GMANPatch::bicubic's own
// layout): a shallow saddle, curved enough that dP/du x dP/dv stays
// nonzero across the sample grid below.
std::vector<RtFloat> bezierGrid() {
  auto p = std::vector<RtFloat>(48);
  for (auto j = 0; j < 4; j++) {
    for (auto i = 0; i < 4; i++) {
      const auto x = (i - 1.5) * 0.3;
      const auto y = (j - 1.5) * 0.3;
      const auto z = 0.05 * ((i - 1.5) * (i - 1.5) - (j - 1.5) * (j - 1.5));
      const auto idx = i + 4 * j;
      p[3 * idx + 0] = (RtFloat)x;
      p[3 * idx + 1] = (RtFloat)y;
      p[3 * idx + 2] = (RtFloat)z;
    }
  }
  return p;
}

std::vector<GMANPoint> asPoints3(std::vector<RtFloat> const& p) {
  auto pts = std::vector<GMANPoint>();
  for (auto i = std::size_t{0}; i + 2 < p.size(); i += 3) {
    pts.emplace_back(p[i], p[i + 1], p[i + 2]);
  }
  return pts;
}

// Order 4 both directions (degree 3, clamped Bezier knots), matched
// against a bicubic GMANPatch over the same points and a default
// (Bezier) GMANBasis -- both consume the same u-fastest/v-major array, so
// this is a direct evaluator-vs-evaluator comparison, not a hand-derived
// closed form.
void testBezierEquivalence() {
  RtFloat uknot[8] = {0, 0, 0, 0, 1, 1, 1, 1};
  RtFloat vknot[8] = {0, 0, 0, 0, 1, 1, 1, 1};
  const auto base = bezierGrid();

  for (auto scale : kScales) {
    auto p = scaled(base, scale, 3);
    const auto tol = 1e-5 * hullExtent(asPoints3(p));

    auto pl = GMANParameterList();
    auto nupatch = GMANNuPatch(4, 4, uknot, 0, 1, 4, 4, vknot, 0, 1, p.data(), false, pl);
    auto basis = GMANBasis(); // default: Bezier.
    auto patch = GMANPatch((RtToken)RI_BICUBIC, p.data(), basis, pl);

    for (auto iu = 0; iu <= 4; iu++) {
      for (auto iv = 0; iv <= 4; iv++) {
        const auto u = iu / 4.0;
        const auto v = iv / 4.0;
        auto a = nupatch.getLocation(u, v);
        auto b = patch.getLocation(u, v);
        check(pointsNear(a, b, tol), "Bezier equivalence: getLocation(" + std::to_string(u) + "," + std::to_string(v) +
                                         ") matches GMANPatch at scale " + std::to_string(scale));

        // GMANPatch::getNormal central-differences and loses precision at
        // the other two scales on its own -- compare normals at scale 1
        // only.
        if (scale == 1.0) {
          auto na = nupatch.getNormal(u, v);
          auto nb = patch.getNormal(u, v);
          check(normalsParallel(na, nb, 1e-4, true),
                "Bezier equivalence: getNormal(" + std::to_string(u) + "," + std::to_string(v) + ") matches GMANPatch");
        }
      }
    }
  }
}

// On a surface with clamped knots, getLocation(1,1) is the last control
// point's own cartesian position -- the span at umax/vmax closes on the
// right rather than falling off the knot vector.
void testClosedRightEnd() {
  RtFloat uknot[8] = {0, 0, 0, 0, 1, 1, 1, 1};
  RtFloat vknot[8] = {0, 0, 0, 0, 1, 1, 1, 1};
  const auto base = bezierGrid();

  for (auto scale : kScales) {
    auto p = scaled(base, scale, 3);
    const auto tol = 1e-5 * hullExtent(asPoints3(p));

    auto pl = GMANParameterList();
    auto nupatch = GMANNuPatch(4, 4, uknot, 0, 1, 4, 4, vknot, 0, 1, p.data(), false, pl);
    auto last = GMANPoint(p[3 * 15], p[3 * 15 + 1], p[3 * 15 + 2]);
    auto got = nupatch.getLocation(1.0, 1.0);
    check(pointsNear(got, last, tol), "Closed right end: getLocation(1,1) is the last control point "
                                      "at scale " +
                                          std::to_string(scale));
  }
}

// A rational NURBS circle of radius r (u: order 3, nine points, weights
// 1, sqrt(2)/2 alternating, starting and ending at 1, knots
// [0 0 0 .25 .25 .5 .5 .75 .75 1 1 1]) swept along v (order 2, z=0 to
// z=h) into an exact cylinder. Standard construction (Piegl and Tiller,
// The NURBS Book, Ex. 4.2): every homogeneous control point (i,j) is
// (r*cos(theta_i), r*sin(theta_i), h*j*w_i, w_i), theta_i = i*45deg,
// because for both the weight-1 corners and the weight-sqrt(2)/2
// midpoints, cartesian.xy * weight collapses to (r*cos theta_i,
// r*sin theta_i) -- the corner sits on the circle at weight 1; the
// midpoint sits at r*sqrt(2) from the axis at weight sqrt(2)/2, and
// sqrt(2)*sqrt(2)/2 = 1 cancels the radius back to r.
//
// A rational quadratic circle is exact for every u, not only at the
// knots: distance from the z axis is r and the normal is radial
// everywhere, so the grid below checks both at every sampled u, not only
// the u in {0.25, 0.5, 1} RiSpec's own knot values land on.
struct Cylinder {
  std::vector<RtFloat> pw; // 9*2 control points, 4 floats each.
  double r;
  double h;
};

Cylinder buildCylinder(double r, double h) {
  auto c = Cylinder();
  c.r = r;
  c.h = h;
  c.pw.resize(9 * 2 * 4);
  const auto sqrt2over2 = std::numbers::sqrt2 / 2.0;
  for (auto j = 0; j < 2; j++) {
    for (auto i = 0; i < 9; i++) {
      const auto theta = i * 45.0 * std::numbers::pi / 180.0;
      const auto w = (i % 2 == 0) ? 1.0 : sqrt2over2;
      const auto idx = i + 9 * j;
      c.pw[4 * idx + 0] = (RtFloat)(r * std::cos(theta));
      c.pw[4 * idx + 1] = (RtFloat)(r * std::sin(theta));
      c.pw[4 * idx + 2] = (RtFloat)(h * j * w);
      c.pw[4 * idx + 3] = (RtFloat)w;
    }
  }
  return c;
}

std::vector<GMANPoint> cylinderHull(Cylinder const& c) {
  auto pts = std::vector<GMANPoint>();
  for (auto i = std::size_t{0}; i + 3 < c.pw.size(); i += 4) {
    const auto w = c.pw[i + 3];
    pts.emplace_back(c.pw[i] / w, c.pw[i + 1] / w, c.pw[i + 2] / w);
  }
  return pts;
}

void testRationalCylinder() {
  RtFloat uknot[12] = {0, 0, 0, 0.25f, 0.25f, 0.5f, 0.5f, 0.75f, 0.75f, 1, 1, 1};
  RtFloat vknot[4] = {0, 0, 1, 1};
  const auto baseR = 2.0;
  const auto baseH = 3.0;

  for (auto scale : kScales) {
    auto c = buildCylinder(baseR * scale, baseH * scale);
    const auto tol = 1e-5 * hullExtent(cylinderHull(c));

    auto pl = GMANParameterList();
    auto cyl = GMANNuPatch(9, 3, uknot, 0, 1, 2, 2, vknot, 0, 1, c.pw.data(), true, pl);

    const double us[] = {0.0, 0.125, 0.25, 0.375, 0.5, 0.625, 0.75, 0.875, 1.0};
    const double vs[] = {0.0, 0.5, 1.0};
    for (auto u : us) {
      for (auto v : vs) {
        auto loc = cyl.getLocation(u, v);
        const auto dist = std::sqrt((double)loc.getX() * loc.getX() + (double)loc.getY() * loc.getY());
        check(std::fabs(dist - c.r) <= tol, "Rational cylinder: distance from z axis is r at u=" + std::to_string(u) +
                                                " v=" + std::to_string(v) + " scale=" + std::to_string(scale));
        check(std::fabs((double)loc.getZ() - c.h * v) <= tol, "Rational cylinder: z = h*v at u=" + std::to_string(u) +
                                                                  " v=" + std::to_string(v) +
                                                                  " scale=" + std::to_string(scale));

        auto n = cyl.getNormal(u, v);
        auto expected = GMANVector((RtFloat)loc.getX(), (RtFloat)loc.getY(), 0.0f);
        check(normalsParallel(n, expected, 1e-4, true),
              "Rational cylinder: normal is radial, outward, at u=" + std::to_string(u) + " v=" + std::to_string(v) +
                  " scale=" + std::to_string(scale));
      }
    }
  }
}

// The same cylinder restricted to umin=0.25, umax=0.75: getLocation(0,v)
// on the sub-range surface equals the full-range surface at u=0.25, and
// getLocation(1,v) equals it at u=0.75.
void testSubRange() {
  RtFloat uknot[12] = {0, 0, 0, 0.25f, 0.25f, 0.5f, 0.5f, 0.75f, 0.75f, 1, 1, 1};
  RtFloat vknot[4] = {0, 0, 1, 1};
  const auto baseR = 2.0;
  const auto baseH = 3.0;

  for (auto scale : kScales) {
    auto c = buildCylinder(baseR * scale, baseH * scale);
    const auto tol = 1e-5 * hullExtent(cylinderHull(c));

    auto pl = GMANParameterList();
    auto full = GMANNuPatch(9, 3, uknot, 0, 1, 2, 2, vknot, 0, 1, c.pw.data(), true, pl);
    auto sub = GMANNuPatch(9, 3, uknot, 0.25, 0.75, 2, 2, vknot, 0, 1, c.pw.data(), true, pl);

    const double vs[] = {0.0, 0.5, 1.0};
    for (auto v : vs) {
      check(pointsNear(sub.getLocation(0.0, v), full.getLocation(0.25, v), tol),
            "Sub-range: getLocation(0,v) matches full range at u=0.25, "
            "v=" +
                std::to_string(v) + " scale=" + std::to_string(scale));
      check(pointsNear(sub.getLocation(1.0, v), full.getLocation(0.75, v), tol),
            "Sub-range: getLocation(1,v) matches full range at u=0.75, "
            "v=" +
                std::to_string(v) + " scale=" + std::to_string(scale));
    }
  }
}

// ---- Rendering and texture-coordinates helpers ----

int runGman(std::string const& gman, std::string const& rib) { return ::runGman(gman, {rib}).exitStatus; }

bool writeSmallTwin(std::string const& sourcePath, std::string const& outputPath) {
  auto text = readTextFile(sourcePath);
  const auto format = text.find(kTwinSourceFormat);
  if (format == std::string::npos) {
    return false;
  }
  text.replace(format, std::strlen(kTwinSourceFormat), kSmallFormat);
  auto file = std::ofstream(outputPath, std::ios::binary | std::ios::trunc);
  file << text;
  return file.good();
}

void testRenderTwin(std::string const& gman, std::string const& ribDir) {
  const auto twinRib = std::string("patch_bilinear_twin_small.rib");
  check(writeSmallTwin(ribDir + "/patch_bilinear_twin.rib", twinRib),
        "patch_bilinear_twin.rib writes at the nupatch frame");
  check(runGman(gman, ribDir + "/nupatch_bilinear.rib") == 0, "nupatch_bilinear.rib renders");
  check(runGman(gman, twinRib) == 0, "patch_bilinear_twin.rib renders");
  checkGoldenImage("nupatch_bilinear.tif", "patch_bilinear_twin.tif", GOLDEN_CHANNEL_TOL, GOLDEN_MAX_FRACTION,
                   "nupatch_bilinear_diff.tif");
}

bool pixelIdentical(GmanImage const& a, GmanImage const& b) {
  if (!a.ok || !b.ok || a.width != b.width || a.height != b.height) {
    return false;
  }
  for (auto y = static_cast<uint32_t>(0); y < a.height; ++y) {
    for (auto x = static_cast<uint32_t>(0); x < a.width; ++x) {
      if (a.at(x, y) != b.at(x, y)) {
        return false;
      }
    }
  }
  return true;
}

void testTextureCoordinatesNoOp(std::string const& gman, std::string const& ribDir) {
  check(writeCheckerTexture("checker_texture.tif"), "checker_texture.tif writes into the render's working directory");
  check(runGman(gman, ribDir + "/nupatch_texturecoordinates.rib") == 0, "nupatch_texturecoordinates.rib renders");
  check(runGman(gman, ribDir + "/nupatch_texturecoordinates_default.rib") == 0,
        "nupatch_texturecoordinates_default.rib renders");

  auto withCoords = readGmanTIFF("nupatch_texturecoordinates.tif");
  auto defaultCoords = readGmanTIFF("nupatch_texturecoordinates_default.tif");
  check(withCoords.ok && defaultCoords.ok, "both renders read back");
  check(pixelIdentical(withCoords, defaultCoords), "TextureCoordinates leaves a NuPatch's render unchanged: "
                                                   "nupatch_texturecoordinates.rib and "
                                                   "nupatch_texturecoordinates_default.rib are pixel-identical");

  // The pair cannot agree by both rendering blank: two grid corners land
  // in different checker quadrants (identity corners, so s=u, t=v),
  // texture.rib's own frame projecting (u,v)=(0.25,0.25) to raster
  // (45,55) [red] and (0.75,0.25) to (55,55) [green].
  if (defaultCoords.ok && defaultCoords.width > kProbeRightX && defaultCoords.height > kProbeY) {
    auto px1 = defaultCoords.at(kProbeLeftX, kProbeY);
    auto px2 = defaultCoords.at(kProbeRightX, kProbeY);
    auto dr = std::abs((int)TIFFGetR(px1) - (int)TIFFGetR(px2));
    auto dg = std::abs((int)TIFFGetG(px1) - (int)TIFFGetG(px2));
    auto db = std::abs((int)TIFFGetB(px1) - (int)TIFFGetB(px2));
    check(dr > GOLDEN_CHANNEL_TOL || dg > GOLDEN_CHANNEL_TOL || db > GOLDEN_CHANNEL_TOL,
          "nupatch_texturecoordinates_default.rib is not uniform: two "
          "pixels in different checker quadrants differ");
  } else {
    check(false, "nupatch_texturecoordinates_default.tif large enough to "
                 "sample both quadrant pixels");
  }
}

// ---- Malformed requests (commit 1) ----

GMANRunResult runCapturingOutput(std::string const& gman, std::string const& rib, int timeoutSeconds,
                                 bool debug = false) {
  auto options = GMANRunOptions();
  options.timeoutSeconds = timeoutSeconds;
  return debug ? runGman(gman, {"-d", rib}, options) : runGman(gman, {rib}, options);
}

void testMalformedFixtures(std::string const& gman, std::string const& malformedDir) {
  struct Fixture {
    char const* file;
    char const* expectedWarning;
    bool stopsFile = false;
  };
  const Fixture fixtures[] = {
      {"nupatch_short_uknot.rib", "ERROR: RIE_CONSISTENCY -- NuPatch: uknot length 3 does not match nu + uorder = 4.",
       true},
      {"nupatch_long_vknot.rib", "ERROR: RIE_CONSISTENCY -- NuPatch: vknot length 5 does not match nv + vorder = 4.",
       true},
      {"nupatch_decreasing_knots.rib", "NuPatch: uknot[2]=0.25 is less than uknot[1]=0.5, not "
                                       "non-decreasing; ignoring."},
      {"nupatch_order_exceeds_n.rib", "NuPatch: nu=2 uorder=3 violates nu >= uorder >= 1; ignoring."},
      {"nupatch_empty_range.rib", "NuPatch: umin=0.5 umax=0.5 violates umin < umax; ignoring."},
      {"nupatch_umin_below_knot.rib", "NuPatch: umin=-0.1 is less than uknot[uorder-1]=0; ignoring."},
      {"nupatch_short_pw.rib",
       "RIE_CONSISTENCY -- Parameter \"Pw\": declared length 16, supplied length 14; the array is shorter than the "
       "request requires.",
       true},
      {"nupatch_zero_weight.rib", "NuPatch: control point 2 has non-positive \"Pw\" weight 0; "
                                  "ignoring."},
      {"nupatch_v_order_exceeds_n.rib", "NuPatch: nv=2 vorder=3 violates nv >= vorder >= 1; "
                                        "ignoring."},
      {"nupatch_v_decreasing_knots.rib", "NuPatch: vknot[2]=0.25 is less than vknot[1]=0.5, not "
                                         "non-decreasing; ignoring."},
      {"nupatch_v_empty_range.rib", "NuPatch: vmin=0.5 vmax=0.5 violates vmin < vmax; ignoring."},
      {"nupatch_vmin_below_knot.rib", "NuPatch: vmin=-0.1 is less than vknot[vorder-1]=0; "
                                      "ignoring."},
      {"nupatch_vmax_above_knot.rib", "NuPatch: vmax=1.5 exceeds vknot[nv]=1; ignoring."},
      {"nupatch_umax_above_knot.rib", "NuPatch: umax=1.5 exceeds uknot[nu]=1; ignoring."},
      {"nupatch_rule_order.rib", "NuPatch: nv=2 vorder=3 violates nv >= vorder >= 1; ignoring."},
  };

  for (auto const& fixture : fixtures) {
    const auto rib = malformedDir + "/" + fixture.file;
    auto r = runCapturingOutput(gman, rib, 10);
    check(!r.timedOut, std::string(fixture.file) + ": does not hang (10s bound)");
    check(!r.crashed, std::string(fixture.file) + ": does not crash");
    check(r.exitStatus == (fixture.stopsFile ? EXIT_FAILURE : 0),
          std::string(fixture.file) + (fixture.stopsFile ? ": exits with failure (the array stops the file)"
                                                         : ": exits 0 (degrade, don't abort)"));
    check(r.output.find(fixture.expectedWarning) != std::string::npos,
          std::string(fixture.file) + (fixture.stopsFile ? ": stops with RIE_CONSISTENCY naming the rule and "
                                                           "both lengths"
                                                         : ": warns naming the rule and its values"));
    if (fixture.stopsFile) {
      auto debugRun = runCapturingOutput(gman, rib, 10, /*debug=*/true);
      check(debugRun.output.find("Keyword token: Sphere") == std::string::npos,
            std::string(fixture.file) + ": the file stops before the Sphere that follows");
    }
  }

  // nupatch_rule_order.rib breaks both a uknot and a vorder rule; the row
  // above already pins that the vorder warning fires. This pins the other
  // half: the uknot check is skipped, so its warning stays silent.
  {
    const auto rib = malformedDir + "/nupatch_rule_order.rib";
    auto r = runCapturingOutput(gman, rib, 10);
    check(!r.timedOut, "nupatch_rule_order.rib: does not hang (10s bound)");
    check(!r.crashed, "nupatch_rule_order.rib: does not crash");
    check(r.output.find("uknot") == std::string::npos,
          "nupatch_rule_order.rib: the order check preempts the knot check, so no uknot warning prints");
  }
}

// ---- The ray factory's NuPatch warning ----

// gmanraytracer cannot render a NuPatch: the request is dropped with one
// warning, not silently. The render runs in a directory of its own, so the
// ray-traced image never overwrites the golden comparison's nupatch_bilinear.tif.
void testRayTracerWarnsOnceForNuPatch(std::string const& gman, std::string const& ribDir) {
  const auto workingDirectory = std::string("nupatch_raytracer");
  auto error = std::error_code();
  std::filesystem::create_directory(workingDirectory, error);

  auto options = GMANRunOptions();
  options.workingDirectory = workingDirectory;
  options.timeoutSeconds = 10;
  const auto r = ::runGman(gman, {"-r", "gmanraytracer", ribDir + "/nupatch_bilinear.rib"}, options);
  check(!r.timedOut && !r.crashed && r.exitStatus == 0, "nupatch_bilinear.rib under gmanraytracer exits 0");

  const auto text = std::string("NuPatch: the ray and path tracers cannot render a NuPatch; ignoring.");
  auto count = std::size_t{0};
  for (auto at = r.output.find(text); at != std::string::npos; at = r.output.find(text, at + text.size())) {
    ++count;
  }
  check(count == 1, "nupatch_bilinear.rib under gmanraytracer: the ray factory's NuPatch warning appears once, not " +
                        std::to_string(count) + " times");
}

// ---- Exception safety (commit 1) ----

void testIllegalBlockLeaksNothing(std::string const& gman, std::string const& malformedDir) {
  const auto rib = malformedDir + "/nupatch_illegal_block.rib";
  auto r = runCapturingOutput(gman, rib, 10);
  check(!r.timedOut, "nupatch_illegal_block.rib: does not hang (10s bound)");
  check(!r.crashed, "nupatch_illegal_block.rib: does not crash");
  check(r.exitStatus == 0, "nupatch_illegal_block.rib: exits 0, the request ignored");
  const auto warning = r.output.find("WARNING: RIE_ILLSTATE");
  check(warning != std::string::npos && r.output.rfind("WARNING: RIE_ILLSTATE") == warning,
        "nupatch_illegal_block.rib: reports WARNING: RIE_ILLSTATE exactly once");
  check(r.output.find("LeakSanitizer") == std::string::npos, "nupatch_illegal_block.rib: no LeakSanitizer report");
}

// A singular CTM (Scale 1 0 1) has no inverted(), so createParametric throws
// RIE_MATH past RiNuPatchV's transform lines, the same lines the other 13
// primitive requests share. The check asserts the run's own output carries
// no LeakSanitizer report, the proof that bites on the Linux ASan leg.
void testSingularCtmLeaksNothing(std::string const& gman, std::string const& malformedDir) {
  const auto rib = malformedDir + "/nupatch_singular_ctm.rib";
  auto r = runCapturingOutput(gman, rib, 10);
  check(!r.timedOut, "nupatch_singular_ctm.rib: does not hang (10s bound)");
  check(!r.crashed, "nupatch_singular_ctm.rib: does not crash");
  check(r.exitStatus == 1, "nupatch_singular_ctm.rib: exits 1 through GMANHandleError, RIE_MATH");
  check(r.output.find("RIE_MATH") != std::string::npos, "nupatch_singular_ctm.rib: names RIE_MATH");
  check(r.output.find("LeakSanitizer") == std::string::npos, "nupatch_singular_ctm.rib: no LeakSanitizer report");
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s <gman-binary> <tests/rib dir>\n", argv[0]);
    return 2;
  }
  const auto gman = std::string(argv[1]);
  const auto ribDir = std::string(argv[2]);
  const auto malformedDir = ribDir + "/malformed";

  testBezierEquivalence();
  testClosedRightEnd();
  testRationalCylinder();
  testSubRange();

  testRenderTwin(gman, ribDir);
  testTextureCoordinatesNoOp(gman, ribDir);
  testRayTracerWarnsOnceForNuPatch(gman, ribDir);

  testMalformedFixtures(gman, malformedDir);
  testIllegalBlockLeaksNothing(gman, malformedDir);
  testSingularCtmLeaksNothing(gman, malformedDir);

  return checkSummary("nupatch holds");
}
