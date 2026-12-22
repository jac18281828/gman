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
 * A point behind the camera clips rather than wrapping to a plausible
 * pixel; a known world-space point traced through world -> camera ->
 * screen -> NDC -> raster lands on a
 * hand-computed pixel; a polygon straddling the near plane clips to the
 * expected vertex count and intersection point; and backface culling
 * gates on RiSides/RiOrientation rather than culling unconditionally.
 *
 * Revert checks (verified by actually reverting, not asserted):
 *   - Revert GMANTransform::apply to `return p;` (step 1): the full-chain
 *     test's camera-space point stops moving with the object's Translate,
 *     and the raster-pixel assertions go red.
 *   - Revert GMANClipEdge::intersect's `p = s.getCoord() + r*t;` (drop it,
 *     restoring the uninitialized-vector bug): the near-plane vertex count
 *     stays 4 but its NDC z is garbage, not -1.
 *   - Revert GMANClipEdge::clip's `output(isect, out)` back to
 *     `output(current, out)`: the near-plane intersection assertion goes
 *     red because no output vertex has NDC z near -1.
 *   - Revert GMANFace::calcNormal's call site in createParametric, or make
 *     gman::faceVisible unconditional again: the backface test
 *     goes red for both winding orders (see the backface culling section).
 *
 * Step 4: the clipper's other five planes (LEFT, RIGHT, TOP, BOTTOM, and
 * BACK/far) -- testClipperNearPlane above only exercised FRONT/near.
 *
 * The perspective culling term: a face near the
 * silhouette, off-axis enough that the true eye-to-face view vector and
 * the z axis disagree on sign. Revert gman::VSPerspective::facesCamera to
 * `normal.getZ() > 0` and testPerspectiveCullingNearSilhouette goes
 * red -- the orthographic approximation culls a face the real view vector
 * says is visible.
 */

#include <cmath>
#include <cstdio>
#include <string>

#include "check.h"
#include "gmanface.h"
#include "gmanmatrix4.h"
#include "gmanoptions.h"
#include "gmanoutputpolygon.h"
#include "gmanpoint.h"
#include "gmanpolygonclipper.h"
#include "gmantransform.h"
#include "gmanvertex.h"
#include "gmanvsperspective.h"
#include "maketransform.h"

namespace {

bool near(RtFloat a, RtFloat b, RtFloat tol) { return std::fabs(a - b) <= tol; }

GMANOptions::ScreenWindowStruct squareWindow() {
  GMANOptions::ScreenWindowStruct sw;
  sw.left = -1.0;
  sw.right = 1.0;
  sw.bottom = -1.0;
  sw.top = 1.0;
  return sw;
}

// ---- proof item 2: the full chain, a known point to a known pixel ----
void testFullChain() {
  auto sw = squareWindow();

  // Camera setup: "Translate 0 0 5" before RiWorldBegin, matching
  // tests/rib/sphere.rib.
  GMANMatrix4 worldToCamera;
  worldToCamera = worldToCamera * gman::trans<RtFloat>(0.0, 0.0, 5.0);

  auto vs = gman::VSPerspective(100, 100, sw, worldToCamera, 90.0, 1.0, 100.0);

  // The primitive's own CTM: "Translate 1 0 0" declared inside the world
  // block, composed ahead of worldToCamera as it stood at RiWorldBegin --
  // exactly how GMANGraphicState::buildTransform builds a primitive's
  // transform (CTM_new = Local . CTM_old), since RiWorldBegin doesn't reset
  // the CTM (it snapshots it) and a local transform applies to the point
  // before everything already accumulated, not after.
  GMANMatrix4 localTranslate;
  localTranslate = localTranslate * gman::trans<RtFloat>(1.0, 0.0, 0.0);
  auto objectCTM = makeTransform(worldToCamera);
  auto localXform = makeTransform(localTranslate);
  localXform.concat(objectCTM);
  objectCTM = localXform;

  // The sphere's own local origin -- object space, before any transform.
  auto objectSpace = GMANPoint(0.0, 0.0, 0.0);
  auto cameraSpace = objectCTM.apply(objectSpace);
  check(near(cameraSpace.getX(), 1.0, 1e-4) && near(cameraSpace.getY(), 0.0, 1e-4) &&
            near(cameraSpace.getZ(), 5.0, 1e-4),
        "full chain: object CTM carries object space to camera space "
        "(camera Translate 0 0 5, object Translate 1 0 0 -> (1,0,5))");

  // fov=90 -> invT=1, so ndc = (x/z, y/z) = (0.2, 0). Screen window is
  // [-1,1]^2 and the raster is 100x100, so raster.x = 100*(0.2+1)/2 = 60,
  // raster.y = 100 - 100*(0+1)/2 = 50.
  auto raster = vs.project(cameraSpace);
  check(near(raster.getX(), 60.0, 0.5), "full chain: known point lands at the hand-computed raster x (60)");
  check(near(raster.getY(), 50.0, 0.5), "full chain: known point lands at the hand-computed raster y (50)");
}

// ---- proof item 1: a point behind the camera clips ----
void testBehindCameraClips() {
  auto sw = squareWindow();
  GMANMatrix4 identity;
  auto vs = gman::VSPerspective(100, 100, sw, identity, 90.0, 1.0, 100.0);

  // All four corners sit behind the camera (negative camera-space z);
  // none can survive near-plane clipping.
  GMANVertex a, b, c, d;
  a.setLocation(GMANPoint(-1.0, -1.0, -5.0));
  b.setLocation(GMANPoint(1.0, -1.0, -5.0));
  c.setLocation(GMANPoint(1.0, 1.0, -5.0));
  d.setLocation(GMANPoint(-1.0, 1.0, -5.0));
  GMANVertex* verts[4] = {&a, &b, &c, &d};
  auto behind = GMANFace(verts, nullptr);

  GMANPolygonClipper clipper;
  GMANOutputPolygon out;
  auto n = clipper.clip(&behind, out, &vs);
  check(n == 0, "clip: a face entirely behind the camera clips away completely, "
                "rather than wrapping to a plausible-looking pixel");
}

// ---- proof item 4: a polygon straddling the near plane ----
void testClipperNearPlane() {
  auto sw = squareWindow();
  GMANMatrix4 identity;
  auto vs = gman::VSPerspective(100, 100, sw, identity, 90.0, 1.0, 100.0);

  // A quad with two vertices too close (z=0.5, inside near=1) and two
  // safely in the frustum (z=5). x,y stay small enough that only the
  // FRONT (near) plane clips; hand-derived expected result: 4 output
  // vertices, two of them exactly on the near plane (NDC z = -1).
  GMANVertex v0, v1, v2, v3;
  v0.setLocation(GMANPoint(-0.1, -0.1, 0.5));
  v1.setLocation(GMANPoint(0.1, -0.1, 0.5));
  v2.setLocation(GMANPoint(0.1, 0.1, 5.0));
  v3.setLocation(GMANPoint(-0.1, 0.1, 5.0));
  GMANVertex* verts[4] = {&v0, &v1, &v2, &v3};
  auto straddling = GMANFace(verts, nullptr);

  GMANPolygonClipper clipper;
  GMANOutputPolygon out;
  auto n = clipper.clip(&straddling, out, &vs);
  check(n == 4, "clip: a quad straddling the near plane keeps 4 vertices "
                "(2 original + 2 new intersection points)");

  auto onNearPlane = 0;
  for (auto i = 0; i < n; ++i) {
    if (near(out.getVertexPosn(i).getZ(), -1.0, 1e-3)) {
      ++onNearPlane;
    }
  }
  check(onNearPlane == 2, "clip: exactly the two intersection vertices land on the near "
                          "plane (NDC z = -1) -- catches both an unused interpolation "
                          "parameter and a current/isect output swap");
}

// ---- Step 4: the other five of the clipper's six planes ----
// testClipperNearPlane above already covers FRONT. Under fov=90 (invT=1)
// and 100 pixels over a window of width 2, the side planes are |x|<=1.02z and
// |y|<=1.02z; BACK is the far plane, z=100. Each case here places two vertices
// outside a single plane and two inside, at a z away from every other plane's
// own boundary, so exactly one plane clips: a quad clipped this way always
// produces 4 output vertices (2 original + 2 new intersections), matching the
// near plane test's own derivation.
int clipQuad(const GMANPoint& p0, const GMANPoint& p1, const GMANPoint& p2, const GMANPoint& p3,
             gman::VSPerspective const& vs) {
  GMANVertex v0, v1, v2, v3;
  v0.setLocation(p0);
  v1.setLocation(p1);
  v2.setLocation(p2);
  v3.setLocation(p3);
  GMANVertex* verts[4] = {&v0, &v1, &v2, &v3};
  auto quad = GMANFace(verts, nullptr);
  GMANPolygonClipper clipper;
  GMANOutputPolygon out;
  return clipper.clip(&quad, out, &vs);
}

void testClipperOtherFivePlanes() {
  auto sw = squareWindow();
  GMANMatrix4 identity;
  auto vs = gman::VSPerspective(100, 100, sw, identity, 90.0, 1.0, 100.0);

  // LEFT: boundary at x=-1.02z=-5.1, one pixel outside the frame. Two
  // vertices at x=-6 (outside), two at x=-4 (inside).
  auto nLeft = clipQuad(GMANPoint(-6.0, -0.1, 5.0), GMANPoint(-4.0, -0.1, 5.0), GMANPoint(-4.0, 0.1, 5.0),
                        GMANPoint(-6.0, 0.1, 5.0), vs);
  check(nLeft == 4, "clip: a quad straddling the LEFT plane keeps 4 vertices");

  // RIGHT: boundary at x=+1.02z=5.1. Two at x=6 (outside), two at x=4
  // (inside).
  auto nRight = clipQuad(GMANPoint(6.0, -0.1, 5.0), GMANPoint(4.0, -0.1, 5.0), GMANPoint(4.0, 0.1, 5.0),
                         GMANPoint(6.0, 0.1, 5.0), vs);
  check(nRight == 4, "clip: a quad straddling the RIGHT plane keeps 4 vertices");

  // TOP: boundary at y=+1.02z=5.1. Two at y=6 (outside), two at y=4
  // (inside).
  auto nTop = clipQuad(GMANPoint(-0.1, 6.0, 5.0), GMANPoint(0.1, 6.0, 5.0), GMANPoint(0.1, 4.0, 5.0),
                       GMANPoint(-0.1, 4.0, 5.0), vs);
  check(nTop == 4, "clip: a quad straddling the TOP plane keeps 4 vertices");

  // BOTTOM: boundary at y=-1.02z=-5.1. Two at y=-6 (outside), two at y=-4
  // (inside).
  auto nBottom = clipQuad(GMANPoint(-0.1, -6.0, 5.0), GMANPoint(0.1, -6.0, 5.0), GMANPoint(0.1, -4.0, 5.0),
                          GMANPoint(-0.1, -4.0, 5.0), vs);
  check(nBottom == 4, "clip: a quad straddling the BOTTOM plane keeps 4 vertices");

  // BACK (far): boundary at z=100. Two at z=110 (outside), two at z=90
  // (inside). x,y stay near 0 so no side plane also clips.
  auto nBack = clipQuad(GMANPoint(-0.1, -0.1, 110.0), GMANPoint(0.1, -0.1, 110.0), GMANPoint(0.1, 0.1, 90.0),
                        GMANPoint(-0.1, 0.1, 90.0), vs);
  check(nBack == 4, "clip: a quad straddling the BACK (far) plane keeps 4 vertices");
}

// ---- proof item 5: backface culling gated on RiSides/RiOrientation ----
void testBackfaceCulling() {
  auto sw = squareWindow();
  GMANMatrix4 identity;
  auto vs = gman::VSPerspective(100, 100, sw, identity, 90.0, 1.0, 100.0);

  GMANVertex p0, p1, p2, p3;
  p0.setLocation(GMANPoint(-1.0, -1.0, 5.0));
  p1.setLocation(GMANPoint(1.0, -1.0, 5.0));
  p2.setLocation(GMANPoint(1.0, 1.0, 5.0));
  p3.setLocation(GMANPoint(-1.0, 1.0, 5.0));

  // Wound so cross(e1,e2) points toward +z -- facing the camera.
  GMANVertex* windingFacing[4] = {&p0, &p1, &p2, &p3};
  auto facing = GMANFace(windingFacing, nullptr);
  facing.calcNormal();
  facing.setSides(1);
  facing.setOrientation(RI_OUTSIDE);
  check(near(facing.getNormal().getZ(), 1.0, 1e-4), "backface: sanity check, this winding's normal is +z");
  check(gman::faceVisible(vs, facing), "backface: a face whose normal faces the camera is visible");

  // Reverse winding -- normal flips to -z, facing away.
  GMANVertex* windingAway[4] = {&p0, &p3, &p2, &p1};
  auto away = GMANFace(windingAway, nullptr);
  away.calcNormal();
  away.setSides(1);
  away.setOrientation(RI_OUTSIDE);
  check(near(away.getNormal().getZ(), -1.0, 1e-4), "backface: sanity check, the reversed winding's normal is -z");
  check(!gman::faceVisible(vs, away), "backface: a face whose normal faces away from the camera is culled");

  // RiSides 2: both windings stay visible -- the case that catches an
  // unconditional single-sided cull.
  away.setSides(2);
  check(gman::faceVisible(vs, away), "backface: RiSides 2 keeps a face facing away from the camera");
  facing.setSides(2);
  check(gman::faceVisible(vs, facing), "backface: RiSides 2 keeps a face facing the camera too");

  // RiOrientation "inside" inverts which winding counts as facing out.
  away.setSides(1);
  away.setOrientation(RI_INSIDE);
  check(gman::faceVisible(vs, away), "backface: RiOrientation inside flips a culled face to visible");
}

// ---- the perspective culling term ----
void testPerspectiveCullingNearSilhouette() {
  auto sw = squareWindow();
  GMANMatrix4 identity;
  auto vs = gman::VSPerspective(100, 100, sw, identity, 90.0, 1.0, 100.0);

  // A small quad centered at (5, 0, 0.01), spanned by e1=(0,0.02,0) and
  // e2=(0.00002,0.02,0.02) -- both perpendicular to (1, 0, -0.001), so
  // that plane's normal is almost pure +x with a hairline-negative z,
  // exactly the shape of a silhouette point on a sphere translated well
  // off to one side. calcNormal computes cross(v1-v0, v2-v0) = cross(e1,
  // e2) = (0.0004, 0, -0.0000004): direction (1, 0, -0.001), confirmed
  // below before this relies on it.
  auto centroid = GMANPoint(5.0, 0.0, 0.01);
  GMANVertex q0, q1, q2, q3;
  q0.setLocation(GMANPoint(centroid.getX() - 0.00001, centroid.getY() - 0.01, centroid.getZ() - 0.01));
  q1.setLocation(GMANPoint(centroid.getX() - 0.00001, centroid.getY() + 0.01, centroid.getZ() - 0.01));
  q2.setLocation(GMANPoint(centroid.getX() + 0.00001, centroid.getY() + 0.01, centroid.getZ() + 0.01));
  q3.setLocation(GMANPoint(centroid.getX() + 0.00001, centroid.getY() - 0.01, centroid.getZ() + 0.01));
  GMANVertex* verts[4] = {&q0, &q1, &q2, &q3};
  auto face = GMANFace(verts, nullptr);
  face.calcNormal();

  // Confirms the hand derivation above landed where intended before
  // trusting the gman::faceVisible result below: almost pure +x, tiny negative z.
  check(face.getNormal().getX() > 0.99 && face.getNormal().getZ() < 0.0 && face.getNormal().getZ() > -0.01,
        "perspective culling: hand-built near-silhouette quad's own "
        "geometric normal is +x with a hairline-negative z");
  face.setSides(1);
  face.setOrientation(RI_OUTSIDE);

  // Under the orthographic approximation (getZ() > 0), this face's
  // hairline-negative z would cull it. Under the real per-face view
  // vector (eye at the camera-space origin to the centroid, ~(5,0,0.01),
  // almost pure +x) dotted with a normal that is almost pure +x, the
  // result is strongly positive: visible. This is exactly the
  // disagreement step 3 exists to fix.
  check(!(face.getNormal().getZ() > 0.0), "perspective culling: sanity check, the orthographic "
                                          "approximation would have culled this face");
  check(gman::faceVisible(vs, face), "perspective culling: the real per-face view vector keeps this "
                                     "near-silhouette face visible where the orthographic "
                                     "approximation would have culled it");
}

} // namespace

int main() {
  testFullChain();
  testBehindCameraClips();
  testClipperNearPlane();
  testClipperOtherFivePlanes();
  testBackfaceCulling();
  testPerspectiveCullingNearSilhouette();

  return checkSummary("space chain holds");
}
