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
 * Under fov=90 the LEFT plane's boundary at z=5 is x=-5. A quad spans
 * x=-7 (colour 0, alpha 0.2) to x=-4 (colour 1, alpha 0.8), so each edge
 * crosses at t = (-5 - -7) / (-4 - -7) = 2/3 and the two clip vertices
 * read colour 0 + (1 - 0) * 2/3 = 2/3 and alpha 0.2 + (0.8 - 0.2) * 2/3 =
 * 0.6. A weight that is the edge's end alpha instead gives colour 0.8 and
 * alpha 0.68.
 *
 * Revert check: restore GMANClipEdge::intersect's colour and alpha weights
 * to e.getAlpha() and the clip-vertex colour and alpha assertions go red.
 *
 * A default-constructed GMANVertex holds location and normal (0, 0, 0), colour
 * DefaultBGColor and alpha DefaultAlpha. Alpha must default
 * to opaque because GMANClipEdge::intersect blends the two end vertices' alpha
 * by the clip parameter, so a vertex left at the default alpha must not
 * corrupt a clipped vertex's alpha.
 *
 * Revert check: change a GMANVertex member's default initializer, such as
 * alpha to GMANAlpha(0.0), colour to GMANColor(1.0) or location to (1, 0, 0),
 * and the vertex-defaults assertions go red.
 */

#include <array>
#include <cmath>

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

bool near(RtFloat a, RtFloat b) { return std::fabs(a - b) <= tolerance; }

template <class Channel> bool channelIs(Channel const& c, RtFloat v) {
  return near(c.getRed(), v) && near(c.getGreen(), v) && near(c.getBlue(), v);
}

template <class Channel> bool channelsMatch(Channel const& a, Channel const& b) {
  return near(a.getRed(), b.getRed()) && near(a.getGreen(), b.getGreen()) && near(a.getBlue(), b.getBlue());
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
  check(channelsMatch(v.getColor(), DefaultBGColor), "vertex: a default colour is DefaultBGColor");
  check(channelsMatch(v.getAlpha(), DefaultAlpha), "vertex: a default alpha is DefaultAlpha");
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
    if (near(x, -1.0)) {
      ++onPlane;
      check(channelIs(out.getVertexColor(i), 2.0 / 3.0), "clip: a clip vertex reads the colour interpolated at t=2/3");
      check(channelIs(out.getVertexAlpha(i), 0.6), "clip: a clip vertex reads the alpha interpolated at t=2/3");
    } else {
      ++inside;
      check(near(x, -0.8), "clip: the inside vertex at x=-4 projects to NDC x=-0.8");
      check(channelIs(out.getVertexColor(i), 1.0), "clip: an inside vertex keeps its colour");
      check(channelIs(out.getVertexAlpha(i), 0.8), "clip: an inside vertex keeps its alpha");
    }
  }
  check(onPlane == 2 && inside == 2, "clip: two vertices land on the LEFT plane and two stay inside");
}

} // namespace

int main() {
  testVertexDefaults();
  testClipVertexInterpolation();

  return checkSummary("clip colour holds");
}
