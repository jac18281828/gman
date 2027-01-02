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
 * A vertex the clipper introduces at a plane crossing carries the colour
 * and alpha interpolated at the crossing: the end vertices' values weighted
 * by the crossing's fraction t along the edge.
 *
 * The side planes stand one pixel outside the frame. The camera has 100
 * pixels over a window of width 2, so they stand at 1.02 and, under fov=90,
 * the LEFT plane's boundary at z=5 is x=-5.1. A quad spans x=-7 (colour 0,
 * alpha 0.2) to x=-4 (colour 1, alpha 0.8), so each edge crosses at
 * t = (-5.1 - -7) / (-4 - -7) = 1.9/3 and the two clip vertices read colour
 * 0 + (1 - 0) * 1.9/3 = 1.9/3 and alpha 0.2 + (0.8 - 0.2) * 1.9/3 = 0.58. A
 * weight that is the outside end's alpha instead gives colour 0.8 and alpha
 * 0.68.
 *
 * Revert check: restore GMANClipEdge::intersect's colour and alpha weights
 * to outside.getAlpha() and the clip-vertex colour and alpha assertions go
 * red.
 *
 * A default-constructed GMANVertex holds location and normal (0, 0, 0), colour
 * kDefaultBGColor and alpha kDefaultAlpha. Alpha must default
 * to opaque because GMANClipEdge::intersect blends the two end vertices' alpha
 * by the clip parameter, so a vertex left at the default alpha must not
 * corrupt a clipped vertex's alpha.
 *
 * Revert check: change a GMANVertex member's default initializer, such as
 * alpha to GMANAlpha(0.0), colour to GMANColor(1.0) or location to (1, 0, 0),
 * and the vertex-defaults assertions go red.
 *
 * A quad wholly inside the frustum keeps its four corners, in input order,
 * each with its own colour, alpha and projection. A quad wholly beyond any
 * one of the six planes keeps no vertex. A quad larger than the window has
 * each corner outside two planes and no plane holding all four outside, so
 * it clips to the four corners of the window grown by one pixel.
 *
 * Revert check: emit an inside quad's corners in another order and the
 * inside assertions go red; drop a quad when each corner fails some plane,
 * not necessarily the same one, and the covering assertions go red; accept a
 * quad whose corners pass the hither plane alone and the clip-vertex
 * assertions go red.
 */

#include <array>
#include <cmath>
#include <string>

#include "check.h"
#include "gmancolor.h"
#include "gmandefaults.h"
#include "gmanface.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanoutputpolygon.h"
#include "gmanpoint.h"
#include "gmanpolygonclipper.h"
#include "gmanvertex.h"
#include "gmanvsperspective.h"

namespace {

constexpr RtFloat tolerance = 1e-3;
constexpr RtFloat sideBound = 1.02;

bool near(RtFloat a, RtFloat b) { return std::fabs(a - b) <= tolerance; }

template <class Channel> bool channelIs(Channel const& c, RtFloat v) {
  return near(c.getRed(), v) && near(c.getGreen(), v) && near(c.getBlue(), v);
}

template <class Channel> bool channelsMatch(Channel const& a, Channel const& b) {
  return near(a.getRed(), b.getRed()) && near(a.getGreen(), b.getGreen()) && near(a.getBlue(), b.getBlue());
}

template <class Channel> bool identical(Channel const& a, Channel const& b) {
  return a.getRed() == b.getRed() && a.getGreen() == b.getGreen() && a.getBlue() == b.getBlue();
}

GMANOptions::ScreenWindowStruct squareWindow() {
  auto sw = GMANOptions::ScreenWindowStruct();
  sw.left = -1.0;
  sw.right = 1.0;
  sw.bottom = -1.0;
  sw.top = 1.0;
  return sw;
}

void setVertex(GMANVertex& v, GMANPoint const& p, RtFloat color, RtFloat alpha) {
  v.setLocation(p);
  v.setColor(GMANColor(color));
  v.setAlpha(GMANAlpha(alpha));
}

void testVertexDefaults() {
  auto v = GMANVertex();
  auto const& location = v.getLocation();
  auto const& normal = v.getNormal();
  check(near(location.getX(), 0.0) && near(location.getY(), 0.0) && near(location.getZ(), 0.0),
        "vertex: a default location is (0, 0, 0)");
  check(near(normal.getX(), 0.0) && near(normal.getY(), 0.0) && near(normal.getZ(), 0.0),
        "vertex: a default normal is (0, 0, 0)");
  check(channelsMatch(v.getColor(), kDefaultBGColor), "vertex: a default colour is kDefaultBGColor");
  check(channelsMatch(v.getAlpha(), kDefaultAlpha), "vertex: a default alpha is kDefaultAlpha");
}

void testClipVertexInterpolation() {
  auto identity = GMANMatrix4();
  auto vs = gman::VSPerspective(100, 100, squareWindow(), identity, 90.0, 1.0, 100.0);

  auto v0 = GMANVertex();
  auto v1 = GMANVertex();
  auto v2 = GMANVertex();
  auto v3 = GMANVertex();
  setVertex(v0, GMANPoint(-7.0, -0.1, 5.0), 0.0, 0.2);
  setVertex(v1, GMANPoint(-4.0, -0.1, 5.0), 1.0, 0.8);
  setVertex(v2, GMANPoint(-4.0, 0.1, 5.0), 1.0, 0.8);
  setVertex(v3, GMANPoint(-7.0, 0.1, 5.0), 0.0, 0.2);
  auto verts = std::array<GMANVertex*, 4>{&v0, &v1, &v2, &v3};
  auto quad = GMANFace(verts.data(), nullptr);

  auto clipper = GMANPolygonClipper();
  auto out = GMANOutputPolygon();
  const auto n = clipper.clip(&quad, out, &vs);
  check(n == 4, "clip: a quad straddling the LEFT plane keeps 4 vertices");
  if (n != 4) {
    return;
  }

  auto onPlane = 0;
  auto inside = 0;
  for (auto i = 0; i < n; ++i) {
    const auto x = out.getVertexPosn(i).getX();
    if (near(x, -sideBound)) {
      ++onPlane;
      check(channelIs(out.getVertexColor(i), 1.9 / 3.0),
            "clip: a clip vertex reads the colour interpolated at t=1.9/3");
      check(channelIs(out.getVertexAlpha(i), 0.58), "clip: a clip vertex reads the alpha interpolated at t=1.9/3");
    } else {
      ++inside;
      check(near(x, -0.8), "clip: the inside vertex at x=-4 projects to NDC x=-0.8");
      check(channelIs(out.getVertexColor(i), 1.0), "clip: an inside vertex keeps its colour");
      check(channelIs(out.getVertexAlpha(i), 0.8), "clip: an inside vertex keeps its alpha");
    }
  }
  check(onPlane == 2 && inside == 2, "clip: two vertices land on the LEFT plane and two stay inside");
}

struct Corner {
  RtFloat x;
  RtFloat y;
  RtFloat z;
  RtFloat colour;
  RtFloat alpha;
};

using Quad = std::array<Corner, 4>;

Quad quadAt(RtFloat z, RtFloat xLow, RtFloat xHigh, RtFloat yLow, RtFloat yHigh) {
  return {Corner{xLow, yLow, z, 0.1, 0.2}, Corner{xHigh, yLow, z, 0.3, 0.4}, Corner{xHigh, yHigh, z, 0.5, 0.6},
          Corner{xLow, yHigh, z, 0.7, 0.8}};
}

int clipQuad(Quad const& corners, GMANOutputPolygon& out) {
  auto identity = GMANMatrix4();
  auto vs = gman::VSPerspective(100, 100, squareWindow(), identity, 90.0, 1.0, 100.0);

  auto vertices = std::array<GMANVertex, 4>();
  auto pointers = std::array<GMANVertex*, 4>();
  for (auto i = 0U; i < corners.size(); ++i) {
    setVertex(vertices[i], GMANPoint(corners[i].x, corners[i].y, corners[i].z), corners[i].colour, corners[i].alpha);
    pointers[i] = &vertices[i];
  }
  auto face = GMANFace(pointers.data(), nullptr);

  auto clipper = GMANPolygonClipper();
  return clipper.clip(&face, out, &vs);
}

void testFaceWhollyInside() {
  const auto corners = quadAt(5.0, -1.0, 1.0, -1.0, 1.0);
  auto out = GMANOutputPolygon();
  const auto n = clipQuad(corners, out);
  check(n == 4, "clip: a quad wholly inside the frustum keeps 4 vertices");
  if (n != 4) {
    return;
  }

  for (auto i = 0; i < n; ++i) {
    auto const& corner = corners[i];
    check(identical(out.getVertexColor(i), GMANColor(corner.colour)),
          "clip: an inside vertex keeps its corner's colour");
    check(identical(out.getVertexAlpha(i), GMANAlpha(corner.alpha)), "clip: an inside vertex keeps its corner's alpha");
    check(near(out.getVertexPosn(i).getX(), corner.x / corner.z) &&
              near(out.getVertexPosn(i).getY(), corner.y / corner.z),
          "clip: an inside vertex lands on its corner's projection, in input order");
  }
}

void testFaceBeyondOnePlane() {
  struct Case {
    char const* plane;
    Quad corners;
  };
  const auto cases = std::array<Case, 6>{
      Case{"left", quadAt(5.0, -7.0, -6.0, -0.1, 0.1)},  Case{"right", quadAt(5.0, 6.0, 7.0, -0.1, 0.1)},
      Case{"top", quadAt(5.0, -0.1, 0.1, 6.0, 7.0)},     Case{"bottom", quadAt(5.0, -0.1, 0.1, -7.0, -6.0)},
      Case{"hither", quadAt(0.5, -0.1, 0.1, -0.1, 0.1)}, Case{"yon", quadAt(150.0, -0.1, 0.1, -0.1, 0.1)}};
  for (auto const& c : cases) {
    auto out = GMANOutputPolygon();
    check(clipQuad(c.corners, out) == 0,
          std::string("clip: a quad wholly beyond the ") + c.plane + " plane keeps no vertex");
  }
}

void testFaceCoveringTheWindow() {
  auto out = GMANOutputPolygon();
  const auto n = clipQuad(quadAt(5.0, -20.0, 20.0, -20.0, 20.0), out);
  check(n == 4, "clip: a quad larger than the window keeps 4 vertices");
  if (n != 4) {
    return;
  }

  auto onCorner = 0;
  auto quadrants = 0U;
  for (auto i = 0; i < n; ++i) {
    auto const& posn = out.getVertexPosn(i);
    if (near(std::fabs(posn.getX()), sideBound) && near(std::fabs(posn.getY()), sideBound)) {
      ++onCorner;
      quadrants |= 1U << ((posn.getX() > 0.0 ? 1U : 0U) + (posn.getY() > 0.0 ? 2U : 0U));
    }
  }
  check(onCorner == 4 && quadrants == 0xFU,
        "clip: a quad larger than the window clips to the grown window's four corners");
}

} // namespace

int main() {
  testVertexDefaults();
  testClipVertexInterpolation();
  testFaceWhollyInside();
  testFaceBeyondOnePlane();
  testFaceCoveringTheWindow();

  return checkSummary("clip colour holds");
}
